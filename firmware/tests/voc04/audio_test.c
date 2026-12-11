// Real WAV parser and request queue, no audio hardware or speech synthesis.
#include <assert.h>
#include <stdio.h>
#include "audio/board_codec.h"
esp_codec_dev_handle_t aruka_board_codec_create(aruka_board_codec_t *owner, bool speaker) {
    assert(speaker && !owner->device);
    return owner->device = owner;
}
void aruka_board_codec_destroy(aruka_board_codec_t *owner) {
    assert(owner->device);
    *owner = (aruka_board_codec_t){0};
}
void aruka_log_memory(const char *label) { (void)label; }
#include "../../main/audio/audio_player.c"
static void u16(uint8_t *p, unsigned n) {p[0]=n;p[1]=n>>8;}
static void u32(uint8_t *p, unsigned n) {p[0]=n;p[1]=n>>8;p[2]=n>>16;p[3]=n>>24;}
int main(void) {
    uint8_t wav[58]={0};
    memcpy(wav,"RIFF",4);u32(wav+4,50);memcpy(wav+8,"WAVE",4);
    memcpy(wav+12,"JUNK",4);u32(wav+16,1); // padded metadata
    memcpy(wav+22,"fmt ",4);u32(wav+26,16);u16(wav+30,1);u16(wav+32,1);
    u32(wav+34,16000);u32(wav+38,32000);u16(wav+42,2);u16(wav+44,16);
    memcpy(wav+46,"data",4);u32(wav+50,4);
    const uint8_t *pcm;size_t bytes;
    assert(parse_wav(wav,sizeof(wav),&pcm,&bytes)==ESP_OK && bytes==4 && pcm==wav+54);
    for (size_t n=0;n<sizeof(wav);++n) assert(parse_wav(wav,n,&pcm,&bytes)!=ESP_OK);
    u16(wav+32,2);assert(parse_wav(wav,sizeof(wav),&pcm,&bytes)==ESP_ERR_NOT_SUPPORTED);u16(wav+32,1);
    u32(wav+34,44100);assert(parse_wav(wav,sizeof(wav),&pcm,&bytes)==ESP_ERR_NOT_SUPPORTED);u32(wav+34,16000);
    u32(wav+50,0xffffffff);assert(parse_wav(wav,sizeof(wav),&pcm,&bytes)==ESP_ERR_INVALID_SIZE);
    u32(wav+50,0);assert(parse_wav(wav,sizeof(wav),&pcm,&bytes)==ESP_ERR_INVALID_SIZE);
    assert(aruka_audio_player_init()==ESP_OK);
    assert(aruka_audio_play(ARUKA_CLIP_COUNT)==ESP_ERR_INVALID_ARG);
    assert(aruka_audio_play_sequence(NULL,1,7)==ESP_ERR_INVALID_ARG);
#ifdef TEST_WITH_ASSET
#ifdef TEST_WRITE_FAILURE
    test_codec_error = 9;
    esp_err_t expected = ESP_FAIL;
#else
    esp_err_t expected = ESP_OK;
#endif
    aruka_audio_clip_t clip = ARUKA_CLIP_ASK;
#else
    esp_err_t expected = ESP_ERR_NOT_FOUND;
    aruka_audio_clip_t clip = ARUKA_CLIP_THANKS;
#endif
    assert(aruka_audio_play_sequence(&clip, 1, 7) == ESP_OK && aruka_audio_is_busy());
    assert(aruka_audio_play(ARUKA_CLIP_REPEAT) == ESP_ERR_INVALID_STATE);
    playback_task(NULL);
    assert(!aruka_audio_is_busy());
    aruka_audio_result_t result;
    assert(aruka_audio_take_result(&result) && result.token == 7 && result.status == expected);
    assert(!aruka_audio_take_result(&result));
#ifdef TEST_WITH_ASSET
    assert(test_codec_bytes == 4 && test_first_sample == 1);
#else
    assert(test_codec_bytes == 0);
#endif
    assert(aruka_audio_player_deinit() == ESP_OK);
    assert(aruka_audio_player_deinit() == ESP_OK);
    assert(aruka_audio_player_init() == ESP_OK);
    assert(aruka_audio_play_mode(clip, 0) == ESP_ERR_INVALID_ARG);
    assert(aruka_audio_play_mode(ARUKA_CLIP_COUNT, 8) == ESP_ERR_INVALID_ARG);
    assert(aruka_audio_play_mode(clip, 8) == ESP_OK);
    assert(aruka_audio_play_sequence(&clip, 1, 9) == ESP_ERR_INVALID_STATE);
    playback_task(NULL);
    assert(!aruka_audio_take_result(&result));
    assert(aruka_audio_take_mode_result(&result) && result.token == 8 && result.status == expected);
    assert(aruka_audio_player_deinit() == ESP_OK);
    puts("Audio: WAV validation, playback, result routing and repeated init/deinit passed.");
}
