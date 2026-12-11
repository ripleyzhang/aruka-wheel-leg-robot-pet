#pragma once
#include "mode_manager/mode_manager.h"
#include "network/network.h"
#include "sdkconfig.h"
#if CONFIG_ARUKA_TOF_BENCH
#include "explore/tof.h"
#endif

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
#if CONFIG_ARUKA_TOF_BENCH
typedef enum { TOF_REPORT_OFF, TOF_REPORT_WAITING, TOF_REPORT_ACTIVE, TOF_REPORT_FAULT } aruka_tof_report_state_t;
void aruka_diag_tof_update(aruka_tof_report_state_t state, const aruka_tof_frame_t *frame);
#endif
#ifdef __cplusplus
}
#endif
