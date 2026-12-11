#pragma once

#include "driver/i2c_master.h"

esp_err_t aruka_component_motor_init(i2c_master_bus_handle_t bus);
esp_err_t aruka_component_motor_jog(unsigned side);
