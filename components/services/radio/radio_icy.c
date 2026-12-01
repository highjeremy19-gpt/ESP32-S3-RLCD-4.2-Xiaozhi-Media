#include "radio_icy.h"
#include <string.h>

void radio_icy_init(radio_icy_t *icy, uint32_t interval)
{
    memset(icy, 0, sizeof(*icy));
    icy->interval = icy->audio_remaining = interval;
}

/* Keep complete valid UTF-8 codepoints; replace malformed bytes and controls.
 * Metadata comes from an untrusted radio server, not the local font system. */
static void copy_title(char *out, size_t cap, const uint8_t *p, size_t len)
{
    size_t used = 0;
    for (size_t i = 0; i < len && used + 1 < cap;) {
        uint8_t c = p[i];
        size_t width = c < 0x80 ? 1 : c >= 0xc2 && c <= 0xdf ? 2 :
                       c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
        bool valid = width != 0 && i + width <= len;
        for (size_t n = 1; valid && n < width; ++n)
            if ((p[i + n] & 0xc0) != 0x80) valid = false;
        if (valid && width >= 3) {
            uint8_t next = p[i + 1];
            if ((c == 0xe0 && next < 0xa0) || (c == 0xed && next >= 0xa0) ||
                (c == 0xf0 && next < 0x90) || (c == 0xf4 && next >= 0x90)) valid = false;
        }
        if (!valid) { out[used++] = '?'; ++i; continue; }
        if (used + width >= cap) break;
        if (c < 0x20 || c == 0x7f) out[used++] = ' ';
        else { memcpy(out + used, p + i, width); used += width; }
        i += width;
    }
    out[used] = '\0';
}

static void metadata_title(radio_icy_t *icy, const radio_transport_callbacks_t *cb, void *ctx)
{
    icy->metadata[icy->metadata_used] = 0;
    const char *p = strstr((const char *)icy->metadata, "StreamTitle='");
    if (!p || !cb->title) return;
    p += sizeof("StreamTitle='") - 1;
    const char *end = strstr(p, "';");
    if (!end) return;
    char title[RADIO_ICY_TITLE_MAX];
    copy_title(title, sizeof(title), (const uint8_t *)p, (size_t)(end - p));
    cb->title(ctx, title);
}

bool radio_icy_feed(radio_icy_t *icy, const uint8_t *data, size_t len,
    const radio_transport_callbacks_t *cb, void *ctx)
{
    if (!icy || !cb || !cb->audio || (!data && len)) return false;
    while (len) {
        if (cb->cancelled && cb->cancelled(ctx)) return false;
        if (!icy->interval) return cb->audio(ctx, data, len);
        if (icy->audio_remaining) {
            size_t n = len < icy->audio_remaining ? len : icy->audio_remaining;
            if (!cb->audio(ctx, data, n)) return false;
            data += n; len -= n; icy->audio_remaining -= (uint32_t)n;
        } else if (icy->metadata_remaining) {
            size_t n = len < icy->metadata_remaining ? len : icy->metadata_remaining;
            memcpy(icy->metadata + icy->metadata_used, data, n);
            icy->metadata_used += n; icy->metadata_remaining -= n;
            data += n; len -= n;
            if (!icy->metadata_remaining) {
                metadata_title(icy, cb, ctx);
                icy->audio_remaining = icy->interval;
            }
        } else {
            icy->metadata_remaining = (size_t)*data++ * 16;
            icy->metadata_used = 0; --len;
            if (!icy->metadata_remaining) icy->audio_remaining = icy->interval;
        }
    }
    return true;
}
