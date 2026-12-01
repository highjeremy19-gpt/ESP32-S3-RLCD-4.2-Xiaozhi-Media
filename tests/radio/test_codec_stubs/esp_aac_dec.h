#pragma once
#include <stdbool.h>
typedef struct { int sample_rate; unsigned char channel; unsigned char bits_per_sample; bool no_adts_header; bool aac_plus_enable; } esp_aac_dec_cfg_t;
#define ESP_AAC_DEC_CONFIG_DEFAULT() { .sample_rate = 48000, .channel = 1, .bits_per_sample = 16 }
int esp_aac_dec_register(void);
