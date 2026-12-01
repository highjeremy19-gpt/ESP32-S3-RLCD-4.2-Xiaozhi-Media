#pragma once
#include "esp_audio_simple_dec.h"
typedef struct { bool aac_plus_enable; } esp_ts_dec_cfg_t;
int esp_ts_dec_register(void);
