#include "component_bench_motor.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/usb_serial_jtag.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

enum {
  MCP23017_ADDRESS = 0x20,
  STANDBY = GPIO_NUM_14,
  JOG_US = 300000,
  JOG_DUTY = 51, // Approximately 20% at 8-bit resolution.
  IODIRB = 0x01,
  OLATB = 0x15,
  I2C_TIMEOUT_MS = 50,
};

static const char *TAG = "ARUKA_BENCH_MOTOR";
static const gpio_num_t pwm_pins[] = {GPIO_NUM_12, GPIO_NUM_13};
// Leave LEDC channel/timer 1 reserved for the BSP backlight.
static const ledc_channel_t pwm_channels[] = {LEDC_CHANNEL_0, LEDC_CHANNEL_2};
static i2c_master_dev_handle_t s_expander;
static esp_timer_handle_t s_jog_timer;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_expiry_pending;

static void jog_expired(void *arg) {
  (void)arg;
  portENTER_CRITICAL(&s_lock);
  (void)gpio_set_level(STANDBY, 0);
  s_expiry_pending = false;
  portEXIT_CRITICAL(&s_lock);
}

static esp_err_t write_port_b(uint8_t reg, uint8_t value) {
  const uint8_t tx[] = {reg, value};
  ESP_RETURN_ON_ERROR(i2c_master_transmit(s_expander, tx, sizeof(tx), I2C_TIMEOUT_MS),
                      TAG, "MCP23017 write 0x%02x", reg);
  uint8_t actual;
  ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(s_expander, &reg, 1, &actual, 1,
                                                 I2C_TIMEOUT_MS),
                      TAG, "MCP23017 read 0x%02x", reg);
  ESP_RETURN_ON_FALSE(actual == value, ESP_ERR_INVALID_RESPONSE, TAG,
                      "MCP23017 reg 0x%02x read 0x%02x, expected 0x%02x", reg, actual, value);
  return ESP_OK;
}

static esp_err_t set_motor_pwm(ledc_channel_t channel, uint32_t duty) {
  // The bench task is the sole PWM writer and does not install the fade service.
  ESP_RETURN_ON_ERROR(ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, duty), TAG,
                      "set PWM duty");
  return ledc_update_duty(LEDC_LOW_SPEED_MODE, channel);
}

esp_err_t aruka_component_motor_init(i2c_master_bus_handle_t bus) {
  ESP_RETURN_ON_ERROR(gpio_set_level(STANDBY, 0), TAG, "STBY low");
  ESP_RETURN_ON_ERROR(gpio_set_direction(STANDBY, GPIO_MODE_OUTPUT), TAG, "STBY output");
  const i2c_device_config_t expander = {
    .dev_addr_length = I2C_ADDR_BIT_LEN_7,
    .device_address = MCP23017_ADDRESS,
    .scl_speed_hz = 100000,
  };
  ESP_RETURN_ON_ERROR(i2c_master_probe(bus, MCP23017_ADDRESS, I2C_TIMEOUT_MS), TAG,
                      "no MCP23017 ACK at 0x%02x", MCP23017_ADDRESS);
  ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &expander, &s_expander), TAG,
                      "add MCP23017");
  // Use the MCP23017 power-on register map (IOCON.BANK=0).
  ESP_RETURN_ON_ERROR(write_port_b(OLATB, 0), TAG, "initialize direction levels");
  ESP_RETURN_ON_ERROR(write_port_b(IODIRB, 0), TAG, "set all port B pins to outputs");

  const ledc_timer_config_t pwm_timer = {
    .speed_mode = LEDC_LOW_SPEED_MODE,
    .duty_resolution = LEDC_TIMER_8_BIT,
    .timer_num = LEDC_TIMER_0,
    .freq_hz = 1000,
    .clk_cfg = LEDC_AUTO_CLK,
  };
  ESP_RETURN_ON_ERROR(ledc_timer_config(&pwm_timer), TAG, "configure PWM timer");
  for (unsigned side = 0; side < 2; ++side) {
    const ledc_channel_config_t pwm = {
      .gpio_num = pwm_pins[side],
      .speed_mode = LEDC_LOW_SPEED_MODE,
      .channel = pwm_channels[side],
      .timer_sel = LEDC_TIMER_0,
      .duty = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&pwm), TAG, "configure motor %c PWM", 'A' + side);
  }
  const esp_timer_create_args_t timeout = {
    .callback = jog_expired,
    .dispatch_method = ESP_TIMER_TASK,
    .name = "component_motor_jog",
  };
  return esp_timer_create(&timeout, &s_jog_timer);
}

esp_err_t aruka_component_motor_jog(unsigned side) {
  // AIN1 on PB0/PB4, BIN1 on PB2/PB6. The other direction inputs stay low.
  const uint8_t direction = side == 0 ? (1u << 0) | (1u << 4) : (1u << 2) | (1u << 6);
  const ledc_channel_t pwm = pwm_channels[side];
  ESP_RETURN_ON_ERROR(gpio_set_level(STANDBY, 0), TAG, "STBY low before direction change");
  ESP_RETURN_ON_ERROR(write_port_b(OLATB, direction), TAG, "set direction");
  ESP_RETURN_ON_ERROR(set_motor_pwm(pwm, JOG_DUTY), TAG, "set motor PWM");

  const int64_t deadline = esp_timer_get_time() + JOG_US;
  portENTER_CRITICAL(&s_lock);
  esp_err_t err = s_expiry_pending ? ESP_ERR_INVALID_STATE : ESP_OK;
  if (err == ESP_OK) s_expiry_pending = true;
  portEXIT_CRITICAL(&s_lock);
  if (err == ESP_OK) {
    err = esp_timer_start_once(s_jog_timer, JOG_US);
    portENTER_CRITICAL(&s_lock);
    if (err != ESP_OK) {
      s_expiry_pending = false;
    } else if (s_expiry_pending && esp_timer_get_time() < deadline &&
               usb_serial_jtag_is_connected()) {
      err = gpio_set_level(STANDBY, 1);
    } else {
      err = ESP_ERR_INVALID_STATE;
    }
    portEXIT_CRITICAL(&s_lock);
  }
  while (err == ESP_OK && esp_timer_get_time() < deadline && usb_serial_jtag_is_connected()) {
    uint8_t key;
    if (usb_serial_jtag_read_bytes(&key, 1, pdMS_TO_TICKS(15) + 1) == 1 && key == 'x') break;
  }

  const esp_err_t stop = gpio_set_level(STANDBY, 0);
  if (esp_timer_stop(s_jog_timer) == ESP_OK) {
    portENTER_CRITICAL(&s_lock);
    s_expiry_pending = false;
    portEXIT_CRITICAL(&s_lock);
  }
  const esp_err_t idle = set_motor_pwm(pwm, 0);
  ESP_RETURN_ON_ERROR(stop, TAG, "stop motor");
  ESP_RETURN_ON_ERROR(idle, TAG, "clear motor PWM");
  return err;
}
