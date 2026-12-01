#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

/* Whole-glyph scrolling: hold the first/last window, advance every 500 ms. */
typedef struct {
    size_t offset;
    uint32_t last_ms;
    uint32_t delay_ms;
} text_marquee_t;

static inline size_t text_marquee_char_bytes(const char *s) {
    unsigned char c=(unsigned char)*s;
    size_t n=c<0x80?1:c<0xe0?2:c<0xf0?3:4;
    for (size_t i=1;i<n;++i)
        if (!s[i] || ((unsigned char)s[i]&0xc0)!=0x80) return 1;
    return n;
}

static inline void text_marquee_reset(text_marquee_t *s,uint32_t now) {
    s->offset=0;s->last_ms=now;s->delay_ms=1200;
}

static inline bool text_marquee_tick(text_marquee_t *s,const char *text,int max_w,
                                     int (*width)(const char *),uint32_t now) {
    if (max_w<=0 || width(text)<=max_w) return false;
    if ((uint32_t)(now-s->last_ms)<s->delay_ms) return false;
    if (width(text+s->offset)<=max_w) {
        s->offset=0;s->delay_ms=1200;
    } else {
        s->offset+=text_marquee_char_bytes(text+s->offset);
        s->delay_ms=width(text+s->offset)<=max_w?1200:500;
    }
    s->last_ms=now;
    return true;
}

static inline void text_marquee_window(const text_marquee_t *s,const char *text,int max_w,
                                        int (*width)(const char *),char *out,size_t cap) {
    if (!cap) return;
    const char *p=text+s->offset;
    size_t used=0;
    out[0]='\0';
    while (*p) {
        size_t n=text_marquee_char_bytes(p);
        if (used+n>=cap) break;
        memcpy(out+used,p,n);out[used+n]='\0';
        if (width(out)>max_w) {out[used]='\0';break;}
        used+=n;p+=n;
    }
}
