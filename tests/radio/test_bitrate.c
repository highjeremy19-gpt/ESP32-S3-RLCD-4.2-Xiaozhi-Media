#include "radio_bitrate.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static void mp3(unsigned version,unsigned layer,unsigned index,unsigned rate,unsigned expected){
    uint8_t h[]={255,(uint8_t)(0xe1|(version<<3)|(layer<<1)),(uint8_t)((index<<4)|(rate<<2)),0};
    radio_bitrate_frame_t f;assert(radio_bitrate_mp3(h,&f));assert(f.kbps==expected);
}
static void adts(uint8_t *p,size_t n,unsigned sr,unsigned blocks){
    memset(p,0,n);p[0]=255;p[1]=0xf1;p[2]=(uint8_t)(0x40|(sr<<2));p[3]=(uint8_t)(0x80|(n>>11));p[4]=(uint8_t)(n>>3);p[5]=(uint8_t)((n&7)<<5|31);p[6]=(uint8_t)(0xfc|blocks);
}
static void fixture(const char *file,bool mp3,unsigned low,unsigned high){
    FILE *f=fopen(file,"rb");assert(f);radio_bitrate_probe_t a={.mp3=mp3},b={.mp3=mp3};
    uint8_t block[307];size_t n;while((n=fread(block,1,sizeof(block),f))){radio_bitrate_feed(&a,block,n);for(size_t i=0;i<n;++i)radio_bitrate_feed(&b,block+i,1);}fclose(f);
    assert(a.completed>30 && a.completed==b.completed && a.kbps==b.kbps);assert(a.kbps>=low && a.kbps<=high);
}
int main(void){
    mp3(3,3,14,0,448);mp3(3,2,14,0,384);mp3(3,1,9,0,128);
    mp3(2,3,14,0,256);mp3(2,2,1,0,8);mp3(0,1,8,0,64);
    radio_bitrate_frame_t f;uint8_t bad[]={255,0xeb,0x90,0};assert(!radio_bitrate_mp3(bad,&f));
    bad[1]=0xfb;bad[2]=0xf0;assert(!radio_bitrate_mp3(bad,&f));bad[2]=0;assert(!radio_bitrate_mp3(bad,&f));bad[2]=0x9c;assert(!radio_bitrate_mp3(bad,&f));
    uint8_t aac[200];adts(aac,100,4,0);radio_bitrate_probe_t p={0};
    radio_bitrate_feed(&p,aac,6);assert(!p.kbps);radio_bitrate_feed(&p,aac+6,93);assert(!p.kbps);radio_bitrate_feed(&p,aac+99,1);assert(p.kbps==34);
    for(int i=0;i<1299;++i)radio_bitrate_feed(&p,aac,100);
    adts(aac,200,4,0);
    for(int i=0;i<1283;++i)radio_bitrate_feed(&p,aac,200);
    assert(p.kbps==34); /* less than 60 audio seconds: keep the first result */
    for(int i=0;i<17;++i)radio_bitrate_feed(&p,aac,200);
    assert(p.kbps==52); /* first minute: cumulative mean, not latest frame */
    adts(aac,100,4,0);
    for(int i=0;i<2500;++i)radio_bitrate_feed(&p,aac,100);
    assert(p.kbps==52); /* next calculation is still throttled */
    for(int i=0;i<100;++i)radio_bitrate_feed(&p,aac,100);
    assert(p.kbps==43); /* second minute retains the first minute's audio */
    p=(radio_bitrate_probe_t){0};adts(aac,100,4,3);radio_bitrate_feed(&p,aac,100);assert(p.kbps==9);
    adts(aac,100,15,0);assert(!radio_bitrate_adts(aac,&f));aac[2]=0x50;aac[1]=0xf3;assert(!radio_bitrate_adts(aac,&f));
    fixture("tests/radio/fixtures/tone-128.mp3",true,128,128);fixture("tests/radio/fixtures/tone-96.aac",false,80,110);
    puts("bitrate: MPEG versions/layers, ADTS average/rawblocks, split frames, reserved fields, real encoded fixtures PASS");
}
