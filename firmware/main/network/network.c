#include "network.h"
#include "voice_api.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>

#include "esp_crt_bundle.h"
#include "cJSON.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_log.h"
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
#include "sensor/dht11.h"

#define WIFI_READY_BIT BIT0
#define NETWORK_WORKER_ENABLED_BIT BIT1
#define SNTP_SYNCED_BIT BIT2
#define TELEMETRY_PATH "/api/device/telemetry"
#define TELEMETRY_MAX_ATTEMPTS 3
#define TELEMETRY_RETRY_WINDOW_US 120000000LL
#define HTTP_TIMEOUT_MS 10000
#define HTTP_RESPONSE_MAX 4096
#define PROBE_PATH "/api/device/points/balance"
#define COMMANDS_PATH "/api/device/commands"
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
static char s_last_reminder_id[37];
static bool s_last_reminder_loaded;
static aruka_http_response_t *s_worker_response;
static volatile bool s_display_ready;

static void network_diag(const char *label) {
  UBaseType_t high_water = uxTaskGetStackHighWaterMark(NULL);
  ESP_LOGI(TAG, "%s: stack_hwm=%u bytes internal=%u largest=%u dma_largest=%u psram=%u",
           label, (unsigned)(high_water),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

static void load_last_reminder_id(void) {
  if (s_last_reminder_loaded) return;
  s_last_reminder_loaded = true;
  nvs_handle_t handle;
  if (nvs_open("aruka_cmd", NVS_READONLY, &handle) != ESP_OK) return;
  size_t size = sizeof(s_last_reminder_id);
  (void)nvs_get_str(handle, "last_reminder", s_last_reminder_id, &size);
  nvs_close(handle);
}

static void save_last_reminder_id(const char *id) {
  nvs_handle_t handle;
  if (nvs_open("aruka_cmd", NVS_READWRITE, &handle) != ESP_OK) return;
  if (nvs_set_str(handle, "last_reminder", id) == ESP_OK) (void)nvs_commit(handle);
  nvs_close(handle);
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

static char s_inflight_reminder[37];
static bool s_failed_reminder_result;

static void send_reminder_result(const char *id, bool played) {
  char path[96];
  snprintf(path, sizeof(path), "/api/device/commands/%s/result", id);
  const char *body = played ? "{\"status\":\"executed\",\"result\":{}}"
      : "{\"status\":\"failed\",\"result\":{\"reason\":\"playback_failed\"}}";
  esp_err_t err = aruka_https_request(ARUKA_HTTP_POST, path, body, s_worker_response);
  ESP_LOGI(TAG, "Reminder playback result sent: %s HTTP=%d", esp_err_to_name(err),
           s_worker_response->status_code);
}

static void finish_reminder_playback(void) {
  if (!s_inflight_reminder[0]) return;
  aruka_reminder_result_t result = aruka_mode_manager_take_reminder_result();
  if (result == ARUKA_REMINDER_WAITING) return;
  if (result == ARUKA_REMINDER_PLAYED || result == ARUKA_REMINDER_FAILED) {
    strlcpy(s_last_reminder_id, s_inflight_reminder, sizeof(s_last_reminder_id));
    s_failed_reminder_result = result == ARUKA_REMINDER_FAILED;
    if (!s_failed_reminder_result) save_last_reminder_id(s_last_reminder_id);
    send_reminder_result(s_last_reminder_id, !s_failed_reminder_result);
  }
  // If Voice beat the reminder to the mode queue, the server keeps it
  // acknowledged. It must be fetched again and revalidated in IDLE.
  s_inflight_reminder[0] = '\0';
}

static bool reminder_acknowledged(const aruka_http_response_t *response, const char *id) {
  cJSON *root = cJSON_ParseWithLength(response->body, response->body_len);
  const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
  const cJSON *status = cJSON_GetObjectItemCaseSensitive(data, "status");
  const cJSON *ack_id = cJSON_GetObjectItemCaseSensitive(data, "id");
  bool valid = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "success")) &&
      cJSON_IsString(status) && strcmp(status->valuestring, "acknowledged") == 0 &&
      cJSON_IsString(ack_id) && strcmp(ack_id->valuestring, id) == 0;
  cJSON_Delete(root);
  return valid;
}

static void poll_reminder_commands(void) {
  if (s_inflight_reminder[0]) return;
  load_last_reminder_id();
  aruka_http_response_t *response = s_worker_response;
  if (!response) return;
  esp_err_t err = aruka_https_request(ARUKA_HTTP_GET, COMMANDS_PATH, NULL, response);
  if (err != ESP_OK || response->status_code < 200 || response->status_code >= 300) return;
  network_diag("before command json parse");
  cJSON *root = cJSON_ParseWithLength(response->body, response->body_len);
  network_diag("after command json parse");
  cJSON *data = root ? cJSON_GetObjectItemCaseSensitive(root, "data") : NULL;
  cJSON *commands = data ? cJSON_GetObjectItemCaseSensitive(data, "commands") : NULL;
  if (!cJSON_IsArray(commands)) { cJSON_Delete(root); return; }
  cJSON *command = NULL;
  cJSON_ArrayForEach(command, commands) {
    cJSON *type = cJSON_GetObjectItemCaseSensitive(command, "command_type");
    cJSON *id = cJSON_GetObjectItemCaseSensitive(command, "id");
    cJSON *payload = cJSON_GetObjectItemCaseSensitive(command, "payload");
    cJSON *title = cJSON_GetObjectItemCaseSensitive(payload, "title");
    if (!cJSON_IsString(type) || strcmp(type->valuestring, "TASK_REMINDER") != 0 ||
        !cJSON_IsString(id) || strlen(id->valuestring) != 36) continue;
    if (strcmp(id->valuestring, s_last_reminder_id) == 0) {
      send_reminder_result(id->valuestring, !s_failed_reminder_result);
      continue;
    }
    if (aruka_mode_manager_state() != ARUKA_MODE_IDLE) break;
    char path[96];
    snprintf(path, sizeof(path), "/api/device/commands/%s/ack", id->valuestring);
    err = aruka_https_request(ARUKA_HTTP_POST, path, NULL, response);
    if (err != ESP_OK || response->status_code < 200 || response->status_code >= 300 ||
        !reminder_acknowledged(response, id->valuestring)) continue;
    if (aruka_mode_manager_state() != ARUKA_MODE_IDLE) break;
    aruka_mode_manager_set_reminder_title(cJSON_IsString(title) ? title->valuestring : "Task reminder");
    esp_err_t posted = aruka_mode_manager_post(ARUKA_MODE_EVENT_REMINDER);
    if (posted == ESP_OK) {
      strlcpy(s_inflight_reminder, id->valuestring, sizeof(s_inflight_reminder));
      break;
    }
  }
  cJSON_Delete(root);
}

typedef struct {
  int64_t next_sample_us;
  int64_t next_attempt_us;
  int64_t expires_us;
  unsigned attempts;
  bool pending;
  char utc[24];
  char body[192];
} telemetry_t;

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

static bool prepare_telemetry(telemetry_t *telemetry) {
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
  if (aruka_network_get_utc(telemetry->utc, sizeof(telemetry->utc)) != ESP_OK)
    return false;
  ESP_LOGI(TAG, "Telemetry sample UTC=%s GPIO=%d temperature_c=%s humidity_percent=%s sensor=%s",
           telemetry->utc, pin, temperature, humidity, esp_err_to_name(sensor_err));
  int used = snprintf(telemetry->body, sizeof(telemetry->body),
      "{\"temperature_c\":%s,\"humidity_percent\":%s,\"wifi_ip\":%s,"
      "\"distance_mm\":null,\"recorded_at\":\"%s\"}",
      temperature, humidity, json_ip, telemetry->utc);
  return used > 0 && used < sizeof(telemetry->body);
}

static void service_telemetry(telemetry_t *telemetry) {
  int64_t now = esp_timer_get_time();
  if (telemetry->pending && now >= telemetry->expires_us) {
    ESP_LOGW(TAG, "Telemetry retry window expired UTC=%s", telemetry->utc);
    telemetry->pending = false;
  }
  // Give the powered sensor its startup settling time even on a fast Wi-Fi boot.
  if (now < 2000000 || !telemetry_has_headroom() ||
      aruka_network_get_state() != ARUKA_NET_CONNECTED) return;
  if (!telemetry->pending && now >= telemetry->next_sample_us) {
    network_diag("before telemetry sample");
    telemetry->pending = prepare_telemetry(telemetry);
    telemetry->next_sample_us = now + CONFIG_ARUKA_TELEMETRY_INTERVAL_SECONDS * 1000000LL;
    telemetry->next_attempt_us = now;
    telemetry->expires_us = now + TELEMETRY_RETRY_WINDOW_US;
    telemetry->attempts = 0;
    if (!telemetry->pending) ESP_LOGW(TAG, "Could not prepare telemetry snapshot");
  }
  if (!telemetry->pending || now < telemetry->next_attempt_us ||
      !telemetry_has_headroom() || aruka_network_get_state() != ARUKA_NET_CONNECTED) return;

  ++telemetry->attempts;
  esp_err_t err = aruka_https_request(ARUKA_HTTP_POST, TELEMETRY_PATH, telemetry->body,
                                      s_worker_response);
  int status = s_worker_response->status_code;
  if (err == ESP_OK && status >= 200 && status < 300) {
    ESP_LOGI(TAG, "Telemetry accepted UTC=%s HTTP=%d attempts=%u",
             telemetry->utc, status, telemetry->attempts);
    telemetry->pending = false;
    return;
  }

  bool retryable = err != ESP_OK || status == 408 || status == 429 ||
                   (status >= 500 && status < 600);
  telemetry->pending = retryable && telemetry->attempts < TELEMETRY_MAX_ATTEMPTS;
  ESP_LOGW(TAG, "Telemetry failed UTC=%s HTTP=%d transport=%s attempt=%u retry=%s",
           telemetry->utc, status, esp_err_to_name(err), telemetry->attempts,
           telemetry->pending ? "yes" : "no");
  if (telemetry->pending)
    telemetry->next_attempt_us = esp_timer_get_time() +
                                (telemetry->attempts == 1 ? 5000000LL : 30000000LL);
}

static void network_worker(void *arg) {
  (void)arg;
  const uint32_t backoff_seconds[] = {1, 2, 4, 8, 16, 32, 60};
  size_t attempt = 0;
  bool probe_done = false;
  bool time_reported = false;
  telemetry_t telemetry = {0};
  TickType_t next_command_poll = 0;
  TickType_t next_probe = 0;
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
    if (aruka_mode_manager_state() == ARUKA_MODE_IDLE &&
        (int32_t)(now - next_command_poll) >= 0) {
      poll_reminder_commands();
      next_command_poll = xTaskGetTickCount() + pdMS_TO_TICKS(60000);
    }
    if (now >= next_probe) {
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
    if (!aruka_voice_api_pending()) service_telemetry(&telemetry);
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
