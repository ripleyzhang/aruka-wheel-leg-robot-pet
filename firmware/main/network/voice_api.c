#include "voice_api.h"

#include <stdio.h>
#include <string.h>

#include "behavior/behavior.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#ifdef ESP_PLATFORM
#include "esp_random.h"
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mode_manager/mode_manager.h"
#include "network.h"

static const char *TAG = "ARUKA_VOICE_API";
enum { EMPTY, REQUESTED, READY };
static int s_slot;
static aruka_voice_api_result_t s_result;

bool aruka_voice_api_submit(aruka_voice_operation_t operation, uint32_t interaction_id,
                            const aruka_voice_cursor_t *cursor) {
  if (__atomic_load_n(&s_slot, __ATOMIC_ACQUIRE) != EMPTY) return false;
  s_result = (aruka_voice_api_result_t){.operation = operation, .interaction_id = interaction_id};
  if (cursor) s_result.cursor = *cursor;
  __atomic_store_n(&s_slot, REQUESTED, __ATOMIC_RELEASE);
  return true;
}

bool aruka_voice_api_pending(void) {
  return __atomic_load_n(&s_slot, __ATOMIC_ACQUIRE) != EMPTY;
}

bool aruka_voice_api_take(aruka_voice_api_result_t *result) {
  if (__atomic_load_n(&s_slot, __ATOMIC_ACQUIRE) != READY) return false;
  *result = s_result;
  __atomic_store_n(&s_slot, EMPTY, __ATOMIC_RELEASE);
  return true;
}

static bool session_live(void) {
  aruka_mode_state_t mode = aruka_mode_manager_state();
  return mode == ARUKA_MODE_VOICE_ACTIVE &&
         aruka_behavior_voice_session_valid(s_result.interaction_id) &&
         aruka_network_get_state() == ARUKA_NET_CONNECTED;
}

static bool has_headroom(void) {
  unsigned caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  return heap_caps_get_free_size(caps) >= 24 * 1024 &&
         heap_caps_get_largest_free_block(caps) >= 8 * 1024;
}

static const cJSON *field(const cJSON *object, const char *key) {
  return cJSON_GetObjectItemCaseSensitive(object, key);
}

static const char *string_field(const cJSON *object, const char *key) {
  const cJSON *item = field(object, key);
  return cJSON_IsString(item) ? item->valuestring : "";
}

static bool copy_id(const cJSON *item, char id[37]) {
  const char *value = string_field(item, "id");
  if (strlen(value) != 36) return false;
  for (unsigned i = 0; i < 36; ++i) {
    char ch = value[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (ch != '-') return false;
    } else if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') ||
                 (ch >= 'A' && ch <= 'F'))) {
      return false;
    }
  }
  memcpy(id, value, 37);
  return true;
}

static cJSON *request(aruka_http_method_t method, const char *path, const char *body,
                      aruka_http_response_t *response) {
  // Each mutation retry reuses the exact URL and entity UUID.
  for (unsigned attempt = 0; attempt < 2; ++attempt) {
    if (!session_live() || !has_headroom()) return NULL;
    if (method == ARUKA_HTTP_POST) s_result.outcome = ARUKA_API_UNCONFIRMED;
    esp_err_t err = aruka_https_request(method, path, body, response);
    int status = response->status_code;
    ESP_LOGI(TAG, "operation=%d method=%d try=%u HTTP=%d transport=%s",
             s_result.operation, method, attempt + 1, status, esp_err_to_name(err));
    if (err == ESP_OK && status >= 200 && status < 300) {
      cJSON *root = cJSON_ParseWithLengthOpts(response->body, response->body_len + 1, NULL, true);
      if (cJSON_IsTrue(field(root, "success")) && cJSON_IsObject(field(root, "data"))) return root;
      cJSON_Delete(root);
      return NULL;
    }
    bool retryable = (err != ESP_OK && err != ESP_ERR_INVALID_SIZE) ||
                     status == 408 || status == 429 || (status >= 500 && status < 600);
    if (!retryable) {
      // A later rejection does not prove a prior timed-out write never committed.
      if (attempt == 0) {
        s_result.outcome = s_result.operation == ARUKA_API_COMPLETE &&
            (status == 404 || status == 409) ? ARUKA_API_NO_TASK : ARUKA_API_UNAVAILABLE;
      }
      return NULL;
    }
    if (attempt == 0) vTaskDelay(pdMS_TO_TICKS(500));
  }
  return NULL;
}

static bool read_balance(const cJSON *data) {
  const cJSON *balance = field(data, "points_balance");
  if (!cJSON_IsNumber(balance) || !(balance->valuedouble >= 0 &&
      balance->valuedouble <= 9007199254740991.0) ||
      balance->valuedouble != (double)(int64_t)balance->valuedouble) return false;
  s_result.points_balance = (int64_t)balance->valuedouble;
  return true;
}

static void new_operation_body(char body[64]) {
  uint8_t random[16] = {0};
#ifdef ESP_PLATFORM
  esp_fill_random(random, sizeof(random));
#endif
  random[6] = (random[6] & 0x0f) | 0x40;
  random[8] = (random[8] & 0x3f) | 0x80;
  snprintf(body, 64, "{\"operation_id\":\"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x\"}",
           random[0], random[1], random[2], random[3], random[4], random[5], random[6], random[7],
           random[8], random[9], random[10], random[11], random[12], random[13], random[14], random[15]);
}

static void execute(aruka_http_response_t *response) {
  aruka_voice_operation_t operation = s_result.operation;
  char path[144];
  char body[64];
  cJSON *root = NULL;
  if (operation == ARUKA_API_REDEEM) {
    new_operation_body(body);
    root = request(ARUKA_HTTP_POST, "/api/device/rewards/redeem-first", body, response);
  } else if (operation == ARUKA_API_COMPLETE) {
    if (!s_result.cursor.id[0]) {
      s_result.outcome = ARUKA_API_NO_TASK;
      return;
    }
    snprintf(path, sizeof(path), "/api/device/tasks/%s/complete", s_result.cursor.id);
    root = request(ARUKA_HTTP_POST, path, NULL, response);
  } else {
    const aruka_voice_cursor_t *cursor = &s_result.cursor;
    if (cursor->id[0])
      snprintf(path, sizeof(path), "/api/device/tasks/next?category=%s&sort_order=%ld&id=%s",
               cursor->category, (long)cursor->sort_order, cursor->id);
    else
      strlcpy(path, "/api/device/tasks/next", sizeof(path));
    root = request(ARUKA_HTTP_GET, path, NULL, response);
  }
  if (!root) return;

  const cJSON *data = field(root, "data");
  bool reward = operation == ARUKA_API_REDEEM;
  const cJSON *record = field(data, reward ? "reward" : "task");
  if (cJSON_IsNull(record)) {
    s_result.outcome = reward ? ARUKA_API_NO_WISH : ARUKA_API_NO_TASK;
    goto done;
  }

  char id[37];
  if (!copy_id(record, id)) goto done;
  const char *status = string_field(record, "status");
  if (reward || operation == ARUKA_API_COMPLETE) {
    if (strcmp(status, reward ? "redeemed" : "completed") != 0 ||
        (!reward && strcmp(id, s_result.cursor.id) != 0) || !read_balance(data)) goto done;
  } else {
    const char *category = string_field(record, "category");
    const cJSON *sort = field(record, "sort_order");
    if (strcmp(status, "pending") != 0 ||
        (strcmp(category, "coursework") && strcmp(category, "work") && strcmp(category, "daily_life")) ||
        !cJSON_IsNumber(sort) || sort->valuedouble != (double)sort->valueint) goto done;
    memcpy(s_result.cursor.id, id, sizeof(id));
    strlcpy(s_result.cursor.category, category, sizeof(s_result.cursor.category));
    s_result.cursor.sort_order = sort->valueint;
  }
  strlcpy(s_result.title, string_field(record, "title"), sizeof(s_result.title));
  s_result.outcome = ARUKA_API_OK;

done:
  cJSON_Delete(root);
}

bool aruka_voice_api_service(aruka_http_response_t *response) {
  if (__atomic_load_n(&s_slot, __ATOMIC_ACQUIRE) != REQUESTED) return false;
  s_result.outcome = ARUKA_API_UNAVAILABLE;
  if (response && session_live() && aruka_network_time_is_synchronized() && has_headroom())
    execute(response);
  __atomic_store_n(&s_slot, READY, __ATOMIC_RELEASE);
  return true;
}
