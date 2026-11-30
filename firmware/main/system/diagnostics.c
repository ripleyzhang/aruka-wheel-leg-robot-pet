#include "diagnostics.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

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
