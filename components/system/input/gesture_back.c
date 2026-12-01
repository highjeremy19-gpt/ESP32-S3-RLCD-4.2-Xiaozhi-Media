/* gesture_back.c — 微雪 ESP32-S3-RLCD-4.2 无触摸屏，保留空桩 */
#include "gesture_back.h"
#include "input.h"

bool gesture_back_in_bottom_zone(int sx, int sy) { (void)sx; (void)sy; return false; }
void gesture_back_enable(bool en) { (void)en; }
void gesture_back_on_press(int sx, int sy, uint32_t t_ms) { (void)sx; (void)sy; (void)t_ms; }
void gesture_back_on_move(int sx, int sy, uint32_t t_ms) { (void)sx; (void)sy; (void)t_ms; }
menu_action_t gesture_back_on_release(int sx, int sy, uint32_t t_ms) {
    (void)sx; (void)sy; (void)t_ms;
    return MENU_ACTION_NONE;
}
bool gesture_home_decide(int sx0, int sy0, int cur_x, int cur_y, uint32_t dt_ms) {
    (void)sx0; (void)sy0; (void)cur_x; (void)cur_y; (void)dt_ms;
    return false;
}
