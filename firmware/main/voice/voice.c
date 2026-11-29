#include "voice.h"
#include "audio/audio_player.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "behavior.h"
#include "bsp/esp-box-3.h"
#include "esp_afe_config.h"
#include "esp_afe_sr_iface.h"
#include "esp_afe_sr_models.h"
#include "esp_codec_dev.h"
#include "esp_log.h"
#include "esp_mn_iface.h"
#include "esp_mn_models.h"
#include "esp_mn_speech_commands.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "model_path.h"

#define SAMPLE_RATE 16000

static const char * TAG = "ARUKA_VOICE";

static esp_codec_dev_handle_t s_mic = NULL;
static const esp_afe_sr_iface_t * s_afe = NULL;
static esp_afe_sr_data_t * s_afe_data = NULL;
static srmodel_list_t * s_models = NULL;
static const esp_mn_iface_t *s_mn;
static model_iface_data_t *s_mn_data;
static EventGroupHandle_t s_ready;
#define FEED_READY BIT0
#define DETECT_READY BIT1
#define START_FAILED BIT2

static const char *s_commands[] = {
    "WISH COMPLETED", "WHAT IS MY NEXT TASK", "REMIND ME LATER",
    "GRANT MY WISH", "THANK YOU"
};
static const char *s_fallbacks[] = {
    "COMPLETE TASK", "NEXT TASK", "NOT NOW", "GRANT WISH", "THANKS"
};

// continuously capture microphone data.
static void audio_feed_task(void * arg) {
  const int chunk = s_afe->get_feed_chunksize(s_afe_data);
  const int channels = s_afe->get_feed_channel_num(s_afe_data);

  const size_t bytes = (size_t)chunk * channels * sizeof(int16_t);

  int16_t * buffer = malloc(bytes);

  if (!buffer) {
    ESP_LOGE(TAG, "Cannot allocate feed buffer");
    xEventGroupSetBits(s_ready, START_FAILED);
    vTaskDelete(NULL);
    return;
  }

  ESP_LOGI(TAG, "Audio feed started: %d samples, %d channels", chunk, channels);
  xEventGroupSetBits(s_ready, FEED_READY);

  while (1) {
    int ret = esp_codec_dev_read(s_mic, buffer, bytes);

    if (ret != 0) {
      ESP_LOGE(TAG, "Microphone read error: %d", ret);
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }

    s_afe->feed(s_afe_data, buffer);
  }
}

static esp_err_t init_multinet(const esp_mn_iface_t ** out_mn,
                               model_iface_data_t ** out_data) {
  // Find the selected English MultiNet model.
  char * mn_name = esp_srmodel_filter(s_models, ESP_MN_PREFIX, ESP_MN_ENGLISH);

  if (mn_name == NULL) {
    ESP_LOGE(TAG, "English MultiNet model not found");
    return ESP_ERR_NOT_FOUND;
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
  ret = esp_mn_commands_clear();
  for (int i = 0; ret == ESP_OK && i < 5; ++i) {
    ret = esp_mn_commands_add(i + 1, s_commands[i]);
  }
  if (ret != ESP_OK) goto command_failure;

  // The installed API returns an error-list pointer, not esp_err_t.
  esp_mn_error_t *errors = esp_mn_commands_update();
  if (errors) {
    bool rejected[5] = {false};
    for (int i = 0; i < errors->num; ++i) {
      esp_mn_phrase_t *phrase = errors->phrases[i];
      ESP_LOGW(TAG, "MultiNet rejected phrase: %s", phrase->string);
      if (phrase->command_id >= 1 && phrase->command_id <= 5) {
        rejected[phrase->command_id - 1] = true;
      }
    }
    // Copy rejection IDs before modifying the linked list (invalidates phrases).
    for (int i = 0; i < 5; ++i) {
      if (rejected[i]) {
        ret = esp_mn_commands_modify(s_commands[i], s_fallbacks[i]);
        if (ret != ESP_OK) goto command_failure;
        s_commands[i] = s_fallbacks[i];
      }
    }
    errors = esp_mn_commands_update();
    if (errors) {
      for (int i = 0; i < errors->num; ++i) {
        ESP_LOGE(TAG, "MultiNet rejected fallback: %s", errors->phrases[i]->string);
      }
      ret = ESP_ERR_NOT_SUPPORTED;
      goto command_failure;
    }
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
    xEventGroupSetBits(s_ready, START_FAILED);
    vTaskDelete(NULL);
    return;
  }

  bool listening = false;
  bool suppressed = false;
  uint32_t generation = aruka_audio_generation();
  uint32_t session = 0;
  uint32_t pending_timeout = 0;

  ESP_LOGI(TAG, "Voice recognition ready");
  ESP_LOGI(TAG, "Say 'Hi ESP'");
  xEventGroupSetBits(s_ready, DETECT_READY);

  while (1) {
    afe_fetch_result_t * result = s_afe->fetch(s_afe_data);

    if (!result || result->ret_value == ESP_FAIL) {
      ESP_LOGE(TAG, "AFE fetch failed");
      break;
    }

    // Keep capture/AFE running during playback, but discard all recognition.
    // Generation detects even a short failed/missing-clip playback between fetches.
    uint32_t current_generation = aruka_audio_generation();
    bool busy = aruka_audio_is_busy();
    if (busy || current_generation != generation || suppressed) {
      if (listening) pending_timeout = session;
      listening = false;
      if (!suppressed || !busy) {
        mn->clean(mn_data);
        s_afe->enable_wakenet(s_afe_data);
      }
      generation = current_generation;
      suppressed = busy;
      if (pending_timeout && aruka_behavior_post_voice_event(
              ARUKA_EVENT_COMMAND_TIMEOUT, pending_timeout) == ESP_OK) pending_timeout = 0;
      continue;
    }
    if (pending_timeout) {
      if (aruka_behavior_post_voice_event(ARUKA_EVENT_COMMAND_TIMEOUT, pending_timeout) == ESP_OK)
        pending_timeout = 0;
      // Do not start a fresh wake session until its predecessor is closed.
      continue;
    }

    // One wake session authorizes at most one command intent.
    if (!listening && result->wakeup_state == WAKENET_DETECTED) {
      if (++session == 0) ++session;
      mn->clean(mn_data);
      esp_err_t ret = aruka_behavior_post_voice_event(ARUKA_EVENT_WAKE_WORD, session);
      if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Wake event rejected: %s", esp_err_to_name(ret));
        s_afe->enable_wakenet(s_afe_data);
        continue;
      }
      listening = true;
      ESP_LOGI(TAG, "WAKE WORD DETECTED! session=%lu", (unsigned long)session);
      ESP_LOGI(TAG, "Waiting for voice command...");
    }

    // Ignore speech commands before wake-up.
    if (!listening) {
      continue;
    }

    // Process audio using MultiNet.
    esp_mn_state_t state = mn->detect(mn_data, result->data);

    if (state == ESP_MN_STATE_DETECTED) {
      esp_mn_results_t * cmd = mn->get_results(mn_data);

      if (cmd != NULL && cmd->num > 0) {
        int command_id = cmd->command_id[0];

        ESP_LOGI(TAG,
                 "COMMAND DETECTED: id=%d, phrase=%d, confidence=%.3f",
                 command_id,
                 cmd->phrase_id[0],
                 (double)cmd->prob[0]);

        esp_err_t ret = ESP_ERR_INVALID_STATE;
        if (!aruka_audio_is_busy() && aruka_audio_generation() == generation) {
          ret = execute_voice_command(command_id, session);
        }
        if (ret != ESP_OK) {
          ESP_LOGW(TAG, "Command intent not delivered: %s", esp_err_to_name(ret));
          pending_timeout = session;
        }
      } else {
        pending_timeout = session;
      }

      // Single-command mode:
      // require another wake word for next command.
      listening = false;

      s_afe->enable_wakenet(s_afe_data);

      ESP_LOGI(TAG, "Waiting for wake word...");
    }

    else if (state == ESP_MN_STATE_TIMEOUT) {
      ESP_LOGI(TAG, "Command listening timed out");

      listening = false;
      s_afe->enable_wakenet(s_afe_data);
      pending_timeout = session;
      ESP_LOGI(TAG, "Waiting for wake word...");
    }
  }

  if (listening) {
    aruka_behavior_post_voice_event(ARUKA_EVENT_COMMAND_TIMEOUT, session);
  }
  // Do not destroy AFE while the independent capture task is feeding it.
  ESP_LOGE(TAG, "Voice recognition stopped; restart required");
  vTaskDelete(NULL);
}

esp_err_t aruka_voice_init(void) {
  if (s_mic) return ESP_ERR_INVALID_STATE;
  ESP_LOGI(TAG, "Initializing ESP-SR WakeNet...");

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

  config->wakenet_init = true;
  ESP_LOGI(TAG, "AFE input M (no playback reference); half-duplex output suppression enabled");

  if (!config->wakenet_model_name) {
    ESP_LOGE(TAG, "No WakeNet model selected");
    afe_config_free(config);
    return ESP_FAIL;
  }

  ESP_LOGI(TAG, "WakeNet model: %s", config->wakenet_model_name);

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

  esp_err_t ret = init_multinet(&s_mn, &s_mn_data);
  if (ret != ESP_OK) return ret;
  s_ready = xEventGroupCreate();
  if (!s_ready) return ESP_ERR_NO_MEM;

  BaseType_t feed_ok = xTaskCreatePinnedToCore(
      audio_feed_task, "aruka_audio_feed", 8192, NULL, 5, NULL, 0);

  if (feed_ok != pdPASS) {
    ESP_LOGE(TAG, "Cannot create feed task");
    return ESP_ERR_NO_MEM;
  }

  BaseType_t detect_ok = xTaskCreatePinnedToCore(
      wake_detect_task, "aruka_wake_detect", 8192, NULL, 5, NULL, 1);

  if (detect_ok != pdPASS) {
    ESP_LOGE(TAG, "Cannot create detection task");
    return ESP_ERR_NO_MEM;
  }

  // Readiness is signaled by the real tasks, never a guessed startup delay.
  // Check failure separately because wait-for-all must not wait for START_FAILED.
  EventBits_t ready = xEventGroupWaitBits(s_ready, FEED_READY | DETECT_READY,
                                         pdFALSE, pdTRUE, pdMS_TO_TICKS(10000));
  if ((ready & START_FAILED) || (ready & (FEED_READY | DETECT_READY)) !=
      (FEED_READY | DETECT_READY)) {
    ESP_LOGE(TAG, "Voice task startup failed/timed out");
    return ESP_FAIL;
  }
  ESP_LOGI(TAG, "Aruka voice system initialized");

  return ESP_OK;
}
