
#pragma once

#include "esp_err.h"

// Start capture and offline recognition; returns only after both tasks are ready.
// Call after audio_player_init so shared I2S configuration is settled first.
esp_err_t aruka_voice_init(void);

