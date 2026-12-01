/* svc_quickbar.c — 微雪按键屏无触摸下拉快捷栏，保留空桩（同时省掉 4KB 内部 RAM 的 qb_act 任务） */
#include "os.h"

void os_quickbar_set_platform(const os_platform_ops_t *ops) { (void)ops; }
void os_svc_quickbar_register(void) {}
bool os_quickbar_is_open(void) { return false; }
void os_quickbar_close(void) {}
void os_quickbar_game_frame(st7305_handle_t *lcd) { (void)lcd; }
void os_quickbar_game_tick(void) {}
void os_quickbar_game_draw(st7305_handle_t *lcd) { (void)lcd; }
