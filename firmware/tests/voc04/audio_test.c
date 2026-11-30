// Real WAV parser and request queue, no audio hardware or speech synthesis.
#include <assert.h>
#include <stdio.h>
#include "../../main/voice/audio/audio_player.c"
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
    aruka_audio_clip_t clips[]={ARUKA_CLIP_THANKS,ARUKA_CLIP_NEXT};
    assert(aruka_audio_play_sequence(clips,2,7)==ESP_OK && aruka_audio_is_busy());
    assert(aruka_audio_play(ARUKA_CLIP_ASK)==ESP_OK);
    assert(aruka_audio_play(ARUKA_CLIP_REPEAT)==ESP_ERR_TIMEOUT); // bounded queue
    assert(s_pending==2);
    playback_task(NULL); // fake queue is finite, fake delay advances clock
    assert(!aruka_audio_is_busy());
    aruka_audio_result_t result;
    assert(aruka_audio_take_result(&result) && result.token==7 && result.status==ESP_ERR_NOT_FOUND);
    assert(!aruka_audio_take_result(&result));
#ifdef TEST_WITH_ASSET
    assert(test_codec_bytes==4 && test_first_sample==1); // no RIFF header sent
    test_codec_error=9;
    assert(aruka_audio_play_sequence(clips,1,8)==ESP_OK); // missing still recovers
    playback_task(NULL);
    assert(aruka_audio_take_result(&result) && result.status==ESP_ERR_NOT_FOUND);
    aruka_audio_clip_t fixture=ARUKA_CLIP_ASK;
    assert(aruka_audio_play_sequence(&fixture,1,9)==ESP_OK);
    playback_task(NULL);
    assert(aruka_audio_take_result(&result) && result.token==9 && result.status==ESP_FAIL);
    assert(!aruka_audio_is_busy() && test_codec_bytes==8);
#else
    assert(test_codec_bytes==0);
#endif
    puts("VOC-04 Audio: WAV validation, padded chunks, truncation, missing assets, bounded queue and busy recovery passed");
}
