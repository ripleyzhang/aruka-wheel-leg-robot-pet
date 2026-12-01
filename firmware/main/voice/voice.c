#include "voice.h"
#include "audio/audio_player.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "behavior.h"
#include "network/voice_api.h"
#include "mode_manager/mode_manager.h"
#include "bsp/esp-box-3.h"
#include "esp_afe_config.h"
#include "esp_afe_sr_iface.h"
#include "esp_afe_sr_models.h"
#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mn_iface.h"
#include "esp_mn_models.h"
#include "esp_mn_speech_commands.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/idf_additions.h"
#include "model_path.h"
#include "system/diagnostics.h"

#define SAMPLE_RATE 16000

static const char * TAG = "ARUKA_VOICE";

static esp_codec_dev_handle_t s_mic = NULL;
static const esp_afe_sr_iface_t * s_afe = NULL;
static esp_afe_sr_data_t * s_afe_data = NULL;
static srmodel_list_t * s_models = NULL;
static const esp_mn_iface_t *s_mn;
static model_iface_data_t *s_mn_data;
static EventGroupHandle_t s_ready;
static TaskHandle_t s_feed_task;
static TaskHandle_t s_detect_task;
static bool s_feed_caps;
static bool s_detect_caps;
static volatile bool s_stop_requested;
static volatile bool s_running;
static bool s_mic_opened;
static bool s_commands_allocated;
static uint32_t s_session_serial;
static uint32_t s_active_session;
#define FEED_READY BIT0
#define DETECT_READY BIT1
#define START_FAILED BIT2
#define FEED_STOPPED BIT3
#define DETECT_STOPPED BIT4
#define VOICE_MIN_INTERNAL_FREE (32 * 1024)
#define VOICE_MIN_INTERNAL_BLOCK (12 * 1024)
#define VOICE_MIN_PSRAM_FREE (1024 * 1024)
#define VOICE_MIN_PSRAM_BLOCK (256 * 1024)

static const char *const s_commands[] = {
    "COMPLETE TASK", "NEXT TASK", "NOT NOW", "GRANT WISH", "THANKS"
};

esp_err_t aruka_voice_memory_admission(void) {
  aruka_log_memory("voice admission check");
  size_t internal_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  size_t internal_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  size_t psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  size_t psram_largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (internal_free < VOICE_MIN_INTERNAL_FREE || internal_largest < VOICE_MIN_INTERNAL_BLOCK ||
      psram_free < VOICE_MIN_PSRAM_FREE || psram_largest < VOICE_MIN_PSRAM_BLOCK) {
    ESP_LOGW(TAG, "Voice admission denied: internal=%u/%u PSRAM=%u/%u",
             (unsigned)internal_free, (unsigned)internal_largest,
             (unsigned)psram_free, (unsigned)psram_largest);
    return ESP_ERR_NO_MEM;
  }
  return ESP_OK;
}

static BaseType_t create_voice_task(TaskFunction_t entry, const char *name,
                                    uint32_t stack_bytes, UBaseType_t priority,
                                    BaseType_t core, TaskHandle_t *task_handle, bool *uses_caps) {
  *uses_caps = false;
#if CONFIG_SPIRAM && CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
  BaseType_t result = xTaskCreatePinnedToCoreWithCaps(
      entry, name, stack_bytes, NULL, priority, task_handle, core,
      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (result == pdPASS) {
    *uses_caps = true;
    return result;
  }
  ESP_LOGW(TAG, "%s PSRAM stack allocation failed; trying internal RAM", name);
#endif
  return xTaskCreatePinnedToCore(entry, name, stack_bytes, NULL, priority, task_handle, core);
}

static void park_voice_worker(EventBits_t stopped) {
  xEventGroupSetBits(s_ready, stopped);
  // The owner deletes the parked worker with its matching allocation API.
  for (;;) vTaskSuspend(NULL);
}

static void delete_voice_worker(TaskHandle_t *handle, bool uses_caps) {
  if (!*handle) return;
#if CONFIG_SPIRAM && CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
  if (uses_caps) vTaskDeleteWithCaps(*handle);
  else
#endif
    vTaskDelete(*handle);
  *handle = NULL;
}

// continuously capture microphone data.
static void audio_feed_task(void * arg) {
  const int chunk = s_afe->get_feed_chunksize(s_afe_data);
  const int channels = s_afe->get_feed_channel_num(s_afe_data);

  if (chunk <= 0 || channels <= 0) {
    ESP_LOGE(TAG, "Invalid AFE feed geometry: chunk=%d channels=%d", chunk, channels);
    park_voice_worker(START_FAILED | FEED_STOPPED);
    return;
  }
  const size_t bytes = (size_t)chunk * channels * sizeof(int16_t);

  int16_t *buffer = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  bool buffer_psram = buffer != NULL;
  if (!buffer) buffer = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

  if (!buffer) {
    ESP_LOGE(TAG, "Cannot allocate feed buffer");
    ESP_LOGI(TAG, "Audio feed task stack high-water=%u bytes",
             (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
    park_voice_worker(START_FAILED | FEED_STOPPED);
    return;
  }

  ESP_LOGI(TAG, "Audio feed started: %d samples, %d channels", chunk, channels);
  xEventGroupSetBits(s_ready, FEED_READY);

  unsigned read_errors = 0;
  while (!s_stop_requested) {
    int ret = esp_codec_dev_read(s_mic, buffer, bytes);

    if (ret != 0) {
      if (++read_errors >= 20) {
        ESP_LOGE(TAG, "Microphone read failed repeatedly; stopping Voice session (%d)", ret);
        s_stop_requested = true;
        s_running = false;
        xEventGroupSetBits(s_ready, START_FAILED);
        break;
      }
      ESP_LOGW(TAG, "Microphone read error %u/20: %d", read_errors, ret);
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    read_errors = 0;

    if (s_afe->feed(s_afe_data, buffer) < 0) {
      ESP_LOGE(TAG, "AFE feed failed; stopping Voice session");
      s_stop_requested = true;
      s_running = false;
      xEventGroupSetBits(s_ready, START_FAILED);
      break;
    }
  }
  heap_caps_free(buffer);
  ESP_LOGI(TAG, "Audio feed task stack high-water=%u bytes; feed buffer=%s",
           (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)),
           buffer_psram ? "PSRAM" : "internal");
  park_voice_worker(FEED_STOPPED);
}

static esp_err_t init_multinet(const esp_mn_iface_t ** out_mn,
                               model_iface_data_t ** out_data) {
  // Find the selected English MultiNet model.
  char * mn_name = esp_srmodel_filter(s_models, ESP_MN_PREFIX, ESP_MN_ENGLISH);

  if (mn_name == NULL) {
    ESP_LOGE(TAG, "English MultiNet model not found");
    return ESP_ERR_NOT_FOUND;
  }
  if (strcmp(mn_name, "mn6_en") != 0) {
    ESP_LOGE(TAG, "Expected MultiNet6 English model mn6_en, found %s", mn_name);
    return ESP_ERR_NOT_SUPPORTED;
  }

  ESP_LOGI(TAG, "MultiNet model: %s", mn_name);

  const esp_mn_iface_t * mn = esp_mn_handle_from_name(mn_name);

  if (mn == NULL) {
    ESP_LOGE(TAG, "MultiNet interface unavailable");
    return ESP_FAIL;
  }

  // 6000 ms recognition timeout.
  model_iface_data_t * data = mn->create(mn_name, 6000);

  if (data == NULL) {
    ESP_LOGE(TAG, "MultiNet model creation failed");
    return ESP_ERR_NO_MEM;
  }

  esp_err_t ret = esp_mn_commands_alloc(mn, data);
  if (ret != ESP_OK) {
    mn->destroy(data);
    return ret;
  }
  s_commands_allocated = true;
  ret = esp_mn_commands_clear();
  for (int i = 0; ret == ESP_OK && i < 5; ++i) {
    ret = esp_mn_commands_add(i + 1, s_commands[i]);
  }
  if (ret != ESP_OK) goto command_failure;

  // The installed API returns an error-list pointer, not esp_err_t.
  esp_mn_error_t *errors = esp_mn_commands_update();
  if (errors) {
    for (int i = 0; i < errors->num; ++i) {
      ESP_LOGE(TAG, "MultiNet rejected phrase: %s", errors->phrases[i]->string);
    }
    ret = ESP_ERR_NOT_SUPPORTED;
    goto command_failure;
  }
  for (int i = 0; i < 5; ++i) {
    ESP_LOGI(TAG, "Registered command %d: %s", i + 1, s_commands[i]);
  }

  mn->print_active_speech_commands(data);

  *out_mn = mn;
  *out_data = data;

  ESP_LOGI(TAG, "MultiNet initialized successfully");
  return ESP_OK;

command_failure:
  esp_mn_commands_free();
  s_commands_allocated = false;
  mn->destroy(data);
  return ret;
}

static esp_err_t execute_voice_command(int command_id, uint32_t session) {
  static const aruka_event_type_t events[] = {
      ARUKA_EVENT_TASK_COMPLETION_REQUESTED,
      ARUKA_EVENT_NEXT_TASK_REQUESTED,
      ARUKA_EVENT_REMIND_LATER_REQUESTED,
      ARUKA_EVENT_REWARD_CLAIM_REQUESTED,
      ARUKA_EVENT_PRAISE_RECEIVED
  };
  if (command_id < 1 || command_id > 5) return ESP_ERR_INVALID_ARG;
  ESP_LOGI(TAG, "Intent detected: %s (user request)", s_commands[command_id - 1]);
  return aruka_behavior_post_voice_event(events[command_id - 1], session);
}

static void wake_detect_task(void * arg) {
  const esp_mn_iface_t *mn = s_mn;
  model_iface_data_t *mn_data = s_mn_data;

  const int afe_chunk = s_afe->get_fetch_chunksize(s_afe_data);

  const int mn_chunk = mn->get_samp_chunksize(mn_data);

  if (afe_chunk != mn_chunk) {
    ESP_LOGE(TAG, "Chunk mismatch: AFE=%d MultiNet=%d", afe_chunk, mn_chunk);
    ESP_LOGI(TAG, "Detect task stack high-water=%u bytes",
             (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
    park_voice_worker(START_FAILED | DETECT_STOPPED);
    return;
  }

  typedef enum { LOADING, RESPONDING, LISTENING, PROCESSING } voice_phase_t;
  voice_phase_t phase = LOADING;
  bool load_sent = false;
  bool arm_sent = false;
  bool speech_before_deadline = false;
  uint32_t session = 0;
  TickType_t listening_since = 0;
  const TickType_t listen_ticks = pdMS_TO_TICKS(20000);
  const TickType_t grace_ticks = pdMS_TO_TICKS(1000);

  ESP_LOGI(TAG, "Voice LOADING");
  xEventGroupSetBits(s_ready, DETECT_READY);
  while (!s_stop_requested) {
    afe_fetch_result_t *result = s_afe->fetch_with_delay(s_afe_data, pdMS_TO_TICKS(100));
    if (!result || result->ret_value == ESP_FAIL) result = NULL;
    if (aruka_mode_manager_state() != ARUKA_MODE_VOICE_ACTIVE) continue;

    bool audio = aruka_audio_is_busy();
    bool pending = aruka_behavior_voice_event_pending() || aruka_voice_api_pending();
    if (phase == LOADING && !load_sent) {
      if (pending || audio) continue;
      if (++s_session_serial == 0) ++s_session_serial;
      s_active_session = s_session_serial;
      load_sent = aruka_behavior_post_voice_event(ARUKA_EVENT_VOICE_LOAD, s_active_session) == ESP_OK;
      continue;
    }
    if (phase == LOADING || phase == PROCESSING || phase == RESPONDING) {
      if (phase != RESPONDING && (audio || !pending)) {
        phase = RESPONDING;
        ESP_LOGD(TAG, "Voice RESPONDING");
      }
      if (audio || pending) continue;
      if (!arm_sent) {
        if (++s_session_serial == 0) ++s_session_serial;
        session = s_active_session = s_session_serial;
        arm_sent = aruka_behavior_post_voice_event(ARUKA_EVENT_VOICE_ROUND_READY, session) == ESP_OK;
        continue;
      }
      mn->clean(mn_data);
      listening_since = xTaskGetTickCount();
      speech_before_deadline = false;
      arm_sent = false;
      phase = LISTENING;
      ESP_LOGI(TAG, "Voice LISTENING (20 seconds)");
      continue;
    }

    TickType_t elapsed = xTaskGetTickCount() - listening_since;
    if (elapsed < listen_ticks && result) speech_before_deadline = result->vad_state == VAD_SPEECH;
    if (elapsed >= listen_ticks && (!speech_before_deadline || elapsed >= listen_ticks + grace_ticks)) {
      ESP_LOGI(TAG, "Voice session timed out");
      break;
    }
    if (!result || audio || pending) continue;
    esp_mn_state_t state = mn->detect(mn_data, result->data);
    if (state == ESP_MN_STATE_TIMEOUT) {
      mn->clean(mn_data);
      continue;
    }
    if (state != ESP_MN_STATE_DETECTED) continue;
    esp_mn_results_t *cmd = mn->get_results(mn_data);
    if (!cmd || cmd->num == 0 || execute_voice_command(cmd->command_id[0], session) != ESP_OK) {
      mn->clean(mn_data);
      continue;
    }
    ESP_LOGI(TAG, "Voice PROCESSING command=%d", cmd->command_id[0]);
    phase = PROCESSING;
  }

  if (s_active_session)
    (void)aruka_behavior_end_voice_session(s_active_session);
  ESP_LOGI(TAG, "Detect task stack high-water=%u bytes",
           (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
  s_running = false;
  park_voice_worker(DETECT_STOPPED);
}

esp_err_t aruka_voice_init(void) {
  if (s_running || s_feed_task || s_detect_task || s_mic || s_models || s_afe_data || s_mn_data)
    return ESP_ERR_INVALID_STATE;
  s_stop_requested = false;
  ESP_LOGI(TAG, "Initializing touch-activated ESP-SR voice...");
  aruka_log_memory("voice activation before allocations");
  esp_err_t admission = aruka_voice_memory_admission();
  if (admission != ESP_OK) return admission;

  // Initialize the onboard microphone.
  s_mic = bsp_audio_codec_microphone_init();

  if (!s_mic) {
    ESP_LOGE(TAG, "Microphone init failed");
    return ESP_FAIL;
  }

  esp_codec_dev_sample_info_t format = {
      .sample_rate = SAMPLE_RATE,
      .channel = 1,
      .bits_per_sample = 16,
  };

  if (esp_codec_dev_open(s_mic, &format) != 0) {
    ESP_LOGE(TAG, "Cannot open microphone");
    return ESP_FAIL;
  }
  s_mic_opened = true;

  // The model partition is named "model".
  s_models = esp_srmodel_init("model");

  if (!s_models || s_models->num == 0) {
    ESP_LOGE(TAG, "No ESP-SR models found");
    return ESP_FAIL;
  }

  ESP_LOGI(TAG, "Found %d speech models", s_models->num);

  // One microphone channel: "M".
  afe_config_t * config = afe_config_init("M", s_models, AFE_TYPE_SR, AFE_MODE_LOW_COST);

  if (!config) {
    ESP_LOGE(TAG, "AFE config failed");
    return ESP_FAIL;
  }

  // Voice is explicitly armed by touch; do not allocate or execute WakeNet.
  config->wakenet_init = false;
  config->vad_init = true;
  ESP_LOGI(TAG, "AFE input M (no playback reference); half-duplex output suppression enabled");

  s_afe = esp_afe_handle_from_config(config);

  if (!s_afe) {
    ESP_LOGE(TAG, "AFE interface init failed");
    afe_config_free(config);
    return ESP_FAIL;
  }

  s_afe_data = s_afe->create_from_config(config);
  afe_config_free(config);

  if (!s_afe_data) {
    ESP_LOGE(TAG, "AFE instance creation failed");
    return ESP_FAIL;
  }
  aruka_log_memory("voice AFE initialized");

  esp_err_t ret = init_multinet(&s_mn, &s_mn_data);
  if (ret != ESP_OK) return ret;
  aruka_log_memory("voice MultiNet initialized");
  s_ready = xEventGroupCreate();
  if (!s_ready) return ESP_ERR_NO_MEM;

  BaseType_t feed_ok = create_voice_task(
      audio_feed_task, "aruka_audio_feed", 8192, 5, 0, &s_feed_task, &s_feed_caps);

  if (feed_ok != pdPASS) {
    ESP_LOGE(TAG, "Cannot create feed task");
    ESP_LOGE(TAG, "Cannot create feed task (internal free=%u, PSRAM free=%u)",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    return ESP_ERR_NO_MEM;
  }

  BaseType_t detect_ok = create_voice_task(
      wake_detect_task, "aruka_voice_detect", 8192, 5, 1, &s_detect_task, &s_detect_caps);

  if (detect_ok != pdPASS) {
    ESP_LOGE(TAG, "Cannot create detection task");
    ESP_LOGE(TAG, "Cannot create detection task (internal free=%u, PSRAM free=%u)",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    s_stop_requested = true;
    if (s_mic_opened) {
      (void)esp_codec_dev_close(s_mic);
      s_mic_opened = false;
    }
    xEventGroupWaitBits(s_ready, FEED_STOPPED, pdFALSE, pdTRUE, pdMS_TO_TICKS(3000));
    return ESP_ERR_NO_MEM;
  }

  // Wait for either readiness or an explicit task failure; a failed task must
  // not force the full startup timeout while the other task continues.
  TickType_t start = xTaskGetTickCount();
  EventBits_t ready;
  while (true) {
    ready = xEventGroupGetBits(s_ready);
    if ((ready & (FEED_READY | DETECT_READY)) == (FEED_READY | DETECT_READY) ||
        (ready & (START_FAILED | FEED_STOPPED | DETECT_STOPPED)) ||
        xTaskGetTickCount() - start >= pdMS_TO_TICKS(10000)) break;
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  if ((ready & (START_FAILED | FEED_STOPPED | DETECT_STOPPED)) ||
      !s_feed_task || !s_detect_task ||
      (ready & (FEED_READY | DETECT_READY)) !=
      (FEED_READY | DETECT_READY)) {
    ESP_LOGE(TAG, "Voice task startup failed/timed out");
    return ESP_FAIL;
  }
  ESP_LOGI(TAG, "Aruka voice system initialized");
  s_running = true;
  ESP_LOGI(TAG, "Voice task stack high-water feed=%u detect=%u bytes",
           (unsigned)(uxTaskGetStackHighWaterMark(s_feed_task) * sizeof(StackType_t)),
           (unsigned)(uxTaskGetStackHighWaterMark(s_detect_task) * sizeof(StackType_t)));
  aruka_log_memory("voice recognition ready");

  return ESP_OK;
}

esp_err_t aruka_voice_stop(void) {
  if (!s_running && !s_feed_task && !s_detect_task && !s_mic && !s_models &&
      !s_afe && !s_afe_data && !s_mn && !s_mn_data && !s_ready)
    return ESP_OK;
  s_stop_requested = true;
  if (s_mic && s_mic_opened) {
    (void)esp_codec_dev_close(s_mic); // unblocks a pending PCM read
    s_mic_opened = false;
  }
  EventBits_t required = 0;
  if (s_feed_task) required |= FEED_STOPPED;
  if (s_detect_task) required |= DETECT_STOPPED;
  EventBits_t stopped = required;
  if (required && s_ready) {
    stopped = xEventGroupWaitBits(s_ready, required, pdFALSE, pdTRUE, pdMS_TO_TICKS(5000));
  }
  if ((stopped & required) != required) {
    ESP_LOGE(TAG, "Voice workers did not stop; retaining resources they may access");
    return ESP_ERR_TIMEOUT;
  }
  TickType_t park_start = xTaskGetTickCount();
  while ((s_feed_task && eTaskGetState(s_feed_task) != eSuspended) ||
         (s_detect_task && eTaskGetState(s_detect_task) != eSuspended)) {
    if (xTaskGetTickCount() - park_start >= pdMS_TO_TICKS(500)) return ESP_ERR_TIMEOUT;
    vTaskDelay(1);
  }
  delete_voice_worker(&s_feed_task, s_feed_caps);
  delete_voice_worker(&s_detect_task, s_detect_caps);
  if (s_commands_allocated) {
    esp_mn_commands_free();
    s_commands_allocated = false;
  }
  if (s_mn_data && s_mn) s_mn->destroy(s_mn_data);
  s_mn_data = NULL;
  s_mn = NULL;
  if (s_afe_data && s_afe) s_afe->destroy(s_afe_data);
  s_afe_data = NULL;
  s_afe = NULL;
  if (s_models) esp_srmodel_deinit(s_models);
  s_models = NULL;
  if (s_mic) { esp_codec_dev_delete(s_mic); s_mic = NULL; }
  if (s_ready) { vEventGroupDelete(s_ready); s_ready = NULL; }
  s_active_session = 0;
  s_running = false;
  s_stop_requested = false;
  ESP_LOGI(TAG, "Voice session stopped; ESP-SR allocations released");
  aruka_log_memory("voice cleanup complete");
  return ESP_OK;
}

bool aruka_voice_is_running(void) { return s_running; }
