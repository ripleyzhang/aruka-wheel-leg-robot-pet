#pragma once

#include "esp_err.h"

esp_err_t aruka_motor_bench_init(void);
esp_err_t aruka_motor_bench_arm(void);
esp_err_t aruka_motor_bench_jog(void);
void aruka_motor_bench_disarm(void);
