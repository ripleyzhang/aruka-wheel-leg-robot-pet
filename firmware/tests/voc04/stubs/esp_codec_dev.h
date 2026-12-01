#pragma once
#include <stdint.h>
typedef struct audio_codec_if audio_codec_if_t;
typedef void *esp_codec_dev_handle_t;
typedef struct {uint32_t sample_rate; int channel; int bits_per_sample;} esp_codec_dev_sample_info_t;
static int test_codec_error;
static int test_codec_bytes;
static int16_t test_first_sample;
static inline int esp_codec_dev_open(void *c, const esp_codec_dev_sample_info_t *f) {(void)c;(void)f;return 0;}
static inline int esp_codec_dev_set_out_vol(void *c, int v) {(void)c;(void)v;return 0;}
static inline int esp_codec_dev_write(void *c, void *b, int n) {(void)c;test_first_sample=((int16_t *)b)[0];test_codec_bytes+=n;return test_codec_error;}
static inline int esp_codec_dev_close(void *c) {(void)c;return 0;}
static inline void esp_codec_dev_delete(void *c) {(void)c;}
