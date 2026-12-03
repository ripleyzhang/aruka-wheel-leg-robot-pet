#pragma once
#include <time.h>

#include "esp_err.h"

typedef enum {
  ARUKA_MODE_BOOT = 0,
  ARUKA_MODE_IDLE,
  ARUKA_MODE_ACTIVATING,
  ARUKA_MODE_VOICE_ACTIVE,
  ARUKA_MODE_AUDIO_ONLY,
  ARUKA_MODE_VISION_ACTIVE,
  ARUKA_MODE_RELEASING,
} aruka_mode_state_t;

typedef enum {
  ARUKA_MODE_EVENT_TOUCH_VOICE = 0,
  ARUKA_MODE_EVENT_TOUCH_EXPLORE,
  ARUKA_MODE_EVENT_TOUCH_AUDIO_TEST,
  ARUKA_MODE_EVENT_REMINDER,
  ARUKA_MODE_EVENT_VISION_COMPLETE,
  ARUKA_MODE_EVENT_STOP,
  ARUKA_MODE_EVENT_AUDIO_COMPLETE,
  ARUKA_MODE_EVENT_AUDIO_CANCELLED,
  ARUKA_MODE_EVENT_AUDIO_FAILED,
  ARUKA_MODE_EVENT_MOTOR_JOG,
} aruka_mode_event_t;

esp_err_t aruka_mode_manager_start(void);
esp_err_t aruka_mode_manager_post(aruka_mode_event_t event);
aruka_mode_state_t aruka_mode_manager_state(void);


typedef enum {
  ARUKA_REMINDER_WAITING = 0,
  ARUKA_REMINDER_DEFERRED,
  ARUKA_REMINDER_PLAYED,
  ARUKA_REMINDER_FAILED,
} aruka_reminder_result_t;

// One outstanding reminder owned by the serialized worker.
aruka_reminder_result_t aruka_mode_manager_take_reminder_result(void);
void aruka_mode_manager_set_reminder_title(const char *title);

void aruka_mode_manager_set_reminder_deadline(time_t deadline);
