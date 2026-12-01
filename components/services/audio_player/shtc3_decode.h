#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
// Sensirion SHTC3: CRC-8, polynomial 0x31, initial value 0xff.
static inline uint8_t shtc3_crc(const uint8_t *p,size_t n) {
    uint8_t crc=0xff;
    while(n--) {
        crc^=*p++;
        for(int i=0;i<8;++i) crc=(uint8_t)((crc&0x80)?(crc<<1)^0x31:crc<<1);
    }
    return crc;
}
static inline bool shtc3_decode(const uint8_t raw[6],float *t,float *h) {
    if (!raw || !t || !h || shtc3_crc(raw,2)!=raw[2] || shtc3_crc(raw+3,2)!=raw[5]) return false;
    *t=-45.0f+175.0f*((raw[0]<<8)|raw[1])/65536.0f;
    *h=100.0f*((raw[3]<<8)|raw[4])/65536.0f;
    return true;
}
