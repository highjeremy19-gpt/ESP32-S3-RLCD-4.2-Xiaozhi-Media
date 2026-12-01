/* touch_panel.c — 微雪 ESP32-S3-RLCD-4.2 无触摸屏，保留空桩 */
#include "touch_panel.h"

void touch_panel_set_pins(const tp_pins_t *pins) { (void)pins; }
tp_chip_t touch_panel_init(void) { return TP_CHIP_NONE; }
bool touch_panel_read(tp_point_t *pt) {
    if (pt) { pt->pressed = false; pt->x = 0; pt->y = 0; }
    return false;
}
bool touch_panel_read_points(tp_point_t pts[TP_MAX_POINTS], int *count) {
    (void)pts;
    if (count) *count = 0;
    return false;
}
void touch_panel_deinit(void) {}
void touch_panel_recover(void) {}
void touch_panel_power_down(void) {}
tp_chip_t touch_panel_get_chip(void) { return TP_CHIP_NONE; }
bool touch_panel_is_present(void) { return false; }
uint8_t touch_panel_get_ft_axis(void) { return 0; }
void touch_panel_set_ft_axis(uint8_t v) { (void)v; }
uint32_t touch_panel_bus_gen(void) { return 0; }
void touch_panel_sleep(void) {}
void touch_panel_get_resolution(int *max_x, int *max_y) {
    if (max_x) *max_x = TP_DEFAULT_RES_X;
    if (max_y) *max_y = TP_DEFAULT_RES_Y;
}
void touch_panel_debug_dump(void) {}
