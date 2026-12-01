/* gps_nmea.c — 微雪 ESP32-S3-RLCD-4.2 无 GPS 模块，保留空桩 */
#include "gps_nmea.h"
#include <string.h>

void gps_nmea_reset(void) {}
void gps_nmea_feed(const uint8_t *buf, size_t len) { (void)buf; (void)len; }
bool gps_nmea_get(gps_fix_t *out) { if (out) memset(out, 0, sizeof(*out)); return false; }
int  gps_nmea_sats(gps_sat_t *out, int max) { (void)out; (void)max; return 0; }
void gps_nmea_demo(bool on) { (void)on; }
bool gps_nmea_is_demo(void) { return false; }
esp_err_t gps_service_start(void) { return ESP_ERR_NOT_SUPPORTED; }
void gps_service_stop(void) {}
bool gps_service_is_running(void) { return false; }
