#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "voice/recognition_policy.h"

int main(void) {
  assert(!aruka_voice_accept_result(2, 4, .310f, false));
  assert(!aruka_voice_accept_result(0, 4, .310f, true));
  assert(!aruka_voice_accept_result(5, 4, .310f, true));
  assert(!aruka_voice_accept_result(2, 4, 0.0f, true));
  assert(!aruka_voice_accept_result(2, 4, -.01f, true));
  assert(!aruka_voice_accept_result(2, 4, 1.01f, true));
  assert(!aruka_voice_accept_result(2, 4, NAN, true));
  assert(aruka_voice_accept_result(2, 4, .168f, true));
  assert(aruka_voice_accept_result(4, 4, 1.0f, true));
  for (int id = 1; id <= 4; ++id)
    assert(aruka_voice_accept_result(id, 4, .10f, true));
  puts("Voice recognition policy checks passed.");
}
