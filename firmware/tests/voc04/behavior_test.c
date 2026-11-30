// Host model: real Behavior source; deterministic clock and audio completion.
#include <assert.h>
#include <stdio.h>
#include "expression/expression.h"
#include "voice/audio/audio_player.h"
static aruka_face_persona_t persona;
static aruka_face_expression_t face;
static bool busy, result_ready;
static aruka_audio_result_t result;
static esp_err_t submit_status;
static aruka_audio_clip_t played[2];
static size_t played_count;
esp_err_t aruka_set_face(aruka_face_persona_t p, aruka_face_expression_t f) {persona=p;face=f;return ESP_OK;}
bool aruka_audio_is_busy(void) {return busy;}
esp_err_t aruka_audio_play_sequence(const aruka_audio_clip_t *c, size_t n, uint32_t token) {
    played_count=n; for (size_t i=0;i<n;++i) played[i]=c[i];
    result.token=token; busy=submit_status==ESP_OK; return submit_status;
}
bool aruka_audio_take_result(aruka_audio_result_t *out) {
    if (!result_ready) return false; *out=result; result_ready=false; return true;
}
#include "../../main/behavior/behavior.c"
static void event(aruka_event_type_t type) {handle_event((aruka_event_t){.type=type});}
static void task(int id) {handle_event((aruka_event_t){.type=ARUKA_EVENT_TASK_CONFIRMED,.task_id=id});}
static void voice(aruka_event_type_t type, uint32_t id) {handle_event((aruka_event_t){.type=type,.interaction_id=id});}
static void done(esp_err_t status) {busy=false;result.status=status;result_ready=true;poll_audio();}
static void request(aruka_event_type_t intent, uint32_t id) {voice(ARUKA_EVENT_WAKE_WORD,id);voice(intent,id);}
int main(void) {
    assert(aruka_behavior_init()==ESP_OK);
    event(ARUKA_EVENT_CYCLE_START);
    assert(!s_request_armed && busy && played[0]==ARUKA_CLIP_ASK);
    request(ARUKA_EVENT_TASK_COMPLETION_REQUESTED,1); assert(completed_count()==0);
    done(ESP_ERR_NOT_FOUND); assert(s_request_armed);
    request(ARUKA_EVENT_TASK_COMPLETION_REQUESTED,2); assert(completed_count()==0); // cooldown
    test_ticks+=1500;
#ifdef TEST_BACKEND_MODE
    request(ARUKA_EVENT_TASK_COMPLETION_REQUESTED,3); assert(completed_count()==0);
    task(1); done(ESP_OK); task(2); done(ESP_OK); task(3); done(ESP_OK);
    request(ARUKA_EVENT_REWARD_CLAIM_REQUESTED,4); assert(s_wish_state==ARUKA_WISH_READY);
    event(ARUKA_EVENT_REWARD_CLAIMED); done(ESP_OK);
    puts("VOC-04 backend mode: voice cannot confirm tasks/reward; confirmed-ID API retained");
#else
    request(ARUKA_EVENT_REWARD_CLAIM_REQUESTED,3); assert(s_wish_state==ARUKA_WISH_REQUESTING);
    request(ARUKA_EVENT_PRAISE_RECEIVED,4); assert(s_wish_state==ARUKA_WISH_REQUESTING);
    request(ARUKA_EVENT_TASK_COMPLETION_REQUESTED,5);
    assert(completed_count()==1 && !s_request_armed && s_active_request==2);
    assert(played_count==2 && played[0]==ARUKA_CLIP_THANKS && played[1]==ARUKA_CLIP_NEXT);
    voice(ARUKA_EVENT_TASK_COMPLETION_REQUESTED,5); assert(completed_count()==1);
    request(ARUKA_EVENT_TASK_COMPLETION_REQUESTED,6); assert(completed_count()==1); // playback
    done(ESP_OK); test_ticks+=1500;
    request(ARUKA_EVENT_TASK_COMPLETION_REQUESTED,5); assert(completed_count()==1); // replayed wake
    request(ARUKA_EVENT_NEXT_TASK_REQUESTED,7); assert(completed_count()==1 && !s_request_armed);
    done(ESP_OK); test_ticks+=1500;
    request(ARUKA_EVENT_REMIND_LATER_REQUESTED,8); assert(completed_count()==1);
    done(ESP_OK); test_ticks+=1500;
    request(ARUKA_EVENT_TASK_COMPLETION_REQUESTED,9);
    assert(completed_count()==2 && played[1]==ARUKA_CLIP_LAST);
    task(2); assert(completed_count()==2); // confirmed-ID deduplication
    done(ESP_OK); test_ticks+=1500;
    request(ARUKA_EVENT_TASK_COMPLETION_REQUESTED,10);
    assert(completed_count()==3 && s_wish_state==ARUKA_WISH_READY);
    assert(persona==ARUKA_FACE_PERSONA_NANIKA && face==ARUKA_FACE_WISH_READY);
    assert(played[0]==ARUKA_CLIP_WISH_READY);
    done(ESP_OK);
    voice(ARUKA_EVENT_WAKE_WORD,11); assert(face==ARUKA_FACE_LISTENING);
    voice(ARUKA_EVENT_COMMAND_TIMEOUT,11); assert(face==ARUKA_FACE_WISH_READY);
    request(ARUKA_EVENT_REWARD_CLAIM_REQUESTED,12);
    assert(s_wish_state==ARUKA_WISH_GRANTED && played[0]==ARUKA_CLIP_WISH_GRANTED);
    done(ESP_OK);
    request(ARUKA_EVENT_REWARD_CLAIM_REQUESTED,13); assert(!busy); // duplicate reward
    request(ARUKA_EVENT_PRAISE_RECEIVED,14);
    assert(s_wish_state==ARUKA_WISH_GRANTED && persona==ARUKA_FACE_PERSONA_NANIKA);
    uint32_t valid_token=result.token;
    result.token=valid_token-1; result_ready=true;poll_audio();
    assert(s_wish_state==ARUKA_WISH_GRANTED); // stale completion
    result.token=valid_token;done(ESP_OK);
    assert(s_wish_state==ARUKA_WISH_NONE && persona==ARUKA_FACE_PERSONA_ALLUKA);
    assert(completed_count()==0 && !s_request_armed);
    // Fast authoritative confirmations coalesce prompts and cannot arm an old slot.
    event(ARUKA_EVENT_CYCLE_START); task(1); task(2); task(3);
    done(ESP_OK); assert(busy && played[0]==ARUKA_CLIP_WISH_READY);
    done(ESP_OK); assert(!s_request_armed && s_wish_state==ARUKA_WISH_READY);
    event(ARUKA_EVENT_REWARD_CLAIMED);done(ESP_OK);
    submit_status=ESP_ERR_TIMEOUT;
    event(ARUKA_EVENT_PRAISE_RECEIVED); assert(s_wish_state==ARUKA_WISH_NONE); // enqueue failure
    event(ARUKA_EVENT_CYCLE_START); assert(s_request_armed && !s_pending_audio);
    puts("VOC-04 Behavior: arming, cooldown, sessions, dialogue order, stale tokens, deduplication and failure recovery passed");
#endif
}
