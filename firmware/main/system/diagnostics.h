#pragma once
#include "mode_manager/mode_manager.h"
#include "network/network.h"

#ifdef __cplusplus
extern "C" {
#endif

void aruka_log_memory(const char *label);
const char *aruka_diag_mode_name(aruka_mode_state_t mode);
/* Level, module and type have static lifetime. JSON-safe message is copied. */
void aruka_diag_event(const char *level, const char *module, const char *type,
                      const char *message);
void aruka_diag_mode_stack(unsigned bytes);
bool aruka_diag_pending(void);
bool aruka_diag_publish(aruka_mode_state_t mode, aruka_http_response_t *response);
#ifdef __cplusplus
}
#endif
