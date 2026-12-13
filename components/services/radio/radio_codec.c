#include "radio_codec.h"
#include "radio_bitrate.h"
#include "esp_audio_simple_dec.h"
#include "esp_mp3_dec.h"
#include "esp_aac_dec.h"
#include "impl/esp_ts_dec.h"
#include <stdlib.h>
#include <string.h>

#define RADIO_CODEC_INPUT_LIMIT (16 * 1024)
#define RADIO_CODEC_PCM_LIMIT (16 * 1024)

struct radio_codec {
    esp_audio_simple_dec_handle_t decoder;
    uint8_t *input;
    size_t input_used;
    uint8_t *output;
    size_t output_size;
    int16_t *stereo;
    size_t stereo_size;
    radio_format_t format;
    radio_bitrate_probe_t bitrate;
    uint64_t reported_duration_ns,reported_weighted_kbps_ns,reported_update_ns;
    unsigned reported_kbps;
    unsigned consecutive_errors;
};

radio_codec_t *radio_codec_open(radio_format_t format)
{
    if (format != RADIO_FORMAT_MP3 && format != RADIO_FORMAT_AAC && format != RADIO_FORMAT_TS) return NULL;
    /* Called only on the service's single decoder worker. Keep MP3/AAC and TS
     * registrations for the process lifetime; unregistering could invalidate
     * another audio client. No broad register_default() dependency pull-in. */
    static bool mp3_registered;
    static bool aac_registered;
    static bool ts_registered;
    esp_audio_err_t err;
    if ((format == RADIO_FORMAT_MP3 || format == RADIO_FORMAT_TS) && !mp3_registered) {
        err = esp_mp3_dec_register();
        if (err != ESP_AUDIO_ERR_OK && err != ESP_AUDIO_ERR_ALREADY_EXIST) return NULL;
        mp3_registered = true;
    }
    if ((format == RADIO_FORMAT_AAC || format == RADIO_FORMAT_TS) && !aac_registered) {
        err = esp_aac_dec_register();
        if (err != ESP_AUDIO_ERR_OK && err != ESP_AUDIO_ERR_ALREADY_EXIST) return NULL;
        aac_registered = true;
    }
    if(format==RADIO_FORMAT_TS&&!ts_registered){
        err=esp_ts_dec_register();
        if(err!=ESP_AUDIO_ERR_OK&&err!=ESP_AUDIO_ERR_ALREADY_EXIST)return NULL;
        ts_registered=true;
    }
    radio_codec_t *codec = calloc(1, sizeof(*codec));
    if (!codec) return NULL;
    codec->format=format;codec->bitrate.mp3=format==RADIO_FORMAT_MP3;
    codec->input = malloc(RADIO_CODEC_INPUT_LIMIT);
    codec->output_size = 4096;
    codec->output = malloc(codec->output_size);
    esp_aac_dec_cfg_t aac = ESP_AAC_DEC_CONFIG_DEFAULT();
    aac.aac_plus_enable = true;
    esp_ts_dec_cfg_t ts={.aac_plus_enable=true};
    esp_audio_simple_dec_cfg_t cfg = {
        .dec_type = format == RADIO_FORMAT_TS ? ESP_AUDIO_SIMPLE_DEC_TYPE_TS :
            format == RADIO_FORMAT_MP3 ? ESP_AUDIO_SIMPLE_DEC_TYPE_MP3 : ESP_AUDIO_SIMPLE_DEC_TYPE_AAC,
        .dec_cfg = format == RADIO_FORMAT_TS ? (void *)&ts : format == RADIO_FORMAT_AAC ? (void *)&aac : NULL,
        .cfg_size = format == RADIO_FORMAT_TS ? sizeof(ts) : format == RADIO_FORMAT_AAC ? sizeof(aac) : 0,
        .use_frame_dec = false,
    };
    if (!codec->input || !codec->output ||
        esp_audio_simple_dec_open(&cfg, &codec->decoder) != ESP_AUDIO_ERR_OK) {
        radio_codec_close(codec); return NULL;
    }
    return codec;
}

static radio_stream_result_t emit_pcm(radio_codec_t *codec, size_t bytes,
    radio_pcm_callback_t callback, void *ctx)
{
    esp_audio_simple_dec_info_t info = {0};
    if (esp_audio_simple_dec_get_info(codec->decoder, &info) != ESP_AUDIO_ERR_OK)
        return RADIO_STREAM_DECODE;
    if (info.bits_per_sample != 16 || (info.channel != 1 && info.channel != 2) ||
        info.sample_rate < 8000 || info.sample_rate > 96000 || bytes % (info.channel * 2))
        return RADIO_STREAM_UNSUPPORTED;
    size_t frames = bytes / (info.channel * 2);
    const int16_t *pcm = (const int16_t *)codec->output;
    if (info.channel == 1) {
        size_t needed = frames * 2 * sizeof(int16_t);
        if (needed > RADIO_CODEC_PCM_LIMIT * 2) return RADIO_STREAM_UNSUPPORTED;
        if (codec->stereo_size < needed) {
            int16_t *next = realloc(codec->stereo, needed);
            if (!next) return RADIO_STREAM_NO_MEMORY;
            codec->stereo = next; codec->stereo_size = needed;
        }
        for (size_t i = 0; i < frames; ++i)
            codec->stereo[2 * i] = codec->stereo[2 * i + 1] = pcm[i];
        pcm = codec->stereo;
    }
    unsigned kbps=codec->bitrate.kbps;
    /* Parsed compressed frames are authoritative. Some decoder reports are
     * absent or too small to represent a bitrate in kbit/s. Do not let those
     * erase a valid stream measurement. TS uses the decoder's audio rate,
     * never the container byte count (which may also include video/nulls). */
    if(!kbps && info.bitrate>=1000){
        uint64_t ns=(uint64_t)frames*1000000000/info.sample_rate;
        codec->reported_duration_ns+=ns;
        codec->reported_weighted_kbps_ns+=(uint64_t)info.bitrate*ns/1000;
        codec->reported_update_ns+=ns;
        if(!codec->reported_kbps || codec->reported_update_ns>=RADIO_BITRATE_UPDATE_NS){
            codec->reported_kbps=codec->reported_duration_ns?(unsigned)((codec->reported_weighted_kbps_ns+codec->reported_duration_ns/2)/codec->reported_duration_ns):info.bitrate/1000;
            if(codec->reported_update_ns>=RADIO_BITRATE_UPDATE_NS)codec->reported_update_ns%=RADIO_BITRATE_UPDATE_NS;
        }
        kbps=codec->reported_kbps;
    }
    return callback(ctx, pcm, frames, (int)info.sample_rate, (int)kbps) ?
        RADIO_STREAM_OK : RADIO_STREAM_CANCELLED;
}

radio_stream_result_t radio_codec_feed(radio_codec_t *codec,
    const uint8_t *data, size_t len, radio_pcm_callback_t pcm, void *ctx)
{
    if (!codec || !pcm || (!data && len)) return RADIO_STREAM_INVALID;
    if (len > RADIO_CODEC_INPUT_LIMIT - codec->input_used) return RADIO_STREAM_UNSUPPORTED;
    if(codec->format==RADIO_FORMAT_MP3 || codec->format==RADIO_FORMAT_AAC)
        radio_bitrate_feed(&codec->bitrate,data,len);
    if (len) memcpy(codec->input + codec->input_used, data, len);
    codec->input_used += len;
    size_t off = 0;
    unsigned output_only = 0;
    while (off < codec->input_used) {
        esp_audio_simple_dec_raw_t raw = {
            .buffer = codec->input + off, .len = (uint32_t)(codec->input_used - off),
        };
        esp_audio_simple_dec_out_t out = {
            .buffer = codec->output, .len = (uint32_t)codec->output_size,
        };
        esp_audio_err_t err = esp_audio_simple_dec_process(codec->decoder, &raw, &out);
        if (raw.consumed > raw.len || out.decoded_size > out.len) return RADIO_STREAM_DECODE;
        if (err == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
            if (out.needed_size <= codec->output_size || out.needed_size > RADIO_CODEC_PCM_LIMIT)
                return RADIO_STREAM_UNSUPPORTED;
            uint8_t *next = realloc(codec->output, out.needed_size);
            if (!next) return RADIO_STREAM_NO_MEMORY;
            codec->output = next; codec->output_size = out.needed_size;
            /* The simple decoder's documented example retries the same input
             * on this result; consumed/decoded_size are not committed yet. */
            continue;
        }
        if (err != ESP_AUDIO_ERR_OK && err != ESP_AUDIO_ERR_DATA_LACK && err != ESP_AUDIO_ERR_CONTINUE) {
            if (err == ESP_AUDIO_ERR_MEM_LACK) return RADIO_STREAM_NO_MEMORY;
            if ((codec->format == RADIO_FORMAT_MP3 || codec->format == RADIO_FORMAT_AAC) &&
                ++codec->consecutive_errors <= 16) {
                /* Live streams may join mid-frame or contain occasional corrupt
                 * frames at encoder splices. Resync to the next 0xFF header
                 * instead of tearing down the HTTP connection immediately. */
                off += raw.consumed ? raw.consumed : 1;
                while (off < codec->input_used && codec->input[off] != 0xff) ++off;
                output_only = 0;
                continue;
            }
            return RADIO_STREAM_DECODE;
        }
        off += raw.consumed;
        if (out.decoded_size) {
            codec->consecutive_errors = 0;
            radio_stream_result_t result = emit_pcm(codec, out.decoded_size, pcm, ctx);
            if (result != RADIO_STREAM_OK) return result;
        }
        if (!raw.consumed) {
            if (out.decoded_size) {
                if (++output_only > 64) return RADIO_STREAM_DECODE;
                continue;
            }
            /* Retain an incomplete tail for the next network block. A full
             * bounded input with no forward progress is malformed data. */
            if (codec->input_used - off == RADIO_CODEC_INPUT_LIMIT) return RADIO_STREAM_DECODE;
            break;
        }
        output_only = 0;
    }
    if (off) {
        codec->input_used -= off;
        memmove(codec->input, codec->input + off, codec->input_used);
    }
    return RADIO_STREAM_OK;
}

void radio_codec_close(radio_codec_t *codec)
{
    if (!codec) return;
    if (codec->decoder) esp_audio_simple_dec_close(codec->decoder);
    free(codec->stereo); free(codec->output); free(codec->input); free(codec);
}
