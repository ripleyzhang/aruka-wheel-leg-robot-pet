#include "behavior.h"

#include <stdio.h>
#include <string.h>

#include "audio/audio_player.h"
#include "esp_log.h"
#include "expression/expression.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mode_manager/mode_manager.h"
#include "network/voice_api.h"

static const char *TAG = "ARUKA_BEHAVIOR";
static QueueHandle_t s_events;
static uint32_t s_pending_events;
static uint32_t s_ended_interaction;
static uint32_t s_listening_round;
static uint32_t s_audio_serial;
static uint32_t s_audio_token;
static bool s_end_wish_after_audio;
static bool s_wish_granted;

static void refresh_face(void) {
  bool listening = s_listening_round != 0;
  (void)aruka_set_face(s_wish_granted ? ARUKA_FACE_PERSONA_NANIKA : ARUKA_FACE_PERSONA_ALLUKA,
      listening ? ARUKA_FACE_LISTENING :
      s_wish_granted ? ARUKA_FACE_WISH_GRANTED : ARUKA_FACE_DEFAULT);
}

static void speak(aruka_audio_clip_t clip, bool finish_wish) {
  if (++s_audio_serial == 0) ++s_audio_serial;
  if (aruka_audio_play_sequence(&clip, 1, s_audio_serial) == ESP_OK) {
    s_audio_token = s_audio_serial;
    s_end_wish_after_audio = finish_wish;
  } else if (finish_wish) {
    s_wish_granted = false;
    refresh_face();
  }
}

static void poll_audio(void) {
  aruka_audio_result_t result;
  if (!aruka_audio_take_result(&result) || !s_audio_token || s_audio_token != result.token) return;
  s_audio_token = 0;
  if (s_end_wish_after_audio && aruka_mode_manager_state() == ARUKA_MODE_VOICE_ACTIVE) {
    s_wish_granted = false;
    refresh_face();
  }
}

bool aruka_behavior_voice_event_pending(void) {
  return __atomic_load_n(&s_pending_events, __ATOMIC_ACQUIRE) != 0;
}

bool aruka_behavior_voice_session_valid(uint32_t id) {
  return id && (int32_t)(id - __atomic_load_n(&s_ended_interaction, __ATOMIC_ACQUIRE)) > 0;
}

static esp_err_t post(aruka_event_type_t type, uint32_t id) {
  if (!s_events || !id) return ESP_ERR_INVALID_STATE;
  aruka_event_t event = {.type = type, .interaction_id = id};
  __atomic_add_fetch(&s_pending_events, 1, __ATOMIC_ACQ_REL);
  if (xQueueSend(s_events, &event, 0) == pdTRUE) return ESP_OK;
  __atomic_sub_fetch(&s_pending_events, 1, __ATOMIC_ACQ_REL);
  return ESP_ERR_TIMEOUT;
}

esp_err_t aruka_behavior_post_voice_event(aruka_event_type_t type, uint32_t id) {
  return post(type, id);
}

esp_err_t aruka_behavior_end_voice_session(uint32_t id) {
  if (!id) return ESP_ERR_INVALID_ARG;
  __atomic_store_n(&s_ended_interaction, id, __ATOMIC_RELEASE);
  return post(ARUKA_EVENT_VOICE_SESSION_END, id);
}

static aruka_voice_cursor_t s_voice_cursor;
static bool s_voice_task_loaded;
static bool s_voice_end_of_list;
static char s_voice_task_title[80];

static void submit_voice_intent(aruka_event_t event) {
  aruka_voice_operation_t operation;
  const aruka_voice_cursor_t *cursor = NULL;
  switch (event.type) {
    case ARUKA_EVENT_VOICE_LOAD:
      s_voice_cursor = (aruka_voice_cursor_t){0};
      s_voice_task_loaded = false;
      s_voice_end_of_list = false;
      s_wish_granted = false;
      operation = ARUKA_API_LOAD;
      break;
    case ARUKA_EVENT_TASK_COMPLETION_REQUESTED:
      if (!s_voice_task_loaded) {
        aruka_expression_show_voice_message("No active task");
        return;
      }
      operation = ARUKA_API_COMPLETE;
      cursor = &s_voice_cursor;
      break;
    case ARUKA_EVENT_NEXT_TASK_REQUESTED:
      if (s_voice_end_of_list) {
        aruka_expression_show_voice_message("No more tasks");
        return;
      }
      operation = ARUKA_API_NEXT;
      cursor = &s_voice_cursor;
      break;
    case ARUKA_EVENT_REMIND_LATER_REQUESTED:
      if (s_voice_task_loaded) aruka_expression_show_voice_message(s_voice_task_title);
      else aruka_expression_show_voice_message("Okay, later");
      speak(ARUKA_CLIP_REMINDER, false);
      return;
    case ARUKA_EVENT_REWARD_CLAIM_REQUESTED:
      operation = ARUKA_API_REDEEM;
      break;
    case ARUKA_EVENT_PRAISE_RECEIVED:
      aruka_expression_show_voice_message("Thanks");
      if (s_wish_granted)
        speak(ARUKA_CLIP_SATISFIED, true);
      else
        speak(ARUKA_CLIP_THANKS, false);
      return;
    default: return;
  }
  bool submitted = aruka_voice_api_submit(operation, event.interaction_id, cursor);
  aruka_expression_show_voice_message(submitted
      ? operation == ARUKA_API_LOAD ? "Loading tasks..." : "Processing..."
      : "Still finishing previous request");
}

static void present_voice_result(aruka_voice_api_result_t result) {
  if (!aruka_behavior_voice_session_valid(result.interaction_id) ||
      aruka_mode_manager_state() != ARUKA_MODE_VOICE_ACTIVE) return;

  if (result.outcome != ARUKA_API_OK) {
    const char *message = "Device API unavailable";
    switch (result.outcome) {
      case ARUKA_API_NO_TASK:
        s_voice_task_loaded = false;
        if (result.operation == ARUKA_API_COMPLETE) message = "Task unavailable";
        else {
          s_voice_end_of_list = true;
          message = result.operation == ARUKA_API_LOAD ? "No pending tasks" : "No more tasks";
        }
        break;
      case ARUKA_API_NO_WISH: message = "Wish unavailable"; break;
      case ARUKA_API_UNCONFIRMED: message = "Unconfirmed. Check website"; break;
      default: break;
    }
    aruka_expression_show_voice_message(message);
    return;
  }

  char notice[112];
  switch (result.operation) {
    case ARUKA_API_COMPLETE:
      s_voice_task_loaded = false;
      snprintf(notice, sizeof(notice), "%lld pts | Done: %s",
               (long long)result.points_balance, result.title);
      speak(ARUKA_CLIP_THANKS, false);
      break;
    case ARUKA_API_LOAD:
    case ARUKA_API_NEXT:
      s_voice_cursor = result.cursor;
      s_voice_task_loaded = true;
      strlcpy(s_voice_task_title, result.title, sizeof(s_voice_task_title));
      snprintf(notice, sizeof(notice), "Task: %s", result.title);
      speak(result.operation == ARUKA_API_LOAD ? ARUKA_CLIP_ASK : ARUKA_CLIP_REPEAT, false);
      break;
    case ARUKA_API_REDEEM:
      snprintf(notice, sizeof(notice), "%lld pts | Granted: %s",
               (long long)result.points_balance, result.title);
      s_wish_granted = true;
      refresh_face();
      speak(ARUKA_CLIP_WISH_GRANTED, false);
      break;
  }
  aruka_expression_show_voice_message(notice);
}

static void handle_event(aruka_event_t event) {
  if (event.type == ARUKA_EVENT_VOICE_SESSION_END) {
    s_listening_round = 0;
    s_audio_token = 0;
    return;
  }
  if (aruka_mode_manager_state() != ARUKA_MODE_VOICE_ACTIVE ||
      !aruka_behavior_voice_session_valid(event.interaction_id)) return;

  if (event.type == ARUKA_EVENT_VOICE_LOAD) {
    s_listening_round = 0;
    s_audio_token = 0;
    submit_voice_intent(event);
    return;
  }
  if (event.type == ARUKA_EVENT_VOICE_ROUND_READY) {
    s_listening_round = event.interaction_id;
    refresh_face();
    return;
  }
  if (s_listening_round != event.interaction_id || aruka_audio_is_busy()) return;
  s_listening_round = 0;
  refresh_face();
  submit_voice_intent(event);
}

static void behavior_task(void *arg) {
  (void)arg;
  while (true) {
    aruka_event_t event;
    if (xQueueReceive(s_events, &event, pdMS_TO_TICKS(50)) == pdTRUE) {
      poll_audio();
      handle_event(event);
      __atomic_sub_fetch(&s_pending_events, 1, __ATOMIC_ACQ_REL);
    }
    poll_audio();
    if (aruka_voice_api_pending()) {
      // Keep recognition gated until result feedback has been queued.
      __atomic_add_fetch(&s_pending_events, 1, __ATOMIC_ACQ_REL);
      aruka_voice_api_result_t result;
      if (aruka_voice_api_take(&result)) present_voice_result(result);
      __atomic_sub_fetch(&s_pending_events, 1, __ATOMIC_ACQ_REL);
    }
  }
}

esp_err_t aruka_behavior_init(void) {
  if (s_events) return ESP_ERR_INVALID_STATE;
  s_events = xQueueCreate(6, sizeof(aruka_event_t));
  if (!s_events) return ESP_ERR_NO_MEM;
  if (xTaskCreate(behavior_task, "aruka_behavior", 4096, NULL, 5, NULL) != pdPASS) {
    vQueueDelete(s_events);
    s_events = NULL;
    return ESP_ERR_NO_MEM;
  }
  ESP_LOGI(TAG, "Voice Behavior ready");
  return ESP_OK;
}
