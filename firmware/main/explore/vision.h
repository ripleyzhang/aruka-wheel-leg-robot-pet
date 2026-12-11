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
enum { ARUKA_DETECTION_LIMIT = 10 };
typedef struct {
  const char *label;
  float confidence;
  uint16_t x1, y1, x2, y2;
} aruka_detection_box_t;
typedef struct {
  int64_t captured_us, completed_us;
  unsigned latency_ms, count;
  aruka_detection_box_t boxes[ARUKA_DETECTION_LIMIT];
} aruka_detection_t;
const uint16_t *aruka_vision_take_frame(char *text, size_t size, bool *show_preview,
                                        aruka_detection_t *detection);
#if CONFIG_ARUKA_VISION_BENCH
const char *aruka_vision_detection_report(aruka_detection_t *detection, bool *camera_active);
bool aruka_vision_static_input(void);
#endif
void aruka_vision_return_frame(void);
#if CONFIG_ARUKA_CAMERA_BENCH
const char *aruka_vision_camera_state(void);
#endif
#ifdef __cplusplus
}
#endif
