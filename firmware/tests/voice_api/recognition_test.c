#include <assert.h>
#include <stdio.h>
#include "voice/recognition_policy.h"

int main(void) {
  assert(aruka_voice_same_phrase("next\tTASK ", 10, "NEXT TASK"));
  assert(!aruka_voice_same_phrase("not next task", 13, "NEXT TASK"));
  assert(aruka_voice_decide(2, .168f, .0f, 0, false, false) == ARUKA_VOICE_REJECT);
  assert(aruka_voice_decide(2, .310f, .0f, 4, true, false) == ARUKA_VOICE_REJECT);
  assert(aruka_voice_decide(2, .310f, .0f, 0, true, false) == ARUKA_VOICE_VERIFY_NEXT);
  assert(aruka_voice_decide(2, .310f, .30f, 0, true, true) == ARUKA_VOICE_REJECT);
  assert(aruka_voice_decide(2, .168f, .0f, 0, true, true) == ARUKA_VOICE_ACCEPT);
  for (int id = 1; id <= 5; ++id)
    assert(aruka_voice_decide(id, .10f, .05f, id, true, false) == ARUKA_VOICE_ACCEPT);
  puts("Voice recognition policy checks passed.");
}
