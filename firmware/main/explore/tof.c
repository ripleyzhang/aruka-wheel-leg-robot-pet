#include "tof.h"

#include <stdlib.h>

#include "bsp/esp-box-3.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "vl53l5cx_api.h"

static const char *TAG = "ARUKA_TOF";
static struct {
  VL53L5CX_Configuration device;
  VL53L5CX_ResultsData results;
  bool start_attempted;
} *s_tof;

static esp_err_t check_status(const char *operation, uint8_t status) {
  if (status == VL53L5CX_STATUS_OK) return ESP_OK;
  ESP_LOGW(TAG, "%s failed: ULD status=%u", operation, status);
  return ESP_FAIL;
}

esp_err_t aruka_tof_start(void) {
  if (s_tof) return ESP_ERR_INVALID_STATE;

  // BSP owns both controllers. Dock is on the other port from onboard I2C.
  i2c_master_bus_handle_t bus;
  const i2c_port_num_t dock_port = BSP_I2C_NUM == 0 ? I2C_NUM_1 : I2C_NUM_0;
  esp_err_t err = i2c_master_get_bus_handle(dock_port, &bus);
  if (err != ESP_OK) return err;
  const i2c_device_config_t config = {
      .dev_addr_length = I2C_ADDR_BIT_LEN_7,
      .device_address = VL53L5CX_DEFAULT_I2C_ADDRESS >> 1,
      .scl_speed_hz = 100000,
      .scl_wait_us = 10000,
  };
  err = i2c_master_probe(bus, config.device_address, 50);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "I2C%d probe at 0x%02x failed: %s", dock_port,
             config.device_address, esp_err_to_name(err));
    return err;
  }

  s_tof = calloc(1, sizeof(*s_tof));
  if (!s_tof) return ESP_ERR_NO_MEM;
  VL53L5CX_Configuration *device = &s_tof->device;

  err = i2c_master_bus_add_device(bus, &config, &device->platform.handle);
  if (err != ESP_OK) return err;
  device->platform.address = VL53L5CX_DEFAULT_I2C_ADDRESS;
  uint8_t alive = 0;
  err = check_status("read device ID", vl53l5cx_is_alive(device, &alive));
  if (err != ESP_OK || !alive) return err == ESP_OK ? ESP_ERR_NOT_FOUND : err;

  ESP_LOGI(TAG, "Device ID verified at 0x%02x; initializing at %u kHz",
           config.device_address, (unsigned)(config.scl_speed_hz / 1000));
  err = check_status("initialize", vl53l5cx_init(device));
  if (err != ESP_OK) return err;
  err = check_status("set 4x4 resolution",
                     vl53l5cx_set_resolution(device, VL53L5CX_RESOLUTION_4X4));
  if (err != ESP_OK) return err;
  err = check_status("set 5 Hz ranging", vl53l5cx_set_ranging_frequency_hz(device, 5));
  if (err != ESP_OK) return err;
  s_tof->start_attempted = true;
  err = check_status("start ranging", vl53l5cx_start_ranging(device));
  if (err == ESP_OK) ESP_LOGI(TAG, "Ranging started: I2C=%d address=0x%02x 4x4 at 5 Hz",
                             dock_port, config.device_address);
  return err;
}

esp_err_t aruka_tof_poll(aruka_tof_frame_t *frame) {
  if (!s_tof || !s_tof->start_attempted) return ESP_ERR_INVALID_STATE;

  VL53L5CX_Configuration *device = &s_tof->device;
  int64_t observed_us = esp_timer_get_time();
  uint8_t ready = 0;
  esp_err_t err = check_status("check data ready", vl53l5cx_check_data_ready(device, &ready));
  if (err != ESP_OK) return err;
  if (!ready) return ESP_ERR_NOT_FOUND;

  VL53L5CX_ResultsData *results = &s_tof->results;
  err = check_status("read frame", vl53l5cx_get_ranging_data(device, results));
  if (err != ESP_OK) return err;

  *frame = (aruka_tof_frame_t){.observed_us = observed_us};
  for (unsigned zone = 0; zone < ARUKA_TOF_ZONES; zone++) {
    unsigned target = zone * VL53L5CX_NB_TARGET_PER_ZONE;
    uint8_t status = results->target_status[target];
    frame->target_status[zone] = status;
    if (results->nb_target_detected[zone] && status == 5 && results->distance_mm[target] > 0) {
      frame->valid_zones |= 1u << zone;
      frame->distance_mm[zone] = results->distance_mm[target];
    }
  }
  return ESP_OK;
}

esp_err_t aruka_tof_stop(void) {
  if (!s_tof) return ESP_OK;

  VL53L5CX_Configuration *device = &s_tof->device;
  if (s_tof->start_attempted) {
    // Check transport first. The ULD stop loop can otherwise retry a detached sensor.
    uint8_t page;
    uint8_t status = VL53L5CX_RdByte(&device->platform, 0x7fff, &page);
    if (status == VL53L5CX_STATUS_OK) status = vl53l5cx_stop_ranging(device);
    (void)check_status("stop ranging", status);
    s_tof->start_attempted = false;
  }
  if (device->platform.handle) {
    esp_err_t err = i2c_master_bus_rm_device(device->platform.handle);
    if (err != ESP_OK) return err;
  }
  free(s_tof);
  s_tof = NULL;
  ESP_LOGI(TAG, "ToF host resources released");
  return ESP_OK;
}
