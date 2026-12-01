#ifndef APPS_PAGES_H
#define APPS_PAGES_H

#include <stdbool.h>
#include "os.h"

/* 内置应用页的"注册入口"声明 (V1.2 模块化: 从 os_internal.h 迁到 apps 层).
 * 分层理由: 页面入口点是**应用层内部**的装配细节, os 内核不该知道有哪些应用.
 * 新增应用: 由 tools/new_app.py 自动在此追加一行 + 在 apps_registry.c 调用.
 * 注: os_page_dialog_register 属 os 内核自带弹窗页, 仍在 os_internal.h 声明. */

void os_page_main_register(void);           /* 主菜单桌面 */
void os_page_select_game_register(void);    /* 选择文曲星游戏 */
void os_page_settings_register(void);       /* 设置 */
void os_page_gamepad_register(void);        /* 手柄配置 */
void os_page_games_register(void);          /* 模拟器收纳 */
void os_page_book_register(void);           /* 电子书 */
void os_page_mp3_register(void);
void os_page_radio_register(void);            /* 网络电台 */
void os_page_pomodoro_register(void);       /* 番茄钟 */
void os_page_weather_clock_register(void);  /* 天气时钟 */
void home_desktop_register(void);           /* 首页融合语音服务 */
void os_page_wallpaper_register(void);      /* 壁纸设置 */
void os_page_app_manager_register(void);    /* 应用管家 (应用管理+商店合并) */
void os_page_storage_register(void);        /* 存储管理 */
void os_page_modtool_register(void);        /* 修改机 (内存搜索工具) */
void os_page_wifiprobe_register(void);      /* Wi-Fi 万用表 (扫描/热力图/探针) */
void os_page_fav_register(void);            
void os_page_lua_register(void);            /* Lua single-file app */

/* ★ 连接后自动映射 (C5): 让手柄页 on_enter 直接打开按键映射向导 (任何页面可触发) */
void page_gamepad_request_map_on_enter(void);

void os_page_pal_register(void);             /* 仙剑奇侠传 */
void os_page_alarm_register(void);           /* 闹钟 */
void os_page_memo_register(void);            /* 备忘录 */

#endif /* APPS_PAGES_H */
