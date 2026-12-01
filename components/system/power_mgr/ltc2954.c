/* ltc2954.c — 微雪 ESP32-S3-RLCD-4.2 无 LTC2954 硬件断电芯片，保留空桩 */
#include "ltc2954.h"

esp_err_t ltc2954_init(void) { return ESP_ERR_NOT_SUPPORTED; }
bool ltc2954_is_hw_available(void) { return false; }
bool ltc2954_is_enabled(void) { return false; }
void ltc2954_set_enabled(bool en) { (void)en; }
void ltc2954_autoconf_from_rtc(void) {}
void ltc2954_force_cut_once(void) {}
bool ltc2954_is_cut_requested(void) { return false; }
void ltc2954_power_cut(void) {}
