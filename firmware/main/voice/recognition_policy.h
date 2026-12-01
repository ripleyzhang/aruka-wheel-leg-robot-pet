#pragma once

#include <stdbool.h>

static inline bool aruka_voice_accept_result(int id, int command_count, float score,
                                             bool recent_speech)
{
    return id >= 1 && id <= command_count && score > 0.0f && score <= 1.0f &&
           recent_speech;
}
