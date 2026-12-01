#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "network.h"

typedef enum {
  ARUKA_API_LOAD,
  ARUKA_API_COMPLETE,
  ARUKA_API_NEXT,
  ARUKA_API_REDEEM,
} aruka_voice_operation_t;

typedef enum {
  ARUKA_API_OK,
  ARUKA_API_UNAVAILABLE,
  ARUKA_API_NO_TASK,
  ARUKA_API_NO_WISH,
  ARUKA_API_REDEEM_NOT_READY,
  ARUKA_API_UNCONFIRMED,
} aruka_voice_outcome_t;

typedef struct {
  char id[37];
  char category[12];
  int32_t sort_order;
} aruka_voice_cursor_t;

typedef struct {
  aruka_voice_operation_t operation;
  aruka_voice_outcome_t outcome;
  uint32_t interaction_id;
  int64_t points_balance;
  char title[80];
  aruka_voice_cursor_t cursor;
} aruka_voice_api_result_t;

// Single-slot handoff between Behavior (submit/take) and the HTTPS worker.
bool aruka_voice_api_submit(aruka_voice_operation_t operation,
                            uint32_t interaction_id,
                            const aruka_voice_cursor_t * cursor);
bool aruka_voice_api_pending(void);
bool aruka_voice_api_take(aruka_voice_api_result_t * result);
bool aruka_voice_api_service(aruka_http_response_t * response);
