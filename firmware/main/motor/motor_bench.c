#include "motor_bench.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "sdkconfig.h"

// H5 candidate wiring, channel A of one module only.
#define BENCH_IN1 GPIO_NUM_10
#define BENCH_IN2 GPIO_NUM_11
#define BENCH_PWM GPIO_NUM_12
#define BENCH_STBY GPIO_NUM_14
#define BENCH_JOG_US 300000
#define BENCH_DUTY 51  // 51 / 256, approximately 20%.

_Static_assert(CONFIG_ARUKA_DHT11_GPIO != BENCH_IN1 &&
               CONFIG_ARUKA_DHT11_GPIO != BENCH_IN2 &&
               CONFIG_ARUKA_DHT11_GPIO != BENCH_PWM &&
               CONFIG_ARUKA_DHT11_GPIO != BENCH_STBY,
               "H5 motor outputs must not overlap DHT11 DATA");

static const char *TAG = "ARUKA_MOTOR";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static esp_timer_handle_t s_timer;
static bool s_armed;
static bool s_pending;

static void jog_expired(void *arg) {
  (void)arg;
  portENTER_CRITICAL(&s_lock);
  (void)gpio_set_level(BENCH_STBY, 0);
  s_pending = false;
  portEXIT_CRITICAL(&s_lock);
  ESP_LOGI(TAG, "Jog timeout: STBY low");
}

esp_err_t aruka_motor_bench_init(void) {
  // The external pull-down must also hold STBY low before firmware starts.
  esp_err_t err = gpio_set_level(BENCH_STBY, 0);
  if (err != ESP_OK) return err;
  err = gpio_set_direction(BENCH_STBY, GPIO_MODE_OUTPUT);
  if (err != ESP_OK) return err;

  err = gpio_set_level(BENCH_IN1, 1);
  if (err != ESP_OK) return err;
  err = gpio_set_level(BENCH_IN2, 0);
  if (err != ESP_OK) return err;
  gpio_config_t direction = {
      .pin_bit_mask = (1ULL << BENCH_IN1) | (1ULL << BENCH_IN2),
      .mode = GPIO_MODE_OUTPUT,
  };
  err = gpio_config(&direction);
  if (err != ESP_OK) return err;

  // The LCD backlight owns low-speed timer 1 and channel 1.
  const ledc_timer_config_t pwm_timer = {
      .speed_mode = LEDC_LOW_SPEED_MODE,
      .duty_resolution = LEDC_TIMER_8_BIT,
      .timer_num = LEDC_TIMER_0,
      .freq_hz = 1000,
      .clk_cfg = LEDC_AUTO_CLK,
  };
  err = ledc_timer_config(&pwm_timer);
  if (err != ESP_OK) return err;
  const ledc_channel_config_t pwm = {
      .gpio_num = BENCH_PWM,
      .speed_mode = LEDC_LOW_SPEED_MODE,
      .channel = LEDC_CHANNEL_0,
      .timer_sel = LEDC_TIMER_0,
      .duty = BENCH_DUTY,
  };
  err = ledc_channel_config(&pwm);
  if (err != ESP_OK) return err;

  const esp_timer_create_args_t timeout = {
      .callback = jog_expired,
      .dispatch_method = ESP_TIMER_TASK,
      .name = "h5_motor_jog",
  };
  err = esp_timer_create(&timeout, &s_timer);
  if (err == ESP_OK) ESP_LOGI(TAG, "H5 channel A ready: STBY low");
  return err;
}

esp_err_t aruka_motor_bench_arm(void) {
  if (!s_timer) return ESP_ERR_INVALID_STATE;
  portENTER_CRITICAL(&s_lock);
  s_armed = true;
  portEXIT_CRITICAL(&s_lock);
  return ESP_OK;
}

esp_err_t aruka_motor_bench_jog(void) {
  portENTER_CRITICAL(&s_lock);
  if (!s_armed || s_pending) {
    portEXIT_CRITICAL(&s_lock);
    return ESP_ERR_INVALID_STATE;
  }
  s_pending = true;
  portEXIT_CRITICAL(&s_lock);

  // Arm expiry before applying drive. An outstanding callback must finish
  // before another jog can start, even if the previous jog was stopped early.
  const int64_t deadline = esp_timer_get_time() + BENCH_JOG_US;
  esp_err_t err = esp_timer_start_once(s_timer, BENCH_JOG_US);
  portENTER_CRITICAL(&s_lock);
  if (err != ESP_OK) {
    s_pending = false;
  } else if (!s_armed || !s_pending || esp_timer_get_time() >= deadline) {
    err = ESP_ERR_INVALID_STATE;
  } else {
    err = gpio_set_level(BENCH_STBY, 1);
  }
  portEXIT_CRITICAL(&s_lock);
  if (err == ESP_OK) ESP_LOGI(TAG, "Channel A jog requested: 300 ms, duty 51/256");
  return err;
}

void aruka_motor_bench_disarm(void) {
  if (!s_timer) return;
  portENTER_CRITICAL(&s_lock);
  (void)gpio_set_level(BENCH_STBY, 0);
  s_armed = false;
  portEXIT_CRITICAL(&s_lock);
}
