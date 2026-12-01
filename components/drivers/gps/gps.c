/* gps.c — 微雪 ESP32-S3-RLCD-4.2 无 GPS 模块，保留空桩 */
#include "gps.h"

static const gps_config_t s_gps_stub_cfg = {
    .uart_num = 1, .pin_tx = -1, .pin_rx = -1, .pin_extint = -1, .baud = 9600, .drive_extint = false
};

const gps_config_t *gps_default_config(void) { return &s_gps_stub_cfg; }
esp_err_t gps_init(const gps_config_t *cfg) { (void)cfg; return ESP_ERR_NOT_SUPPORTED; }
bool gps_is_ready(void) { return false; }
bool gps_module_absent(void) { return true; }
uint32_t gps_baud(void) { return 0; }
gps_power_state_t gps_power_state(void) { return GPS_POWER_UNKNOWN; }
esp_err_t gps_send_ubx(uint8_t cls, uint8_t id, const uint8_t *payload, uint16_t len) {
    (void)cls; (void)id; (void)payload; (void)len; return ESP_ERR_NOT_SUPPORTED;
}
int gps_read(uint8_t *buf, size_t max_len, uint32_t timeout_ms) {
    (void)buf; (void)max_len; (void)timeout_ms; return -1;
}
esp_err_t gps_sleep(void) { return ESP_OK; }
esp_err_t gps_wakeup(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t gps_release(void) { return ESP_OK; }
esp_err_t gps_boot_park(void) { return ESP_OK; }
void gps_tx_hold_high(void) {}
bool gps_sleep_verified(void) { return true; }
bool gps_seen_valid_frame(void) { return false; }
gps_sm_t gps_sleep_state(void) { return GPS_SM_IDLE; }
bool gps_is_busy(void) { return false; }
void gps_diag(void) {}
void gps_probe_bauds(void) {}
