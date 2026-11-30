#include "audio_player.h"

#include <string.h>
#include "bsp/esp-box-3.h"
#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "system/diagnostics.h"

#define AUDIO_QUEUE_LENGTH 1
#define PCM_CHUNK_BYTES 1024
#define PLAYER_STACK_BYTES 4096
#define ECHO_GUARD_MS 400

static const char *TAG = "ARUKA_AUDIO";
static esp_codec_dev_handle_t s_speaker;
static QueueHandle_t s_queue;
static QueueHandle_t s_results;
static QueueHandle_t s_mode_results;
static QueueHandle_t s_stopped;
static int16_t *s_pcm_buffer;
static bool s_pcm_in_psram;
static TaskHandle_t s_task;
static volatile uint32_t s_pending;
static volatile uint32_t s_generation;
static volatile bool s_cancel_requested;
static bool s_stopping;

typedef struct {
    aruka_audio_clip_t clips[2];
    size_t count;
    uint32_t token;
    bool stop;
    bool mode_completion;
} audio_request_t;

typedef struct {
    const char *name;
    const uint8_t *start;
    const uint8_t *end;
} clip_asset_t;

#include "aruka_audio_assets.h"
static const clip_asset_t s_assets[ARUKA_CLIP_COUNT] = {
    ARUKA_ASSET_ask, ARUKA_ASSET_thanks, ARUKA_ASSET_next, ARUKA_ASSET_last,
    ARUKA_ASSET_reminder, ARUKA_ASSET_repeat, ARUKA_ASSET_wish_ready,
    ARUKA_ASSET_wish_granted, ARUKA_ASSET_satisfied
};

static uint16_t read_u16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static uint32_t read_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static esp_err_t parse_wav(const uint8_t *wav, size_t size,
                           const uint8_t **pcm, size_t *pcm_size) {
    if (size < 12 || memcmp(wav, "RIFF", 4) || memcmp(wav + 8, "WAVE", 4))
        return ESP_ERR_INVALID_ARG;
    uint32_t riff_size = read_u32(wav + 4);
    if (riff_size < 4 || riff_size > size - 8) return ESP_ERR_INVALID_SIZE;
    size_t limit = (size_t)riff_size + 8;
    bool format_ok = false;
    *pcm = NULL;
    *pcm_size = 0;
    for (size_t offset = 12; offset < limit;) {
        if (limit - offset < 8) return ESP_ERR_INVALID_SIZE;
        const uint8_t *chunk = wav + offset;
        size_t length = read_u32(chunk + 4);
        offset += 8;
        if (length > limit - offset) return ESP_ERR_INVALID_SIZE;
        const uint8_t *data = wav + offset;
        if (!memcmp(chunk, "fmt ", 4)) {
            if (length < 16 || read_u16(data) != 1 || read_u16(data + 2) != 1 ||
                read_u32(data + 4) != 16000 || read_u32(data + 8) != 32000 ||
                read_u16(data + 12) != 2 || read_u16(data + 14) != 16)
                return ESP_ERR_NOT_SUPPORTED;
            format_ok = true;
        } else if (!memcmp(chunk, "data", 4)) {
            if (*pcm || !length || (length & 1)) return ESP_ERR_INVALID_SIZE;
            *pcm = data;
            *pcm_size = length;
        }
        offset += length + (length & 1);
    }
    return format_ok && *pcm ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static esp_err_t play_clip(aruka_audio_clip_t clip) {
    const clip_asset_t *asset = &s_assets[clip];
    if (!asset->start || !asset->end || asset->end <= asset->start) {
        ESP_LOGW(TAG, "Missing dialogue clip: %s", asset->name);
        return ESP_ERR_NOT_FOUND;
    }
    const uint8_t *pcm;
    size_t bytes;
    esp_err_t ret = parse_wav(asset->start, asset->end - asset->start, &pcm, &bytes);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Rejected WAV %s: %s (need mono PCM16/16000 Hz)",
                 asset->name, esp_err_to_name(ret));
        return ret;
    }
    if (!s_speaker || !s_pcm_buffer) return ESP_ERR_INVALID_STATE;
    ESP_LOGI(TAG, "Playing %s", asset->name);
    aruka_log_memory("audio playback streaming");
    while (bytes && !__atomic_load_n(&s_cancel_requested, __ATOMIC_SEQ_CST)) {
        size_t count = bytes < PCM_CHUNK_BYTES ? bytes : PCM_CHUNK_BYTES;
        memcpy(s_pcm_buffer, pcm, count);
        int err = esp_codec_dev_write(s_speaker, s_pcm_buffer, count);
        if (err != 0) {
            ESP_LOGE(TAG, "Codec write failed for %s: %d", asset->name, err);
            return ESP_FAIL;
        }
        pcm += count;
        bytes -= count;
    }
    return ESP_OK;
}

static void playback_task(void *arg) {
    (void)arg;
    audio_request_t request;
    while (xQueueReceive(s_queue, &request, portMAX_DELAY) == pdTRUE) {
        if (request.stop) break;
        aruka_log_memory("audio playback start");
        esp_err_t status = ESP_OK;
        for (size_t i = 0; i < request.count; ++i) {
            status = play_clip(request.clips[i]);
            if (status != ESP_OK || __atomic_load_n(&s_cancel_requested, __ATOMIC_SEQ_CST)) break;
        }
        bool cancelled = __atomic_load_n(&s_cancel_requested, __ATOMIC_SEQ_CST);
        if (cancelled) status = ESP_ERR_INVALID_STATE;
        if (!cancelled && status == ESP_OK) {
            for (int elapsed = 0; elapsed < ECHO_GUARD_MS && !s_cancel_requested; elapsed += 50)
                vTaskDelay(pdMS_TO_TICKS(50));
            cancelled = s_cancel_requested;
            if (cancelled) status = ESP_ERR_INVALID_STATE;
        }
        if (request.token) {
            aruka_audio_result_t result = {
                .token = request.token, .status = status, .cancelled = cancelled
            };
            (void)xQueueOverwrite(request.mode_completion ? s_mode_results : s_results, &result);
        }
        __atomic_store_n(&s_pending, 0, __ATOMIC_SEQ_CST);
        s_cancel_requested = false;
        ESP_LOGI(TAG, "Playback worker stack high-water=%u bytes",
                 (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
        aruka_log_memory("audio playback complete");
    }
    if (s_speaker) {
        (void)esp_codec_dev_close(s_speaker);
        esp_codec_dev_delete(s_speaker);
        s_speaker = NULL;
    }
    if (s_pcm_buffer) {
        heap_caps_free(s_pcm_buffer);
        s_pcm_buffer = NULL;
    }
    (void)xQueueSend(s_stopped, &(uint8_t){1}, portMAX_DELAY);
    vTaskDelete(NULL);
}

esp_err_t aruka_audio_player_init(void) {
    if (s_queue) return ESP_ERR_INVALID_STATE;
    aruka_log_memory("audio activation before allocation");
    s_pcm_buffer = heap_caps_malloc(PCM_CHUNK_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_pcm_in_psram = s_pcm_buffer != NULL;
    if (!s_pcm_buffer)
        s_pcm_buffer = heap_caps_malloc(PCM_CHUNK_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_pcm_buffer) return ESP_ERR_NO_MEM;
    s_queue = xQueueCreate(AUDIO_QUEUE_LENGTH, sizeof(audio_request_t));
    s_results = xQueueCreate(1, sizeof(aruka_audio_result_t));
    s_mode_results = xQueueCreate(1, sizeof(aruka_audio_result_t));
    s_stopped = xQueueCreate(1, sizeof(uint8_t));
    if (!s_queue || !s_results || !s_mode_results || !s_stopped) goto no_mem;
    s_speaker = bsp_audio_codec_speaker_init();
    if (!s_speaker) goto device_error;
    esp_codec_dev_sample_info_t format = {
        .sample_rate = 16000, .channel = 1, .bits_per_sample = 16,
    };
    if (esp_codec_dev_open(s_speaker, &format) != 0 ||
        esp_codec_dev_set_out_vol(s_speaker, 60) != 0) goto device_error;
    if (xTaskCreate(playback_task, "aruka_playback", PLAYER_STACK_BYTES, NULL, 4,
                    &s_task) != pdPASS) goto no_mem;
    s_stopping = false;
    ESP_LOGI(TAG, "On-demand player ready; PCM staging=%u bytes (%s)", PCM_CHUNK_BYTES,
             s_pcm_in_psram ? "PSRAM" : "internal");
    aruka_log_memory("audio activation allocated");
    return ESP_OK;

device_error:
    if (s_speaker) {
        (void)esp_codec_dev_close(s_speaker);
        esp_codec_dev_delete(s_speaker);
        s_speaker = NULL;
    }
    if (s_queue) vQueueDelete(s_queue);
    if (s_results) vQueueDelete(s_results);
    if (s_mode_results) vQueueDelete(s_mode_results);
    if (s_stopped) vQueueDelete(s_stopped);
    s_queue = s_results = s_mode_results = s_stopped = NULL;
    heap_caps_free(s_pcm_buffer);
    s_pcm_buffer = NULL;
    aruka_log_memory("audio activation failed");
    return ESP_FAIL;
no_mem:
    if (s_speaker) {
        (void)esp_codec_dev_close(s_speaker);
        esp_codec_dev_delete(s_speaker);
        s_speaker = NULL;
    }
    if (s_queue) vQueueDelete(s_queue);
    if (s_results) vQueueDelete(s_results);
    if (s_mode_results) vQueueDelete(s_mode_results);
    if (s_stopped) vQueueDelete(s_stopped);
    s_queue = s_results = s_mode_results = s_stopped = NULL;
    heap_caps_free(s_pcm_buffer);
    s_pcm_buffer = NULL;
    return ESP_ERR_NO_MEM;
}

esp_err_t aruka_audio_player_deinit(void) {
    if (!s_queue) return ESP_OK;
    if (aruka_audio_is_busy()) return ESP_ERR_INVALID_STATE;
    audio_request_t stop = {.stop = true};
    s_stopping = true;
    if (xQueueSend(s_queue, &stop, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    uint8_t stopped;
    if (xQueueReceive(s_stopped, &stopped, pdMS_TO_TICKS(2000)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    s_task = NULL;
    vQueueDelete(s_queue);
    vQueueDelete(s_results);
    vQueueDelete(s_mode_results);
    vQueueDelete(s_stopped);
    s_queue = s_results = s_mode_results = s_stopped = NULL;
    s_stopping = false;
    aruka_log_memory("audio resources released");
    return ESP_OK;
}

esp_err_t aruka_audio_play_sequence(const aruka_audio_clip_t *clips, size_t count,
                                    uint32_t token) {
    if (!clips || !count || count > 2) return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < count; ++i)
        if (clips[i] < ARUKA_CLIP_ASK || clips[i] >= ARUKA_CLIP_COUNT)
            return ESP_ERR_INVALID_ARG;
    if (!s_queue || s_stopping) return ESP_ERR_INVALID_STATE;
    if (aruka_audio_is_busy()) return ESP_ERR_INVALID_STATE;
    audio_request_t request = {.count = count, .token = token};
    memcpy(request.clips, clips, count * sizeof(*clips));
    s_cancel_requested = false;
    __atomic_store_n(&s_pending, 1, __ATOMIC_SEQ_CST);
    __atomic_add_fetch(&s_generation, 1, __ATOMIC_SEQ_CST);
    if (xQueueSend(s_queue, &request, 0) != pdTRUE) {
        __atomic_store_n(&s_pending, 0, __ATOMIC_SEQ_CST);
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t aruka_audio_play(aruka_audio_clip_t clip) {
    return aruka_audio_play_sequence(&clip, 1, 0);
}
esp_err_t aruka_audio_play_mode(aruka_audio_clip_t clip, uint32_t token) {
    if (!token || clip < ARUKA_CLIP_ASK || clip >= ARUKA_CLIP_COUNT)
        return ESP_ERR_INVALID_ARG;
    if (!s_queue || s_stopping) return ESP_ERR_INVALID_STATE;
    if (aruka_audio_is_busy()) return ESP_ERR_INVALID_STATE;
    audio_request_t request = {.clips = {clip}, .count = 1, .token = token,
                               .mode_completion = true};
    s_cancel_requested = false;
    __atomic_store_n(&s_pending, 1, __ATOMIC_SEQ_CST);
    __atomic_add_fetch(&s_generation, 1, __ATOMIC_SEQ_CST);
    if (xQueueSend(s_queue, &request, 0) != pdTRUE) {
        __atomic_store_n(&s_pending, 0, __ATOMIC_SEQ_CST);
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}
bool aruka_audio_take_result(aruka_audio_result_t *result) {
    return result && s_results && xQueueReceive(s_results, result, 0) == pdTRUE;
}
bool aruka_audio_take_mode_result(aruka_audio_result_t *result) {
    return result && s_mode_results && xQueueReceive(s_mode_results, result, 0) == pdTRUE;
}
bool aruka_audio_is_busy(void) {
    return __atomic_load_n(&s_pending, __ATOMIC_SEQ_CST) != 0;
}
esp_err_t aruka_audio_cancel(void) {
    if (!aruka_audio_is_busy()) return ESP_ERR_INVALID_STATE;
    __atomic_store_n(&s_cancel_requested, true, __ATOMIC_SEQ_CST);
    return ESP_OK;
}
uint32_t aruka_audio_generation(void) {
    return __atomic_load_n(&s_generation, __ATOMIC_SEQ_CST);
}
