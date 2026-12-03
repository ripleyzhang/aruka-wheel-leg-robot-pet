#pragma once

#include <stdint.h>

#include "esp_err.h"

enum { ARUKA_TOF_ZONES = 16 };

typedef struct {
  int64_t observed_us;
  uint16_t valid_zones;
  int16_t distance_mm[ARUKA_TOF_ZONES];
  uint8_t target_status[ARUKA_TOF_ZONES];
} aruka_tof_frame_t;

// Called only by the Explore mode owner. ESP_ERR_NOT_FOUND means no new frame.
esp_err_t aruka_tof_start(void);
esp_err_t aruka_tof_poll(aruka_tof_frame_t *frame);
esp_err_t aruka_tof_stop(void);
