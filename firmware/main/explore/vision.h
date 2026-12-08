#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif
esp_err_t aruka_vision_start(void);
esp_err_t aruka_vision_stop(void);
void aruka_vision_boot_status(char *text, size_t size);
// Mode Manager borrows the completed frame until it returns it. The worker
// does not decode into that buffer while it is published or borrowed.
enum { ARUKA_VISION_WIDTH = 320, ARUKA_VISION_HEIGHT = 240 };
const uint16_t *aruka_vision_take_frame(char *text, size_t size, bool *show_preview);
void aruka_vision_return_frame(void);
#if CONFIG_ARUKA_CAMERA_BENCH
const char *aruka_vision_camera_state(void);
#endif
#ifdef __cplusplus
}
#endif
