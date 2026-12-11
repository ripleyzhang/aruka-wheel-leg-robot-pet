#include <stdbool.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "ARUKA_SERVO_DIRECT";

enum {
  SERVO_GPIO = GPIO_NUM_21,
  PWM_HZ = 50,
  PWM_PERIOD_US = 1000000 / PWM_HZ,
  PWM_DUTY_BITS = LEDC_TIMER_14_BIT,
  CENTER_US = 1500,
  STEP_US = 700000,
  USB_RX_SIZE = 256,
#ifdef ARUKA_SERVO_CALIBRATION_BENCH
  CAL_STEP_US = 25,
#ifdef ARUKA_SERVO_1200_SPAN
  CAL_MIN_US = 900,
  CAL_MAX_US = 2100,
#else
  CAL_MIN_US = 1000,
  CAL_MAX_US = 2000,
#endif
#endif
};

static esp_err_t run_pulses(const unsigned *pulses, unsigned count, bool *stopped) {
  for (unsigned step = 0; step < count; ++step) {
    if (!usb_serial_jtag_is_connected()) {
      *stopped = true;
      break;
    }

    const unsigned duty = (pulses[step] * (1u << PWM_DUTY_BITS) + PWM_PERIOD_US / 2)
                          / PWM_PERIOD_US;
    ESP_RETURN_ON_ERROR(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty),
                        TAG, "set PWM duty");
    ESP_RETURN_ON_ERROR(ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0),
                        TAG, "enable PWM output");

    const int64_t deadline = esp_timer_get_time() + STEP_US;
    while (esp_timer_get_time() < deadline) {
      uint8_t key;
      const int received = usb_serial_jtag_read_bytes(&key, 1, pdMS_TO_TICKS(20) + 1);
      if ((received == 1 && key == 'x') || !usb_serial_jtag_is_connected()) {
        *stopped = true;
        return ESP_OK;
      }
    }
  }
  return ESP_OK;
}

void app_main(void) {
#ifdef ARUKA_SERVO_CALIBRATION_BENCH
  unsigned last_us = CENTER_US;
#else
  static const unsigned center[] = {CENTER_US};
  static const unsigned jog[] = {CENTER_US, 1400, 1600, CENTER_US};
#endif

  const ledc_timer_config_t timer = {
    .speed_mode = LEDC_LOW_SPEED_MODE,
    .duty_resolution = PWM_DUTY_BITS,
    .timer_num = LEDC_TIMER_0,
    .freq_hz = PWM_HZ,
    .clk_cfg = LEDC_AUTO_CLK,
  };
  const ledc_channel_config_t channel = {
    .gpio_num = SERVO_GPIO,
    .speed_mode = LEDC_LOW_SPEED_MODE,
    .channel = LEDC_CHANNEL_0,
    .timer_sel = LEDC_TIMER_0,
    .duty = 0,
  };
  ESP_RETURN_VOID_ON_ERROR(ledc_timer_config(&timer), TAG, "configure timer");
  ESP_RETURN_VOID_ON_ERROR(ledc_channel_config(&channel), TAG, "configure GPIO21");
  ESP_RETURN_VOID_ON_ERROR(ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0), TAG, "idle low");

  usb_serial_jtag_driver_config_t usb = {
    .rx_buffer_size = USB_RX_SIZE,
    .tx_buffer_size = 256,
  };
  ESP_RETURN_VOID_ON_ERROR(usb_serial_jtag_driver_install(&usb), TAG, "USB console init");
  usb_serial_jtag_vfs_use_driver();
#ifdef ARUKA_SERVO_CALIBRATION_BENCH
  ESP_LOGI(TAG, "Pan calibration %u-%u us; c=center, [=minus 25, ]=plus 25, x=stop",
           CAL_MIN_US, CAL_MAX_US);
#else
  ESP_LOGI(TAG, "Ready: GPIO21 PWM off; c=center, j=jog, x=stop. One servo only.");
#endif

  while (true) {
    uint8_t key;
    if (usb_serial_jtag_read_bytes(&key, 1, portMAX_DELAY) != 1) {
      ESP_LOGE(TAG, "USB input failed. Cut servo power before restarting.");
      return;
    }
#ifdef ARUKA_SERVO_CALIBRATION_BENCH
    if (key != 'c' && key != '[' && key != ']') continue;
    const int next_us = key == 'c' ? CENTER_US
        : (int)last_us + (key == '[' ? -CAL_STEP_US : CAL_STEP_US);
    if (next_us < CAL_MIN_US || next_us > CAL_MAX_US) {
      ESP_LOGW(TAG, "Limit: %u us. GPIO21 PWM off.", last_us);
      continue;
    }
    const unsigned pulse = (unsigned)next_us;
    ESP_LOGI(TAG, "GPIO21 %u Hz: %u us", PWM_HZ, pulse);
    bool stopped = false;
    const esp_err_t motion = run_pulses(&pulse, 1, &stopped);
#else
    if (key != 'c' && key != 'j') continue;

    ESP_LOGI(TAG, "GPIO21 %u Hz: %s", PWM_HZ,
             key == 'c' ? "1500 us" : "1500 / 1400 / 1600 / 1500 us");
    bool stopped = false;
    const esp_err_t motion = key == 'c'
        ? run_pulses(center, sizeof(center) / sizeof(center[0]), &stopped)
        : run_pulses(jog, sizeof(jog) / sizeof(jog[0]), &stopped);
#endif
    if (ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0) != ESP_OK) {
      ESP_LOGE(TAG, "PWM shutdown failed. Cut servo power now.");
      return;
    }
    if (motion != ESP_OK) {
      ESP_LOGE(TAG, "PWM failed (%s). Cut servo power before restarting.", esp_err_to_name(motion));
      return;
    }
    // Drop buffered keystrokes so a test does not queue a second motion.
    uint8_t pending[USB_RX_SIZE];
    while (usb_serial_jtag_read_bytes(pending, sizeof(pending), 0) > 0) {
    }
#ifdef ARUKA_SERVO_CALIBRATION_BENCH
    if (!stopped) last_us = pulse;
#endif
    ESP_LOGI(TAG, "%s; GPIO21 PWM off. Ready.", stopped ? "Stopped" : "Complete");
  }
}
