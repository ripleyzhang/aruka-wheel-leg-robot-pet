#include "voice.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "audio/audio_player.h"
#include "behavior.h"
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
#include "freertos/event_groups.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mode_manager/mode_manager.h"
#include "model_path.h"
#include "network/voice_api.h"
#include "system/diagnostics.h"

#define SAMPLE_RATE 16000
#define LISTEN_MS 20000
#define SPEECH_GRACE_MS 1000
#define RECENT_SPEECH_MS 800
#define PRIME_TIMEOUT_MS 1200

static const char * TAG = "ARUKA_VOICE";

static esp_codec_dev_handle_t s_mic = NULL;
static const esp_afe_sr_iface_t * s_afe = NULL;
static esp_afe_sr_data_t * s_afe_data = NULL;
static srmodel_list_t * s_models = NULL;
static const esp_mn_iface_t * s_mn;
static model_iface_data_t * s_mn_data;
static EventGroupHandle_t s_ready;
static SemaphoreHandle_t s_feed_lock;
static unsigned s_priming_frames;  // guarded by s_feed_lock
static TaskHandle_t s_feed_task;
static TaskHandle_t s_detect_task;
static bool s_feed_caps;
static bool s_detect_caps;
static atomic_bool s_stop_requested;
static atomic_bool s_running;
static bool s_mic_opened;
static bool s_commands_allocated;
static uint32_t s_round_serial;
static uint32_t s_active_round;
#define FEED_READY BIT0
#define DETECT_READY BIT1
#define START_FAILED BIT2
#define FEED_STOPPED BIT3
#define DETECT_STOPPED BIT4
#define AFE_CAPTURE BIT5
#define AFE_PRIMED BIT6
#define VOICE_MIN_INTERNAL_FREE (32 * 1024)
#define VOICE_MIN_INTERNAL_BLOCK (12 * 1024)
#define VOICE_MIN_PSRAM_FREE (1024 * 1024)
#define VOICE_MIN_PSRAM_BLOCK (256 * 1024)

// The array index + 1 is the MultiNet command ID.
static const struct {
  const char * phrase;
  aruka_event_type_t event;
} s_commands[] = {
    {"COMPLETE TASK", ARUKA_EVENT_TASK_COMPLETION_REQUESTED},
    {"NEXT TASK", ARUKA_EVENT_NEXT_TASK_REQUESTED},
    {"NOT NOW", ARUKA_EVENT_REMIND_LATER_REQUESTED},
    {"GRANT WISH", ARUKA_EVENT_REWARD_CLAIM_REQUESTED},
    {"THANKS", ARUKA_EVENT_PRAISE_RECEIVED},
};

#define COMMAND_COUNT ((int)(sizeof(s_commands) / sizeof(s_commands[0])))

esp_err_t aruka_voice_memory_admission(void) {
  aruka_log_memory("voice admission check");
  size_t internal_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  size_t internal_largest =
      heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  size_t psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  size_t psram_largest =
      heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (internal_free < VOICE_MIN_INTERNAL_FREE ||
      internal_largest < VOICE_MIN_INTERNAL_BLOCK || psram_free < VOICE_MIN_PSRAM_FREE ||
      psram_largest < VOICE_MIN_PSRAM_BLOCK) {
    ESP_LOGW(TAG,
             "Voice admission denied: internal=%u/%u PSRAM=%u/%u",
             (unsigned)internal_free,
             (unsigned)internal_largest,
             (unsigned)psram_free,
             (unsigned)psram_largest);
    return ESP_ERR_NO_MEM;
  }
  return ESP_OK;
}

static BaseType_t create_voice_task(TaskFunction_t entry,
                                    const char * name,
                                    uint32_t stack_bytes,
                                    UBaseType_t priority,
                                    BaseType_t core,
                                    TaskHandle_t * task_handle,
                                    bool * uses_caps) {
  *uses_caps = false;
#if CONFIG_SPIRAM && CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
  BaseType_t result =
      xTaskCreatePinnedToCoreWithCaps(entry,
                                      name,
                                      stack_bytes,
                                      NULL,
                                      priority,
                                      task_handle,
                                      core,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (result == pdPASS) {
    *uses_caps = true;
    return result;
  }
  ESP_LOGW(TAG, "%s PSRAM stack allocation failed; trying internal RAM", name);
#endif
  return xTaskCreatePinnedToCore(
      entry, name, stack_bytes, NULL, priority, task_handle, core);
}

static void park_voice_worker(EventBits_t stopped) {
  xEventGroupSetBits(s_ready, stopped);
  // The owner deletes the parked worker with its matching allocation API.
  for (;;)
    vTaskSuspend(NULL);
}

static void delete_voice_worker(TaskHandle_t * handle, bool uses_caps) {
  if (!*handle)
    return;
#if CONFIG_SPIRAM && CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
  if (uses_caps)
    vTaskDeleteWithCaps(*handle);
  else
#endif
    vTaskDelete(*handle);
  *handle = NULL;
}

// continuously capture microphone data.
static void audio_feed_task(void * arg) {
  (void)arg;
  const int chunk = s_afe->get_feed_chunksize(s_afe_data);
  const int channels = s_afe->get_feed_channel_num(s_afe_data);

  if (chunk <= 0 || channels != 1) {
    ESP_LOGE(TAG, "Invalid AFE feed geometry: chunk=%d channels=%d", chunk, channels);
    park_voice_worker(START_FAILED | FEED_STOPPED);
    return;
  }
  const size_t bytes = (size_t)chunk * channels * sizeof(int16_t);

  int16_t * buffer = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!buffer)
    buffer = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

  if (!buffer) {
    ESP_LOGE(TAG, "Cannot allocate feed buffer");
    park_voice_worker(START_FAILED | FEED_STOPPED);
    return;
  }

  ESP_LOGI(TAG, "Audio feed started: %d samples, %d channels", chunk, channels);
  xEventGroupSetBits(s_ready, FEED_READY);

  unsigned read_errors = 0;
  while (!s_stop_requested) {
    int ret = esp_codec_dev_read(s_mic, buffer, bytes);

    if (s_stop_requested)
      break;
    if (ret != 0) {
      if (++read_errors >= 20) {
        ESP_LOGE(
            TAG, "Microphone read failed repeatedly; stopping Voice session (%d)", ret);
        s_stop_requested = true;
        s_running = false;
        xEventGroupSetBits(s_ready, START_FAILED);
        break;
      }
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    read_errors = 0;

    if (xSemaphoreTake(s_feed_lock, pdMS_TO_TICKS(100)) != pdTRUE)
      continue;
    int fed = 0;
    if (xEventGroupGetBits(s_ready) & AFE_CAPTURE) {
      fed = s_afe->feed(s_afe_data, buffer);
      if (fed >= 0 && s_priming_frames < 3 && ++s_priming_frames == 3)
        xEventGroupSetBits(s_ready, AFE_PRIMED);
    }  // Keep draining I2S during paused capture to discard stale samples.
    xSemaphoreGive(s_feed_lock);
    if (fed < 0) {
      ESP_LOGE(TAG, "AFE feed failed; stopping Voice session");
      s_stop_requested = true;
      s_running = false;
      xEventGroupSetBits(s_ready, START_FAILED);
      break;
    }
  }
  heap_caps_free(buffer);
  park_voice_worker(FEED_STOPPED);
}

static esp_err_t init_multinet(void) {
  char * name = esp_srmodel_filter(s_models, ESP_MN_PREFIX, ESP_MN_ENGLISH);
  if (!name || strcmp(name, "mn6_en") != 0) {
    ESP_LOGE(TAG, "MultiNet6 English model not found");
    return ESP_ERR_NOT_FOUND;
  }
  s_mn = esp_mn_handle_from_name(name);
  if (!s_mn)
    return ESP_FAIL;
  s_mn_data = s_mn->create(name, 6000);
  if (!s_mn_data)
    return ESP_ERR_NO_MEM;

  esp_err_t ret = esp_mn_commands_alloc(s_mn, s_mn_data);
  if (ret != ESP_OK)
    return ret;
  s_commands_allocated = true;
  ret = esp_mn_commands_clear();
  for (int i = 0; ret == ESP_OK && i < COMMAND_COUNT; ++i)
    ret = esp_mn_commands_add(i + 1, s_commands[i].phrase);
  if (ret != ESP_OK)
    return ret;

  esp_mn_error_t * errors = esp_mn_commands_update();
  if (errors) {
    for (int i = 0; i < errors->num; ++i)
      ESP_LOGE(TAG, "MultiNet rejected phrase: %s", errors->phrases[i]->string);
    return ESP_ERR_NOT_SUPPORTED;
  }
  for (int i = 0; i < COMMAND_COUNT; ++i) {
    esp_mn_phrase_t * phrase = esp_mn_commands_get_from_string(s_commands[i].phrase);
    if (!phrase || phrase->command_id != i + 1) {
      ESP_LOGE(TAG, "Command registration mismatch for ID=%d", i + 1);
      return ESP_ERR_INVALID_STATE;
    }
    ESP_LOGI(TAG, "Registered command %d: %s", i + 1, s_commands[i].phrase);
  }
  return ESP_OK;
}

static esp_err_t execute_voice_command(int id, uint32_t round) {
  if (id < 1 || id > COMMAND_COUNT)
    return ESP_ERR_INVALID_ARG;
  ESP_LOGI(TAG, "Intent detected: %s", s_commands[id - 1].phrase);
  return aruka_behavior_post_voice_event(s_commands[id - 1].event, round);
}

// The Behavior queue and API worker own business operations. Voice only
// waits for their completion and for the speaker to become idle.
static bool wait_for_feedback(void) {
  while (!s_stop_requested) {
    if (aruka_mode_manager_state() == ARUKA_MODE_VOICE_ACTIVE &&
        !aruka_voice_api_pending() && !aruka_behavior_voice_event_pending() &&
        !aruka_voice_api_pending() && !aruka_audio_is_busy())
      return true;
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  return false;
}

static bool post_round_event(aruka_event_type_t event) {
  if (++s_round_serial == 0)
    ++s_round_serial;
  if (aruka_behavior_post_voice_event(event, s_round_serial) != ESP_OK) {
    ESP_LOGE(TAG, "Cannot enqueue voice event %d", (int)event);
    return false;
  }
  s_active_round = s_round_serial;
  return true;
}

static void pause_capture(void) {
  xEventGroupClearBits(s_ready, AFE_CAPTURE | AFE_PRIMED);
}

static bool start_capture(void) {
  if (s_stop_requested)
    return false;
  if (xSemaphoreTake(s_feed_lock, pdMS_TO_TICKS(100)) != pdTRUE)
    return false;
  // Feed and AFE reset must never run concurrently.
  s_priming_frames = 0;
  int ret = s_afe->reset_buffer(s_afe_data);
  xSemaphoreGive(s_feed_lock);
  if (ret < 0) {
    ESP_LOGE(TAG, "AFE reset failed: %d", ret);
    return false;
  }
  s_mn->clean(s_mn_data);
  xEventGroupClearBits(s_ready, AFE_PRIMED);
  xEventGroupSetBits(s_ready, AFE_CAPTURE);
  TickType_t start = xTaskGetTickCount();
  while (!s_stop_requested &&
         xTaskGetTickCount() - start < pdMS_TO_TICKS(PRIME_TIMEOUT_MS)) {
    if (xEventGroupWaitBits(s_ready, AFE_PRIMED, pdFALSE, pdTRUE, pdMS_TO_TICKS(40)) &
        AFE_PRIMED)
      return !s_stop_requested;
  }
  pause_capture();
  if (!s_stop_requested)
    ESP_LOGE(TAG, "AFE priming timed out");
  return false;
}

// A listening window may extend by at most one second for speech that
// was already present before its deadline. All times are relative ticks.
static bool listening_open(TickType_t elapsed, bool speech_seen, TickType_t last_speech) {
  const TickType_t duration = pdMS_TO_TICKS(LISTEN_MS);
  return elapsed < duration ||
         (speech_seen && duration - last_speech <= pdMS_TO_TICKS(RECENT_SPEECH_MS) &&
          elapsed < duration + pdMS_TO_TICKS(SPEECH_GRACE_MS));
}

// Return a command ID, 0 to end the session, or -1 to rearm after playback.
// Voice only recognizes commands; Behavior owns task/wish semantics.
static int listen_for_command(void) {
  const TickType_t start = xTaskGetTickCount();
  TickType_t last_speech = 0;
  bool speech_seen = false;
  ESP_LOGI(TAG, "Voice LISTENING (%d seconds)", LISTEN_MS / 1000);

  while (!s_stop_requested && aruka_mode_manager_state() == ARUKA_MODE_VOICE_ACTIVE) {
    if (!listening_open(xTaskGetTickCount() - start, speech_seen, last_speech))
      break;
    afe_fetch_result_t * frame = s_afe->fetch_with_delay(s_afe_data, pdMS_TO_TICKS(100));
    if (s_stop_requested)
      return 0;
    TickType_t elapsed = xTaskGetTickCount() - start;
    if (!listening_open(elapsed, speech_seen, last_speech))
      break;
    if (!frame || frame->ret_value == ESP_FAIL || !frame->data) {
      vTaskDelay(1);
      continue;
    }
    // Never recognize unexpected audio from the device itself.
    if (aruka_audio_is_busy()) {
      ESP_LOGW(TAG, "Unexpected playback during LISTENING; rearming after feedback");
      return -1;
    }
    if (frame->vad_state == VAD_SPEECH && elapsed < pdMS_TO_TICKS(LISTEN_MS)) {
      last_speech = elapsed;
      speech_seen = true;
    }

    esp_mn_state_t state = s_mn->detect(s_mn_data, frame->data);
    if (state == ESP_MN_STATE_TIMEOUT) {
      s_mn->clean(s_mn_data);
      speech_seen = false;
      continue;
    }
    if (state != ESP_MN_STATE_DETECTED)
      continue;

    esp_mn_results_t * result = s_mn->get_results(s_mn_data);
    if (result && result->num > 0 && result->num <= ESP_MN_RESULT_MAX_NUM) {
      int id = result->command_id[0];
      float score = result->prob[0];
      bool recent_speech =
          speech_seen && elapsed - last_speech <= pdMS_TO_TICKS(RECENT_SPEECH_MS);
      ESP_LOGI(TAG,
               "MultiNet id=%d phrase=%d score=%.3f recent_speech=%d",
               id,
               result->phrase_id[0],
               (double)score,
               recent_speech);
      // Use the model's best command; no raw text, rival score or special NEXT policy.
      if (id >= 1 && id <= COMMAND_COUNT && score > 0.0f && score <= 1.0f &&
          recent_speech)
        return id;
    }
    s_mn->clean(s_mn_data);
    speech_seen = false;
  }
  if (!s_stop_requested)
    ESP_LOGI(TAG, "Voice listening ended");
  return 0;
}

static void voice_detect_task(void * arg) {
  (void)arg;
  int afe_chunk = s_afe->get_fetch_chunksize(s_afe_data);
  int mn_chunk = s_mn->get_samp_chunksize(s_mn_data);
  if (afe_chunk <= 0 || afe_chunk != mn_chunk) {
    ESP_LOGE(TAG, "Chunk mismatch: AFE=%d MultiNet=%d", afe_chunk, mn_chunk);
    park_voice_worker(START_FAILED | DETECT_STOPPED);
    return;
  }

  xEventGroupSetBits(s_ready, DETECT_READY);
  ESP_LOGI(TAG, "Voice LOADING");
  // Exactly one initial load per activation. NEXT TASK is dispatched only
  // through the recognized command event, never through this loop itself.
  if (wait_for_feedback() && post_round_event(ARUKA_EVENT_VOICE_LOAD)) {
    while (wait_for_feedback()) {
      ESP_LOGI(TAG, "Voice RESPONDING / preparing next listening window");
      if (!post_round_event(ARUKA_EVENT_VOICE_ROUND_READY) || !wait_for_feedback() ||
          !start_capture())
        break;

      int command = listen_for_command();
      pause_capture();
      if (!command || s_stop_requested ||
          aruka_mode_manager_state() != ARUKA_MODE_VOICE_ACTIVE)
        break;
      if (command < 0 || aruka_audio_is_busy())
        continue;

      ESP_LOGI(TAG,
               "Voice PROCESSING round=%lu command=%s",
               (unsigned long)s_active_round,
               s_commands[command - 1].phrase);
      if (execute_voice_command(command, s_active_round) != ESP_OK) {
        ESP_LOGE(TAG, "Cannot dispatch recognized command");
        break;
      }
      // Next iteration waits for API, Behavior and WAV feedback to finish.
    }
  }
  pause_capture();
  s_stop_requested = true;
  if (s_active_round)
    (void)aruka_behavior_end_voice_session(s_active_round);
  s_running = false;
  park_voice_worker(DETECT_STOPPED);
}

esp_err_t aruka_voice_init(void) {
  if (s_running || s_feed_task || s_detect_task || s_mic || s_models || s_afe_data ||
      s_mn_data || s_ready || s_feed_lock)
    return ESP_ERR_INVALID_STATE;
  s_stop_requested = false;
  esp_err_t ret = aruka_voice_memory_admission();
  if (ret != ESP_OK)
    return ret;

  ret = ESP_FAIL;
  s_mic = bsp_audio_codec_microphone_init();
  if (!s_mic)
    goto fail;
  esp_codec_dev_sample_info_t format = {
      .sample_rate = SAMPLE_RATE,
      .channel = 1,
      .bits_per_sample = 16,
  };
  if (esp_codec_dev_open(s_mic, &format) != 0)
    goto fail;
  s_mic_opened = true;

  s_models = esp_srmodel_init("model");
  if (!s_models || s_models->num == 0)
    goto fail;
  afe_config_t * config = afe_config_init("M", s_models, AFE_TYPE_SR, AFE_MODE_LOW_COST);
  if (!config)
    goto fail;
  config->wakenet_init = false;
  config->vad_init = true;
  s_afe = esp_afe_handle_from_config(config);
  if (s_afe)
    s_afe_data = s_afe->create_from_config(config);
  afe_config_free(config);
  if (!s_afe_data)
    goto fail;

  ret = init_multinet();
  if (ret != ESP_OK)
    goto fail;
  ret = ESP_ERR_NO_MEM;
  s_ready = xEventGroupCreate();
  s_feed_lock = xSemaphoreCreateMutex();
  if (!s_ready || !s_feed_lock)
    goto fail;

  s_running = true;
  if (create_voice_task(
          audio_feed_task, "aruka_audio_feed", 8192, 5, 0, &s_feed_task, &s_feed_caps) !=
      pdPASS)
    goto fail;
  if (create_voice_task(voice_detect_task,
                        "aruka_voice_detect",
                        8192,
                        5,
                        1,
                        &s_detect_task,
                        &s_detect_caps) != pdPASS)
    goto fail;

  TickType_t start = xTaskGetTickCount();
  const EventBits_t ready_mask = FEED_READY | DETECT_READY;
  while (xTaskGetTickCount() - start < pdMS_TO_TICKS(10000)) {
    EventBits_t bits = xEventGroupGetBits(s_ready);
    if (bits & (START_FAILED | FEED_STOPPED | DETECT_STOPPED))
      break;
    if ((bits & ready_mask) == ready_mask) {
      aruka_log_memory("voice ready");
      return ESP_OK;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  ret = ESP_FAIL;

fail:
  ESP_LOGE(TAG, "Voice startup failed: %s", esp_err_to_name(ret));
  {
    esp_err_t cleanup = aruka_voice_stop();
    return cleanup == ESP_OK ? ret : cleanup;
  }
}

esp_err_t aruka_voice_stop(void) {
  if (!s_running && !s_feed_task && !s_detect_task && !s_mic && !s_models && !s_afe &&
      !s_afe_data && !s_mn && !s_mn_data && !s_ready && !s_feed_lock)
    return ESP_OK;
  s_stop_requested = true;
  s_running = false;
  if (s_mic && s_mic_opened) {
    (void)esp_codec_dev_close(s_mic);  // unblocks a pending PCM read
    s_mic_opened = false;
  }
  EventBits_t required = 0;
  if (s_feed_task)
    required |= FEED_STOPPED;
  if (s_detect_task)
    required |= DETECT_STOPPED;
  EventBits_t stopped = required;
  if (required && s_ready) {
    stopped =
        xEventGroupWaitBits(s_ready, required, pdFALSE, pdTRUE, pdMS_TO_TICKS(5000));
  }
  if ((stopped & required) != required) {
    ESP_LOGE(TAG, "Voice workers did not stop; retaining resources they may access");
    return ESP_ERR_TIMEOUT;
  }
  TickType_t park_start = xTaskGetTickCount();
  while ((s_feed_task && eTaskGetState(s_feed_task) != eSuspended) ||
         (s_detect_task && eTaskGetState(s_detect_task) != eSuspended)) {
    if (xTaskGetTickCount() - park_start >= pdMS_TO_TICKS(500))
      return ESP_ERR_TIMEOUT;
    vTaskDelay(1);
  }
  delete_voice_worker(&s_feed_task, s_feed_caps);
  delete_voice_worker(&s_detect_task, s_detect_caps);
  if (s_commands_allocated) {
    esp_mn_commands_free();
    s_commands_allocated = false;
  }
  if (s_mn_data && s_mn)
    s_mn->destroy(s_mn_data);
  s_mn_data = NULL;
  s_mn = NULL;
  if (s_afe_data && s_afe)
    s_afe->destroy(s_afe_data);
  s_afe_data = NULL;
  s_afe = NULL;
  if (s_models)
    esp_srmodel_deinit(s_models);
  s_models = NULL;
  if (s_mic) {
    esp_codec_dev_delete(s_mic);
    s_mic = NULL;
  }
  if (s_feed_lock) {
    vSemaphoreDelete(s_feed_lock);
    s_feed_lock = NULL;
  }
  if (s_ready) {
    vEventGroupDelete(s_ready);
    s_ready = NULL;
  }
  s_active_round = 0;
  s_running = false;
  s_stop_requested = false;
  ESP_LOGI(TAG, "Voice session stopped; ESP-SR allocations released");
  aruka_log_memory("voice cleanup complete");
  return ESP_OK;
}

bool aruka_voice_is_running(void) {
  return s_running;
}
