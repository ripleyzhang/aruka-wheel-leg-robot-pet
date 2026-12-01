#include "board_codec.h"

#include "bsp/esp-box-3.h"
#include "esp_codec_dev_defaults.h"

void aruka_board_codec_destroy(aruka_board_codec_t *owner)
{
    if (owner->device) esp_codec_dev_delete(owner->device);
    if (owner->codec) audio_codec_delete_codec_if(owner->codec);
    if (owner->control) audio_codec_delete_ctrl_if(owner->control);
    if (owner->gpio) audio_codec_delete_gpio_if(owner->gpio);
    *owner = (aruka_board_codec_t){0};
}

esp_codec_dev_handle_t aruka_board_codec_create(aruka_board_codec_t *owner, bool speaker)
{
    const audio_codec_data_if_t *data = bsp_audio_get_codec_itf();
    if (!data) {
        if (bsp_i2c_init() != ESP_OK || bsp_audio_init(NULL) != ESP_OK) return NULL;
        data = bsp_audio_get_codec_itf();
        if (!data) return NULL;
    }

    audio_codec_i2c_cfg_t i2c = {
        .port = BSP_I2C_NUM,
        .addr = speaker ? ES8311_CODEC_DEFAULT_ADDR : ES7210_CODEC_DEFAULT_ADDR,
        .bus_handle = bsp_i2c_get_handle(),
    };
    owner->control = audio_codec_new_i2c_ctrl(&i2c);
    if (!owner->control) goto fail;

    // Match ESP-BOX-3 BSP codec settings while keeping the allocated handles.
    if (speaker) {
        owner->gpio = audio_codec_new_gpio();
        if (!owner->gpio) goto fail;
        es8311_codec_cfg_t config = {
            .ctrl_if = owner->control,
            .gpio_if = owner->gpio,
            .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
            .pa_pin = BSP_POWER_AMP_IO,
            .use_mclk = true,
            .hw_gain = {.pa_voltage = 5.0, .codec_dac_voltage = 3.3},
        };
        owner->codec = es8311_codec_new(&config);
    } else {
        es7210_codec_cfg_t config = {.ctrl_if = owner->control};
        owner->codec = es7210_codec_new(&config);
    }
    if (!owner->codec) goto fail;

    esp_codec_dev_cfg_t config = {
        .dev_type = speaker ? ESP_CODEC_DEV_TYPE_OUT : ESP_CODEC_DEV_TYPE_IN,
        .codec_if = owner->codec,
        .data_if = data,
    };
    owner->device = esp_codec_dev_new(&config);
    if (owner->device) return owner->device;

fail:
    aruka_board_codec_destroy(owner);
    return NULL;
}
