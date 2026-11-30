#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum {
    ARUKA_CLIP_ASK = 0,
    ARUKA_CLIP_THANKS,
    ARUKA_CLIP_NEXT,
    ARUKA_CLIP_LAST,
    ARUKA_CLIP_REMINDER,
    ARUKA_CLIP_REPEAT,
    ARUKA_CLIP_WISH_READY,
    ARUKA_CLIP_WISH_GRANTED,
    ARUKA_CLIP_SATISFIED,
    ARUKA_CLIP_COUNT
} aruka_audio_clip_t;

typedef struct {
    uint32_t token;
    esp_err_t status;
    bool cancelled;
} aruka_audio_result_t;

// Initialize on demand. Uses the BSP shared I2S speaker interface and returns
// allocation/codec errors after unwinding any resources acquired so far.
esp_err_t aruka_audio_player_init(void);
// Stop the worker and release the speaker handle and staging buffer. Call only
// after playback has completed or cancellation has been reported.
esp_err_t aruka_audio_player_deinit(void);
esp_err_t aruka_audio_play(aruka_audio_clip_t clip);
// Completion is delivered on a dedicated mailbox so Behavior cannot consume
// an AUDIO_ONLY lifecycle event.
esp_err_t aruka_audio_play_mode(aruka_audio_clip_t clip, uint32_t token);
// Atomic ordered batch, one or two clips. Nonzero token requests completion.
// Behavior is the sole completion consumer and keeps only one batch outstanding.
esp_err_t aruka_audio_play_sequence(const aruka_audio_clip_t *clips, size_t count,
                                    uint32_t token);
bool aruka_audio_take_result(aruka_audio_result_t *result);
bool aruka_audio_take_mode_result(aruka_audio_result_t *result);
// Includes queued audio and a short drain/echo guard, including on failure.
bool aruka_audio_is_busy(void);
esp_err_t aruka_audio_cancel(void);
uint32_t aruka_audio_generation(void);
