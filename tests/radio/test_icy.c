#include "radio_icy.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t audio[1024];
static size_t audio_len;
static char title[192];
static bool cancel;
static bool cancelled(void *ctx) { (void)ctx; return cancel; }
static bool emit_audio(void *ctx, const uint8_t *p, size_t n) {
    (void)ctx; assert(audio_len + n <= sizeof(audio));
    memcpy(audio + audio_len, p, n); audio_len += n; return true;
}
static void emit_title(void *ctx, const char *s) {
    (void)ctx; snprintf(title, sizeof(title), "%s", s);
}

int main(void) {
    const radio_transport_callbacks_t callbacks = {
        .cancelled = cancelled, .audio = emit_audio, .title = emit_title,
    };
    uint8_t source[64] = {'a', 'b', 'c', 2};
    memcpy(source + 4, "StreamTitle='Hello';", 20);
    memcpy(source + 36, "def", 3); source[39] = 0;
    memcpy(source + 40, "ghi", 3);
    for (size_t chunk = 1; chunk < 44; ++chunk) {
        radio_icy_t icy;
        radio_icy_init(&icy, 3); audio_len = 0; title[0] = 0;
        for (size_t off = 0; off < 43;) {
            size_t n = 43 - off; if (n > chunk) n = chunk;
            assert(radio_icy_feed(&icy, source + off, n, &callbacks, NULL)); off += n;
        }
        assert(audio_len == 9 && memcmp(audio, "abcdefghi", 9) == 0);
        assert(strcmp(title, "Hello") == 0);
    }
    radio_icy_t icy; radio_icy_init(&icy, 0); audio_len = 0;
    assert(radio_icy_feed(&icy, (const uint8_t *)"1234", 4, &callbacks, NULL));
    assert(audio_len == 4);
    /* Long Chinese titles must end at a full UTF-8 character boundary. */
    uint8_t utf8[1 + 1 + 208 + 1] = {0};
    utf8[0] = 'a'; utf8[1] = 13;
    memcpy(utf8 + 2, "StreamTitle='", 13);
    for (size_t i = 0; i < 64; ++i) memcpy(utf8 + 15 + i * 3, "\xe4\xb8\xad", 3);
    memcpy(utf8 + 207, "';", 2); utf8[210] = 'b';
    radio_icy_init(&icy, 1); audio_len = 0; title[0] = 0;
    assert(radio_icy_feed(&icy, utf8, sizeof(utf8), &callbacks, NULL));
    assert(audio_len == 2 && strlen(title) == 189);
    assert((unsigned char)title[188] == 0xad);
    cancel = true;
    assert(!radio_icy_feed(&icy, (const uint8_t *)"x", 1, &callbacks, NULL));
    puts("radio ICY chunk-boundary/cancellation tests passed");
    return 0;
}
