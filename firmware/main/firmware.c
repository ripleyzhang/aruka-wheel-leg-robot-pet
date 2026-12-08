
#include "esp_err.h"
#include "esp_log.h"
#include "expression/expression.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "network/network.h"
#include "mode_manager/mode_manager.h"
#include "system/diagnostics.h"
#include "sdkconfig.h"
#if CONFIG_ARUKA_MOTOR_BENCH
#include "motor/motor_bench.h"
#endif

static const char * TAG = "ARUKA";

void app_main(void) {
#if CONFIG_ARUKA_MOTOR_BENCH
  esp_err_t motor_ret = aruka_motor_bench_init();
  if (motor_ret != ESP_OK)
    ESP_LOGE(TAG, "H5 motor bench unavailable: %s", esp_err_to_name(motor_ret));
#endif
  ESP_LOGI(TAG, "Starting Aruka...");
  aruka_log_memory("startup");
  aruka_diag_event("INFO", "system", "boot", "Firmware boot");
  // Lightweight boot: start networking first, then display and manager. No
  // audio, AFE, WakeNet, or MultiNet allocations occur during boot.
  esp_err_t net_ret = aruka_network_start();
  if (net_ret != ESP_OK) {
    ESP_LOGW(TAG, "Wi-Fi unavailable (%s); device remains in local IDLE", esp_err_to_name(net_ret));
  }
  esp_err_t display_ret = aruka_expression_init();
  if (display_ret != ESP_OK) {
    ESP_LOGE(TAG, "Display initialization failed: %s", esp_err_to_name(display_ret));
    aruka_diag_event("ERROR", "expression", "hardware_init_failure", "LCD or touch initialization failed");
  } else {
    aruka_diag_event("INFO", "expression", "display_init", "LCD and touch initialized");
  }
  esp_err_t mode_ret = aruka_mode_manager_start();
  if (mode_ret != ESP_OK) {
    ESP_LOGE(TAG, "Mode Manager unavailable: %s", esp_err_to_name(mode_ret));
    aruka_diag_event("ERROR", "system", "mode_init_failure", "Mode Manager initialization failed");
  }
  if (net_ret == ESP_OK) {
    aruka_network_set_display_ready(display_ret == ESP_OK);
    (void)aruka_network_enable_worker();
  }
  aruka_log_memory("idle baseline");

  while (1) {
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}
