#pragma once
#include <stddef.h>
#include <stdint.h>

/* A single output block, at most 20 ms and never larger than local_buf. */
static inline size_t pcm_fade_frame_limit(int sample_rate)
{
    size_t frames=sample_rate>0?(size_t)sample_rate/50:1;
    if(!frames)frames=1;
    return frames>1024?1024:frames;
}

/* Endpoint-exact linear gain in Q15. Input is interleaved signed stereo. */
static inline void pcm_fade_out_stereo(int16_t *pcm,size_t frames)
{
    for(size_t i=0;i<frames;++i){
        int32_t gain=frames>1?(int32_t)(((frames-1-i)*32768u)/(frames-1)):0;
        pcm[i*2]=(int16_t)((int32_t)pcm[i*2]*gain/32768);
        pcm[i*2+1]=(int16_t)((int32_t)pcm[i*2+1]*gain/32768);
    }
}
