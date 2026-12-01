#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "esp_random.h"
#include "nvs.h"
#include "network/voice_api.h"
#include "mode_manager/mode_manager.h"

#define ID "12345678-1234-4234-8234-123456789abc"
#define ID2 "12345678-1234-4234-8234-123456789abd"
#define OK(data) "{\"success\":true,\"data\":" data "}"
#define NAV_NOT_READY "{\"success\":false,\"error\":{\"code\":\"VOICE_NAVIGATION_NOT_READY\"}}"
#define TASK(id, status) "{\"id\":\"" id "\",\"title\":\"Example\",\"status\":\"" status "\",\"category\":\"work\",\"sort_order\":4}"

typedef struct {
  aruka_http_method_t method;
  const char *path;
  int status;
  const char *response;
} step_t;

static const step_t *steps;
static size_t used, step_count;
static bool live = true, connected = true, memory = true;
static aruka_http_response_t response;
static char seen_operation[64];
static char previous_operation[64];
static unsigned char random_seed;

void esp_fill_random(void *buffer, size_t length) {
  memset(buffer, ++random_seed, length);
}

static char journal[37];
static char staged_operation[37];
static bool journal_writable = true;

esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *handle) {
  assert(strcmp(name, "aruka_voice") == 0 && mode == NVS_READWRITE);
  strcpy(staged_operation, journal);
  *handle = 1;
  return ESP_OK;
}
esp_err_t nvs_get_str(nvs_handle_t handle, const char *key, char *value, size_t *length) {
  assert(handle == 1 && strcmp(key, "wish_operation") == 0 && *length == sizeof(journal));
  if (!journal[0]) return ESP_ERR_NVS_NOT_FOUND;
  strcpy(value, journal);
  *length = sizeof(journal);
  return ESP_OK;
}
esp_err_t nvs_set_str(nvs_handle_t handle, const char *key, const char *value) {
  assert(handle == 1 && strcmp(key, "wish_operation") == 0 && strlen(value) == 36);
  strcpy(staged_operation, value);
  return ESP_OK;
}
esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key) {
  assert(handle == 1 && strcmp(key, "wish_operation") == 0);
  staged_operation[0] = 0;
  return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t handle) {
  assert(handle == 1);
  if (!journal_writable) return ESP_FAIL;
  strcpy(journal, staged_operation);
  return ESP_OK;
}
void nvs_close(nvs_handle_t handle) { assert(handle == 1); }

bool aruka_behavior_voice_session_valid(uint32_t id) { return live && id == 10; }
bool aruka_network_time_is_synchronized(void) { return true; }
aruka_mode_state_t aruka_mode_manager_state(void) { return ARUKA_MODE_VOICE_ACTIVE; }
aruka_net_state_t aruka_network_get_state(void) { return connected ? ARUKA_NET_CONNECTED : ARUKA_NET_DISCONNECTED; }
size_t heap_caps_get_free_size(unsigned caps) { (void)caps; return memory ? 40000 : 100; }
size_t heap_caps_get_largest_free_block(unsigned caps) { (void)caps; return memory ? 20000 : 100; }

esp_err_t aruka_https_request(aruka_http_method_t method, const char *path,
                              const char *body, aruka_http_response_t *out) {
  assert(used < step_count);
  const step_t *step = &steps[used++];
  assert(method == step->method && strcmp(path, step->path) == 0);
  if (strcmp(path, "/api/device/rewards/redeem-first") == 0) {
    assert(body && strlen(body) == 55 && strstr(body, "\"operation_id\""));
    assert(body[31] == '4' && strchr("89ab", body[36]));
    if (used == 1) strcpy(seen_operation, body);
    else assert(strcmp(seen_operation, body) == 0);
  } else assert(!body);
  memset(out, 0, sizeof(*out));
  if (!step->status) return ESP_ERR_TIMEOUT;
  out->status_code = step->status;
  if (step->response) {
    strcpy(out->body, step->response);
    out->body_len = strlen(out->body);
  }
  return ESP_OK;
}

static aruka_voice_api_result_t check(aruka_voice_operation_t operation, aruka_voice_outcome_t expected,
       const aruka_voice_cursor_t *cursor, const step_t *script, size_t length) {
  steps = script;
  step_count = length;
  used = 0;
  assert(aruka_voice_api_submit(operation, 10, cursor));
  assert(!aruka_voice_api_submit(operation, 11, cursor));
  assert(aruka_voice_api_service(&response));
  assert(!aruka_voice_api_service(&response));
  aruka_voice_api_result_t result;
  assert(aruka_voice_api_take(&result) && used == step_count);
  assert(result.outcome == expected && result.interaction_id == 10 && result.operation == operation);
  assert(!aruka_voice_api_pending());
  return result;
}
#define CHECK(op, result, cursor, steps) check(op, result, cursor, steps, sizeof(steps) / sizeof(*steps))

int main(void) {
  const step_t first[] = {{ARUKA_HTTP_GET, "/api/device/tasks/next", 200, OK("{\"task\":" TASK(ID, "pending") "}")}};
  aruka_voice_api_result_t loaded = CHECK(ARUKA_API_LOAD, ARUKA_API_OK, NULL, first);
  assert(strcmp(loaded.cursor.id, ID) == 0 && loaded.cursor.sort_order == 4);

  const step_t next[] = {
    {ARUKA_HTTP_GET, "/api/device/tasks/next?category=work&sort_order=4&id=" ID, 200,
     OK("{\"task\":" TASK(ID2, "pending") "}")},
  };
  CHECK(ARUKA_API_NEXT, ARUKA_API_OK, &loaded.cursor, next);

  const step_t legacy_first[] = {
    {ARUKA_HTTP_GET, "/api/device/tasks/next", 503, NAV_NOT_READY},
    {ARUKA_HTTP_GET, "/api/device/tasks", 200,
     OK("{\"pending\":[" TASK(ID, "pending") "," TASK(ID2, "pending") "]}")},
  };
  CHECK(ARUKA_API_LOAD, ARUKA_API_OK, NULL, legacy_first);
  const step_t legacy_after_server_failure[] = {
    {ARUKA_HTTP_GET, "/api/device/tasks/next", 500, NULL},
    {ARUKA_HTTP_GET, "/api/device/tasks/next", 500, NULL},
  };
  CHECK(ARUKA_API_LOAD, ARUKA_API_UNAVAILABLE, NULL, legacy_after_server_failure);
  const step_t legacy_next[] = {
    {ARUKA_HTTP_GET, "/api/device/tasks/next?category=work&sort_order=4&id=" ID, 503, NAV_NOT_READY},
    {ARUKA_HTTP_GET, "/api/device/tasks", 200,
     OK("{\"pending\":[" TASK(ID, "pending") "," TASK(ID2, "pending") "]}")},
  };
  aruka_voice_api_result_t fallback = CHECK(ARUKA_API_NEXT, ARUKA_API_OK, &loaded.cursor, legacy_next);
  assert(strcmp(fallback.cursor.id, ID2) == 0);
  const step_t category_boundary[] = {
    {ARUKA_HTTP_GET, "/api/device/tasks/next?category=daily_life&sort_order=4&id=" ID, 503, NAV_NOT_READY},
    {ARUKA_HTTP_GET, "/api/device/tasks", 200,
     OK("{\"pending\":[" TASK(ID2, "pending") "]}")},
  };
  aruka_voice_cursor_t daily = loaded.cursor;
  strcpy(daily.category, "daily_life");
  aruka_voice_api_result_t after_daily = CHECK(
      ARUKA_API_NEXT, ARUKA_API_OK, &daily, category_boundary);
  assert(strcmp(after_daily.cursor.category, "work") == 0);
  const step_t legacy_empty[] = {
    {ARUKA_HTTP_GET, "/api/device/tasks/next", 503, NAV_NOT_READY},
    {ARUKA_HTTP_GET, "/api/device/tasks", 200, OK("{\"pending\":[]}")},
  };
  CHECK(ARUKA_API_LOAD, ARUKA_API_NO_TASK, NULL, legacy_empty);

  const step_t complete[] = {
    {ARUKA_HTTP_POST, "/api/device/tasks/" ID "/complete", 200,
     OK("{\"task\":" TASK(ID, "completed") ",\"points_balance\":20}")},
  };
  CHECK(ARUKA_API_COMPLETE, ARUKA_API_OK, &loaded.cursor, complete);
  check(ARUKA_API_COMPLETE, ARUKA_API_NO_TASK, NULL, NULL, 0);
  const step_t gone[] = {{ARUKA_HTTP_POST, "/api/device/tasks/" ID "/complete", 404, NULL}};
  CHECK(ARUKA_API_COMPLETE, ARUKA_API_NO_TASK, &loaded.cursor, gone);
  const step_t empty[] = {{ARUKA_HTTP_GET, "/api/device/tasks/next", 200, OK("{\"task\":null}")}};
  CHECK(ARUKA_API_LOAD, ARUKA_API_NO_TASK, NULL, empty);

  const step_t redeem[] = {
    {ARUKA_HTTP_POST, "/api/device/rewards/redeem-first", 0, NULL},
    {ARUKA_HTTP_POST, "/api/device/rewards/redeem-first", 200, OK("{\"reward\":" TASK(ID2, "redeemed") ",\"points_balance\":3}")},
  };
  // First redemption since startup resumes an operation persisted by a prior boot.
  strcpy(journal, ID);
  CHECK(ARUKA_API_REDEEM, ARUKA_API_OK, NULL, redeem);
  assert(strstr(seen_operation, ID) && !journal[0]);
  const step_t none[] = {{ARUKA_HTTP_POST, "/api/device/rewards/redeem-first", 200, OK("{\"reward\":null,\"points_balance\":0}")}};
  CHECK(ARUKA_API_REDEEM, ARUKA_API_NO_WISH, NULL, none);
  const step_t server_failure[] = {
    {ARUKA_HTTP_POST, "/api/device/rewards/redeem-first", 500,
     "{\"success\":false,\"error\":{\"code\":\"DATABASE_ERROR\",\"message\":\"private detail\"}}"},
    {ARUKA_HTTP_POST, "/api/device/rewards/redeem-first", 500, "<html>upstream error</html>"},
  };
  CHECK(ARUKA_API_REDEEM, ARUKA_API_UNCONFIRMED, NULL, server_failure);
  strcpy(previous_operation, seen_operation);
  assert(strlen(journal) == 36 && strstr(seen_operation, journal));
  CHECK(ARUKA_API_REDEEM, ARUKA_API_NO_WISH, NULL, none);
  assert(strcmp(previous_operation, seen_operation) == 0);
  const step_t missing_schema[] = {
    {ARUKA_HTTP_POST, "/api/device/rewards/redeem-first", 503,
     "{\"success\":false,\"error\":{\"code\":\"VOICE_REDEMPTION_NOT_READY\"}}"},
  };
  CHECK(ARUKA_API_REDEEM, ARUKA_API_REDEEM_NOT_READY, NULL, missing_schema);
  assert(strcmp(previous_operation, seen_operation) != 0);
  const step_t unsafe_to_repeat[] = {
    {ARUKA_HTTP_POST, "/api/device/rewards/redeem-first", 0, NULL},
    {ARUKA_HTTP_POST, "/api/device/rewards/redeem-first", 503,
     "{\"success\":false,\"error\":{\"code\":\"VOICE_REDEMPTION_NOT_READY\"}}"},
  };
  CHECK(ARUKA_API_REDEEM, ARUKA_API_UNCONFIRMED, NULL, unsafe_to_repeat);
  CHECK(ARUKA_API_REDEEM, ARUKA_API_NO_WISH, NULL, none);
  const step_t unauthorized[] = {{ARUKA_HTTP_GET, "/api/device/tasks/next", 401, NULL}};
  CHECK(ARUKA_API_NEXT, ARUKA_API_UNAVAILABLE, NULL, unauthorized);
  const step_t uncertain[] = {
    {ARUKA_HTTP_POST, "/api/device/tasks/" ID "/complete", 0, NULL},
  };
  CHECK(ARUKA_API_COMPLETE, ARUKA_API_UNCONFIRMED, &loaded.cursor, uncertain);
  assert(!journal[0]);
  journal_writable = false;
  check(ARUKA_API_REDEEM, ARUKA_API_UNAVAILABLE, NULL, NULL, 0);
  journal_writable = true;
  connected = false;
  check(ARUKA_API_COMPLETE, ARUKA_API_UNAVAILABLE, &loaded.cursor, NULL, 0);
  connected = true;
  memory = false;
  check(ARUKA_API_COMPLETE, ARUKA_API_UNAVAILABLE, &loaded.cursor, NULL, 0);
  memory = true;
  live = false;
  check(ARUKA_API_COMPLETE, ARUKA_API_UNAVAILABLE, &loaded.cursor, NULL, 0);
  puts("Voice API tests passed (local scripted transport).");
}
