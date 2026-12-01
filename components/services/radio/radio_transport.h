#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RADIO_FORMAT_UNKNOWN = 0,
    RADIO_FORMAT_MP3,
    RADIO_FORMAT_AAC,
    RADIO_FORMAT_HLS,
    RADIO_FORMAT_TS,
} radio_format_t;

typedef enum {
    RADIO_STREAM_OK = 0,
    RADIO_STREAM_CANCELLED,
    RADIO_STREAM_NETWORK,
    RADIO_STREAM_HTTP,
    RADIO_STREAM_UNSUPPORTED,
    RADIO_STREAM_NO_MEMORY,
    RADIO_STREAM_DECODE,
    RADIO_STREAM_INVALID,
} radio_stream_result_t;

typedef struct {
    bool (*cancelled)(void *ctx);
    void (*info)(void *ctx, radio_format_t format, int bitrate_kbps);
    /* Must apply bounded backpressure and periodically check cancellation. */
    bool (*audio)(void *ctx, const uint8_t *bytes, size_t len);
    void (*title)(void *ctx, const char *title);
    /* Ordered boundary: discard old compressed input and reset decoder/output before
     * returning true. The fetch worker sends no new bytes until acknowledged. */
    bool (*discontinuity)(void *ctx);
} radio_transport_callbacks_t;

/* Only the calling fetch worker owns HTTP handles. Never close them elsewhere.
 * Open/header operations may block up to their bounded network timeout; old
 * audio output must be invalidated independently by the service on stop. */
radio_stream_result_t radio_transport_run(const char *url,
    const radio_transport_callbacks_t *callbacks, void *ctx);

/* Portable policy helpers, shared with focused host tests. */
bool radio_transport_url_valid(const char *url);
radio_format_t radio_transport_probe(const char *content_type,
    const uint8_t *bytes, size_t len);

#ifdef __cplusplus
}
#endif
