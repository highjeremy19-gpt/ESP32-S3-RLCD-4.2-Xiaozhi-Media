#pragma once
#include "radio_transport.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RADIO_ICY_TITLE_MAX 192
typedef struct {
    uint32_t interval;
    uint32_t audio_remaining;
    size_t metadata_remaining;
    size_t metadata_used;
    uint8_t metadata[4080 + 1];
} radio_icy_t;

void radio_icy_init(radio_icy_t *icy, uint32_t interval);
bool radio_icy_feed(radio_icy_t *icy, const uint8_t *data, size_t len,
    const radio_transport_callbacks_t *callbacks, void *ctx);

#ifdef __cplusplus
}
#endif
