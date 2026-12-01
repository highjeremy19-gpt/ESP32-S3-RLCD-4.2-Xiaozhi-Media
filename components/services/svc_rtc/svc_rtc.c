/* svc_rtc.c — 微雪 ESP32-S3-RLCD-4.2 无触摸总线 DS3231MZ+，保留空桩 */
#include "svc_rtc.h"

bool svc_rtc_init(void) { return false; }
bool svc_rtc_boot_sync(void) { return false; }
bool svc_rtc_present(void) { return false; }
bool svc_rtc_lost_power(void) { return false; }
bool svc_rtc_read(int64_t *epoch) { (void)epoch; return false; }
bool svc_rtc_write(int64_t epoch) { (void)epoch; return false; }
void svc_rtc_save_now(void) {}
int  svc_rtc_last_drift(void) { return -1; }
bool svc_rtc_dump(uint8_t regs[7], uint8_t *status) { (void)regs; (void)status; return false; }
