#include <assert.h>
#include <stdio.h>
#include "audio/audio_player.h"
#include "expression/expression.h"
#include "mode_manager/mode_manager.h"
#include "network/voice_api.h"

static unsigned requests, clips;
static aruka_voice_operation_t last_operation;
static aruka_voice_cursor_t target;
static char notice[112];
static aruka_audio_clip_t last_clip;
static aruka_mode_state_t mode = ARUKA_MODE_VOICE_ACTIVE;

aruka_mode_state_t aruka_mode_manager_state(void) { return mode; }
esp_err_t aruka_set_face(aruka_face_persona_t persona, aruka_face_expression_t expression) {
  (void)persona; (void)expression;
  return ESP_OK;
}
void aruka_expression_show_voice_message(const char *text) {
  snprintf(notice, sizeof(notice), "%s", text);
}
bool aruka_audio_is_busy(void) { return false; }
bool aruka_audio_take_result(aruka_audio_result_t *result) { (void)result; return false; }
esp_err_t aruka_audio_play_sequence(const aruka_audio_clip_t *items, size_t count, uint32_t token) {
  assert(count == 1 && token);
  ++clips;
  last_clip = items[0];
  return ESP_OK;
}
bool aruka_voice_api_submit(aruka_voice_operation_t operation, uint32_t id,
                            const aruka_voice_cursor_t *cursor) {
  assert(id);
  ++requests;
  last_operation = operation;
  target = cursor ? *cursor : (aruka_voice_cursor_t){0};
  return true;
}
bool aruka_voice_api_pending(void) { return false; }
bool aruka_voice_api_take(aruka_voice_api_result_t *result) { (void)result; return false; }

#include "../../main/behavior/behavior.c"

static void event(aruka_event_type_t type, uint32_t id) {
  handle_event((aruka_event_t){.type = type, .interaction_id = id});
}

static void command(aruka_event_type_t type, uint32_t id) {
  event(ARUKA_EVENT_VOICE_ROUND_READY, id);
  event(type, id);
}

static void task_result(aruka_voice_operation_t op, uint32_t id, int order) {
  aruka_voice_api_result_t result = {
    .operation = op, .outcome = ARUKA_API_OK, .interaction_id = id,
    .cursor = {.category = "work", .sort_order = order}, .title = "Task",
  };
  snprintf(result.cursor.id, sizeof(result.cursor.id), "task-%d", order);
  present_voice_result(result);
}

int main(void) {
  assert(aruka_behavior_init() == ESP_OK);
  event(ARUKA_EVENT_VOICE_LOAD, 1);
  assert(last_operation == ARUKA_API_LOAD && !target.id[0]);
  task_result(ARUKA_API_LOAD, 1, 0);
  assert(last_clip == ARUKA_CLIP_ASK && s_voice_task_loaded);
  command(ARUKA_EVENT_REMIND_LATER_REQUESTED, 2);
  assert(requests == 1 && s_voice_task_loaded && last_clip == ARUKA_CLIP_REMINDER);
  command(ARUKA_EVENT_REWARD_CLAIM_REQUESTED, 3);
  assert(last_operation == ARUKA_API_REDEEM && s_voice_task_loaded);
  present_voice_result((aruka_voice_api_result_t){.interaction_id = 3, .operation = ARUKA_API_REDEEM,
      .outcome = ARUKA_API_OK, .title = "Wish", .points_balance = 2});
  assert(last_clip == ARUKA_CLIP_WISH_GRANTED && s_voice_cursor.sort_order == 0);
  command(ARUKA_EVENT_PRAISE_RECEIVED, 4);
  assert(requests == 2 && s_voice_task_loaded && last_clip == ARUKA_CLIP_SATISFIED);

  for (uint32_t round = 5; round < 30; ++round) {
    command(ARUKA_EVENT_NEXT_TASK_REQUESTED, round);
    assert(last_operation == ARUKA_API_NEXT && target.sort_order == (int)round - 5);
    task_result(ARUKA_API_NEXT, round, (int)round - 4);
  }
  aruka_voice_cursor_t cursor_before_grant = s_voice_cursor;
  present_voice_result((aruka_voice_api_result_t){.operation = ARUKA_API_REDEEM,
      .outcome = ARUKA_API_UNCONFIRMED, .interaction_id = 29});
  assert(s_voice_task_loaded && strcmp(s_voice_cursor.id, cursor_before_grant.id) == 0 &&
         s_voice_cursor.sort_order == cursor_before_grant.sort_order);
  command(ARUKA_EVENT_TASK_COMPLETION_REQUESTED, 30);
  assert(last_operation == ARUKA_API_COMPLETE && target.sort_order == 25 && strcmp(target.id, cursor_before_grant.id) == 0);
  unsigned before = requests;
  event(ARUKA_EVENT_TASK_COMPLETION_REQUESTED, 30);
  assert(requests == before);
  task_result(ARUKA_API_COMPLETE, 30, 25);
  assert(requests == before && !s_voice_task_loaded && s_voice_cursor.sort_order == 25);
  command(ARUKA_EVENT_TASK_COMPLETION_REQUESTED, 31);
  assert(strcmp(notice, "No active task") == 0 && requests == before);

  command(ARUKA_EVENT_NEXT_TASK_REQUESTED, 32);
  present_voice_result((aruka_voice_api_result_t){.operation = ARUKA_API_NEXT,
      .outcome = ARUKA_API_NO_TASK, .interaction_id = 32});
  assert(strcmp(notice, "No more tasks") == 0 && !s_voice_task_loaded);
  command(ARUKA_EVENT_NEXT_TASK_REQUESTED, 33);
  assert(requests == before + 1);
  assert(aruka_behavior_end_voice_session(33) == ESP_OK);
  task_result(ARUKA_API_NEXT, 32, 99);
  assert(!s_voice_task_loaded && s_voice_cursor.sort_order == 25);
  event(ARUKA_EVENT_VOICE_LOAD, 34);
  assert(!target.id[0] && !s_voice_end_of_list);
  present_voice_result((aruka_voice_api_result_t){.operation = ARUKA_API_LOAD,
      .outcome = ARUKA_API_NO_TASK, .interaction_id = 34});
  assert(strcmp(notice, "No pending tasks") == 0);
  command(ARUKA_EVENT_REWARD_CLAIM_REQUESTED, 35);
  assert(last_operation == ARUKA_API_REDEEM);
  puts("Voice Behavior tests passed (25 next rounds, five commands, duplicate and stale events).");
}
