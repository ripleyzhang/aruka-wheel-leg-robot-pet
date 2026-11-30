
#include "behavior.h"

#include <stdbool.h>
#include <stdint.h>

#include "esp_log.h"
#include "sdkconfig.h"
#include "audio/audio_player.h"
#include "expression/expression.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char * TAG = "ARUKA_BEHAVIOR";

#define EVENT_QUEUE_LENGTH 10
#define REQUEST_COUNT 3

static QueueHandle_t s_event_queue = NULL;

// Only the Behavior Task modifies these variables.
static aruka_wish_state_t s_wish_state = ARUKA_WISH_NONE;

static aruka_interaction_t s_interaction = ARUKA_INTERACTION_WAITING_FOR_WAKE;

static bool s_task_completed[REQUEST_COUNT] = {false};

// Local simulation metadata, never a replacement for confirmed task records.
static uint8_t s_active_request;
static bool s_request_armed;
static TickType_t s_armed_at;
static uint32_t s_session_id;
static uint8_t s_session_request;
static uint32_t s_presentation;
static uint32_t s_session_presentation;

typedef enum { AUDIO_ONLY, ARM_REQUEST, END_CYCLE } audio_action_t;
typedef struct {
  aruka_audio_clip_t clips[2];
  size_t count;
  audio_action_t action;
  uint8_t slot;
} dialogue_t;
static uint32_t s_audio_serial;
static uint32_t s_pending_audio;
static dialogue_t s_dialogue;
static dialogue_t s_deferred;
static bool s_has_deferred;
static volatile uint32_t s_voice_events_pending;
static volatile uint32_t s_ended_voice_session;

static const char * wish_state_name(aruka_wish_state_t state) {
  switch (state) {
    case ARUKA_WISH_NONE:
      return "NONE";

    case ARUKA_WISH_REQUESTING:
      return "REQUESTING";

    case ARUKA_WISH_READY:
      return "WISH_READY";

    case ARUKA_WISH_GRANTED:
      return "WISH_GRANTED";

    default:
      return "UNKNOWN";
  }
}

// Persona is derived from Wish State.
static aruka_persona_t current_persona(void) {
  if (s_wish_state == ARUKA_WISH_READY || s_wish_state == ARUKA_WISH_GRANTED) {
    return ARUKA_PERSONA_NANIKA;
  }

  return ARUKA_PERSONA_ALLUKA;
}

static int completed_count(void) {
  int count = 0;

  for (int i = 0; i < REQUEST_COUNT; i++) {
    if (s_task_completed[i]) {
      count++;
    }
  }

  return count;
}

static void reset_task_progress(void) {
  for (int i = 0; i < REQUEST_COUNT; i++) {
    s_task_completed[i] = false;
  }
}

static void log_status(void) {
  ESP_LOGI(
      TAG,
      "Wish=%s | Persona=%s | Completed=%d/3 | Voice=%s",
      wish_state_name(s_wish_state),
      current_persona() == ARUKA_PERSONA_ALLUKA ? "ALLUKA" : "NANIKA",
      completed_count(),
      s_interaction == ARUKA_INTERACTION_LISTENING ? "LISTENING" : "WAITING_FOR_WAKE");
}

// Only this function decides which face to display.
// Wish State determines Persona.
// Interaction State determines temporary Listening.
static void refresh_face(void) {
  aruka_face_persona_t visual_persona;
  aruka_face_expression_t visual_expression;

  // Determine visual persona.
  if (current_persona() == ARUKA_PERSONA_NANIKA) {
    visual_persona = ARUKA_FACE_PERSONA_NANIKA;
  }
  else {
    visual_persona = ARUKA_FACE_PERSONA_ALLUKA;
  }

  // Determine visual expression.
  if (s_interaction == ARUKA_INTERACTION_LISTENING) {
    visual_expression = ARUKA_FACE_LISTENING;
  }
  else if (s_wish_state == ARUKA_WISH_READY) {
    visual_expression = ARUKA_FACE_WISH_READY;
  }
  else if (s_wish_state == ARUKA_WISH_GRANTED) {
    visual_expression = ARUKA_FACE_WISH_GRANTED;
  }
  else {
    visual_expression = ARUKA_FACE_DEFAULT;
  }

  esp_err_t ret = aruka_set_face(visual_persona, visual_expression);

  if (ret != ESP_OK) {
    ESP_LOGE(TAG, "Failed to refresh face: %s", esp_err_to_name(ret));
  }
}

static void finish_cycle(void) {
  s_wish_state = ARUKA_WISH_NONE;
  reset_task_progress();
  s_active_request = 0;
  s_request_armed = false;
  s_presentation++;
  ESP_LOGI(TAG, "NANIKA -> ALLUKA; local cycle ended");
  refresh_face();
}

static void finish_dialogue(dialogue_t dialogue, esp_err_t status) {
  if (status != ESP_OK) {
    ESP_LOGW(TAG, "Dialogue unavailable/failed: %s; using logged Request in local demo",
             esp_err_to_name(status));
  }
  if (dialogue.action == END_CYCLE && s_wish_state == ARUKA_WISH_GRANTED) {
    finish_cycle();
  } else if (dialogue.action == ARM_REQUEST &&
             s_wish_state == ARUKA_WISH_REQUESTING &&
             dialogue.slot >= 1 && dialogue.slot <= REQUEST_COUNT &&
             s_active_request == dialogue.slot && !s_task_completed[dialogue.slot - 1]) {
    // The prompt was attempted and the active Request is presented in the log.
    // Missing speech assets do not prevent serial-driven local logic tests.
    s_request_armed = true;
    s_armed_at = xTaskGetTickCount();
    s_presentation++;
    ESP_LOGI(TAG, "Active Request: %u; armed after prompt; cooldown=%d ms",
             s_active_request, CONFIG_ARUKA_VOC04_COMPLETION_COOLDOWN_MS);
  }
}

static void submit_dialogue(dialogue_t dialogue) {
  s_dialogue = dialogue;
  if (++s_audio_serial == 0) ++s_audio_serial;
  s_pending_audio = s_audio_serial;
  esp_err_t ret = aruka_audio_play_sequence(dialogue.clips, dialogue.count, s_pending_audio);
  if (ret != ESP_OK) {
    s_pending_audio = 0;
    finish_dialogue(dialogue, ret);
  }
}

static void speak(aruka_audio_clip_t first, int second, audio_action_t action) {
  dialogue_t dialogue = {.clips = {first}, .count = 1, .action = action,
                         .slot = s_active_request};
  if (second >= 0) {
    dialogue.clips[1] = (aruka_audio_clip_t)second;
    dialogue.count = 2;
  }
  if (action == ARM_REQUEST) s_request_armed = false;
  if (s_pending_audio) {
    // Coalesce newer state-driven dialogue; never build a backlog of old prompts.
    s_deferred = dialogue;
    s_has_deferred = true;
  } else {
    submit_dialogue(dialogue);
  }
}

static void poll_audio(void) {
  aruka_audio_result_t result;
  if (!aruka_audio_take_result(&result)) return;
  if (!s_pending_audio || result.token != s_pending_audio) {
    ESP_LOGW(TAG, "Ignoring stale audio completion token=%lu", (unsigned long)result.token);
    return;
  }
  s_pending_audio = 0;
  if (s_has_deferred) {
    s_has_deferred = false;
    submit_dialogue(s_deferred);
  } else {
    finish_dialogue(s_dialogue, result.status);
  }
  log_status();
}

static void select_active_request(void) {
  s_active_request = 0;
  s_request_armed = false;
  s_presentation++;
  for (int i = 0; i < REQUEST_COUNT; ++i) {
    if (!s_task_completed[i]) {
      s_active_request = i + 1;
      ESP_LOGI(TAG, "Active Request: %u (local simulated task slot)", s_active_request);
      break;
    }
  }
}

static esp_err_t post_event(aruka_event_t event) {
  if (s_event_queue == NULL) {
    ESP_LOGE(TAG, "Event queue not initialized");
    return ESP_ERR_INVALID_STATE;
  }

  if (event.type <= ARUKA_EVENT_NONE || event.type >= ARUKA_EVENT_COUNT) {
    return ESP_ERR_INVALID_ARG;
  }

  if (xQueueSend(s_event_queue, &event, 0) != pdTRUE) {
    ESP_LOGW(TAG, "Event queue full");
    return ESP_ERR_TIMEOUT;
  }

  return ESP_OK;
}

esp_err_t aruka_behavior_post_event(aruka_event_type_t type) {
  if (type == ARUKA_EVENT_TASK_CONFIRMED) {
    // Task confirmation requires a task ID.
    return ESP_ERR_INVALID_ARG;
  }

  aruka_event_t event = {.type = type, .task_id = 0};

  return post_event(event);
}

esp_err_t aruka_behavior_post_task_confirmed(uint8_t task_id) {
  if (task_id < 1 || task_id > REQUEST_COUNT) {
    return ESP_ERR_INVALID_ARG;
  }

  aruka_event_t event = {.type = ARUKA_EVENT_TASK_CONFIRMED, .task_id = task_id};

  return post_event(event);
}

esp_err_t aruka_behavior_post_voice_event(aruka_event_type_t type, uint32_t interaction_id) {
  if (!interaction_id) return ESP_ERR_INVALID_ARG;
  switch (type) {
    case ARUKA_EVENT_WAKE_WORD:
    case ARUKA_EVENT_COMMAND_TIMEOUT:
    case ARUKA_EVENT_TASK_COMPLETION_REQUESTED:
    case ARUKA_EVENT_NEXT_TASK_REQUESTED:
    case ARUKA_EVENT_REMIND_LATER_REQUESTED:
    case ARUKA_EVENT_REWARD_CLAIM_REQUESTED:
    case ARUKA_EVENT_PRAISE_RECEIVED:
      __atomic_add_fetch(&s_voice_events_pending, 1, __ATOMIC_SEQ_CST);
      esp_err_t err = post_event((aruka_event_t){.type = type, .interaction_id = interaction_id});
      if (err != ESP_OK) __atomic_sub_fetch(&s_voice_events_pending, 1, __ATOMIC_SEQ_CST);
      return err;
    default:
      return ESP_ERR_INVALID_ARG;
  }
}

bool aruka_behavior_voice_event_pending(void) {
  return __atomic_load_n(&s_voice_events_pending, __ATOMIC_SEQ_CST) != 0;
}

esp_err_t aruka_behavior_end_voice_session(uint32_t interaction_id) {
  if (!interaction_id || !s_event_queue) return ESP_ERR_INVALID_ARG;
  uint32_t ended = __atomic_load_n(&s_ended_voice_session, __ATOMIC_SEQ_CST);
  while ((int32_t)(interaction_id - ended) > 0 &&
         !__atomic_compare_exchange_n(&s_ended_voice_session, &ended, interaction_id,
                                      false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {}
  __atomic_add_fetch(&s_voice_events_pending, 1, __ATOMIC_SEQ_CST);
  aruka_event_t event = {.type = ARUKA_EVENT_VOICE_SESSION_END,
                         .interaction_id = interaction_id};
  if (xQueueSendToFront(s_event_queue, &event, pdMS_TO_TICKS(1000)) == pdTRUE) return ESP_OK;
  __atomic_sub_fetch(&s_voice_events_pending, 1, __ATOMIC_SEQ_CST);
  return ESP_ERR_TIMEOUT;
}

static void handle_task_confirmed(uint8_t task_id) {
  if (s_wish_state != ARUKA_WISH_REQUESTING) {
    ESP_LOGW(TAG, "Task ignored: no active requesting cycle");
    return;
  }

  if (task_id < 1 || task_id > REQUEST_COUNT) {
    ESP_LOGW(TAG, "Invalid task ID: %u", task_id);
    return;
  }

  int index = task_id - 1;

  // Reject duplicate task confirmations.
  if (s_task_completed[index]) {
    ESP_LOGW(TAG, "Task %u already completed; ignoring duplicate", task_id);
    return;
  }

  s_task_completed[index] = true;
  s_request_armed = false;
  s_presentation++;

  ESP_LOGI(TAG, "Task %u confirmed!", task_id);
  ESP_LOGI(TAG, "Progress: %d/3", completed_count());

  // All three requests have been fulfilled.
  if (completed_count() == REQUEST_COUNT) {
    s_wish_state = ARUKA_WISH_READY;

    ESP_LOGI(TAG, "ALLUKA -> NANIKA");
    ESP_LOGI(TAG, "All three requests fulfilled!");
    ESP_LOGI(TAG, "WISH READY: reward can now be claimed");

    s_active_request = 0;
    refresh_face();
    speak(ARUKA_CLIP_WISH_READY, -1, AUDIO_ONLY);
  }
  else {
    ESP_LOGI(TAG, "ALLUKA: Thank you!");

    select_active_request();
    speak(ARUKA_CLIP_THANKS,
          completed_count() == 2 ? ARUKA_CLIP_LAST : ARUKA_CLIP_NEXT, ARM_REQUEST);
  }
}

static void handle_event(aruka_event_t event) {
  bool voice_intent = event.type == ARUKA_EVENT_TASK_COMPLETION_REQUESTED ||
      event.type == ARUKA_EVENT_NEXT_TASK_REQUESTED ||
      event.type == ARUKA_EVENT_REMIND_LATER_REQUESTED ||
      event.type == ARUKA_EVENT_REWARD_CLAIM_REQUESTED ||
      (event.type == ARUKA_EVENT_PRAISE_RECEIVED && event.interaction_id);
  if (event.interaction_id && event.type != ARUKA_EVENT_VOICE_SESSION_END &&
      (int32_t)(event.interaction_id -
                __atomic_load_n(&s_ended_voice_session, __ATOMIC_SEQ_CST)) <= 0) {
    ESP_LOGW(TAG, "Ignoring event from ended voice session=%lu",
             (unsigned long)event.interaction_id);
    return;
  }
  if (voice_intent) {
    if (s_interaction != ARUKA_INTERACTION_LISTENING ||
        event.interaction_id != s_session_id) {
      ESP_LOGW(TAG, "Voice intent rejected: no matching wake session");
      return;
    }
    // Consume the session before any state transition or response is queued.
    s_interaction = ARUKA_INTERACTION_WAITING_FOR_WAKE;
    refresh_face();
    if (aruka_audio_is_busy() || s_pending_audio) {
      ESP_LOGW(TAG, "Voice intent rejected: dialogue in progress");
      return;
    }
  }
  switch (event.type) {
    case ARUKA_EVENT_VOICE_SESSION_END:
      if ((int32_t)(event.interaction_id - s_session_id) >= 0) {
        s_session_id = event.interaction_id;
        s_interaction = ARUKA_INTERACTION_WAITING_FOR_WAKE;
        s_session_request = 0;
        refresh_face();
      }
      break;

    case ARUKA_EVENT_CYCLE_START:

      if (s_wish_state != ARUKA_WISH_NONE) {
        ESP_LOGW(TAG, "Cycle already active; ignoring");
        break;
      }

      reset_task_progress();
      s_wish_state = ARUKA_WISH_REQUESTING;

      ESP_LOGI(TAG, "New Wish Cycle started");
      ESP_LOGI(TAG, "Persona: ALLUKA");

      select_active_request();
      refresh_face();
      speak(ARUKA_CLIP_ASK, -1, ARM_REQUEST);
      break;

    case ARUKA_EVENT_TASK_COMPLETION_REQUESTED:
#ifdef CONFIG_ARUKA_VOC04_LOCAL_SIMULATION
      if (s_wish_state != ARUKA_WISH_REQUESTING || !s_request_armed ||
          !s_active_request || s_session_request != s_active_request ||
          s_session_presentation != s_presentation ||
          (TickType_t)(xTaskGetTickCount() - s_armed_at) <
              pdMS_TO_TICKS(CONFIG_ARUKA_VOC04_COMPLETION_COOLDOWN_MS)) {
        ESP_LOGW(TAG, "Completion rejected: inactive/unarmed Request, stale session, or cooldown");
        break;
      }
      s_request_armed = false;
      ESP_LOGI(TAG, "Task %u completion requested", s_active_request);
      ESP_LOGI(TAG, "Task %u confirmed locally (simulation only)", s_active_request);
      handle_task_confirmed(s_active_request);
#else
      ESP_LOGW(TAG, "Completion request requires INT-03 confirmation; local acceptance disabled");
#endif
      break;

    case ARUKA_EVENT_NEXT_TASK_REQUESTED:
      if (s_wish_state != ARUKA_WISH_REQUESTING || !s_active_request) {
        ESP_LOGW(TAG, "No active Request to repeat");
        break;
      }
      ESP_LOGI(TAG, "Repeating active Request: %u", s_active_request);
      speak(ARUKA_CLIP_REPEAT, -1, ARM_REQUEST);
      break;

    case ARUKA_EVENT_REMIND_LATER_REQUESTED:
      if (s_wish_state == ARUKA_WISH_REQUESTING && s_active_request) {
        ESP_LOGI(TAG, "Request %u postponed; no future reminder scheduled", s_active_request);
        speak(ARUKA_CLIP_REMINDER, -1, ARM_REQUEST);
      } else {
        ESP_LOGW(TAG, "No active Request to postpone");
      }
      break;

    case ARUKA_EVENT_TASK_CONFIRMED:

      handle_task_confirmed(event.task_id);
      break;

    case ARUKA_EVENT_REWARD_CLAIM_REQUESTED:
#ifndef CONFIG_ARUKA_VOC04_LOCAL_SIMULATION
      ESP_LOGW(TAG, "Reward claim requires INT-03 confirmation; simulation disabled");
      break;
#endif
      // Local acceptance uses the same existing confirmed reward transition.
      /* fall through */
    case ARUKA_EVENT_REWARD_CLAIMED:

      if (s_wish_state != ARUKA_WISH_READY) {
        ESP_LOGW(TAG, "Reward not ready; claim ignored");
        break;
      }

      s_wish_state = ARUKA_WISH_GRANTED;

      ESP_LOGI(TAG, "NANIKA: Wish granted!");
      ESP_LOGI(TAG, "Reward marked as claimed");

      // EXP-03: Keep Nanika, change mouth shape.
      refresh_face();
      speak(ARUKA_CLIP_WISH_GRANTED, -1, AUDIO_ONLY);
      break;

    case ARUKA_EVENT_PRAISE_RECEIVED:

      if (s_wish_state != ARUKA_WISH_GRANTED) {
        ESP_LOGW(TAG, "Praise received outside reward phase");
        break;
      }

      if ((s_pending_audio && s_dialogue.action == END_CYCLE) ||
          (s_has_deferred && s_deferred.action == END_CYCLE)) {
        ESP_LOGW(TAG, "Praise acknowledgement already pending");
        break;
      }
      ESP_LOGI(TAG, "NANIKA: Thank you! Returning after acknowledgement");
      s_interaction = ARUKA_INTERACTION_WAITING_FOR_WAKE;
      refresh_face();
      speak(ARUKA_CLIP_SATISFIED, -1, END_CYCLE);
      break;

    case ARUKA_EVENT_WAKE_WORD:

      if (event.interaction_id && s_session_id &&
          (int32_t)(event.interaction_id - s_session_id) <= 0) {
        ESP_LOGW(TAG, "Wake rejected: stale/replayed session");
        break;
      }
      if (s_interaction == ARUKA_INTERACTION_LISTENING) {
        ESP_LOGW(TAG, "Already listening; ignoring wake");
        break;
      }

      if (aruka_audio_is_busy() || s_pending_audio) {
        ESP_LOGW(TAG, "Wake ignored during dialogue");
        break;
      }
      s_session_id = event.interaction_id;
      s_session_request = s_request_armed ? s_active_request : 0;
      s_session_presentation = s_presentation;
      s_interaction = ARUKA_INTERACTION_LISTENING;

      ESP_LOGI(TAG, "Voice interaction started");

      // Change only visual expression.
      // Persona and Wish State remain unchanged.
      refresh_face();
      break;

    case ARUKA_EVENT_COMMAND_TIMEOUT:

      if (s_interaction != ARUKA_INTERACTION_LISTENING ||
          (event.interaction_id && event.interaction_id != s_session_id)) {
        ESP_LOGW(TAG, "Timeout ignored: not listening");
        break;
      }

      s_interaction = ARUKA_INTERACTION_WAITING_FOR_WAKE;

      ESP_LOGI(TAG, "Voice interaction ended");

      // Restore the current persona's normal face.
      // Do not reset Wish State.
      refresh_face();
      break;

    case ARUKA_EVENT_CMD_HAPPY:
    case ARUKA_EVENT_CMD_ANGRY:
    case ARUKA_EVENT_CMD_SLEEP:
    case ARUKA_EVENT_CMD_WAKE_UP:

      ESP_LOGW(TAG, "Legacy emotion command ignored");

      // Voice currently uses single-command mode.
      // End listening after a recognized command.
      if (s_interaction == ARUKA_INTERACTION_LISTENING) {
        s_interaction = ARUKA_INTERACTION_WAITING_FOR_WAKE;

        refresh_face();
      }
      break;

    default:

      ESP_LOGW(TAG, "Unknown event: %d", event.type);
      break;
  }

  log_status();
}

static void behavior_task(void * arg) {
  aruka_event_t event;

  ESP_LOGI(TAG, "Behavior task started");

  while (1) {
    if (xQueueReceive(s_event_queue, &event, pdMS_TO_TICKS(50)) == pdTRUE) {
      // Consume a finished prompt before considering a fresh queued wake.
      poll_audio();
      handle_event(event);
      if (event.interaction_id)
        __atomic_sub_fetch(&s_voice_events_pending, 1, __ATOMIC_SEQ_CST);
    }
    poll_audio();
  }
}

esp_err_t aruka_behavior_init(void) {
  if (s_event_queue != NULL) {
    return ESP_ERR_INVALID_STATE;
  }

  s_wish_state = ARUKA_WISH_NONE;

  s_interaction = ARUKA_INTERACTION_WAITING_FOR_WAKE;

  reset_task_progress();

  // Expression must already be initialized.
  // Initialize the default Alluka face.
  esp_err_t ret = aruka_set_face(ARUKA_FACE_PERSONA_ALLUKA, ARUKA_FACE_DEFAULT);

  if (ret != ESP_OK) {
    ESP_LOGE(TAG, "Cannot initialize Alluka face: %s", esp_err_to_name(ret));

    return ret;
  }

  s_event_queue = xQueueCreate(EVENT_QUEUE_LENGTH, sizeof(aruka_event_t));

  if (s_event_queue == NULL) {
    ESP_LOGE(TAG, "Failed to create event queue");
    return ESP_ERR_NO_MEM;
  }

  BaseType_t result = xTaskCreate(behavior_task, "aruka_behavior", 4096, NULL, 5, NULL);

  if (result != pdPASS) {
    vQueueDelete(s_event_queue);
    s_event_queue = NULL;

    ESP_LOGE(TAG, "Failed to create behavior task");

    return ESP_ERR_NO_MEM;
  }

  ESP_LOGI(TAG, "Wish Cycle controller initialized");

  log_status();

  return ESP_OK;
}
