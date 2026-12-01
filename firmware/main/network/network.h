#pragma once

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "esp_err.h"

typedef enum {
  ARUKA_NET_DISCONNECTED = 0,
  ARUKA_NET_CONNECTING,
  ARUKA_NET_CONNECTED,
} aruka_net_state_t;

typedef enum { ARUKA_HTTP_GET = 0, ARUKA_HTTP_POST } aruka_http_method_t;

typedef struct {
  int status_code;
  size_t body_len;
  char body[4097];
} aruka_http_response_t;

/* Starts Wi-Fi, SNTP, and a network-only worker task. Safe to call once. */
esp_err_t aruka_network_start(void);
/* Enables SNTP/HTTPS work after lightweight system initialization. */
esp_err_t aruka_network_enable_worker(void);
void aruka_network_set_display_ready(bool ready);
aruka_net_state_t aruka_network_get_state(void);
esp_err_t aruka_network_get_ip(char *out, size_t out_size);
bool aruka_network_time_is_synchronized(void);
esp_err_t aruka_network_get_utc(char *out, size_t out_size);

/* Nonblocking reservation for memory-sensitive activation on the mode task. */
bool aruka_network_try_reserve_https(void);
void aruka_network_release_https(void);

/* json_body == NULL sends a bodyless request. URL is relative to API base URL. */
esp_err_t aruka_https_request(aruka_http_method_t method, const char *path,
                              const char *json_body,
                              aruka_http_response_t *response);
