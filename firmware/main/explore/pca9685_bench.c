#include <stdint.h>

#include "bsp/esp-box-3.h"
#include "driver/i2c_master.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef ARUKA_COMPONENT_BENCH
#include "../motor/component_bench_motor.h"
#include "tof.h"
#endif

static const char *TAG = "ARUKA_PCA9685";

enum {
  PCA_ADDRESS = 0x40,
  MODE1 = 0x00,
  MODE2 = 0x01,
  CHANNEL0_ON_L = 0x06,
  ALL_OFF_H = 0xfd,
  PRE_SCALE = 0xfe,
  AUTO_INCREMENT = 0x20,
  SLEEP = 0x10,
  FULL_OFF = 0x10,
  TOTEM_POLE = 0x04,
  PRESCALE_50_HZ = 121,
  PWM_PERIOD_US = 19988, // Nominal 25 MHz oscillator with prescale 121.
  I2C_TIMEOUT_MS = 50,
  STEP_US = 700000,
};

static esp_err_t write_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t value) {
  const uint8_t tx[] = {reg, value};
  return i2c_master_transmit(dev, tx, sizeof(tx), I2C_TIMEOUT_MS);
}

static esp_err_t check_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t mask,
                           uint8_t expected) {
  uint8_t value;
  ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(dev, &reg, 1, &value, 1,
                                                 I2C_TIMEOUT_MS), TAG, "read 0x%02x", reg);
  ESP_RETURN_ON_FALSE((value & mask) == expected, ESP_ERR_INVALID_RESPONSE, TAG,
                      "reg 0x%02x read 0x%02x, expected 0x%02x", reg, value, expected);
  return ESP_OK;
}

static esp_err_t outputs_off(i2c_master_dev_handle_t dev) {
  const uint8_t ch0_off_h = CHANNEL0_ON_L + 3;
  const uint8_t ch1_off_h = CHANNEL0_ON_L + 7;
  // Write the same per-channel registers that we verify below.
  const esp_err_t ch0_write = write_reg(dev, ch0_off_h, FULL_OFF);
  const esp_err_t ch1_write = write_reg(dev, ch1_off_h, FULL_OFF);
  ESP_RETURN_ON_ERROR(ch0_write, TAG, "write CH0 full-off");
  ESP_RETURN_ON_ERROR(ch1_write, TAG, "write CH1 full-off");
  ESP_RETURN_ON_ERROR(check_reg(dev, ch0_off_h, FULL_OFF, FULL_OFF), TAG, "CH0 off");
  return check_reg(dev, ch1_off_h, FULL_OFF, FULL_OFF);
}

static esp_err_t configure_pwm(i2c_master_dev_handle_t dev) {
  ESP_RETURN_ON_ERROR(write_reg(dev, ALL_OFF_H, FULL_OFF), TAG, "initial all-off");
  ESP_RETURN_ON_ERROR(outputs_off(dev), TAG, "initial shutdown");
  ESP_RETURN_ON_ERROR(write_reg(dev, MODE1, AUTO_INCREMENT | SLEEP), TAG, "sleep");
  ESP_RETURN_ON_ERROR(write_reg(dev, MODE2, TOTEM_POLE), TAG, "output mode");
  ESP_RETURN_ON_ERROR(write_reg(dev, PRE_SCALE, PRESCALE_50_HZ), TAG, "set prescale");
  ESP_RETURN_ON_ERROR(write_reg(dev, MODE1, AUTO_INCREMENT), TAG, "wake oscillator");
  vTaskDelay(2); // At least one full FreeRTOS tick for oscillator startup.
  ESP_RETURN_ON_ERROR(check_reg(dev, MODE1, 0xff, AUTO_INCREMENT), TAG, "MODE1 readback");
  ESP_RETURN_ON_ERROR(check_reg(dev, MODE2, 0xff, TOTEM_POLE), TAG, "MODE2 readback");
  ESP_RETURN_ON_ERROR(check_reg(dev, PRE_SCALE, 0xff, PRESCALE_50_HZ), TAG, "prescale readback");
  return outputs_off(dev);
}

static esp_err_t run_axis(i2c_master_dev_handle_t dev, unsigned channel, bool *stopped) {
  static const unsigned pulse_us[] = {1500, 1400, 1600, 1500};
  const uint8_t reg = CHANNEL0_ON_L + 4 * channel;
  for (unsigned i = 0; i < sizeof(pulse_us) / sizeof(pulse_us[0]); ++i) {
    const unsigned count = (pulse_us[i] * 4096 + PWM_PERIOD_US / 2) / PWM_PERIOD_US;
    const uint8_t tx[] = {reg, 0, 0, count & 0xff, count >> 8};
    const esp_err_t err = i2c_master_transmit(dev, tx, sizeof(tx), I2C_TIMEOUT_MS);
    if (err != ESP_OK) return err;
    const int64_t deadline = esp_timer_get_time() + STEP_US;
    do {
      uint8_t command;
      const bool stop_requested =
          usb_serial_jtag_read_bytes(&command, 1, pdMS_TO_TICKS(20) + 1) == 1 && command == 'x';
      if (stop_requested || !usb_serial_jtag_is_connected()) {
        *stopped = true;
        return ESP_OK;
      }
    } while (esp_timer_get_time() < deadline);
  }
  return ESP_OK;
}

static esp_err_t start_pwm(i2c_master_bus_handle_t bus, i2c_master_dev_handle_t *dev) {
  const i2c_device_config_t config = {
    .dev_addr_length = I2C_ADDR_BIT_LEN_7,
    .device_address = PCA_ADDRESS,
    .scl_speed_hz = 100000,
  };
  ESP_RETURN_ON_ERROR(i2c_master_probe(bus, PCA_ADDRESS, I2C_TIMEOUT_MS),
                      TAG, "no PCA9685 ACK at 0x40");
  ESP_LOGI(TAG, "I2C ACK at 0x40");
  ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &config, dev), TAG, "add PCA9685");
  const esp_err_t err = configure_pwm(*dev);
  if (err != ESP_OK) {
    (void)outputs_off(*dev);
    ESP_LOGE(TAG, "Initialization failed. Cut servo power. Reboot after checking wiring.");
  }
  return err;
}

#ifdef ARUKA_COMPONENT_BENCH
static void print_distance(void) {
  aruka_tof_frame_t frame;
  esp_err_t err = aruka_tof_start();
  if (err == ESP_OK) {
    const int64_t deadline = esp_timer_get_time() + 1500000;
    do {
      err = aruka_tof_poll(&frame);
      if (err != ESP_ERR_NOT_FOUND) break;
      vTaskDelay(pdMS_TO_TICKS(20) + 1);
    } while (esp_timer_get_time() < deadline && usb_serial_jtag_is_connected());
  }

  if (err == ESP_OK) {
    int nearest_mm = INT16_MAX + 1;
    for (unsigned zone = 0; zone < ARUKA_TOF_ZONES; ++zone) {
      if ((frame.valid_zones & (1u << zone)) && frame.distance_mm[zone] < nearest_mm) {
        nearest_mm = frame.distance_mm[zone];
      }
    }
    if (nearest_mm <= INT16_MAX) {
      ESP_LOGI(TAG, "ToF: %d mm", nearest_mm);
    } else {
      ESP_LOGI(TAG, "ToF: no valid distance");
    }
  } else {
    ESP_LOGW(TAG, "ToF: no reading (%s)", esp_err_to_name(err));
  }
  const esp_err_t stop = aruka_tof_stop();
  if (stop != ESP_OK) ESP_LOGE(TAG, "ToF cleanup failed: %s", esp_err_to_name(stop));
}
#endif

void app_main(void) {
  i2c_master_bus_handle_t bus;
  i2c_master_dev_handle_t dev = NULL;
  const i2c_port_num_t dock_port = BSP_I2C_NUM == 0 ? I2C_NUM_1 : I2C_NUM_0;
  ESP_LOGI(TAG, "DOCK I2C: SDA GPIO%d, SCL GPIO%d, address 0x%02x",
           BSP_I2C_DOCK_SDA, BSP_I2C_DOCK_SCL, PCA_ADDRESS);
  ESP_RETURN_VOID_ON_ERROR(bsp_i2c_init(), TAG, "BSP I2C init");
  ESP_RETURN_VOID_ON_ERROR(i2c_master_get_bus_handle(dock_port, &bus), TAG, "DOCK bus");
#ifdef ARUKA_COMPONENT_BENCH
  const bool motor_ready = aruka_component_motor_init(bus) == ESP_OK;
  ESP_LOGI(TAG, "Motor bench %s", motor_ready ? "ready, STBY low" : "unavailable");
#endif
  const bool pwm_ready = start_pwm(bus, &dev) == ESP_OK;
#ifndef ARUKA_COMPONENT_BENCH
  if (!pwm_ready) return;
#endif

  usb_serial_jtag_driver_config_t usb = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
  ESP_RETURN_VOID_ON_ERROR(usb_serial_jtag_driver_install(&usb), TAG, "USB console init");
  usb_serial_jtag_vfs_use_driver();
  if (pwm_ready) ESP_LOGI(TAG, "PRE_SCALE=121 verified, nominal 50 Hz, CH0/CH1 PWM off");
#ifdef ARUKA_COMPONENT_BENCH
  ESP_LOGI(TAG, "Ready: a=motor A, b=motor B, d=distance, p=pan, t=tilt, x=stop");
#else
  ESP_LOGI(TAG, "Ready: p=pan CH0, t=tilt CH1, x=stop. One keystroke per test.");
#endif

  while (true) {
    uint8_t command;
    if (usb_serial_jtag_read_bytes(&command, 1, portMAX_DELAY) != 1) {
      ESP_LOGE(TAG, "USB input failed. Cut servo power before restarting.");
      return;
    }
    if (!usb_serial_jtag_is_connected()) continue;

#ifdef ARUKA_COMPONENT_BENCH
    if (command == 'd') {
      print_distance();
    } else if (command == 'a' || command == 'b') {
      if (!motor_ready) {
        ESP_LOGW(TAG, "Motor bench unavailable; check wiring and reboot");
        continue;
      }
      const unsigned side = command == 'a' ? 0 : 1;
      ESP_LOGI(TAG, "Motor %c: one jog, up to 300 ms at approximately 20%% PWM", 'A' + side);
      const esp_err_t err = aruka_component_motor_jog(side);
      if (err != ESP_OK) {
        ESP_LOGE(TAG, "Motor test failed (%s). Cut motor power before checking wiring.",
                 esp_err_to_name(err));
        return;
      }
      ESP_LOGI(TAG, "Motor %c: STBY low", 'A' + side);
    } else
#endif
    if (command == 'p' || command == 't') {
      if (!pwm_ready) {
        ESP_LOGW(TAG, "Servo PWM unavailable; check PCA9685 and reboot");
        continue;
      }
      const unsigned channel = command == 'p' ? 0 : 1;
      bool stopped = false;
      ESP_LOGI(TAG, "CH%u start: 1500 / 1400 / 1600 / 1500 us nominal", channel);
      const esp_err_t motion = run_axis(dev, channel, &stopped);
      if (outputs_off(dev) != ESP_OK) {
        ESP_LOGE(TAG, "PWM shutdown unconfirmed. Cut servo power now.");
        return;
      }
      if (motion != ESP_OK) {
        ESP_LOGE(TAG, "PWM command failed (%s). Cut servo power before restarting.",
                 esp_err_to_name(motion));
        return;
      }
      if (stopped) {
        ESP_LOGI(TAG, "Stopped: CH0/CH1 PWM off");
      } else {
        ESP_LOGI(TAG, "CH%u sequence complete: CH0/CH1 PWM off", channel);
      }
    } else {
      continue;
    }
    // Discard input queued during a test. A fresh command starts the next test.
    uint8_t pending[256];
    (void)usb_serial_jtag_read_bytes(pending, sizeof(pending), 0);
    (void)usb_serial_jtag_read_bytes(pending, sizeof(pending), 0);
    ESP_LOGI(TAG, "Ready for next test");
  }
}
