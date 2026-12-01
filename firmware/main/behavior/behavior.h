#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef enum {
  ARUKA_EVENT_VOICE_LOAD,
  ARUKA_EVENT_VOICE_ROUND_READY,
  ARUKA_EVENT_VOICE_SESSION_END,
  ARUKA_EVENT_TASK_COMPLETION_REQUESTED,
  ARUKA_EVENT_NEXT_TASK_REQUESTED,
  ARUKA_EVENT_REMIND_LATER_REQUESTED,
  ARUKA_EVENT_REWARD_CLAIM_REQUESTED,
  ARUKA_EVENT_PRAISE_RECEIVED,
} aruka_event_type_t;

typedef struct {
  aruka_event_type_t type;
  uint32_t interaction_id;
} aruka_event_t;

esp_err_t aruka_behavior_init(void);
esp_err_t aruka_behavior_post_voice_event(aruka_event_type_t type,
                                          uint32_t interaction_id);
bool aruka_behavior_voice_event_pending(void);
esp_err_t aruka_behavior_end_voice_session(uint32_t interaction_id);
bool aruka_behavior_voice_session_valid(uint32_t id);
