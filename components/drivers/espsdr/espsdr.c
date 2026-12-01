/* espsdr.c — 无触摸板型已裁剪频谱仪，保留空桩 */
#include "espsdr.h"

esp_err_t espsdr_enter(void) { return ESP_ERR_NOT_SUPPORTED; }
void espsdr_exit(void) {}
bool espsdr_ready(void) { return false; }
bool espsdr_nvs_enabled(void) { return false; }
void espsdr_set_enabled(bool en) { (void)en; }
bool espsdr_usable(void) { return false; }
bool espsdr_touch_ok(void) { return false; }
void espsdr_reclaim_boot(bool touch_ok) { (void)touch_ok; }
void espsdr_tune(unsigned mhz) { (void)mhz; }
void espsdr_set_gain(int code) { (void)code; }
int espsdr_gain_max(void) { return 0; }
int espsdr_gain_get(void) { return ESPSDR_GAIN_AUTO; }
unsigned espsdr_rate_msps(unsigned divider) { (void)divider; return 0; }
int espsdr_capture(unsigned n, unsigned divider) { (void)n; (void)divider; return -1; }
const uint32_t *espsdr_raw(void) { return NULL; }
void espsdr_iq(int i, float *out_i, float *out_q) { (void)i; if (out_i) *out_i = 0; if (out_q) *out_q = 0; }
uint32_t espsdr_last_elapsed_us(void) { return 0; }
unsigned espsdr_aperture_words(void) { return 0; }
int espsdr_overrun_word(void) { return -1; }
