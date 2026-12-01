#pragma once

#include <stdbool.h>

#include "audio_codec_ctrl_if.h"
#include "audio_codec_gpio_if.h"
#include "esp_codec_dev.h"

typedef struct {
    esp_codec_dev_handle_t device;
    const audio_codec_if_t *codec;
    const audio_codec_ctrl_if_t *control;
    const audio_codec_gpio_if_t *gpio;
} aruka_board_codec_t;

// The BSP retains ownership of the shared I2C bus and I2S data interface.
esp_codec_dev_handle_t aruka_board_codec_create(aruka_board_codec_t *owner, bool speaker);
void aruka_board_codec_destroy(aruka_board_codec_t *owner);
