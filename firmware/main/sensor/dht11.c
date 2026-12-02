#include "dht11.h"

#include "driver/rmt_rx.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define CAPTURE_SYMBOLS 64
#define SAMPLE_INTERVAL_US 2000000

typedef struct {
  SemaphoreHandle_t ready;
  size_t count;
} dht_capture_t;

static bool capture_done(rmt_channel_handle_t channel,
                         const rmt_rx_done_event_data_t *event, void *arg) {
  (void)channel;
  dht_capture_t *capture = arg;
  capture->count = event->num_symbols;
  BaseType_t wake = pdFALSE;
  xSemaphoreGiveFromISR(capture->ready, &wake);
  return wake == pdTRUE;
}

static unsigned pulse(const rmt_symbol_word_t *symbols, size_t index, unsigned level) {
  rmt_symbol_word_t symbol = symbols[index / 2];
  if (index % 2) return symbol.level1 == level ? symbol.duration1 : 0;
  return symbol.level0 == level ? symbol.duration0 : 0;
}

static esp_err_t decode(const rmt_symbol_word_t *symbols, size_t count,
                        aruka_dht11_sample_t *sample) {
  if (count > CAPTURE_SYMBOLS) return ESP_ERR_INVALID_SIZE;
  // Skip the line release and any partial pulse captured before the response.
  size_t start = 0;
  for (; start < 4 && start + 82 <= count * 2; ++start) {
    unsigned low = pulse(symbols, start, 0);
    unsigned high = pulse(symbols, start + 1, 1);
    if (low >= 65 && low <= 100 && high >= 65 && high <= 100) break;
  }
  if (start == 4 || start + 82 > count * 2) return ESP_ERR_INVALID_RESPONSE;

  uint8_t bytes[5] = {0};
  for (size_t bit = 0; bit < 40; ++bit) {
    unsigned low = pulse(symbols, start + 2 + 2 * bit, 0);
    unsigned high = pulse(symbols, start + 3 + 2 * bit, 1);
    bool zero = high >= 15 && high <= 40;
    bool one = high >= 55 && high <= 90;
    if (low < 35 || low > 70 || (!zero && !one)) return ESP_ERR_INVALID_RESPONSE;
    bytes[bit / 8] = (bytes[bit / 8] << 1) | one;
  }
  if ((uint8_t)(bytes[0] + bytes[1] + bytes[2] + bytes[3]) != bytes[4])
    return ESP_ERR_INVALID_CRC;
  unsigned humidity = bytes[0] * 10 + bytes[1];
  int temperature = (bytes[2] & 0x7f) * 10 + bytes[3];
  if (bytes[1] > 9 || bytes[3] > 9 || humidity < 200 || humidity > 900 || temperature > 500)
    return ESP_ERR_INVALID_RESPONSE;
  if (bytes[2] & 0x80) temperature = -temperature;
  if (temperature < 0) return ESP_ERR_INVALID_RESPONSE;
  *sample = (aruka_dht11_sample_t){temperature, humidity};
  return ESP_OK;
}

esp_err_t aruka_dht11_read(gpio_num_t gpio, aruka_dht11_sample_t *sample) {
  static int64_t last_trigger;
  if (!sample || !GPIO_IS_VALID_OUTPUT_GPIO(gpio)) return ESP_ERR_INVALID_ARG;
  int64_t now = esp_timer_get_time();
  if (now < SAMPLE_INTERVAL_US || (last_trigger && now - last_trigger < SAMPLE_INTERVAL_US))
    return ESP_ERR_INVALID_STATE;

  rmt_symbol_word_t symbols[CAPTURE_SYMBOLS];
  dht_capture_t capture = {.ready = xSemaphoreCreateBinary()};
  if (!capture.ready) return ESP_ERR_NO_MEM;
  rmt_channel_handle_t channel = NULL;
  bool enabled = false;
  bool pin_owned = false;
  const rmt_rx_channel_config_t config = {
      .gpio_num = gpio,
      .clk_src = RMT_CLK_SRC_DEFAULT,
      .resolution_hz = 1000000,
      .mem_block_symbols = CAPTURE_SYMBOLS,
  };
  const rmt_receive_config_t receive = {
      .signal_range_min_ns = 2000,
      .signal_range_max_ns = 250000,
  };
  const rmt_rx_event_callbacks_t callbacks = {.on_recv_done = capture_done};

  esp_err_t err = rmt_new_rx_channel(&config, &channel);
  if (err != ESP_OK) goto cleanup;
  pin_owned = true;
  err = rmt_rx_register_event_callbacks(channel, &callbacks, &capture);
  if (err != ESP_OK) goto cleanup;
  err = rmt_enable(channel);
  if (err != ESP_OK) goto cleanup;
  enabled = true;
  // RMT observes the input while the GPIO output pulls it low or releases it.
  err = gpio_set_level(gpio, 1);
  if (err == ESP_OK) err = gpio_set_direction(gpio, GPIO_MODE_INPUT_OUTPUT_OD);
  if (err == ESP_OK) err = gpio_set_level(gpio, 0);
  if (err != ESP_OK) goto cleanup;
  last_trigger = esp_timer_get_time();
  vTaskDelay(pdMS_TO_TICKS(20) + 1);

  // Arm capture before releasing the bus, so task preemption cannot make us
  // miss the short sensor response. An interrupted capture can time out safely.
  err = rmt_receive(channel, symbols, sizeof(symbols), &receive);
  esp_err_t release = gpio_set_level(gpio, 1);
  if (err == ESP_OK) err = release;
  if (err == ESP_OK) {
    if (xSemaphoreTake(capture.ready, pdMS_TO_TICKS(25) + 1) == pdTRUE)
      err = decode(symbols, capture.count, sample);
    else
      err = ESP_ERR_TIMEOUT;
  }

cleanup:
  if (enabled) rmt_disable(channel);
  if (channel) rmt_del_channel(channel);
  if (pin_owned) gpio_set_direction(gpio, GPIO_MODE_INPUT);
  vSemaphoreDelete(capture.ready);
  return err;
}
