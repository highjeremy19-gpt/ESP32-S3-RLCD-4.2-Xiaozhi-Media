#include "music_metadata.h"
#include "music_control.h"
#include <string.h>

static void copy_text(char *out, size_t cap, const char *text) {
    size_t n = strlen(text);
    if (n >= cap) {
        n = cap - 1;
        while (n && ((unsigned char)text[n] & 0xc0) == 0x80) --n;
    }
    memcpy(out, text, n); out[n] = 0;
}

static uint32_t number(const unsigned char *p, int bytes, int sync) {
    uint32_t n = 0;
    for (int i = 0; i < bytes; ++i) n = (n << (sync ? 7 : 8)) | p[i];
    return n;
}
static int synchsafe(const unsigned char *p) {
    return !((p[0] | p[1] | p[2] | p[3]) & 0x80);
}
static size_t put_utf8(char *out, size_t pos, size_t cap, uint32_t c) {
    unsigned char b[4]; size_t n;
    if (c < 0x80) { b[0] = c; n = 1; }
    else if (c < 0x800) { b[0] = 0xc0 | (c >> 6); b[1] = 0x80 | (c & 63); n = 2; }
    else if (c < 0x10000) { b[0] = 0xe0 | (c >> 12); b[1] = 0x80 | ((c >> 6) & 63); b[2] = 0x80 | (c & 63); n = 3; }
    else { b[0] = 0xf0 | (c >> 18); b[1] = 0x80 | ((c >> 12) & 63); b[2] = 0x80 | ((c >> 6) & 63); b[3] = 0x80 | (c & 63); n = 4; }
    if (pos + n >= cap) return pos;
    memcpy(out + pos, b, n); return pos + n;
}
static void decode(const unsigned char *p, size_t n, char *out, size_t cap) {
    if (!n) return;
    int enc = *p++; --n;
    char text[512]; size_t pos = 0;
    /* Legacy Chinese tags often put GBK bytes in an encoding-0 frame.
     * Latin-1 conversion turns them into invisible characters in our font.
     * Accept ASCII or valid UTF-8 here; otherwise retain the filename fallback
     * instead of guessing a code page and replacing a readable title. */
    if (enc == 0) enc = 3;
    if (enc == 3) {
        /* Validate UTF-8 and retain only complete code points. */
        for (size_t i = 0; i < n && p[i];) {
            unsigned c = p[i++]; int more = 0; uint32_t min = 0;
            if (c >= 0xc2 && c <= 0xdf) { c &= 31; more = 1; min = 0x80; }
            else if (c >= 0xe0 && c <= 0xef) { c &= 15; more = 2; min = 0x800; }
            else if (c >= 0xf0 && c <= 0xf4) { c &= 7; more = 3; min = 0x10000; }
            else if (c >= 0x80) return;
            if (i + more > n) break;
            for (int j = 0; j < more; ++j) { if ((p[i] & 0xc0) != 0x80) return; c = (c << 6) | (p[i++] & 63); }
            if (c < min || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) return;
            pos = put_utf8(text, pos, sizeof(text), c);
        }
    } else if (enc == 1 || enc == 2) {
        int le = 0;
        if (enc == 1) {
            if (n < 2) return;
            if (p[0] == 0xff && p[1] == 0xfe) le = 1;
            else if (!(p[0] == 0xfe && p[1] == 0xff)) return;
            p += 2; n -= 2;
        }
        for (size_t i = 0; i + 1 < n; i += 2) {
            uint32_t c = le ? p[i] | (p[i+1] << 8) : (p[i] << 8) | p[i+1];
            if (!c) break;
            if (c >= 0xd800 && c <= 0xdbff) {
                if (i + 3 >= n) break;
                uint32_t low = le ? p[i+2] | (p[i+3] << 8) : (p[i+2] << 8) | p[i+3];
                if (low < 0xdc00 || low > 0xdfff) return;
                c = 0x10000 + ((c - 0xd800) << 10) + low - 0xdc00; i += 2;
            } else if (c >= 0xdc00 && c <= 0xdfff) return;
            pos = put_utf8(text, pos, sizeof(text), c);
        }
    } else return;
    text[pos] = 0;
    char *start = text;
    while (music_is_space(*start)) ++start;
    size_t len = strlen(start);
    while (len && music_is_space(start[len-1])) start[--len] = 0;
    if (*start) copy_text(out, cap, start);
}

void music_track_read(music_track_t *t, FILE *file, const char *filename) {
    memset(t, 0, sizeof(*t));
    copy_text(t->filename, sizeof(t->filename), filename);
    char fallback[128];
    music_normalize_title(filename, fallback, sizeof(fallback));
    copy_text(t->title, sizeof(t->title), fallback);
    char *sep = strstr(t->title, " - ");
    if (sep) { *sep = 0; copy_text(t->artist, sizeof(t->artist), t->title); memmove(t->title, sep + 3, strlen(sep + 3) + 1); }
    if (!file || fseek(file, 0, SEEK_END)) return;
    long length = ftell(file);
    unsigned char h[10];
    if (fseek(file, 0, SEEK_SET) || fread(h, 1, 10, file) != 10 || memcmp(h, "ID3", 3) ||
        h[3] < 2 || h[3] > 4 || !synchsafe(h+6)) return;
    int v = h[3];
    int global_unsync = h[5] & 0x80;
    /* Compressed v2.2 and globally unsynchronised v2.2/3 need stream decoding. */
    if ((v < 4 && (h[5] & 0x80)) || (v == 2 && (h[5] & 0x40))) return;
    long end = 10L + number(h+6,4,1), pos = 10;
    if (length < end) return;
    if (v >= 3 && (h[5] & 0x40)) {
        unsigned char ext[4];
        if (fread(ext,1,4,file) != 4 || (v == 4 && !synchsafe(ext))) return;
        uint32_t size = number(ext,4,v == 4);
        if (size < 6u) return;
        pos += size + (v == 3 ? 4 : 0);
    }
    for (int frames = 0; frames < 256 && pos < end; ++frames) {
        int hs = v == 2 ? 6 : 10;
        if (end - pos < hs || fseek(file,pos,SEEK_SET) || fread(h,1,hs,file) != (size_t)hs || !h[0]) break;
        int idlen = v == 2 ? 3 : 4;
        if (v == 4 && !synchsafe(h+4)) break;
        uint32_t size = number(h+idlen,v == 2 ? 3 : 4,v == 4);
        if (!size || size > (uint32_t)(end - pos - hs)) break;
        char *dst = NULL; size_t cap = 0;
        if (!memcmp(h,v == 2 ? "TT2" : "TIT2",idlen)) { dst=t->title; cap=sizeof(t->title); }
        else if (!memcmp(h,v == 2 ? "TP1" : "TPE1",idlen)) { dst=t->artist; cap=sizeof(t->artist); }
        else if (!memcmp(h,v == 2 ? "TAL" : "TALB",idlen)) { dst=t->album; cap=sizeof(t->album); }
        int unsupported = v == 3 ? (h[9] & 0xe0) : v == 4 ? (h[9] & 0x4d) : 0;
        if (dst && !unsupported) {
            unsigned char buf[512]; size_t n = size < sizeof(buf) ? size : sizeof(buf);
            if (fread(buf,1,n,file) == n) {
                if (v == 4 && ((h[9] & 2) || global_unsync)) {
                    size_t w = 0;
                    for (size_t r = 0; r < n; ++r) { buf[w++] = buf[r]; if (buf[r] == 0xff && r+1 < n && buf[r+1] == 0) ++r; }
                    n = w;
                }
                decode(buf,n,dst,cap);
            }
        }
        pos += hs + size;
    }
}

static int score(const music_track_t *t, const char *q) {
    if (music_eq_ci(t->title,q)) return 3;
    char combined[192];
    snprintf(combined,sizeof(combined),"%s的%s",t->artist,t->title);
    if (*t->artist && music_eq_ci(combined,q)) return 2;
    char tokens[128]; copy_text(tokens,sizeof(tokens),q);
    int any = 0;
    for (char *p = tokens; *p;) {
        while (music_is_space(*p)) ++p;
        if (!*p) break;
        char *token=p; while (*p && !music_is_space(*p)) ++p;
        if (*p) *p++=0;
        if (!music_contains_ci(t->title,token) && !music_contains_ci(t->artist,token) && !music_contains_ci(t->album,token)) return 0;
        any=1;
    }
    return any;
}
int music_find_tracks(const music_track_t *tracks, int count, const char *query, int *out, int cap) {
    if (!tracks || !query) return 0;
    char q[128]; music_normalize_title(query,q,sizeof(q));
    if (!*q) return 0;
    int best=0, matches=0;
    if (count > MUSIC_TRACK_LIMIT) count=MUSIC_TRACK_LIMIT;
    for (int i=0; i<count; ++i) {
        int s=score(&tracks[i],q);
        if (!s || s < best) continue;
        if (s > best) { best=s; matches=0; }
        if (out && matches < cap) out[matches]=i;
        ++matches;
    }
    return matches;
}
void music_track_label(const music_track_t *t, char *out, size_t cap) {
    char label[164];
    snprintf(label,sizeof(label),"%s%s%s",t->title,*t->artist ? " - " : "",t->artist);
    if (cap) copy_text(out,cap,label);
}
