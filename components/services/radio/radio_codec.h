#pragma once
#include "radio_transport.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct radio_codec radio_codec_t;
/* PCM is stereo signed 16-bit regardless of source channel count. Callback
 * consumes the complete block or returns false to cancel; it may block on a
 * bounded output ring but must check the service generation while doing so.
 * bitrate_kbps is the audio-duration-weighted average since codec_open,
 * or zero until an encoded frame/valid decoder rate is available. */
typedef bool (*radio_pcm_callback_t)(void *ctx, const int16_t *stereo,
    size_t frames, int sample_rate, int bitrate_kbps);

radio_codec_t *radio_codec_open(radio_format_t format);
/* Feed incrementally (service uses 2 KiB chunks). Pending input plus this block
 * is capped at 16 KiB; output is bounded and malformed/no-progress data fails. */
radio_stream_result_t radio_codec_feed(radio_codec_t *codec,
    const uint8_t *data, size_t len, radio_pcm_callback_t pcm, void *ctx);
void radio_codec_close(radio_codec_t *codec);

#ifdef __cplusplus
}
#endif
