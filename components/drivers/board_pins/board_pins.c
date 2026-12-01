/* board_pins.c — 微雪 ESP32-S3-RLCD-4.2 单板引脚表 */
#include "board_pins.h"

static const board_pins_t BP_WEIXUE = {
    .id = BOARD_ID_WEIXUE, .name = "微雪原版",
    .lcd_dc = 5, .lcd_cs = 40, .lcd_sck = 11, .lcd_mosi = 12, .lcd_rst = 41,
    .lcd_freq_mhz = 33,
    .tp_sda = -1, .tp_scl = -1, .tp_int = -1, .tp_rst = -1,
    .btn_pwr = 18, .btn_right = 0, .btn_left = 18,
    .bat_adc_chan = 3,
    .chrg = -1,
    .i2s_mclk = 16, .i2s_bclk = 9, .i2s_ws = 45, .i2s_dout = 8, .i2s_din = 10,
    .codec_sda = 13, .codec_scl = 14, .pa_pin = 46,
    .vib = -1,
    .gps_tx = -1, .gps_rx = -1, .gps_extint = -1,
    .sd_bus = 0, .sd_clk = 38, .sd_cmd = 21, .sd_d0 = 39,
};

void board_pins_set_id(board_id_t id) { (void)id; }
const board_pins_t *board_pins_of(board_id_t id) { (void)id; return &BP_WEIXUE; }
const board_pins_t *board_pins_get(void) { return &BP_WEIXUE; }
bool board_pins_select(board_id_t id) { (void)id; return false; }
uint64_t board_wake_mask(void) { return (1ULL << BP_WEIXUE.btn_left); }
