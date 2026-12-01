/* hw_cfg.c — 微雪 ESP32-S3-RLCD-4.2 单板硬件配置（无跨板 I2C 探测） */
#include "hw_cfg.h"
#include "board_pins.h"
#include "esp_log.h"
#include "esp_err.h"
#include "nvs_flash.h"
#include "nvs.h"

#define TAG "HW_CFG"
#define NS  "os_hw"

static uint8_t s_det = 0;
static uint8_t s_en  = 0;

static uint8_t cfg_get_u8(const char *k, uint8_t def) {
    nvs_handle_t h; uint8_t v = def;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, k, &v); nvs_close(h); }
    return v;
}
static void cfg_set_u8(const char *k, uint8_t v) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, k, v); nvs_commit(h); nvs_close(h); }
}

int hw_cfg_init(void) {
    board_pins_set_id(BOARD_ID_WEIXUE);
    s_det = (uint8_t)((1u << HW_AUDIO) | (1u << HW_SD) | (1u << HW_BATTERY));
    uint8_t ver = cfg_get_u8("cfg_ver", 0);
    if (ver != HWCFG_VER) {
        s_en = s_det;
        cfg_set_u8("cfg_ver", HWCFG_VER);
        cfg_set_u8("board_id", HW_BOARD_WEIXUE);
        cfg_set_u8("det_mask", s_det);
        cfg_set_u8("en_mask", s_en);
    } else {
        s_en = (uint8_t)(cfg_get_u8("en_mask", s_det) & s_det);
        s_en |= (uint8_t)((1u << HW_SD) | (1u << HW_BATTERY));
    }
    ESP_LOGI(TAG, "单板固定: 微雪原版 (ESP32-S3-RLCD-4.2), det=0x%02X en=0x%02X", s_det, s_en);
    return HW_BOARD_WEIXUE;
}

int hw_cfg_board_id(void) { return HW_BOARD_WEIXUE; }
const char *hw_cfg_board_name(void) { return "微雪原版"; }
uint8_t hw_cfg_det_mask(void) { return s_det; }
uint8_t hw_cfg_en_mask(void)  { return s_en; }
bool hw_cfg_detected(hw_id_t id) { return (id < HW_COUNT) && ((s_det >> id) & 1u); }
bool hw_cfg_enabled(hw_id_t id)  { return (id < HW_COUNT) && ((s_en  >> id) & 1u); }
void hw_cfg_set_enabled(hw_id_t id, bool on) {
    if (id >= HW_COUNT || !hw_cfg_detected(id)) return;
    if (on) s_en |= (uint8_t)(1u << id);
    else    s_en &= (uint8_t)~(1u << id);
    cfg_set_u8("en_mask", s_en);
}
void hw_cfg_rescan(void) { hw_cfg_init(); }
void hw_cfg_set_board(int id) { (void)id; }
void hw_cfg_note_rtc(bool present) { (void)present; }
bool hw_cfg_gps_probed(void) { return true; }
void hw_cfg_set_gps_present(bool present) { (void)present; }
void hw_cfg_gps_invalidate(void) {}
bool hw_cfg_board_forced(void) { return true; }
bool hw_cfg_identify_failed(void) { return false; }
bool hw_cfg_touch_missing(void) { return false; }
void hw_cfg_touch_commit(bool present) { (void)present; }
void hw_cfg_touch_mark_missing(void) {}
int  hw_cfg_probe_fingerprint(int which) { (void)which; return 0; }
void hw_cfg_adapt_commit(int which) { (void)which; }
void hw_cfg_board_apply(void) { board_pins_set_id(BOARD_ID_WEIXUE); }
