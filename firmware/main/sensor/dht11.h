#pragma once

#include "driver/gpio.h"
#include "esp_err.h"

typedef struct {
  int temperature_tenths;
  unsigned humidity_tenths;
} aruka_dht11_sample_t;

// Called only by the serialized network worker. Output is valid on ESP_OK.
esp_err_t aruka_dht11_read(gpio_num_t gpio, aruka_dht11_sample_t *sample);
