#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define RADIO_BITRATE_UPDATE_NS UINT64_C(60000000000)

typedef struct {
    size_t bytes;
    unsigned rate,samples,kbps;
} radio_bitrate_frame_t;

static inline bool radio_bitrate_mp3(const uint8_t *h,radio_bitrate_frame_t *f)
{
    static const uint16_t table[2][3][15]={
        {{0,8,16,24,32,40,48,56,64,80,96,112,128,144,160},
         {0,8,16,24,32,40,48,56,64,80,96,112,128,144,160},
         {0,32,48,56,64,80,96,112,128,144,160,176,192,224,256}},
        {{0,32,40,48,56,64,80,96,112,128,160,192,224,256,320},
         {0,32,48,56,64,80,96,112,128,160,192,224,256,320,384},
         {0,32,64,96,128,160,192,224,256,288,320,352,384,416,448}}
    };
    static const unsigned rates[]={44100,48000,32000};
    unsigned version=(h[1]>>3)&3,layer=(h[1]>>1)&3,index=h[2]>>4,sr=(h[2]>>2)&3;
    if(h[0]!=255 || (h[1]&0xe0)!=0xe0 || version==1 || !layer || !index || index==15 || sr==3 || (h[3]&3)==2)return false;
    f->rate=rates[sr]>>(version==3?0:version==2?1:2);
    f->kbps=table[version==3][layer-1][index];
    unsigned padding=(h[2]>>1)&1;
    f->samples=layer==3?384:layer==1&&version!=3?576:1152;
    f->bytes=layer==3?(12*f->kbps*1000/f->rate+padding)*4:
        (layer==1&&version!=3?72:144)*f->kbps*1000/f->rate+padding;
    return f->bytes>=4;
}

static inline bool radio_bitrate_adts(const uint8_t *h,radio_bitrate_frame_t *f)
{
    static const unsigned rates[]={96000,88200,64000,48000,44100,32000,24000,22050,16000,12000,11025,8000,7350};
    unsigned sr=(h[2]>>2)&15;
    if(h[0]!=255 || (h[1]&0xf6)!=0xf0 || sr>=13 || ((h[1]&8) && (h[2]>>6)==3))return false;
    f->bytes=((size_t)(h[3]&3)<<11)|((size_t)h[4]<<3)|(h[5]>>5);
    if(f->bytes<((h[1]&1)?7u:9u))return false;
    f->rate=rates[sr];f->samples=1024*((h[6]&3)+1);f->kbps=0;
    return true;
}

/* Only elementary MP3 or AAC/ADTS bytes may enter this probe. Never pass
 * TS/container bytes, HTTP chunk framing, ICY metadata or network byte counts.
 * It buffers at most seven header bytes and skips the complete frame payload.
 * Each complete frame contributes to the duration-weighted session average.
 * Publish the first frame immediately, then recalculate once per audio minute.
 * Wall-clock gaps, pauses and download bursts do not affect the result. */
typedef struct {
    bool mp3;
    uint8_t header[7];size_t used,remaining;
    radio_bitrate_frame_t frame;
    uint64_t duration_ns,weighted_kbps_ns,update_ns;
    unsigned kbps,completed;
} radio_bitrate_probe_t;

static inline void radio_bitrate_complete(radio_bitrate_probe_t *p)
{
    uint64_t ns=(uint64_t)p->frame.samples*1000000000/p->frame.rate;
    /* ADTS overhead is part of the encoded audio frame size. MP3 uses its
     * exact declared rate, avoiding padding-slot rounding artifacts. */
    uint64_t weighted=p->mp3?(uint64_t)p->frame.kbps*ns:(uint64_t)p->frame.bytes*8*1000000;
    ++p->completed;p->duration_ns+=ns;p->weighted_kbps_ns+=weighted;
    p->update_ns+=ns;
    if(!p->kbps || p->update_ns>=RADIO_BITRATE_UPDATE_NS){
        p->kbps=(unsigned)((p->weighted_kbps_ns+p->duration_ns/2)/p->duration_ns);
        if(p->update_ns>=RADIO_BITRATE_UPDATE_NS)p->update_ns%=RADIO_BITRATE_UPDATE_NS;
    }
}

static inline void radio_bitrate_feed(radio_bitrate_probe_t *p,const uint8_t *bytes,size_t length)
{
    size_t needed=p->mp3?4:7;
    while(length){
        if(p->remaining){
            size_t take=length<p->remaining?length:p->remaining;
            p->remaining-=take;bytes+=take;length-=take;
            if(!p->remaining)radio_bitrate_complete(p);
            continue;
        }
        p->header[p->used++]=*bytes++;--length;
        if(p->used<needed)continue;
        bool valid=p->mp3?radio_bitrate_mp3(p->header,&p->frame):radio_bitrate_adts(p->header,&p->frame);
        if(!valid){memmove(p->header,p->header+1,--p->used);continue;}
        p->used=0;p->remaining=p->frame.bytes-needed;
        if(!p->remaining)radio_bitrate_complete(p);
    }
}
