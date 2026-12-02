#include "network.h"
#include "hourly_schedule.h"
#include "voice_api.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "esp_crt_bundle.h"
#include "cJSON.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_netif_ip_addr.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "mode_manager/mode_manager.h"

#include "net_config.h"
#include "sdkconfig.h"

#define ARUKA_TELEMETRY_TEST_ACTIVE (CONFIG_ARUKA_TELEMETRY_TEST_RUN > 0)
#include "sensor/dht11.h"

#define WIFI_READY_BIT BIT0
#define NETWORK_WORKER_ENABLED_BIT BIT1
#define SNTP_SYNCED_BIT BIT2
#define STATUS_PATH "/api/device/events"
#define TELEMETRY_PATH "/api/device/telemetry"
#define TELEMETRY_MAX_ATTEMPTS 3
#define HTTP_TIMEOUT_MS 10000
#define HTTP_RESPONSE_MAX 4096
#define PROBE_PATH "/api/device/points/balance"
#define COMMANDS_PATH "/api/device/commands?kind=reminders"
#define WIFI_CONNECT_TIMEOUT_MS 20000
#define NETWORK_STACK_BYTES (12 * 1024)

static const char *TAG = "ARUKA_NET";
static EventGroupHandle_t s_events;
static SemaphoreHandle_t s_http_lock;
static esp_netif_t *s_sta_netif;
static volatile aruka_net_state_t s_state = ARUKA_NET_DISCONNECTED;
static bool s_started;
static bool s_sntp_started;
static bool s_connect_timeout_reported;
static aruka_http_response_t *s_worker_response;
static volatile bool s_display_ready;
static uint32_t s_ip_generation;

static void network_diag(const char *label) {
  UBaseType_t high_water = uxTaskGetStackHighWaterMark(NULL);
  ESP_LOGI(TAG, "%s: stack_hwm=%u bytes internal=%u largest=%u dma_largest=%u psram=%u",
           label, (unsigned)(high_water),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

static esp_err_t ensure_nvs(void) {
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_LOGE(TAG, "NVS needs maintenance; refusing to erase existing NVS data");
    return err;
  }
  return err;
}

static void on_sntp_sync(struct timeval *timestamp) {
  (void)timestamp;
  xEventGroupSetBits(s_events, SNTP_SYNCED_BIT);
}

static void start_sntp_once(void) {
  if (s_sntp_started) return;
  esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
  esp_sntp_setservername(0, "pool.ntp.org");
  sntp_set_time_sync_notification_cb(on_sntp_sync);
  esp_sntp_init();
  s_sntp_started = true;
  ESP_LOGI(TAG, "SNTP started");
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id,
                               void *data) {
  (void)arg;
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    s_state = ARUKA_NET_CONNECTING;
    esp_wifi_connect();
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    s_state = ARUKA_NET_CONNECTING;
    xEventGroupClearBits(s_events, WIFI_READY_BIT);
    esp_err_t reconnect = esp_wifi_connect();
    if (reconnect != ESP_OK) ESP_LOGW(TAG, "Reconnect request failed: %s", esp_err_to_name(reconnect));
    ESP_LOGW(TAG, "Wi-Fi disconnected; reconnecting");
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    s_state = ARUKA_NET_CONNECTED;
    s_connect_timeout_reported = false;
    __atomic_add_fetch(&s_ip_generation, 1, __ATOMIC_RELEASE);
    xEventGroupSetBits(s_events, WIFI_READY_BIT);
    start_sntp_once();
    ESP_LOGI(TAG, "Wi-Fi acquired an IP address");
  }
}

static esp_err_t append_response(esp_http_client_event_t *evt) {
  aruka_http_response_t *response = evt->user_data;
  if (evt->event_id != HTTP_EVENT_ON_DATA || evt->data_len <= 0) return ESP_OK;
  size_t len = (size_t)evt->data_len;
  if (response->body_len > HTTP_RESPONSE_MAX || len > HTTP_RESPONSE_MAX - response->body_len) {
    response->body_len = HTTP_RESPONSE_MAX + 1;
    return ESP_ERR_INVALID_SIZE;
  }
  memcpy(response->body + response->body_len, evt->data, len);
  response->body_len += len;
  response->body[response->body_len] = '\0';
  return ESP_OK;
}

bool aruka_network_try_reserve_https(void) {
  return s_http_lock && xSemaphoreTake(s_http_lock, 0) == pdTRUE;
}

void aruka_network_release_https(void) {
  xSemaphoreGive(s_http_lock);
}

esp_err_t aruka_https_request(aruka_http_method_t method, const char *path,
                              const char *json_body,
                              aruka_http_response_t *response) {
  if (!response) return ESP_ERR_INVALID_ARG;
  memset(response, 0, sizeof(*response));
  if (!path || path[0] != '/' ||
      (method != ARUKA_HTTP_GET && method != ARUKA_HTTP_POST)) return ESP_ERR_INVALID_ARG;
  if (strncmp(ARUKA_API_BASE_URL, "https://", 8) != 0 || ARUKA_DEVICE_TOKEN[0] == '\0')
    return ESP_ERR_INVALID_STATE;
  if (json_body && strlen(json_body) > HTTP_RESPONSE_MAX) return ESP_ERR_INVALID_SIZE;
  if (!s_events || !(xEventGroupGetBits(s_events) & WIFI_READY_BIT)) return ESP_ERR_INVALID_STATE;

  char url[256];
  int n = snprintf(url, sizeof(url), "%s%s", ARUKA_API_BASE_URL, path);
  if (n < 0 || (size_t)n >= sizeof(url)) return ESP_ERR_INVALID_SIZE;

  if (xSemaphoreTake(s_http_lock, pdMS_TO_TICKS(HTTP_TIMEOUT_MS + 2000)) != pdTRUE)
    return ESP_ERR_TIMEOUT;
  network_diag("before http init");
  esp_http_client_config_t config = {
      .url = url,
      .method = method == ARUKA_HTTP_GET ? HTTP_METHOD_GET : HTTP_METHOD_POST,
      .timeout_ms = HTTP_TIMEOUT_MS,
      .event_handler = append_response,
      .user_data = response,
      .crt_bundle_attach = esp_crt_bundle_attach,
      .buffer_size = 1024,
      .buffer_size_tx = 1024,
  };
  esp_http_client_handle_t client = esp_http_client_init(&config);
  if (!client) {
    network_diag("http init failed");
    xSemaphoreGive(s_http_lock);
    return ESP_ERR_NO_MEM;
  }
  esp_err_t err = esp_http_client_set_header(client, "Authorization", "Bearer " ARUKA_DEVICE_TOKEN);
  if (err == ESP_OK && json_body) err = esp_http_client_set_header(client, "Content-Type", "application/json");
  if (err == ESP_OK && method == ARUKA_HTTP_POST && json_body)
    err = esp_http_client_set_post_field(client, json_body, (int)strlen(json_body));
  if (err == ESP_OK) {
    network_diag("before https perform");
    err = esp_http_client_perform(client);
    network_diag(err == ESP_OK ? "after https perform" : "https perform failed");
  }
  if (response->body_len > HTTP_RESPONSE_MAX) err = ESP_ERR_INVALID_SIZE;
  if (err == ESP_OK) response->status_code = esp_http_client_get_status_code(client);
  esp_http_client_cleanup(client);
  network_diag("after http cleanup");
  xSemaphoreGive(s_http_lock);
  return err;
}

typedef struct {
  char id[37];
  uint8_t outcome; // 0 = interrupted/unknown, 1 = played, 2 = failed.
} reminder_receipt_t;

static reminder_receipt_t s_receipt;
static bool s_receipt_loaded;
static bool s_reminder_playing;
static int64_t s_result_retry_us;

static esp_err_t reminder_journal(reminder_receipt_t *receipt, bool write) {
  nvs_handle_t handle;
  esp_err_t err = nvs_open("aruka_cmd", write ? NVS_READWRITE : NVS_READONLY, &handle);
  if (err != ESP_OK) return err;
  size_t size = sizeof(*receipt);
  err = write ? nvs_set_blob(handle, "m4_receipt", receipt, size)
              : nvs_get_blob(handle, "m4_receipt", receipt, &size);
  if (write && err == ESP_OK) err = nvs_commit(handle);
  nvs_close(handle);
  return err;
}

static void finish_reminder_playback(void) {
  if (!s_receipt_loaded) {
    esp_err_t err = reminder_journal(&s_receipt, false);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
      ESP_LOGE(TAG, "Reminder receipt load: %s", esp_err_to_name(err));
      return;
    }
    s_receipt_loaded = true;
  }
  if (!s_receipt.id[0]) return;
  if (s_reminder_playing) {
    aruka_reminder_result_t result = aruka_mode_manager_take_reminder_result();
    if (result == ARUKA_REMINDER_WAITING) return;
    s_reminder_playing = false;
    s_receipt.outcome = result == ARUKA_REMINDER_PLAYED ? 1 : 2;
  }
  if (esp_timer_get_time() < s_result_retry_us) return;
  s_result_retry_us = esp_timer_get_time() + 5000000;
  if (reminder_journal(&s_receipt, true) != ESP_OK) return;
  char path[96];
  snprintf(path, sizeof(path), "/api/device/commands/%s/result", s_receipt.id);
  const char *body = s_receipt.outcome == 1 ? "{\"status\":\"executed\",\"result\":{}}"
    : s_receipt.outcome == 2 ? "{\"status\":\"failed\",\"result\":{\"reason\":\"playback_failed_or_not_started\"}}"
    : "{\"status\":\"failed\",\"result\":{\"reason\":\"playback_unknown_after_reboot\"}}";
  esp_err_t err = aruka_https_request(ARUKA_HTTP_POST, path, body, s_worker_response);
  int status = s_worker_response->status_code;
  ESP_LOGI(TAG, "Reminder result id=%s outcome=%u HTTP=%d transport=%s",
           s_receipt.id, s_receipt.outcome, status, esp_err_to_name(err));
  if (err == ESP_OK && status == 200) {
    reminder_receipt_t empty = {0};
    if (reminder_journal(&empty, true) == ESP_OK) s_receipt = empty;
  }
}

static bool reminder_response(const aruka_http_response_t *response, const char *id, bool start) {
  cJSON *root = cJSON_ParseWithLength(response->body, response->body_len);
  const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
  const cJSON *status = cJSON_GetObjectItemCaseSensitive(data, "status");
  const cJSON *ack_id = cJSON_GetObjectItemCaseSensitive(data, "id");
  bool valid = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "success")) &&
      cJSON_IsString(ack_id) && strcmp(ack_id->valuestring, id) == 0 &&
      (start ? cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(data, "granted")) :
       cJSON_IsString(status) && strcmp(status->valuestring, "acknowledged") == 0);
  cJSON_Delete(root);
  return valid;
}

// True means the current hour's queue is empty. A granted item is drained before the next poll.
static bool poll_reminder_commands(time_t hour) {
  aruka_http_response_t *response = s_worker_response;
  if (aruka_https_request(ARUKA_HTTP_GET, COMMANDS_PATH, NULL, response) != ESP_OK ||
      response->status_code != 200) return false;
  cJSON *root = cJSON_ParseWithLength(response->body, response->body_len);
  cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
  cJSON *commands = cJSON_GetObjectItemCaseSensitive(data, "commands");
  if (!cJSON_IsArray(commands)) { cJSON_Delete(root); return false; }
  cJSON *command = cJSON_GetArrayItem(commands, 0);
  if (!command) { cJSON_Delete(root); return true; }
  cJSON *id = cJSON_GetObjectItemCaseSensitive(command, "id");
  cJSON *type = cJSON_GetObjectItemCaseSensitive(command, "command_type");
  cJSON *title = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(command, "payload"), "title");
  if (cJSON_IsString(id) && strlen(id->valuestring) == 36 &&
      cJSON_IsString(type) && strcmp(type->valuestring, "TASK_REMINDER") == 0 &&
      aruka_mode_manager_state() == ARUKA_MODE_IDLE && aruka_hour_key(time(NULL)) == hour) {
    char path[96];
    snprintf(path, sizeof(path), "/api/device/commands/%s/ack", id->valuestring);
    if (aruka_https_request(ARUKA_HTTP_POST, path, NULL, response) == ESP_OK &&
        response->status_code == 200 && reminder_response(response, id->valuestring, false) &&
        aruka_mode_manager_state() == ARUKA_MODE_IDLE && aruka_hour_key(time(NULL)) == hour) {
      snprintf(path, sizeof(path), "/api/device/commands/%s/ack?phase=start", id->valuestring);
      if (aruka_https_request(ARUKA_HTTP_POST, path, NULL, response) == ESP_OK &&
          response->status_code == 200 && reminder_response(response, id->valuestring, true)) {
        reminder_receipt_t receipt = {0};
        strlcpy(receipt.id, id->valuestring, sizeof(receipt.id));
        s_receipt = receipt;
        s_result_retry_us = 0;
        if (reminder_journal(&receipt, true) == ESP_OK &&
            aruka_hour_key(time(NULL)) == hour && aruka_mode_manager_state() == ARUKA_MODE_IDLE) {
          aruka_mode_manager_set_reminder_title(cJSON_IsString(title) ? title->valuestring : "Task reminder");
          aruka_mode_manager_set_reminder_deadline(hour + 3600);
          s_reminder_playing = aruka_mode_manager_post(ARUKA_MODE_EVENT_REMINDER) == ESP_OK;
        }
        if (!s_reminder_playing) s_receipt.outcome = 2;
      }
    }
  }
  cJSON_Delete(root);
  return false;
}

typedef struct {
  int64_t hour;
  char utc[24];
  char body[192];
#if ARUKA_TELEMETRY_TEST_ACTIVE
  unsigned test_group;
#endif
} telemetry_record_t;

typedef struct {
  telemetry_record_t record;
  int64_t next_attempt_us;
  time_t sample_hour;
  unsigned attempts;
  unsigned sensor_attempts;
  bool loaded;
#if ARUKA_TELEMETRY_TEST_ACTIVE
  time_t first_test_slot;
#endif
} telemetry_t;

static time_t telemetry_key(time_t now) {
#if ARUKA_TELEMETRY_TEST_ACTIVE
  return aruka_telemetry_test_key(now);
#else
  return aruka_hour_key(now);
#endif
}

static esp_err_t telemetry_journal(telemetry_record_t *record, bool write) {
#if ARUKA_TELEMETRY_TEST_ACTIVE
  char key[16];
  snprintf(key, sizeof(key), "test_%u", (unsigned)CONFIG_ARUKA_TELEMETRY_TEST_RUN);
#else
  const char *key = "telemetry_v1";
#endif
  nvs_handle_t handle;
  esp_err_t err = nvs_open("aruka_hourly", write ? NVS_READWRITE : NVS_READONLY, &handle);
  if (err == ESP_ERR_NVS_NOT_FOUND && !write) return ESP_OK;
  if (err != ESP_OK) return err;
  if (write) {
    err = nvs_set_blob(handle, key, record, sizeof(*record));
    if (err == ESP_OK) err = nvs_commit(handle);
  } else {
    size_t size = sizeof(*record);
    err = nvs_get_blob(handle, key, record, &size);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    else if (err == ESP_OK && (size != sizeof(*record) ||
             record->utc[sizeof(record->utc) - 1] ||
             record->body[sizeof(record->body) - 1]))
      err = ESP_ERR_INVALID_SIZE;
  }
  nvs_close(handle);
  return err;
}

static bool telemetry_has_headroom(void) {
  aruka_mode_state_t mode = aruka_mode_manager_state();
  const uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  return mode != ARUKA_MODE_BOOT && mode != ARUKA_MODE_ACTIVATING &&
         mode != ARUKA_MODE_RELEASING &&
         heap_caps_get_free_size(internal) >= 32 * 1024 &&
         heap_caps_get_largest_free_block(internal) >= 12 * 1024;
}

static void format_tenths(char *out, size_t capacity, int value) {
  int magnitude = value < 0 ? -value : value;
  snprintf(out, capacity, "%s%d.%d", value < 0 ? "-" : "",
           magnitude / 10, magnitude % 10);
}

static bool prepare_telemetry(telemetry_record_t *record, bool final_sensor_attempt) {
  const int pin = CONFIG_ARUKA_DHT11_GPIO;
  char temperature[12] = "null";
  char humidity[12] = "null";
  char ip[16];
  char json_ip[18] = "null";
  aruka_dht11_sample_t sample;
  esp_err_t sensor_err = ESP_ERR_NOT_SUPPORTED;
  // Only documented dock pins without a fixed BSP peripheral assignment.
  if (pin == 21 || pin == 38 || pin == 39) sensor_err = aruka_dht11_read(pin, &sample);
  if (sensor_err == ESP_OK) {
    format_tenths(temperature, sizeof(temperature), sample.temperature_tenths);
    format_tenths(humidity, sizeof(humidity), (int)sample.humidity_tenths);
  }
  if (aruka_network_get_ip(ip, sizeof(ip)) == ESP_OK && strcmp(ip, "0.0.0.0") != 0)
    snprintf(json_ip, sizeof(json_ip), "\"%s\"", ip);
  if (aruka_network_get_utc(record->utc, sizeof(record->utc)) != ESP_OK)
    return false;
  ESP_LOGI(TAG, "Telemetry sample UTC=%s GPIO=%d temperature_c=%s humidity_percent=%s sensor=%s",
           record->utc, pin, temperature, humidity, esp_err_to_name(sensor_err));
  if (sensor_err != ESP_OK && !final_sensor_attempt) return false;
  int used = snprintf(record->body, sizeof(record->body),
      "{\"temperature_c\":%s,\"humidity_percent\":%s,\"wifi_ip\":%s,"
      "\"distance_mm\":null,\"recorded_at\":\"%s\"}",
      temperature, humidity, json_ip, record->utc);
  return used > 0 && used < sizeof(record->body);
}

static void service_telemetry(telemetry_t *telemetry, time_t hour) {
  const int64_t now = esp_timer_get_time();
  if (now < 2500000 || now < telemetry->next_attempt_us || !telemetry_has_headroom())
    return;
  telemetry_record_t *record = &telemetry->record;
  if (!telemetry->loaded) {
    esp_err_t err = telemetry_journal(record, false);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Hourly telemetry journal read: %s", esp_err_to_name(err));
      telemetry->next_attempt_us = now + 30000000;
      return;
    }
    telemetry->loaded = true;
#if ARUKA_TELEMETRY_TEST_ACTIVE
    // A fresh run starts at the next full 30-second boundary.
    telemetry->first_test_slot = hour + ARUKA_TELEMETRY_TEST_PERIOD;
#endif
  }
  if (record->hour > hour) return; // Clock stepped backward.
  if (record->hour < hour) {
#if ARUKA_TELEMETRY_TEST_ACTIVE
    if (!aruka_telemetry_test_can_sample(record->hour, hour, record->test_group) ||
        (!record->test_group && hour < telemetry->first_test_slot))
      return;
#endif
    if (telemetry->sample_hour != hour) {
      telemetry->sample_hour = hour;
      telemetry->sensor_attempts = 0;
    }
    telemetry_record_t sample = {.hour = hour};
    network_diag("before telemetry sample");
    if (!prepare_telemetry(&sample, ++telemetry->sensor_attempts >= 3)) {
      telemetry->next_attempt_us = now + 3000000;
      return;
    }
    if (telemetry_key(time(NULL)) != hour) return;
#if ARUKA_TELEMETRY_TEST_ACTIVE
    sample.test_group = record->test_group + 1;
#endif
    esp_err_t err = telemetry_journal(&sample, true);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Hourly telemetry journal write: %s", esp_err_to_name(err));
      telemetry->next_attempt_us = now + 30000000;
      return;
    }
    *record = sample;
    telemetry->attempts = 0;
#if ARUKA_TELEMETRY_TEST_ACTIVE
    ESP_LOGI(TAG, "M3 test run=%u group=%u/%u slot=%lld sample=%s",
             (unsigned)CONFIG_ARUKA_TELEMETRY_TEST_RUN, record->test_group,
             ARUKA_TELEMETRY_TEST_GROUPS, (long long)hour, record->utc);
#else
    ESP_LOGI(TAG, "Queued hourly sample hour=%lld timestamp=%s", (long long)hour, record->utc);
#endif
  }
  if (!record->body[0] || telemetry_key(time(NULL)) != hour) return;
  ++telemetry->attempts;
  esp_err_t err = aruka_https_request(ARUKA_HTTP_POST, TELEMETRY_PATH,
                                     record->body, s_worker_response);
  int status = s_worker_response->status_code;
  const bool accepted = err == ESP_OK && status >= 200 && status < 300;
  const bool retryable = err != ESP_OK || status == 408 || status == 429 || status >= 500;
  ESP_LOGI(TAG, "Telemetry slot=%lld sample=%s HTTP=%d transport=%s attempt=%u",
           (long long)hour, record->utc, status, esp_err_to_name(err), telemetry->attempts);
  const bool finished = accepted || !retryable || telemetry->attempts >= TELEMETRY_MAX_ATTEMPTS;
  if (finished) {
    // A lost acknowledgement or interrupted commit replays the same recorded_at.
    record->body[0] = '\0';
    esp_err_t err = telemetry_journal(record, true);
    if (err != ESP_OK)
      ESP_LOGE(TAG, "Hourly telemetry terminal journal write: %s", esp_err_to_name(err));
#if ARUKA_TELEMETRY_TEST_ACTIVE
    if (record->test_group == ARUKA_TELEMETRY_TEST_GROUPS)
      ESP_LOGI(TAG, "M3 test run=%u finished group=%u/%u final_upload=%s",
               (unsigned)CONFIG_ARUKA_TELEMETRY_TEST_RUN, record->test_group,
               ARUKA_TELEMETRY_TEST_GROUPS, accepted ? "accepted" : "failed");
#endif
  } else {
    telemetry->next_attempt_us = esp_timer_get_time() +
                                (telemetry->attempts == 1 ? 5000000LL : 30000000LL);
  }
}

static bool report_device_status(aruka_mode_state_t mode) {
  static const char *const modes[] = {
    "BOOT", "IDLE", "ACTIVATING", "VOICE_ACTIVE", "AUDIO_ONLY", "VISION_ACTIVE", "RELEASING",
  };
  char ip[16], utc[24], body[384];
  if (aruka_network_get_ip(ip, sizeof(ip)) != ESP_OK || !strcmp(ip, "0.0.0.0") ||
      aruka_network_get_utc(utc, sizeof(utc)) != ESP_OK ||
      (unsigned)mode >= sizeof(modes) / sizeof(*modes))
    return false;
  uint32_t a = esp_random(), b = esp_random(), c = esp_random(), d = esp_random();
  int used = snprintf(body, sizeof(body),
      "{\"events\":[{\"event_id\":\"%08lx-%04lx-%04lx-%04lx-%04lx%08lx\","
      "\"timestamp\":\"%s\",\"level\":\"INFO\",\"module\":\"network\","
      "\"event_type\":\"device_status\",\"message\":\"Device status\","
      "\"metadata\":{\"wifi_ip\":\"%s\",\"mode\":\"%s\"}}]}",
      (unsigned long)a, (unsigned long)(b >> 16), (unsigned long)((b & 0xfff) | 0x4000),
      (unsigned long)(((c >> 16) & 0x3fff) | 0x8000), (unsigned long)(c & 0xffff),
      (unsigned long)d, utc, ip, modes[mode]);
  if (used < 0 || used >= sizeof(body)) return false;
  esp_err_t err = aruka_https_request(ARUKA_HTTP_POST, STATUS_PATH, body, s_worker_response);
  int status = s_worker_response->status_code;
  ESP_LOGI(TAG, "Device status mode=%s HTTP=%d transport=%s", modes[mode], status, esp_err_to_name(err));
  return err == ESP_OK && status >= 200 && status < 300;
}

static void network_worker(void *arg) {
  (void)arg;
  const uint32_t backoff_seconds[] = {1, 2, 4, 8, 16, 32, 60};
  size_t attempt = 0;
  bool probe_done = false;
  bool time_reported = false;
  telemetry_t telemetry = {0};
  time_t last_command_hour = 0, command_attempt_hour = 0;
  int64_t next_command_attempt_us = 0;
  uint32_t ip_generation = 0, reported_ip_generation = 0;
  aruka_mode_state_t reported_mode = ARUKA_MODE_BOOT;
  int64_t next_status_attempt_us = 0;
  TickType_t next_probe = 0;
  setenv("TZ", ARUKA_SCHEDULE_TZ, 1);
  tzset();
  network_diag("worker start");
  while (true) {
    if (aruka_voice_api_service(s_worker_response)) continue;
    if (!s_display_ready) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
    if (s_state != ARUKA_NET_CONNECTED) {
      static TickType_t first_wait;
      if (first_wait == 0) first_wait = xTaskGetTickCount();
      if (!s_connect_timeout_reported &&
          xTaskGetTickCount() - first_wait >= pdMS_TO_TICKS(WIFI_CONNECT_TIMEOUT_MS)) {
        ESP_LOGW(TAG, "Wi-Fi connection timed out; retries continue without reboot");
        s_connect_timeout_reported = true;
      }
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    const EventBits_t ready = WIFI_READY_BIT | NETWORK_WORKER_ENABLED_BIT;
    if ((xEventGroupWaitBits(s_events, ready, pdFALSE, pdTRUE, pdMS_TO_TICKS(100)) & ready) != ready)
      continue;
    if (!aruka_network_time_is_synchronized()) {
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    if (!time_reported) {
      char utc[24];
      if (aruka_network_get_utc(utc, sizeof(utc)) == ESP_OK) {
        ESP_LOGI(TAG, "SNTP synchronized (UTC %s)", utc);
        time_reported = true;
      }
    }
    if (ARUKA_DEVICE_TOKEN[0] == '\0' || ARUKA_API_BASE_URL[0] == '\0') {
      if (!probe_done) ESP_LOGW(TAG, "HTTPS probe skipped: local device configuration is missing");
      probe_done = true;
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    aruka_mode_state_t mode = aruka_mode_manager_state();
    if (mode == ARUKA_MODE_ACTIVATING || mode == ARUKA_MODE_RELEASING) {
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    finish_reminder_playback();
    TickType_t now = xTaskGetTickCount();
    uint32_t generation = __atomic_load_n(&s_ip_generation, __ATOMIC_ACQUIRE);
    if (generation != ip_generation) {
      ip_generation = generation;
      next_probe = now;
      next_status_attempt_us = 0;
    }
    time_t hour = aruka_hour_key(time(NULL));
    if (hour > last_command_hour && mode == ARUKA_MODE_IDLE && s_receipt_loaded && !s_receipt.id[0]) {
      if (hour > command_attempt_hour) {
        command_attempt_hour = hour;
        next_command_attempt_us = 0;
      }
      if (hour == command_attempt_hour && esp_timer_get_time() >= next_command_attempt_us) {
        ESP_LOGI(TAG, "Hourly reminder discovery hour=%lld", (long long)hour);
        if (poll_reminder_commands(hour)) last_command_hour = hour;
        else next_command_attempt_us = esp_timer_get_time() + (s_receipt.id[0] ? 0 : 5000000);
      }
    }
    if (aruka_voice_api_pending()) continue;
    if ((int32_t)(now - next_probe) >= 0) {
      esp_err_t err = aruka_https_request(ARUKA_HTTP_GET, PROBE_PATH, NULL, s_worker_response);
      if (err == ESP_OK && s_worker_response->status_code >= 200 && s_worker_response->status_code < 300) {
        if (!probe_done) ESP_LOGI(TAG, "Authenticated HTTPS read-only probe succeeded (HTTP %d)", s_worker_response->status_code);
        attempt = 0;
        probe_done = true;
        next_probe = xTaskGetTickCount() + pdMS_TO_TICKS(60000);
      } else {
        ESP_LOGW(TAG, "HTTPS probe failed (transport=%s, HTTP=%d)", esp_err_to_name(err), s_worker_response->status_code);
        uint32_t delay = backoff_seconds[attempt < 7 ? attempt : 6];
        if (attempt < 6) attempt++;
        next_probe = xTaskGetTickCount() + pdMS_TO_TICKS(delay * 1000);
      }
    }
    if (aruka_voice_api_pending()) continue;
    service_telemetry(&telemetry, telemetry_key(time(NULL)));
    if (aruka_voice_api_pending()) continue;
    mode = aruka_mode_manager_state();
    if ((generation != reported_ip_generation || mode != reported_mode) &&
        esp_timer_get_time() >= next_status_attempt_us && telemetry_has_headroom()) {
      bool sent = report_device_status(mode);
      if (sent) {
        reported_ip_generation = generation;
        reported_mode = mode;
      }
      next_status_attempt_us = esp_timer_get_time() + (sent ? 2000000 : 30000000);
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

esp_err_t aruka_network_start(void) {
  if (s_started) return ESP_ERR_INVALID_STATE;
  if (ARUKA_WIFI_SSID[0] == '\0') {
    ESP_LOGW(TAG, "Wi-Fi is not configured; create firmware/main/net_config.h");
    return ESP_ERR_INVALID_STATE;
  }
  if (strlen(ARUKA_WIFI_SSID) >= sizeof(((wifi_config_t *)0)->sta.ssid) ||
      strlen(ARUKA_WIFI_PASSWORD) >= sizeof(((wifi_config_t *)0)->sta.password))
    return ESP_ERR_INVALID_SIZE;
  esp_err_t err = ensure_nvs();
  if (err != ESP_OK) return err;
  err = esp_netif_init();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
  err = esp_event_loop_create_default();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
  s_events = xEventGroupCreate();
  s_http_lock = xSemaphoreCreateMutex();
  if (!s_events || !s_http_lock) return ESP_ERR_NO_MEM;
  s_worker_response = heap_caps_calloc(1, sizeof(*s_worker_response), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s_worker_response) return ESP_ERR_NO_MEM;
  s_sta_netif = esp_netif_create_default_wifi_sta();
  if (!s_sta_netif) return ESP_FAIL;
  wifi_init_config_t wifi_config = WIFI_INIT_CONFIG_DEFAULT();
  err = esp_wifi_init(&wifi_config);
  if (err != ESP_OK) return err;
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL));
  wifi_config_t sta_config = {0};
  strlcpy((char *)sta_config.sta.ssid, ARUKA_WIFI_SSID, sizeof(sta_config.sta.ssid));
  strlcpy((char *)sta_config.sta.password, ARUKA_WIFI_PASSWORD, sizeof(sta_config.sta.password));
  sta_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
  sta_config.sta.pmf_cfg.capable = true;
  sta_config.sta.pmf_cfg.required = false;
  ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_config));
  ESP_ERROR_CHECK(esp_wifi_start());
  s_started = true;
  if (xTaskCreate(network_worker, "aruka_network", NETWORK_STACK_BYTES, NULL, 4, NULL) != pdPASS)
    return ESP_ERR_NO_MEM;
  return ESP_OK;
}

esp_err_t aruka_network_enable_worker(void) {
  if (!s_started || !s_events) return ESP_ERR_INVALID_STATE;
  xEventGroupSetBits(s_events, NETWORK_WORKER_ENABLED_BIT);
  return ESP_OK;
}

void aruka_network_set_display_ready(bool ready) { s_display_ready = ready; }

aruka_net_state_t aruka_network_get_state(void) { return s_state; }

esp_err_t aruka_network_get_ip(char *out, size_t out_size) {
  if (!out || out_size == 0 || !s_sta_netif || s_state != ARUKA_NET_CONNECTED)
    return ESP_ERR_INVALID_STATE;
  esp_netif_ip_info_t info;
  esp_err_t err = esp_netif_get_ip_info(s_sta_netif, &info);
  if (err != ESP_OK) return err;
  if (!esp_ip4addr_ntoa(&info.ip, out, (int)out_size)) return ESP_ERR_INVALID_SIZE;
  return ESP_OK;
}

bool aruka_network_time_is_synchronized(void) {
  struct timeval now;
  gettimeofday(&now, NULL);
  return s_events && (xEventGroupGetBits(s_events) & SNTP_SYNCED_BIT) &&
         now.tv_sec >= 1700000000;
}

esp_err_t aruka_network_get_utc(char *out, size_t out_size) {
  if (!out || out_size < 21) return ESP_ERR_INVALID_ARG;
  if (!aruka_network_time_is_synchronized()) return ESP_ERR_INVALID_STATE;
  time_t now = time(NULL);
  struct tm utc;
  gmtime_r(&now, &utc);
  return strftime(out, out_size, "%Y-%m-%dT%H:%M:%SZ", &utc) ? ESP_OK : ESP_ERR_INVALID_SIZE;
}
