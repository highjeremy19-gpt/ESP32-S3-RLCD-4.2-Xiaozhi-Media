/* This is a contract test for our streaming adapter, NOT an audio fidelity
 * test. The actual Espressif decoder is only available on the ESP target. */
#include "radio_codec.h"
#include "esp_audio_simple_dec.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

typedef struct { bool pending; } fake_decoder_t;
static bool force_stall;
static unsigned fail_frames;
static bool cancel_pcm;
static size_t pcm_frames;
static unsigned info_bitrate=128000,expected_bitrate=128;
static int last_bitrate;
static unsigned bitrate_changes;
int esp_mp3_dec_register(void) { return 0; }
int esp_aac_dec_register(void) { return 0; }
int esp_ts_dec_register(void) { return 0; }
int esp_audio_simple_dec_open(esp_audio_simple_dec_cfg_t *cfg, void **decoder) {
    assert(!cfg->use_frame_dec);
    *decoder = calloc(1, sizeof(fake_decoder_t)); return *decoder ? 0 : -2;
}
int esp_audio_simple_dec_process(void *handle, esp_audio_simple_dec_raw_t *raw, esp_audio_simple_dec_out_t *out) {
    fake_decoder_t *decoder = handle;
    raw->consumed = 0; out->decoded_size = 0;
    if (force_stall) return ESP_AUDIO_ERR_DATA_LACK;
    if (fail_frames) { --fail_frames; return ESP_AUDIO_ERR_FAIL; }
    if (!decoder->pending) {
        if (raw->len < 3) return ESP_AUDIO_ERR_DATA_LACK;
        decoder->pending = true;
    }
    /* Follow the official simple-decoder example: even if consumed is set on
     * BUFFER_NOT_ENOUGH, retry the identical input after resizing output. */
    if (out->len < 8192) { raw->consumed = 3; out->needed_size = 8192; return ESP_AUDIO_ERR_BUFF_NOT_ENOUGH; }
    assert(raw->len >= 3);
    raw->consumed = 3;
    const int16_t mono[] = {-123, 456};
    memcpy(out->buffer, mono, sizeof(mono)); out->decoded_size = sizeof(mono);
    decoder->pending = false;
    return ESP_AUDIO_ERR_OK;
}
int esp_audio_simple_dec_get_info(void *handle, esp_audio_simple_dec_info_t *info) {
    (void)handle; *info = (esp_audio_simple_dec_info_t){ .sample_rate = 44100, .channel = 1, .bits_per_sample = 16, .bitrate = info_bitrate }; return 0;
}
void esp_audio_simple_dec_close(void *decoder) { free(decoder); }
static bool pcm(void *ctx, const int16_t *data, size_t frames, int rate, int bitrate) {
    (void)ctx;
    assert(frames == 2 && rate == 44100 && bitrate == (int)expected_bitrate);
    assert(data[0] == -123 && data[1] == -123 && data[2] == 456 && data[3] == 456);
    pcm_frames += frames; return !cancel_pcm;
}
static bool capture(void *ctx,const int16_t *data,size_t frames,int rate,int bitrate){
    (void)ctx;assert(data && frames==2 && rate==44100);
    if(last_bitrate!=bitrate){last_bitrate=bitrate;++bitrate_changes;}
    return true;
}
int main(void) {
    uint8_t bytes[16384] = {0};
    radio_codec_t *codec = radio_codec_open(RADIO_FORMAT_MP3); assert(codec);
    assert(radio_codec_feed(codec, bytes, 3, pcm, NULL) == RADIO_STREAM_OK);
    assert(pcm_frames == 2); /* output resize must drain a fully consumed input */
    radio_codec_close(codec);
    codec = radio_codec_open(RADIO_FORMAT_AAC); assert(codec); pcm_frames = 0;
    assert(radio_codec_feed(codec, bytes, 1, pcm, NULL) == RADIO_STREAM_OK);
    assert(pcm_frames == 0);
    assert(radio_codec_feed(codec, bytes + 1, 2, pcm, NULL) == RADIO_STREAM_OK);
    assert(pcm_frames == 2);
    cancel_pcm = true;
    assert(radio_codec_feed(codec, bytes, 3, pcm, NULL) == RADIO_STREAM_CANCELLED);
    radio_codec_close(codec);
    cancel_pcm = false; force_stall = true;
    codec = radio_codec_open(RADIO_FORMAT_MP3); assert(codec);
    assert(radio_codec_feed(codec, bytes, sizeof(bytes), pcm, NULL) == RADIO_STREAM_DECODE);
    radio_codec_close(codec);
    assert(!radio_codec_open(RADIO_FORMAT_HLS));
    codec=radio_codec_open(RADIO_FORMAT_TS);assert(codec);radio_codec_close(codec);
    force_stall=false;info_bitrate=0;
    uint8_t frame[417]={255,0xfb,0x90,0};
    codec=radio_codec_open(RADIO_FORMAT_MP3);assert(codec);
    assert(radio_codec_feed(codec,frame,2,pcm,NULL)==RADIO_STREAM_OK);
    assert(radio_codec_feed(codec,frame+2,sizeof(frame)-2,pcm,NULL)==RADIO_STREAM_OK);radio_codec_close(codec);
    uint8_t adts[100]={255,0xf1,0x50,0x80,12,0x9f,0xfc};expected_bitrate=34;
    codec=radio_codec_open(RADIO_FORMAT_AAC);assert(codec);
    assert(radio_codec_feed(codec,adts,sizeof(adts),pcm,NULL)==RADIO_STREAM_OK);radio_codec_close(codec);
    expected_bitrate=0;codec=radio_codec_open(RADIO_FORMAT_TS);assert(codec);
    assert(radio_codec_feed(codec,frame,sizeof(frame),pcm,NULL)==RADIO_STREAM_OK);radio_codec_close(codec);
    codec=radio_codec_open(RADIO_FORMAT_TS);assert(codec);info_bitrate=192000;
    assert(radio_codec_feed(codec,bytes,3,capture,NULL)==RADIO_STREAM_OK);
    assert(last_bitrate==192 && bitrate_changes==1);
    for(unsigned i=0;i<122;++i)assert(radio_codec_feed(codec,bytes,16383,capture,NULL)==RADIO_STREAM_OK);
    info_bitrate=128000;
    for(unsigned i=0;i<120;++i)assert(radio_codec_feed(codec,bytes,16383,capture,NULL)==RADIO_STREAM_OK);
    assert(last_bitrate==192 && bitrate_changes==1); /* no recalculation before 60 seconds */
    for(unsigned i=0;i<2;++i)assert(radio_codec_feed(codec,bytes,16383,capture,NULL)==RADIO_STREAM_OK);
    assert(last_bitrate==160 && bitrate_changes==2);
    for(unsigned i=0;i<244;++i)assert(radio_codec_feed(codec,bytes,16383,capture,NULL)==RADIO_STREAM_OK);
    assert(last_bitrate==144 && bitrate_changes==3);radio_codec_close(codec);
    info_bitrate=192000;expected_bitrate=128;codec=radio_codec_open(RADIO_FORMAT_MP3);assert(codec);
    assert(radio_codec_feed(codec,frame,sizeof(frame),pcm,NULL)==RADIO_STREAM_OK);radio_codec_close(codec);
    info_bitrate=1;codec=radio_codec_open(RADIO_FORMAT_MP3);assert(codec);
    assert(radio_codec_feed(codec,frame,sizeof(frame),pcm,NULL)==RADIO_STREAM_OK);radio_codec_close(codec);
    /* Transient MP3 frame errors resync without dropping the session; persistent errors still fail. */
    uint8_t dirty[16]={0x11,0x22,0xff,0xfb,0x90,0x64,0x00,0x00,0xff,0xfb,0x90,0x64,0,0,0,0};
    uint8_t bad_syncs[24]; memset(bad_syncs, 0xff, sizeof(bad_syncs));
    info_bitrate=128000;expected_bitrate=128;pcm_frames=0;fail_frames=2;
    codec=radio_codec_open(RADIO_FORMAT_MP3);assert(codec);
    assert(radio_codec_feed(codec,dirty,sizeof(dirty),pcm,NULL)==RADIO_STREAM_OK && pcm_frames>0);
    fail_frames=20;
    assert(radio_codec_feed(codec,bad_syncs,sizeof(bad_syncs),pcm,NULL)==RADIO_STREAM_DECODE);
    fail_frames=0;radio_codec_close(codec);
    puts("radio codec adapter resize/tail/mono/cancel/bounds tests passed");
    return 0;
}
