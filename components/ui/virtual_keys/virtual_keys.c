/* virtual_keys.c — 微雪 ESP32-S3-RLCD-4.2 无触摸屏，保留空桩 */
#include "virtual_keys.h"

void virtual_keys_set_enabled(bool en) { (void)en; }
bool virtual_keys_is_enabled(void) { return false; }
void virtual_keys_set_force_hidden(bool fh) { (void)fh; }
void virtual_keys_set_layout(vk_layout_t layout) { (void)layout; }
void virtual_keys_set_hide_selsta(bool h) { (void)h; }
uint8_t virtual_keys_poll(int touch_x, int touch_y, bool touch_down) {
    (void)touch_x; (void)touch_y; (void)touch_down;
    return 0xFF;
}
uint8_t virtual_keys_poll_multi(int x0, int y0, bool d0, int x1, int y1, bool d1) {
    (void)x0; (void)y0; (void)d0; (void)x1; (void)y1; (void)d1;
    return 0xFF;
}
uint8_t virtual_keys_get_joypad(void) { return 0xFF; }
void virtual_keys_draw(st7305_handle_t *lcd) { (void)lcd; }
