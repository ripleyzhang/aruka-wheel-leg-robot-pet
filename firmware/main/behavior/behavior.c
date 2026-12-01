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

static const char * TAG = "ARUKA_BEHAVIOR";
static QueueHandle_t s_events;
static uint32_t s_pending_events;
static uint32_t s_ended_interaction;
static uint32_t s_audio_serial;
static uint32_t s_wish_feedback_token;

typedef enum { TASK_NONE, TASK_ACTIVE, TASK_END, TASK_UNCONFIRMED } task_state_t;
static struct {
  uint32_t round;
  uint32_t listening_round;
  aruka_voice_cursor_t cursor;
  task_state_t task;
  bool wish_granted;
} s_voice;

static void reset_voice(void) {
  memset(&s_voice, 0, sizeof(s_voice));
  s_wish_feedback_token = 0;
}

static void refresh_face(void) {
  bool listening = s_voice.listening_round != 0;
  (void)aruka_set_face(
      s_voice.wish_granted ? ARUKA_FACE_PERSONA_NANIKA : ARUKA_FACE_PERSONA_ALLUKA,
      listening              ? ARUKA_FACE_LISTENING
      : s_voice.wish_granted ? ARUKA_FACE_WISH_GRANTED
                             : ARUKA_FACE_DEFAULT);
}

static void speak(aruka_audio_clip_t clip) {
  if (++s_audio_serial == 0)
    ++s_audio_serial;
  esp_err_t err = aruka_audio_play_sequence(&clip, 1, s_audio_serial);
  if (clip == ARUKA_CLIP_WISH_GRANTED) {
    if (err == ESP_OK)
      s_wish_feedback_token = s_audio_serial;
    else {
      s_voice.wish_granted = false;
      refresh_face();
    }
  }
  if (err != ESP_OK)
    ESP_LOGW(TAG, "Audio request failed: %s", esp_err_to_name(err));
}

static void poll_audio(void) {
  aruka_audio_result_t result;
  if (!aruka_audio_take_result(&result) || !s_wish_feedback_token ||
      result.token != s_wish_feedback_token)
    return;
  s_wish_feedback_token = 0;
  s_voice.wish_granted = false;
  if (aruka_mode_manager_state() == ARUKA_MODE_VOICE_ACTIVE)
    refresh_face();
}

bool aruka_behavior_voice_event_pending(void) {
  return __atomic_load_n(&s_pending_events, __ATOMIC_ACQUIRE) != 0;
}

bool aruka_behavior_voice_session_valid(uint32_t id) {
  return id &&
         (int32_t)(id - __atomic_load_n(&s_ended_interaction, __ATOMIC_ACQUIRE)) > 0;
}

static esp_err_t post(aruka_event_type_t type, uint32_t id) {
  if (!s_events || !id)
    return ESP_ERR_INVALID_STATE;
  aruka_event_t event = {.type = type, .interaction_id = id};
  __atomic_add_fetch(&s_pending_events, 1, __ATOMIC_ACQ_REL);
  if (xQueueSend(s_events, &event, 0) == pdTRUE)
    return ESP_OK;
  __atomic_sub_fetch(&s_pending_events, 1, __ATOMIC_ACQ_REL);
  return ESP_ERR_TIMEOUT;
}

esp_err_t aruka_behavior_post_voice_event(aruka_event_type_t type, uint32_t id) {
  return post(type, id);
}

esp_err_t aruka_behavior_end_voice_session(uint32_t id) {
  if (!id)
    return ESP_ERR_INVALID_ARG;
  __atomic_store_n(&s_ended_interaction, id, __ATOMIC_RELEASE);
  return post(ARUKA_EVENT_VOICE_SESSION_END, id);
}

static void submit_voice_intent(aruka_event_t event) {
  aruka_voice_operation_t operation;
  const aruka_voice_cursor_t * cursor = NULL;
  switch (event.type) {
    case ARUKA_EVENT_VOICE_LOAD:
      operation = ARUKA_API_LOAD;
      break;
    case ARUKA_EVENT_TASK_COMPLETION_REQUESTED:
      if (s_voice.task != TASK_ACTIVE) {
        aruka_expression_show_voice_message(s_voice.task == TASK_UNCONFIRMED
                                                ? "Unconfirmed. Check website"
                                                : "No active task");
        return;
      }
      operation = ARUKA_API_COMPLETE;
      cursor = &s_voice.cursor;
      break;
    case ARUKA_EVENT_NEXT_TASK_REQUESTED:
      if (s_voice.task == TASK_END) {
        aruka_expression_show_voice_message("No more tasks");
        return;
      }
      operation = ARUKA_API_NEXT;
      cursor = &s_voice.cursor;
      break;
    case ARUKA_EVENT_REWARD_CLAIM_REQUESTED:
      operation = ARUKA_API_REDEEM;
      break;
    case ARUKA_EVENT_PRAISE_RECEIVED:
      aruka_expression_show_voice_message("Thanks");
      speak(ARUKA_CLIP_THANKS);
      return;
    default:
      return;
  }
  ESP_LOGI(TAG,
           "Voice event=%d round=%lu operation=%d loaded=%d cursor=%s order=%ld",
           event.type,
           (unsigned long)event.interaction_id,
           operation,
           s_voice.task == TASK_ACTIVE,
           s_voice.cursor.id,
           (long)s_voice.cursor.sort_order);
  bool submitted = aruka_voice_api_submit(operation, event.interaction_id, cursor);
  if (submitted && operation == ARUKA_API_REDEEM)
    (void)aruka_set_face(ARUKA_FACE_PERSONA_NANIKA, ARUKA_FACE_WISH_READY);
  aruka_expression_show_voice_message(
      submitted ? operation == ARUKA_API_LOAD ? "Loading tasks..." : "Processing..."
                : "Still finishing previous request");
}

static void present_voice_result(aruka_voice_api_result_t result) {
  if (!aruka_behavior_voice_session_valid(result.interaction_id) ||
      result.interaction_id != s_voice.round ||
      aruka_mode_manager_state() != ARUKA_MODE_VOICE_ACTIVE)
    return;

  if (result.outcome != ARUKA_API_OK) {
    if (result.operation == ARUKA_API_REDEEM) {
      s_voice.wish_granted = false;
      refresh_face();
    }
    const char * message = "Device API unavailable";
    switch (result.outcome) {
      case ARUKA_API_NO_TASK:
        if (result.operation == ARUKA_API_COMPLETE) {
          s_voice.task = TASK_NONE;
          message = "Task unavailable";
        }
        else if (result.operation == ARUKA_API_LOAD ||
                 result.operation == ARUKA_API_NEXT) {
          s_voice.task = TASK_END;
          message =
              result.operation == ARUKA_API_LOAD ? "No pending tasks" : "No more tasks";
        }
        break;
      case ARUKA_API_REDEEM_NOT_READY:
        message = "Wish service not ready";
        break;
      case ARUKA_API_NO_WISH:
        message = "Wish unavailable";
        break;
      case ARUKA_API_UNCONFIRMED:
        if (result.operation == ARUKA_API_COMPLETE) {
          s_voice.task = TASK_UNCONFIRMED;
        }
        message = "Unconfirmed. Check website";
        break;
      default:
        break;
    }
    aruka_expression_show_voice_message(message);
    return;
  }

  char notice[112];
  switch (result.operation) {
    case ARUKA_API_COMPLETE:
      s_voice.task = TASK_NONE;
      ESP_LOGI(TAG,
               "Completed UUID=%s; kept cursor order=%ld; awaiting NEXT TASK",
               s_voice.cursor.id,
               (long)s_voice.cursor.sort_order);
      snprintf(notice,
               sizeof(notice),
               "%lld pts | Done: %s",
               (long long)result.points_balance,
               result.title);
      speak(ARUKA_CLIP_THANKS);
      break;
    case ARUKA_API_LOAD:
    case ARUKA_API_NEXT:
      s_voice.cursor = result.cursor;
      s_voice.task = TASK_ACTIVE;
      snprintf(notice, sizeof(notice), "Task: %s", result.title);
      speak(result.operation == ARUKA_API_LOAD ? ARUKA_CLIP_ASK : ARUKA_CLIP_REPEAT);
      break;
    case ARUKA_API_REDEEM:
      snprintf(notice,
               sizeof(notice),
               "%lld pts | Granted: %s",
               (long long)result.points_balance,
               result.title);
      s_voice.wish_granted = true;
      refresh_face();
      speak(ARUKA_CLIP_WISH_GRANTED);
      break;
  }
  aruka_expression_show_voice_message(notice);
}

static void handle_event(aruka_event_t event) {
  if (event.type == ARUKA_EVENT_VOICE_SESSION_END) {
    if (!s_voice.round || (int32_t)(event.interaction_id - s_voice.round) >= 0)
      reset_voice();
    return;
  }
  if (aruka_mode_manager_state() != ARUKA_MODE_VOICE_ACTIVE ||
      !aruka_behavior_voice_session_valid(event.interaction_id))
    return;

  if (event.type == ARUKA_EVENT_VOICE_LOAD) {
    reset_voice();
    s_voice.round = event.interaction_id;
    submit_voice_intent(event);
    return;
  }
  if (event.type == ARUKA_EVENT_VOICE_ROUND_READY) {
    s_voice.round = event.interaction_id;
    s_voice.listening_round = event.interaction_id;
    refresh_face();
    return;
  }
  if (s_voice.listening_round != event.interaction_id || aruka_audio_is_busy())
    return;
  s_voice.listening_round = 0;
  refresh_face();
  submit_voice_intent(event);
}

static void behavior_task(void * arg) {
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
      if (aruka_voice_api_take(&result))
        present_voice_result(result);
      __atomic_sub_fetch(&s_pending_events, 1, __ATOMIC_ACQ_REL);
    }
  }
}

esp_err_t aruka_behavior_init(void) {
  if (s_events)
    return ESP_ERR_INVALID_STATE;
  s_events = xQueueCreate(6, sizeof(aruka_event_t));
  if (!s_events)
    return ESP_ERR_NO_MEM;
  if (xTaskCreate(behavior_task, "aruka_behavior", 4096, NULL, 5, NULL) != pdPASS) {
    vQueueDelete(s_events);
    s_events = NULL;
    return ESP_ERR_NO_MEM;
  }
  ESP_LOGI(TAG, "Voice Behavior ready");
  return ESP_OK;
}
