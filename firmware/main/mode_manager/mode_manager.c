#include "mode_manager.h"

#include "esp_log.h"
#include "system/diagnostics.h"
#include "expression/expression.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "audio/audio_player.h"
#include "network/network.h"
#include "esp_heap_caps.h"
#include "voice/voice.h"
#include "behavior/behavior.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#if CONFIG_ARUKA_CAMERA_BENCH || CONFIG_ARUKA_VISION_BENCH
#include "explore/vision.h"
#endif
#if CONFIG_ARUKA_MOTOR_BENCH
#include "motor/motor_bench.h"
#endif
#if CONFIG_ARUKA_TOF_BENCH
#include "explore/tof.h"
#endif
#include <string.h>

static const char *TAG = "ARUKA_MODE";
static QueueHandle_t s_events;
static aruka_mode_state_t s_state = ARUKA_MODE_BOOT;
static bool s_audio_initialized;
static bool s_behavior_ready;
static uint32_t s_audio_token;
static bool s_reminder_playing;
static int64_t s_reminder_display_until_us;
static int s_reminder_result;
static uint32_t s_idle_generation;

typedef struct {
  aruka_mode_event_t event;
  uint32_t idle_generation;
} mode_request_t;
static char s_reminder_title[96];
static const char *const default_reminder_title = "Task reminder";

void aruka_mode_manager_set_reminder_title(const char *title) {
  if (!title) title = default_reminder_title;
  strlcpy(s_reminder_title, title, sizeof(s_reminder_title));
}

aruka_reminder_result_t aruka_mode_manager_take_reminder_result(void) {
  return __atomic_exchange_n(&s_reminder_result, ARUKA_REMINDER_WAITING, __ATOMIC_ACQ_REL);
}
static TickType_t s_idle_notice_until;
static void process_event(aruka_mode_event_t event);

static void set_state(aruka_mode_state_t state) {
  if (state == ARUKA_MODE_IDLE)
    __atomic_add_fetch(&s_idle_generation, 1, __ATOMIC_RELAXED);
  __atomic_store_n(&s_state, state, __ATOMIC_RELEASE);
  unsigned stack_hwm = uxTaskGetStackHighWaterMark(NULL);
  ESP_LOGI(TAG, "State=%s mode stack high-water=%u bytes", aruka_diag_mode_name(state), stack_hwm);
  aruka_diag_mode_stack(stack_hwm);
  aruka_diag_event("INFO", "system", "mode_transition", aruka_diag_mode_name(state));
  static const aruka_expression_ui_state_t ui_states[] = {
      ARUKA_UI_BOOT, ARUKA_UI_IDLE, ARUKA_UI_ACTIVATING,
      ARUKA_UI_VOICE_ACTIVE, ARUKA_UI_AUDIO_ONLY,
      ARUKA_UI_VISION_ACTIVE, ARUKA_UI_RELEASING};
  (void)aruka_expression_set_mode_ui(ui_states[state]);
  aruka_log_memory("mode state transition");
}

static bool is_active(aruka_mode_state_t state) {
  return state == ARUKA_MODE_VOICE_ACTIVE || state == ARUKA_MODE_AUDIO_ONLY ||
         state == ARUKA_MODE_VISION_ACTIVE;
}

static esp_err_t ensure_audio(void) {
  if (s_audio_initialized) return ESP_OK;
  esp_err_t err = aruka_audio_player_init();
  if (err == ESP_OK) {
    s_audio_initialized = true;
    return ESP_OK;
  }
  aruka_diag_event("ERROR", "expression", "hardware_init_failure", "Audio initialization failed");
  ESP_LOGE(TAG, "Audio player initialization failed: %s", esp_err_to_name(err));
  return err;
}

static esp_err_t release_resources(void) {
#if CONFIG_ARUKA_MOTOR_BENCH
  aruka_motor_bench_disarm();
#endif
#if CONFIG_ARUKA_CAMERA_BENCH || CONFIG_ARUKA_VISION_BENCH
  esp_err_t vision_err = aruka_vision_stop();
#endif
  if (aruka_mode_manager_state() != ARUKA_MODE_RELEASING)
    set_state(ARUKA_MODE_RELEASING);
#if CONFIG_ARUKA_TOF_BENCH
  aruka_diag_tof_update(TOF_REPORT_OFF, NULL);
  esp_err_t tof_err = aruka_tof_stop();
  if (tof_err != ESP_OK) {
    ESP_LOGE(TAG, "ToF cleanup incomplete: %s", esp_err_to_name(tof_err));
    return tof_err;
  }
#endif
#if CONFIG_ARUKA_CAMERA_BENCH || CONFIG_ARUKA_VISION_BENCH
  if (vision_err != ESP_OK) return vision_err;
#endif
  esp_err_t err = aruka_voice_stop();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Voice cleanup incomplete (%s); holding RELEASING to prevent overlap",
             esp_err_to_name(err));
    return err;
  }
  if (aruka_behavior_voice_event_pending()) return ESP_ERR_INVALID_STATE;
  if (s_audio_initialized) {
    if (aruka_audio_is_busy()) {
      (void)aruka_audio_cancel();
      ESP_LOGI(TAG, "Waiting for audio cancellation before releasing mode");
      return ESP_ERR_INVALID_STATE;
    }
    err = aruka_audio_player_deinit();
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Audio cleanup incomplete (%s); holding RELEASING",
               esp_err_to_name(err));
      return err;
    }
    s_audio_initialized = false;
  }
  (void)aruka_set_face(ARUKA_FACE_PERSONA_ALLUKA, ARUKA_FACE_DEFAULT);
  set_state(ARUKA_MODE_IDLE);
  return ESP_OK;
}

static esp_err_t activate_voice(void) {
  if (!s_behavior_ready) return ESP_ERR_INVALID_STATE;
  set_state(ARUKA_MODE_ACTIVATING);
  if (aruka_network_get_state() != ARUKA_NET_CONNECTED) {
    ESP_LOGW(TAG, "Voice activation rejected: Wi-Fi is not connected");
    set_state(ARUKA_MODE_IDLE);
    (void)aruka_expression_show_idle_message("Wi-Fi required");
    s_idle_notice_until = xTaskGetTickCount() + pdMS_TO_TICKS(2200);
    return ESP_ERR_INVALID_STATE;
  }
  esp_err_t err = ESP_ERR_INVALID_STATE;
  if (aruka_network_try_reserve_https()) {
    err = aruka_voice_memory_admission();
    if (err == ESP_OK) err = ensure_audio();
    if (err == ESP_OK) err = aruka_voice_init();
    aruka_network_release_https();
  }
  if (err == ESP_OK && aruka_network_get_state() != ARUKA_NET_CONNECTED)
    err = ESP_ERR_INVALID_STATE;
  if (err != ESP_OK) {
    aruka_diag_event("ERROR", "voice", err == ESP_ERR_NO_MEM ? "allocation_failure" : "voice_init_failure",
                     err == ESP_ERR_NO_MEM ? "Voice memory admission or allocation failed" : "Voice activation failed");
    ESP_LOGE(TAG, "Voice activation failed: %s", esp_err_to_name(err));
    if (release_resources() == ESP_OK) {
      (void)aruka_expression_show_idle_message("Voice unavailable");
      s_idle_notice_until = xTaskGetTickCount() + pdMS_TO_TICKS(2200);
    }
    return err;
  }
  set_state(ARUKA_MODE_VOICE_ACTIVE);
  return ESP_OK;
}

static time_t s_reminder_deadline;

void aruka_mode_manager_set_reminder_deadline(time_t deadline) {
  s_reminder_deadline = deadline;
}

static void play_reminder(void) {
  if (s_state != ARUKA_MODE_IDLE || time(NULL) >= s_reminder_deadline) {
    __atomic_store_n(&s_reminder_result, ARUKA_REMINDER_DEFERRED, __ATOMIC_RELEASE);
    return;
  }
  s_reminder_playing = true;
  set_state(ARUKA_MODE_ACTIVATING);
  if (ensure_audio() != ESP_OK) {
    process_event(ARUKA_MODE_EVENT_AUDIO_FAILED);
    return;
  }
  aruka_log_memory("before audio reminder");
  (void)aruka_set_face(ARUKA_FACE_PERSONA_ALLUKA, ARUKA_FACE_LISTENING);
  set_state(ARUKA_MODE_AUDIO_ONLY);
  if (++s_audio_token == 0) ++s_audio_token;
  esp_err_t err = time(NULL) < s_reminder_deadline
      ? aruka_audio_play_mode(ARUKA_CLIP_REMINDER, s_audio_token) : ESP_ERR_TIMEOUT;
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Reminder audio could not start: %s", esp_err_to_name(err));
    process_event(ARUKA_MODE_EVENT_AUDIO_FAILED);
    return;
  }
  aruka_expression_show_voice_message(s_reminder_title[0] ? s_reminder_title : default_reminder_title);
  s_reminder_display_until_us = esp_timer_get_time() + 10000000;
}

static void play_audio_test(void) {
  if (s_state != ARUKA_MODE_IDLE) {
    ESP_LOGW(TAG, "Audio Test ignored while state=%s", aruka_diag_mode_name(s_state));
    return;
  }
  set_state(ARUKA_MODE_ACTIVATING);
  aruka_log_memory("before Audio Test activation");
  esp_err_t err = ensure_audio();
  if (err == ESP_OK)
    err = aruka_set_face(ARUKA_FACE_PERSONA_ALLUKA, ARUKA_FACE_LISTENING);
  if (err == ESP_OK) {
    set_state(ARUKA_MODE_AUDIO_ONLY);
    if (++s_audio_token == 0) ++s_audio_token;
    err = aruka_audio_play_mode(ARUKA_CLIP_ASK, s_audio_token);
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Audio Test activation/playback failed: %s", esp_err_to_name(err));
    process_event(ARUKA_MODE_EVENT_AUDIO_FAILED);
    return;
  }
  aruka_log_memory("Audio Test playback started");
}

#if CONFIG_ARUKA_TOF_BENCH
static int64_t s_tof_last_frame_us;
static int64_t s_tof_next_log_us;
static const char *s_tof_notice;
static bool s_tof_faulted;

static void explore_fault(esp_err_t err) {
  aruka_diag_tof_update(TOF_REPORT_FAULT, NULL);
  aruka_diag_event("ERROR", "sensor", "tof_failure", "ToF initialization or acquisition failed");
  ESP_LOGW(TAG, "Explore ToF fault: %s", esp_err_to_name(err));
  s_tof_faulted = true;
  (void)aruka_expression_show_explore_message("ToF fault - stopped");
}

static void poll_explore(void) {
  if (s_tof_faulted) return;
  aruka_tof_frame_t frame;
  esp_err_t err = aruka_tof_poll(&frame);
  if (err == ESP_ERR_NOT_FOUND) {
    if (esp_timer_get_time() - s_tof_last_frame_us >= 1000000)
      explore_fault(ESP_ERR_TIMEOUT);
    return;
  }
  if (err != ESP_OK) {
    explore_fault(err);
    return;
  }
  s_tof_last_frame_us = frame.observed_us;
  aruka_diag_tof_update(TOF_REPORT_ACTIVE, &frame);
  const char *notice = frame.valid_zones ? "ToF ranging - stationary" : "ToF: no valid targets";
  if ((!s_tof_notice || strcmp(s_tof_notice, notice) != 0) &&
      aruka_expression_show_explore_message(notice) == ESP_OK)
    s_tof_notice = notice;

  if (frame.observed_us < s_tof_next_log_us) return;
  s_tof_next_log_us = frame.observed_us + 1000000;
  ESP_LOGI(TAG, "ToF sample t=%lld us valid_mask=0x%04x",
           (long long)frame.observed_us, frame.valid_zones);
  for (unsigned zone = 0; zone < ARUKA_TOF_ZONES; zone += 4) {
    ESP_LOGI(TAG, "ToF row %u mm/status: %d/%u %d/%u %d/%u %d/%u", zone / 4,
             frame.distance_mm[zone], frame.target_status[zone],
             frame.distance_mm[zone + 1], frame.target_status[zone + 1],
             frame.distance_mm[zone + 2], frame.target_status[zone + 2],
             frame.distance_mm[zone + 3], frame.target_status[zone + 3]);
  }
}
#endif

#if CONFIG_ARUKA_CAMERA_BENCH || CONFIG_ARUKA_VISION_BENCH
static char s_vision_notice[80];
static bool s_vision_preview;

static void poll_vision(void) {
  char notice[sizeof(s_vision_notice)];
  bool show_preview;
  aruka_detection_t detection;
  const uint16_t *frame = aruka_vision_take_frame(notice, sizeof(notice), &show_preview, &detection);
  if (frame || s_vision_preview != show_preview || strcmp(s_vision_notice, notice) != 0) {
    if (aruka_expression_show_camera_frame(notice, frame, show_preview, &detection) == ESP_OK) {
      strlcpy(s_vision_notice, notice, sizeof(s_vision_notice));
      s_vision_preview = show_preview;
    }
  }
  if (frame) aruka_vision_return_frame();
}
#endif

static void activate_explore(void) {
#if CONFIG_ARUKA_CAMERA_BENCH || CONFIG_ARUKA_VISION_BENCH
  esp_err_t err = aruka_vision_start();
  if (err == ESP_OK) {
    s_idle_notice_until = 0;
    s_vision_notice[0] = '\0';
    s_vision_preview = false;
    set_state(ARUKA_MODE_VISION_ACTIVE);
  } else {
    aruka_diag_event("ERROR", "sensor", "hardware_init_failure", "Vision initialization failed");
    ESP_LOGW(TAG, "Vision activation: %s", esp_err_to_name(err));
    (void)aruka_expression_show_idle_message("Vision unavailable");
    s_idle_notice_until = xTaskGetTickCount() + pdMS_TO_TICKS(1800);
  }
#elif CONFIG_ARUKA_MOTOR_BENCH
  if (aruka_motor_bench_arm() == ESP_OK) {
    s_idle_notice_until = 0;
    set_state(ARUKA_MODE_VISION_ACTIVE);
  } else {
    (void)aruka_expression_show_idle_message("Motor bench unavailable");
    s_idle_notice_until = xTaskGetTickCount() + pdMS_TO_TICKS(1800);
  }
#elif CONFIG_ARUKA_TOF_BENCH
  s_idle_notice_until = 0;
  set_state(ARUKA_MODE_ACTIVATING);
  aruka_diag_tof_update(TOF_REPORT_WAITING, NULL);
  esp_err_t err = aruka_tof_start();
  s_tof_last_frame_us = esp_timer_get_time();
  s_tof_next_log_us = 0;
  s_tof_notice = NULL;
  s_tof_faulted = false;
  set_state(ARUKA_MODE_VISION_ACTIVE);
  if (err != ESP_OK) explore_fault(err);
#else
  ESP_LOGW(TAG, "Explore is unavailable: ToF bench diagnostics disabled");
  (void)aruka_expression_show_idle_message("Explore unavailable");
  s_idle_notice_until = xTaskGetTickCount() + pdMS_TO_TICKS(1800);
#endif
}

static void process_event(aruka_mode_event_t event) {
  if (event == ARUKA_MODE_EVENT_AUDIO_COMPLETE ||
      event == ARUKA_MODE_EVENT_AUDIO_CANCELLED ||
      event == ARUKA_MODE_EVENT_AUDIO_FAILED) {
    if (s_state != ARUKA_MODE_AUDIO_ONLY &&
        !(event == ARUKA_MODE_EVENT_AUDIO_FAILED && s_state == ARUKA_MODE_ACTIVATING)) return;
    ESP_LOGI(TAG, "Audio lifecycle event=%d", event);
    if (event != ARUKA_MODE_EVENT_AUDIO_CANCELLED) {
      bool passed = event == ARUKA_MODE_EVENT_AUDIO_COMPLETE;
      aruka_diag_event(passed ? "INFO" : "ERROR", s_reminder_playing ? "task" : "system",
                       s_reminder_playing ? "reminder_result" : "audio_test_result",
                       passed ? "Audio playback PASS" : "Audio playback FAIL");
    }
    if (s_reminder_playing) {
      s_reminder_playing = false;
      __atomic_store_n(&s_reminder_result, event == ARUKA_MODE_EVENT_AUDIO_COMPLETE
          ? ARUKA_REMINDER_PLAYED : ARUKA_REMINDER_FAILED, __ATOMIC_RELEASE);
    }
    if (!s_reminder_display_until_us) (void)release_resources();
    return;
  }
  if (event == ARUKA_MODE_EVENT_TOUCH_AUDIO_TEST) {
    play_audio_test();
    return;
  }
  if (event == ARUKA_MODE_EVENT_REMINDER) {
    play_reminder();
    return;
  }
  if (event == ARUKA_MODE_EVENT_STOP || event == ARUKA_MODE_EVENT_VISION_COMPLETE) {
    if (s_state == ARUKA_MODE_AUDIO_ONLY) (void)aruka_audio_cancel();
    else if (is_active(s_state)) (void)release_resources();
    return;
  }
  if (s_state != ARUKA_MODE_IDLE) {
    ESP_LOGW(TAG, "Ignoring mode event=%d while state=%s", event, aruka_diag_mode_name(s_state));
    return;
  }
  if (event == ARUKA_MODE_EVENT_TOUCH_VOICE) (void)activate_voice();
  else if (event == ARUKA_MODE_EVENT_TOUCH_EXPLORE) activate_explore();
}

static void manager_task(void *arg) {
  (void)arg;
  aruka_mode_event_t event;
  mode_request_t request;
  set_state(ARUKA_MODE_BOOT);
  esp_err_t behavior_err = aruka_behavior_init();
  s_behavior_ready = behavior_err == ESP_OK;
  if (behavior_err != ESP_OK) {
    ESP_LOGE(TAG, "Behavior event service unavailable: %s", esp_err_to_name(behavior_err));
    aruka_diag_event("ERROR", "behavior", "behavior_init_failure", "Behavior initialization failed");
  }
  set_state(ARUKA_MODE_IDLE);
#if CONFIG_ARUKA_CAMERA_BENCH || CONFIG_ARUKA_VISION_BENCH
  char reset_notice[80];
  aruka_vision_boot_status(reset_notice, sizeof(reset_notice));
  if (reset_notice[0])
    (void)aruka_expression_show_idle_message(reset_notice);
#endif
  while (true) {
    if (xQueueReceive(s_events, &request, pdMS_TO_TICKS(100)) == pdTRUE &&
        (request.event > ARUKA_MODE_EVENT_TOUCH_AUDIO_TEST ||
         request.idle_generation == __atomic_load_n(&s_idle_generation, __ATOMIC_ACQUIRE)))
      process_event(request.event);
    aruka_audio_result_t audio_result;
    if (s_state == ARUKA_MODE_AUDIO_ONLY && !aruka_audio_is_busy() &&
        aruka_audio_take_mode_result(&audio_result) &&
        audio_result.token == s_audio_token) {
      ESP_LOGI(TAG, "Audio token=%lu status=%s cancelled=%s",
               (unsigned long)audio_result.token, esp_err_to_name(audio_result.status),
               audio_result.cancelled ? "yes" : "no");
      event = audio_result.cancelled ? ARUKA_MODE_EVENT_AUDIO_CANCELLED
            : audio_result.status == ESP_OK ? ARUKA_MODE_EVENT_AUDIO_COMPLETE
                                            : ARUKA_MODE_EVENT_AUDIO_FAILED;
      process_event(event);
    }
    if (s_reminder_display_until_us && esp_timer_get_time() >= s_reminder_display_until_us) {
      s_reminder_display_until_us = 0;
      if (s_reminder_playing) (void)aruka_expression_set_mode_ui(ARUKA_UI_AUDIO_ONLY);
      else (void)release_resources();
    }
    if (s_state == ARUKA_MODE_VOICE_ACTIVE && !aruka_voice_is_running()) {
      ESP_LOGI(TAG, "Voice session ended after inactivity or recognition exit");
      (void)release_resources();
#if CONFIG_ARUKA_CAMERA_BENCH || CONFIG_ARUKA_VISION_BENCH
    } else if (s_state == ARUKA_MODE_VISION_ACTIVE) {
      poll_vision();
#elif CONFIG_ARUKA_TOF_BENCH
    } else if (s_state == ARUKA_MODE_VISION_ACTIVE) {
      poll_explore();
#endif
    } else if (s_state == ARUKA_MODE_RELEASING) {
      (void)release_resources();
    }
    if (s_state == ARUKA_MODE_VOICE_ACTIVE &&
        aruka_network_get_state() != ARUKA_NET_CONNECTED) {
      ESP_LOGW(TAG, "Wi-Fi lost during Voice Mode; releasing recognition resources");
      (void)release_resources();
    }
    if (s_state == ARUKA_MODE_IDLE && s_idle_notice_until &&
        (int32_t)(xTaskGetTickCount() - s_idle_notice_until) >= 0) {
      s_idle_notice_until = 0;
      (void)aruka_expression_set_mode_ui(ARUKA_UI_IDLE);
    }
  }
}

esp_err_t aruka_mode_manager_start(void) {
  if (s_events) return ESP_ERR_INVALID_STATE;
  s_events = xQueueCreate(8, sizeof(mode_request_t));
  if (!s_events) return ESP_ERR_NO_MEM;
  if (xTaskCreate(manager_task, "aruka_mode", 4096, NULL, 5, NULL) != pdPASS) {
    vQueueDelete(s_events);
    s_events = NULL;
    return ESP_ERR_NO_MEM;
  }
  return ESP_OK;
}

esp_err_t aruka_mode_manager_post(aruka_mode_event_t event) {
  if (!s_events) return ESP_ERR_INVALID_STATE;
  if (event < ARUKA_MODE_EVENT_TOUCH_VOICE || event > ARUKA_MODE_EVENT_MOTOR_JOG)
    return ESP_ERR_INVALID_ARG;
  mode_request_t request = {
      .event = event,
      .idle_generation = __atomic_load_n(&s_idle_generation, __ATOMIC_ACQUIRE),
  };
  aruka_mode_state_t state = aruka_mode_manager_state();
  if (event == ARUKA_MODE_EVENT_MOTOR_JOG) {
#if CONFIG_ARUKA_MOTOR_BENCH
    if (state == ARUKA_MODE_VISION_ACTIVE) return aruka_motor_bench_jog();
#endif
    return ESP_ERR_INVALID_STATE;
  }
#if CONFIG_ARUKA_MOTOR_BENCH
  if (event == ARUKA_MODE_EVENT_STOP && state == ARUKA_MODE_VISION_ACTIVE)
    aruka_motor_bench_disarm();
#endif
  if (event <= ARUKA_MODE_EVENT_TOUCH_AUDIO_TEST && state != ARUKA_MODE_IDLE) {
    if ((event == ARUKA_MODE_EVENT_TOUCH_VOICE && state == ARUKA_MODE_VOICE_ACTIVE) ||
        (event == ARUKA_MODE_EVENT_TOUCH_EXPLORE && state == ARUKA_MODE_VISION_ACTIVE) ||
        (event == ARUKA_MODE_EVENT_TOUCH_AUDIO_TEST && state == ARUKA_MODE_AUDIO_ONLY))
      return ESP_OK;
    ESP_LOGI(TAG, "Mode touch rejected: busy (%s)", aruka_diag_mode_name(state));
    return ESP_ERR_INVALID_STATE;
  }
  return xQueueSend(s_events, &request, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

aruka_mode_state_t aruka_mode_manager_state(void) { return __atomic_load_n(&s_state, __ATOMIC_ACQUIRE); }
