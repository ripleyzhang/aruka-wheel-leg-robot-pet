
#pragma once

#include <stdbool.h>

#include "esp_err.h"

// Start capture and offline recognition; returns only after both tasks are ready.
// Call after audio_player_init so shared I2S configuration is settled first.
esp_err_t aruka_voice_memory_admission(void);
esp_err_t aruka_voice_init(void);
// Stop capture/recognition tasks and release ESP-SR resources before another mode starts.
esp_err_t aruka_voice_stop(void);
bool aruka_voice_is_running(void);
