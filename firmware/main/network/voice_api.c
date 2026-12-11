#include "voice_api.h"

#include <stdio.h>
#include <string.h>

#include "behavior/behavior.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mode_manager/mode_manager.h"

#define MIN_INTERNAL_FREE (24 * 1024)
#define MIN_INTERNAL_BLOCK (8 * 1024)
#define RETRY_DELAY_MS 500

static const char * TAG = "ARUKA_VOICE_API";
enum { EMPTY, WRITING, REQUESTED, EXECUTING, READY, READING };
static int s_slot;
static aruka_voice_api_result_t s_result;
/* Worker copy of the durable pending wish operation. */
static char s_redemption_id[37];

static bool claim_slot(int from, int to) {
  return __atomic_compare_exchange_n(
      &s_slot, &from, to, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

bool aruka_voice_api_submit(aruka_voice_operation_t operation,
                            uint32_t interaction_id,
                            const aruka_voice_cursor_t * cursor) {
  if (operation < ARUKA_API_LOAD || operation > ARUKA_API_REDEEM ||
      !claim_slot(EMPTY, WRITING))
    return false;
  s_result = (aruka_voice_api_result_t){.operation = operation,
                                        .interaction_id = interaction_id,
                                        .outcome = ARUKA_API_UNAVAILABLE};
  if (cursor && operation != ARUKA_API_LOAD)
    s_result.cursor = *cursor;
  __atomic_store_n(&s_slot, REQUESTED, __ATOMIC_RELEASE);
  return true;
}

bool aruka_voice_api_pending(void) {
  return __atomic_load_n(&s_slot, __ATOMIC_ACQUIRE) != EMPTY;
}

bool aruka_voice_api_take(aruka_voice_api_result_t * result) {
  if (!result || !claim_slot(READY, READING))
    return false;
  *result = s_result;
  __atomic_store_n(&s_slot, EMPTY, __ATOMIC_RELEASE);
  return true;
}

static bool can_request(void) {
  unsigned caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  return aruka_mode_manager_state() == ARUKA_MODE_VOICE_ACTIVE &&
         aruka_behavior_voice_session_valid(s_result.interaction_id) &&
         aruka_network_get_state() == ARUKA_NET_CONNECTED &&
         aruka_network_time_is_synchronized() &&
         heap_caps_get_free_size(caps) >= MIN_INTERNAL_FREE &&
         heap_caps_get_largest_free_block(caps) >= MIN_INTERNAL_BLOCK;
}

static const char * text(const cJSON * object, const char * key) {
  const cJSON * item = cJSON_GetObjectItemCaseSensitive(object, key);
  return cJSON_IsString(item) && item->valuestring ? item->valuestring : "";
}

static bool valid_id(const char * id) {
  if (strnlen(id, 37) != 36)
    return false;
  for (int i = 0; i < 36; ++i) {
    char c = id[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != '-')
        return false;
    }
    else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
               (c >= 'A' && c <= 'F')))
      return false;
  }
  return true;
}

static int category_rank(const char *category) {
  static const char *const categories[] = {"coursework", "daily_life", "work"};
  for (size_t i = 0; i < sizeof(categories) / sizeof(categories[0]); ++i)
    if (!strcmp(category, categories[i])) return (int)i;
  return -1;
}

static bool read_balance(const cJSON * data) {
  const cJSON * n = cJSON_GetObjectItemCaseSensitive(data, "points_balance");
  if (!cJSON_IsNumber(n) ||
      !(n->valuedouble >= 0 && n->valuedouble <= 9007199254740991.0) ||
      n->valuedouble != (double)(int64_t)n->valuedouble)
    return false;
  s_result.points_balance = (int64_t)n->valuedouble;
  return true;
}

/* Never log arbitrary response text or credentials. */
static const char * error_code(const aruka_http_response_t * response) {
  static const char * const codes[] = {"VOICE_REDEMPTION_NOT_READY",
                                       "VOICE_NAVIGATION_NOT_READY",
                                       "DEVICE_UNAUTHORIZED",
                                       "VALIDATION_ERROR",
                                       "NOT_FOUND",
                                       "CONFLICT",
                                       "INSUFFICIENT_POINTS",
                                       "DATABASE_UNAVAILABLE",
                                       "DATABASE_ERROR",
                                       "INTERNAL_ERROR"};
  cJSON * root = response->body_len && response->body_len <= 512
                     ? cJSON_ParseWithLength(response->body, response->body_len)
                     : NULL;
  const cJSON * error = cJSON_GetObjectItemCaseSensitive(root, "error");
  const char * raw = text(error, "code");
  const char * code = *raw ? "OTHER" : "MISSING";
  for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); ++i)
    if (!strcmp(raw, codes[i])) {
      code = codes[i];
      break;
    }
  cJSON_Delete(root);
  return code;
}

/* Return an owned JSON envelope; caller must delete it. A failed POST can
 * be ambiguous even if the transport returned a response. Only retry
 * mutations whose server-side idempotency mechanism is known by design. */
static cJSON * request(aruka_http_response_t * response,
                       aruka_http_method_t method,
                       const char * path,
                       const char * body) {
  bool mutation = method == ARUKA_HTTP_POST;
  bool redeem = s_result.operation == ARUKA_API_REDEEM;
  unsigned attempts = !mutation || redeem ? 2 : 1;
  for (unsigned i = 0; i < attempts; ++i) {
    if (!can_request())
      return NULL;
    response->status_code = 0;
    response->body_len = 0;
    esp_err_t err = aruka_https_request(method, path, body, response);
    int status = response->status_code;
    ESP_LOGI(TAG,
             "op=%d round=%lu try=%u HTTP=%d transport=%s key=%s",
             s_result.operation,
             (unsigned long)s_result.interaction_id,
             i + 1,
             status,
             esp_err_to_name(err),
             redeem ? s_redemption_id : "-");
    if (err == ESP_OK && status >= 200 && status < 300) {
      if (mutation)
        s_result.outcome = ARUKA_API_UNCONFIRMED;
      cJSON * root = response->body_len
                         ? cJSON_ParseWithLengthOpts(
                               response->body, response->body_len + 1, NULL, true)
                         : NULL;
      if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "success")) &&
          cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(root, "data")))
        return root;
      cJSON_Delete(root);
      ESP_LOGW(TAG, "Invalid success envelope");
      return NULL;
    }
    if (err == ESP_OK && status >= 400) {
      const char * code = error_code(response);
      ESP_LOGW(TAG, "HTTP %d code=%s", status, code);
      if (!mutation && status == 503 && !strcmp(code, "VOICE_NAVIGATION_NOT_READY"))
        return NULL;
      if (redeem && status == 503 && !strcmp(code, "VOICE_REDEMPTION_NOT_READY")) {
        if (s_result.outcome != ARUKA_API_UNCONFIRMED)
          s_result.outcome = ARUKA_API_REDEEM_NOT_READY;
        return NULL;
      }
      if (s_result.operation == ARUKA_API_COMPLETE && status == 404 &&
          s_result.outcome != ARUKA_API_UNCONFIRMED) {
        s_result.outcome = ARUKA_API_NO_TASK;
        return NULL;
      }
    }
    bool transient = err != ESP_OK || status == 408 || status == 429 || status >= 500;
    if (mutation && (err != ESP_OK || status == 408 || status >= 500 || status < 400))
      s_result.outcome = ARUKA_API_UNCONFIRMED;
    if (!transient || err == ESP_ERR_INVALID_SIZE || i + 1 == attempts)
      break;
    vTaskDelay(pdMS_TO_TICKS(RETRY_DELAY_MS));
  }
  return NULL;
}

static bool read_task_cursor(const cJSON * task, aruka_voice_cursor_t * cursor) {
  const cJSON * order = cJSON_GetObjectItemCaseSensitive(task, "sort_order");
  const char *id = text(task, "id"), *category = text(task, "category");
  if (!valid_id(id) || category_rank(category) < 0 ||
      strcmp(text(task, "status"), "pending") || !cJSON_IsNumber(order) ||
      order->valuedouble != (double)order->valueint)
    return false;
  memcpy(cursor->id, id, 37);
  snprintf(cursor->category, sizeof(cursor->category), "%s", category);
  cursor->sort_order = order->valueint;
  return true;
}

static int compare_cursor(const aruka_voice_cursor_t * a,
                          const aruka_voice_cursor_t * b) {
  int ra = category_rank(a->category), rb = category_rank(b->category);
  if (ra != rb)
    return ra < rb ? -1 : 1;
  if (a->sort_order != b->sort_order)
    return a->sort_order < b->sort_order ? -1 : 1;
  return strcmp(a->id, b->id);
}

static void accept_task(const cJSON * task, const aruka_voice_cursor_t * cursor) {
  s_result.cursor = *cursor;
  snprintf(s_result.title, sizeof(s_result.title), "%s", text(task, "title"));
  s_result.outcome = ARUKA_API_OK;
}

// Read-only fallback preserves the Device API category, order and UUID ordering.
static void navigate_fallback(aruka_http_response_t * response) {
  cJSON * root = request(response, ARUKA_HTTP_GET, "/api/device/tasks", NULL);
  if (!root)
    return;
  const cJSON * data = cJSON_GetObjectItemCaseSensitive(root, "data");
  const cJSON * pending = cJSON_GetObjectItemCaseSensitive(data, "pending");
  const cJSON *task, *best = NULL;
  aruka_voice_cursor_t selected = {0};
  if (!cJSON_IsArray(pending))
    goto done;
  cJSON_ArrayForEach(task, pending) {
    aruka_voice_cursor_t candidate = {0};
    if (!read_task_cursor(task, &candidate)) {
      ESP_LOGW(TAG, "Malformed pending task in navigation fallback");
      goto done;
    }
    if (s_result.cursor.id[0] && compare_cursor(&candidate, &s_result.cursor) <= 0)
      continue;
    if (!best || compare_cursor(&candidate, &selected) < 0) {
      best = task;
      selected = candidate;
    }
  }
  if (best)
    accept_task(best, &selected);
  else
    s_result.outcome = ARUKA_API_NO_TASK;
done:
  cJSON_Delete(root);
}

static void navigate(aruka_http_response_t * response) {
  char path[144];
  const aruka_voice_cursor_t * cursor = &s_result.cursor;
  if (cursor->id[0]) {
    if (!valid_id(cursor->id) || !memchr(cursor->category, 0, sizeof(cursor->category)) ||
        category_rank(cursor->category) < 0)
      return;
    snprintf(path,
             sizeof(path),
             "/api/device/tasks/next?category=%s&sort_order=%ld&id=%s",
             cursor->category,
             (long)cursor->sort_order,
             cursor->id);
  }
  else {
    snprintf(path, sizeof(path), "/api/device/tasks/next");
  }
  response->status_code = 0;
  response->body_len = 0;
  cJSON * root = request(response, ARUKA_HTTP_GET, path, NULL);
  if (!root) {
    if (response->status_code == 503 &&
        !strcmp(error_code(response), "VOICE_NAVIGATION_NOT_READY")) {
      ESP_LOGW(TAG, "Navigation not ready; using read-only pending tasks fallback");
      navigate_fallback(response);
    }
    return;
  }
  const cJSON * data = cJSON_GetObjectItemCaseSensitive(root, "data");
  const cJSON * task = cJSON_GetObjectItemCaseSensitive(data, "task");
  aruka_voice_cursor_t selected = {0};
  if (cJSON_IsNull(task))
    s_result.outcome = ARUKA_API_NO_TASK;
  else if (read_task_cursor(task, &selected))
    accept_task(task, &selected);
  cJSON_Delete(root);
}

static void complete(aruka_http_response_t * response) {
  if (!s_result.cursor.id[0]) {
    s_result.outcome = ARUKA_API_NO_TASK;
    return;
  }
  if (!valid_id(s_result.cursor.id))
    return;
  char path[80];
  snprintf(path, sizeof(path), "/api/device/tasks/%s/complete", s_result.cursor.id);
  cJSON * root = request(response, ARUKA_HTTP_POST, path, NULL);
  if (!root)
    return;
  const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
  const cJSON *task = cJSON_GetObjectItemCaseSensitive(data, "task");
  if (!strcmp(text(task, "id"), s_result.cursor.id) &&
      !strcmp(text(task, "status"), "completed") && read_balance(data)) {
    snprintf(s_result.title, sizeof(s_result.title), "%s", text(task, "title"));
    s_result.outcome = ARUKA_API_OK;
  }
  cJSON_Delete(root);
}

static void new_redemption_id(void) {
  uint8_t b[16];
  esp_fill_random(b, sizeof(b));
  b[6] = (b[6] & 0x0f) | 0x40;
  b[8] = (b[8] & 0x3f) | 0x80;
  snprintf(s_redemption_id,
           sizeof(s_redemption_id),
           "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
           b[0],
           b[1],
           b[2],
           b[3],
           b[4],
           b[5],
           b[6],
           b[7],
           b[8],
           b[9],
           b[10],
           b[11],
           b[12],
           b[13],
           b[14],
           b[15]);
}

static void redeem(aruka_http_response_t * response) {
  // Store the operation before sending it. A later explicit GRANT WISH
  // reconciles this receipt after a timeout, session exit or reboot.
  nvs_handle_t journal;
  if (nvs_open("aruka_voice", NVS_READWRITE, &journal) != ESP_OK) return;
  size_t length = sizeof(s_redemption_id);
  esp_err_t err = nvs_get_str(journal, "wish_operation", s_redemption_id, &length);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    new_redemption_id();
    err = nvs_set_str(journal, "wish_operation", s_redemption_id);
    if (err == ESP_OK) err = nvs_commit(journal);
  } else if (err == ESP_OK && valid_id(s_redemption_id)) {
    s_result.outcome = ARUKA_API_UNCONFIRMED;
  } else {
    err = ESP_FAIL;
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Wish operation journal unavailable: %s", esp_err_to_name(err));
    s_redemption_id[0] = '\0';
    nvs_close(journal);
    return;
  }
  char body[64];
  snprintf(body, sizeof(body), "{\"operation_id\":\"%s\"}", s_redemption_id);
  cJSON * root =
      request(response, ARUKA_HTTP_POST, "/api/device/rewards/redeem-first", body);
  if (root) {
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    const cJSON *reward = cJSON_GetObjectItemCaseSensitive(data, "reward");
    if (cJSON_IsNull(reward) && read_balance(data))
      s_result.outcome = ARUKA_API_NO_WISH;
    else if (valid_id(text(reward, "id")) &&
             !strcmp(text(reward, "status"), "redeemed") && read_balance(data)) {
      snprintf(s_result.title, sizeof(s_result.title), "%s", text(reward, "title"));
      s_result.outcome = ARUKA_API_OK;
    }
    cJSON_Delete(root);
  }
  if (s_result.outcome == ARUKA_API_OK || s_result.outcome == ARUKA_API_NO_WISH ||
      s_result.outcome == ARUKA_API_REDEEM_NOT_READY) {
    err = nvs_erase_key(journal, "wish_operation");
    if (err == ESP_OK) err = nvs_commit(journal);
    if (err == ESP_OK) s_redemption_id[0] = '\0';
    else ESP_LOGE(TAG, "Wish journal cleanup failed: %s", esp_err_to_name(err));
  }
  nvs_close(journal);
}

bool aruka_voice_api_service(aruka_http_response_t * response) {
  if (!claim_slot(REQUESTED, EXECUTING))
    return false;
  if (s_result.operation == ARUKA_API_REDEEM && s_redemption_id[0])
    s_result.outcome = ARUKA_API_UNCONFIRMED;
  if (response && can_request()) {
    switch (s_result.operation) {
      case ARUKA_API_LOAD:
      case ARUKA_API_NEXT:
        navigate(response);
        break;
      case ARUKA_API_COMPLETE:
        complete(response);
        break;
      case ARUKA_API_REDEEM:
        redeem(response);
        break;
    }
  }
  ESP_LOGI(TAG,
           "Result op=%d round=%lu outcome=%d",
           s_result.operation,
           (unsigned long)s_result.interaction_id,
           s_result.outcome);
  __atomic_store_n(&s_slot, READY, __ATOMIC_RELEASE);
  return true;
}
