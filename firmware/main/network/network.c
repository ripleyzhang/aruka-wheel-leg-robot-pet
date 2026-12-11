#include "network.h"
#include "reminder_schedule.h"
#include "voice_api.h"
#include "system/diagnostics.h"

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

#define WIFI_READY_BIT BIT0
#define NETWORK_WORKER_ENABLED_BIT BIT1
#define SNTP_SYNCED_BIT BIT2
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
    aruka_diag_event("WARN", "network", "wifi_lost", "Wi-Fi disconnected");
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    s_state = ARUKA_NET_CONNECTED;
    s_connect_timeout_reported = false;
    __atomic_add_fetch(&s_ip_generation, 1, __ATOMIC_RELEASE);
    xEventGroupSetBits(s_events, WIFI_READY_BIT);
    start_sntp_once();
    ESP_LOGI(TAG, "Wi-Fi acquired an IP address");
    aruka_diag_event("INFO", "network", "wifi_ip", "Wi-Fi acquired an IP address");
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
    aruka_diag_event("ERROR", "network", "allocation_failure", "HTTPS client allocation failed");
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

// True means the current slot's queue is empty. A granted item is drained before the next poll.
static bool poll_reminder_commands(time_t slot) {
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
      aruka_mode_manager_state() == ARUKA_MODE_IDLE && aruka_reminder_slot_key(time(NULL)) == slot) {
    char path[96];
    snprintf(path, sizeof(path), "/api/device/commands/%s/ack", id->valuestring);
    if (aruka_https_request(ARUKA_HTTP_POST, path, NULL, response) == ESP_OK &&
        response->status_code == 200 && reminder_response(response, id->valuestring, false) &&
        aruka_mode_manager_state() == ARUKA_MODE_IDLE && aruka_reminder_slot_key(time(NULL)) == slot) {
      snprintf(path, sizeof(path), "/api/device/commands/%s/ack?phase=start", id->valuestring);
      if (aruka_https_request(ARUKA_HTTP_POST, path, NULL, response) == ESP_OK &&
          response->status_code == 200 && reminder_response(response, id->valuestring, true)) {
        reminder_receipt_t receipt = {0};
        strlcpy(receipt.id, id->valuestring, sizeof(receipt.id));
        s_receipt = receipt;
        s_result_retry_us = 0;
        if (reminder_journal(&receipt, true) == ESP_OK &&
            aruka_reminder_slot_key(time(NULL)) == slot && aruka_mode_manager_state() == ARUKA_MODE_IDLE) {
          aruka_mode_manager_set_reminder_title(cJSON_IsString(title) ? title->valuestring : "Task reminder");
          aruka_mode_manager_set_reminder_deadline(slot + ARUKA_REMINDER_SLOT_SECONDS);
          s_reminder_playing = aruka_mode_manager_post(ARUKA_MODE_EVENT_REMINDER) == ESP_OK;
        }
        if (!s_reminder_playing) s_receipt.outcome = 2;
      }
    }
  }
  cJSON_Delete(root);
  return false;
}

static bool monitor_has_headroom(void) {
  const uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  return heap_caps_get_free_size(internal) >= 32 * 1024 &&
         heap_caps_get_largest_free_block(internal) >= 12 * 1024;
}

static void network_worker(void *arg) {
  (void)arg;
  const uint32_t backoff_seconds[] = {1, 2, 4, 8, 16, 32, 60};
  size_t attempt = 0;
  bool probe_done = false;
  bool time_reported = false;
  time_t last_command_slot = 0, command_attempt_slot = 0;
  int64_t next_command_attempt_us = 0;
  uint32_t ip_generation = 0, reported_ip_generation = 0;
  aruka_mode_state_t reported_mode = ARUKA_MODE_BOOT;
  int64_t next_status_attempt_us = 0, status_heartbeat_us = 0;
  TickType_t next_probe = 0;
  setenv("TZ", ARUKA_SCHEDULE_TZ, 1);
  tzset();
  network_diag("worker start");
  while (true) {
    if (aruka_voice_api_service(s_worker_response)) continue;
    if (s_state != ARUKA_NET_CONNECTED) {
      static TickType_t first_wait;
      if (first_wait == 0) first_wait = xTaskGetTickCount();
      if (!s_connect_timeout_reported &&
          xTaskGetTickCount() - first_wait >= pdMS_TO_TICKS(WIFI_CONNECT_TIMEOUT_MS)) {
        ESP_LOGW(TAG, "Wi-Fi connection timed out; retries continue without reboot");
        s_connect_timeout_reported = true;
        aruka_diag_event("WARN", "network", "wifi_timeout", "Wi-Fi connection timed out");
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
        aruka_diag_event("INFO", "network", "sntp_sync", "SNTP synchronized");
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
      status_heartbeat_us = 0;
    }
    time_t slot = aruka_reminder_slot_key(time(NULL));
    if (s_display_ready && slot > last_command_slot && mode == ARUKA_MODE_IDLE && s_receipt_loaded && !s_receipt.id[0]) {
      if (slot > command_attempt_slot) {
        command_attempt_slot = slot;
        next_command_attempt_us = 0;
      }
      if (slot == command_attempt_slot && esp_timer_get_time() >= next_command_attempt_us) {
        ESP_LOGI(TAG, "Ten-minute reminder discovery slot=%lld", (long long)slot);
        if (poll_reminder_commands(slot)) last_command_slot = slot;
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
        aruka_diag_event("WARN", "network", "api_failure", "Authenticated API probe failed");
        uint32_t delay = backoff_seconds[attempt < 7 ? attempt : 6];
        if (attempt < 6) attempt++;
        next_probe = xTaskGetTickCount() + pdMS_TO_TICKS(delay * 1000);
      }
    }
    if (aruka_voice_api_pending()) continue;
    mode = aruka_mode_manager_state();
    int64_t now_us = esp_timer_get_time();
    if (mode != ARUKA_MODE_ACTIVATING && mode != ARUKA_MODE_RELEASING &&
        now_us >= next_status_attempt_us && monitor_has_headroom() &&
        (now_us >= status_heartbeat_us || generation != reported_ip_generation ||
         mode != reported_mode || aruka_diag_pending())) {
      bool sent = aruka_diag_publish(mode, s_worker_response);
      now_us = esp_timer_get_time();
      if (sent) {
        reported_ip_generation = generation;
        reported_mode = mode;
        status_heartbeat_us = now_us + 60000000;
      }
#if CONFIG_ARUKA_TOF_BENCH
      const int64_t report_interval_us = 2000000;
#elif CONFIG_ARUKA_VISION_BENCH
      const int64_t report_interval_us = 5000000;
#else
      const int64_t report_interval_us = 15000000;
#endif
      next_status_attempt_us = now_us + (sent ? report_interval_us : 30000000);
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
