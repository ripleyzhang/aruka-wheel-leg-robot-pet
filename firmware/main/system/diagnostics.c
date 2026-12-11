#include "diagnostics.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_attr.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#if CONFIG_ARUKA_CAMERA_BENCH || CONFIG_ARUKA_VISION_BENCH
#include "explore/vision.h"
#endif

static const char *TAG = "ARUKA_MEM";

void aruka_log_memory(const char *label) {
  ESP_LOGI(TAG,
           "%s: internal free=%u largest=%u DMA free=%u largest=%u PSRAM free=%u largest=%u",
           label ? label : "snapshot",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

#define EVENT_CAPACITY 12
#define EVENT_BATCH 8
#define EVENT_MESSAGE_CAPACITY 192

typedef struct {
  const char *level;
  const char *module;
  const char *type;
  char message[EVENT_MESSAGE_CAPACITY];
  int64_t observed_us;
  unsigned sequence;
} diagnostic_event_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static EXT_RAM_BSS_ATTR diagnostic_event_t s_events[EVENT_CAPACITY];
static unsigned s_count, s_event_sequence, s_dropped, s_mode_stack;
static unsigned s_snapshot_sequence;
#if CONFIG_ARUKA_TOF_BENCH
static aruka_tof_report_state_t s_tof_state;
static aruka_tof_frame_t s_tof_frame;

void aruka_diag_tof_update(aruka_tof_report_state_t state, const aruka_tof_frame_t *frame) {
  portENTER_CRITICAL(&s_lock);
  s_tof_state = state;
  s_tof_frame = frame ? *frame : (aruka_tof_frame_t){0};
  portEXIT_CRITICAL(&s_lock);
}
#endif
static char s_boot_id[37];
// Solely owned by the serialized network worker. Keep it out of the TLS heap.
static EXT_RAM_BSS_ATTR diagnostic_event_t s_batch[EVENT_BATCH];
static EXT_RAM_BSS_ATTR char s_body[4097];

const char *aruka_diag_mode_name(aruka_mode_state_t mode) {
  static const char *const names[] = {
    "BOOT", "IDLE", "ACTIVATING", "VOICE_ACTIVE", "AUDIO_ONLY",
    "VISION_ACTIVE", "RELEASING",
  };
  return (unsigned)mode < sizeof(names) / sizeof(*names) ? names[mode] : "BOOT";
}

void aruka_diag_mode_stack(unsigned bytes) {
  __atomic_store_n(&s_mode_stack, bytes, __ATOMIC_RELAXED);
}

void aruka_diag_event(const char *level, const char *module, const char *type,
                      const char *message) {
  diagnostic_event_t event = {
      .level = level, .module = module, .type = type, .observed_us = esp_timer_get_time(),
  };
  strlcpy(event.message, message, sizeof(event.message));
  portENTER_CRITICAL(&s_lock);
  for (unsigned i = 0; i < s_count; ++i) {
    if (!strcmp(s_events[i].type, type) && !strcmp(s_events[i].message, event.message) &&
        event.observed_us - s_events[i].observed_us < 5000000) {
      portEXIT_CRITICAL(&s_lock);
      return;
    }
  }
  if (s_count == EVENT_CAPACITY) {
    memmove(s_events, s_events + 1, (--s_count) * sizeof(*s_events));
    ++s_dropped;
  }
  event.sequence = ++s_event_sequence;
  s_events[s_count++] = event;
  portEXIT_CRITICAL(&s_lock);
}

bool aruka_diag_pending(void) {
  portENTER_CRITICAL(&s_lock);
  bool pending = s_count != 0;
#if CONFIG_ARUKA_TOF_BENCH
  pending = pending || s_tof_state == TOF_REPORT_ACTIVE;
#endif
  portEXIT_CRITICAL(&s_lock);
  return pending;
}

static void init_boot_id(void) {
  if (s_boot_id[0]) return;
  uint32_t a = esp_random(), b = esp_random(), c = esp_random(), d = esp_random();
  snprintf(s_boot_id, sizeof(s_boot_id), "%08x-%04x-%04x-%04x-%04x%08x",
           (unsigned)a, (unsigned)(b >> 16), (unsigned)((b & 0xfff) | 0x4000),
           (unsigned)(((c >> 16) & 0x3fff) | 0x8000), (unsigned)(c & 0xffff),
           (unsigned)d);
}

bool aruka_diag_publish(aruka_mode_state_t mode, aruka_http_response_t *response) {
  char ip[16], utc[24], build[17];
  if (aruka_network_get_ip(ip, sizeof(ip)) != ESP_OK || !strcmp(ip, "0.0.0.0") ||
      aruka_network_get_utc(utc, sizeof(utc)) != ESP_OK) return false;
  init_boot_id();
  const uint8_t *sha = esp_app_get_description()->app_elf_sha256;
  for (unsigned i = 0; i < 8; ++i) snprintf(build + i * 2, 3, "%02x", (unsigned)sha[i]);

  portENTER_CRITICAL(&s_lock);
  unsigned count = s_count < EVENT_BATCH ? s_count : EVENT_BATCH;
  unsigned dropped = s_dropped;
  memcpy(s_batch, s_events, count * sizeof(*s_batch));
#if CONFIG_ARUKA_TOF_BENCH
  const aruka_tof_report_state_t tof_state = s_tof_state;
  const aruka_tof_frame_t tof = s_tof_frame;
#endif
  portEXIT_CRITICAL(&s_lock);

#if CONFIG_ARUKA_CAMERA_BENCH
  char components[48];
  snprintf(components, sizeof(components), ",\"components\":{\"camera\":\"%s\"}",
           aruka_vision_camera_state());
#elif CONFIG_ARUKA_VISION_BENCH
  aruka_detection_t detection;
  bool camera_active;
  const char *detector = aruka_vision_detection_report(&detection, &camera_active);
  const bool has_frame = !strcmp(detector, "detected") || !strcmp(detector, "empty");
  char components[96];
  snprintf(components, sizeof(components), ",\"components\":{\"camera\":\"%s\",\"object_detector\":\"%s\"}",
           camera_active ? "ACTIVE" : "OFF", has_frame ? "ACTIVE" :
           !strcmp(detector, "failure") ? "FAULT" : !strcmp(detector, "off") ? "OFF" : "INITIALIZING");
#elif CONFIG_ARUKA_TOF_BENCH
  static const char *const tof_components[] = {"OFF", "INITIALIZING", "ACTIVE", "FAULT"};
  char components[48];
  snprintf(components, sizeof(components), ",\"components\":{\"vl53l5cx\":\"%s\"}", tof_components[tof_state]);
#else
  const char *components = "";
#endif
  const uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  int used = snprintf(s_body, sizeof(s_body),
      "{\"snapshot\":{\"version\":1,\"recorded_at\":\"%s\",\"boot_id\":\"%s\","
      "\"sequence\":%u,\"build_id\":\"%s\",\"simulated\":false,\"wifi_state\":\"CONNECTED\","
      "\"wifi_ip\":\"%s\",\"mode\":\"%s\",\"dropped_events\":%u,\"resources\":{"
      "\"internal_free\":%u,\"internal_largest\":%u,\"dma_free\":%u,\"dma_largest\":%u,"
      "\"psram_free\":%u,\"internal_min_free\":%u,\"network_stack_hwm\":%u,\"mode_stack_hwm\":%u}%s",
      utc, s_boot_id, ++s_snapshot_sequence, build, ip, aruka_diag_mode_name(mode), dropped,
      (unsigned)heap_caps_get_free_size(internal),
      (unsigned)heap_caps_get_largest_free_block(internal),
      (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
      (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
      (unsigned)heap_caps_get_minimum_free_size(internal),
      (unsigned)uxTaskGetStackHighWaterMark(NULL),
      __atomic_load_n(&s_mode_stack, __ATOMIC_RELAXED), components);
  if (used < 0 || (size_t)used >= sizeof(s_body)) return false;
  const int64_t now_us = esp_timer_get_time();
#if CONFIG_ARUKA_TOF_BENCH
  static const char *const tof_states[] = {"off", "waiting", "active", "fault"};
  int tof_part = snprintf(s_body + used, sizeof(s_body) - used,
                          ",\"tof\":{\"state\":\"%s\"", tof_states[tof_state]);
  if (tof_part < 0 || (size_t)tof_part >= sizeof(s_body) - used) return false;
  used += tof_part;
  if (tof_state == TOF_REPORT_ACTIVE) {
    tof_part = snprintf(s_body + used, sizeof(s_body) - used, ",\"age_ms\":%lld,\"distance_mm\":[",
                        (long long)((now_us - tof.observed_us) / 1000));
    if (tof_part < 0 || (size_t)tof_part >= sizeof(s_body) - used) return false;
    used += tof_part;
    for (unsigned zone = 0; zone < ARUKA_TOF_ZONES; ++zone) {
      const bool valid = (tof.valid_zones & (1u << zone)) != 0;
      tof_part = valid
          ? snprintf(s_body + used, sizeof(s_body) - used, "%s%d", zone ? "," : "", tof.distance_mm[zone])
          : snprintf(s_body + used, sizeof(s_body) - used, "%snull", zone ? "," : "");
      if (tof_part < 0 || (size_t)tof_part >= sizeof(s_body) - used) return false;
      used += tof_part;
    }
    s_body[used++] = ']';
  }
  s_body[used++] = '}';
#endif
#if CONFIG_ARUKA_VISION_BENCH
  int extra = snprintf(s_body + used, sizeof(s_body) - used,
      ",\"detection\":{\"state\":\"%s\",\"source\":\"%s\"",
      detector, aruka_vision_static_input() ? "static" : "camera");
  if (extra < 0 || (size_t)extra >= sizeof(s_body) - used) return false;
  used += extra;
  if (has_frame) {
    extra = snprintf(s_body + used, sizeof(s_body) - used,
        ",\"capture_ms\":%lld,\"completed_ms\":%lld,\"age_ms\":%lld,\"latency_ms\":%u,\"objects\":[",
        (long long)(detection.captured_us / 1000), (long long)(detection.completed_us / 1000),
        (long long)((now_us - detection.captured_us) / 1000), detection.latency_ms);
    if (extra < 0 || (size_t)extra >= sizeof(s_body) - used) return false;
    used += extra;
    for (unsigned i = 0; i < detection.count; ++i) {
      const aruka_detection_box_t *box = &detection.boxes[i];
      extra = snprintf(s_body + used, sizeof(s_body) - used,
          "%s{\"label\":\"%s\",\"confidence\":%.3f,\"box\":[%u,%u,%u,%u]}",
          i ? "," : "", box->label, (double)box->confidence, box->x1, box->y1, box->x2, box->y2);
      if (extra < 0 || (size_t)extra >= sizeof(s_body) - used) return false;
      used += extra;
    }
    s_body[used++] = ']';
  }
  s_body[used++] = '}';
#endif
  if ((size_t)used + sizeof("},\"events\":[") >= sizeof(s_body)) return false;
  memcpy(s_body + used, "},\"events\":[", sizeof("},\"events\":["));
  used += sizeof("},\"events\":[") - 1;

  const time_t now = time(NULL);
  for (unsigned i = 0; i < count; ++i) {
    const diagnostic_event_t *event = &s_batch[i];
    time_t when = now - (now_us - event->observed_us) / 1000000;
    struct tm tm;
    char timestamp[24];
    if (!gmtime_r(&when, &tm) ||
        !strftime(timestamp, sizeof(timestamp), "%Y-%m-%dT%H:%M:%SZ", &tm)) return false;
    size_t remaining = sizeof(s_body) - used;
    int written = snprintf(s_body + used, remaining,
        "%s{\"event_id\":\"%.28s%08x\",\"timestamp\":\"%s\",\"level\":\"%s\","
        "\"module\":\"%s\",\"event_type\":\"%s\",\"message\":\"%s\","
        "\"metadata\":{\"boot_id\":\"%s\",\"sequence\":%u}}",
        i ? "," : "", s_boot_id, event->sequence, timestamp, event->level,
        event->module, event->type, event->message, s_boot_id, event->sequence);
    if (written < 0) return false;
    if ((size_t)written + sizeof("]}") > remaining) {
      count = i;
      break;
    }
    used += written;
  }
  if ((size_t)used + sizeof("]}") > sizeof(s_body)) return false;
  memcpy(s_body + used, "]}", sizeof("]}"));

  esp_err_t err = aruka_https_request(ARUKA_HTTP_POST, "/api/device/events", s_body, response);
  if (err != ESP_OK || response->status_code != 200) {
    ESP_LOGW(TAG, "Monitor publish failed: %s HTTP=%d", esp_err_to_name(err), response->status_code);
    aruka_diag_event("WARN", "network", "monitor_publish_failure", "Monitor upload failed");
    return false;
  }
  if (count) {
    portENTER_CRITICAL(&s_lock);
    unsigned acked = 0;
    while (acked < s_count && s_events[acked].sequence <= s_batch[count - 1].sequence) ++acked;
    s_count -= acked;
    memmove(s_events, s_events + acked, s_count * sizeof(*s_events));
    portEXIT_CRITICAL(&s_lock);
  }
  return true;
}
