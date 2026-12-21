/**
 * apps_registry.c — 内置应用装配层 (V1.2 从 os/kernel/os_pages.c 拆出).
 *
 * 职责: ① 注册全部内置应用页模块 (apps/pages 下每个页面一个 .c)
 *       ② 登记内置应用表 s_builtin_apps[] (主菜单/应用中心共用)
 *
 * 分层: apps 是 L4 应用层, 只依赖 os 内核契约 (os.h/os_internal.h) 与 ui_common.
 *       反向依赖被禁止 —— os 不再 REQUIRE apps; 由 main 在 os_init() 后调 apps_register_all().
 * 迁移规则: 新增/迁移一个应用页, 只需 ①在此加一行 register ②在应用表加一条.
 */
#include "os.h"
#include "esp_log.h"          /* 启动自检日志 (ESP_LOGE/ESP_LOGI) */
#include "esp_timer.h"        /* 启动分段计时 (BOOTREG) */
#include "os_internal.h"      /* os 内核内部 (含 dialog 页注册) */
#include "apps_pages.h"        /* L4 应用页注册入口声明 (本层) */
#include "am_internal.h"       /* 崩溃定位探针 lua_probe_boot_report() */
#include "icons_main_enum.h"

/* ========== 内置应用表 (主菜单/应用管家共用) ==========
 * 顺序即主菜单图标顺序. icon_idx = main_icons[] 下标, 现为语义化 ICON_* 枚举 (icons_main_enum.h).
 * id 全局唯一; cat = 应用管家子分类, NULL=不归类.
 * cat = 应用管家/商店 子分类: "游戏"/"程序"/"网络"/"运维"/"手册"/"学习", NULL=不归类. */
static const os_app_t s_builtin_apps[] = {
    { .id="weather_clock", .label="天气时钟", .icon_idx=ICON_WEATHER_CLOCK, .page=OS_PAGE_WEATHER_CLOCK, .hidden=false, .cat="程序" },
    { .id="weather_todo", .label="天气-待办", .icon_idx=ICON_MEMO, .page=OS_PAGE_WEATHER_TODO, .hidden=false, .cat="程序" },
    { .id="radio", .label="网络电台", .icon_idx=ICON_MP3, .page=OS_PAGE_RADIO, .hidden=false, .cat="网络" },
    { .id="book",    .label="\xe9\x98\x85\xe8\xaf\xbb\xe5\x99\xa8",             .icon_idx=ICON_BOOK,  .page=OS_PAGE_BOOK,        .cat="\xe5\xad\xa6\xe4\xb9\xa0" }, /* 阅读器 学习 */
    { .id="mp3",     .label="\xe9\x9f\xb3\xe4\xb9\x90",             .icon_idx=ICON_MP3,  .page=OS_PAGE_MP3_PLAYER,  .cat="\xe7\xa8\x8b\xe5\xba\x8f" }, /* 音乐 程序 */
    { .id="gamepad", .label="\xe6\x89\x8b\xe6\x9f\x84",             .icon_idx=ICON_GAMEPAD,  .page=OS_PAGE_GAMEPAD,     .cat="\xe7\xb3\xbb\xe7\xbb\x9f" }, /* 手柄 系统 */
    { .id="games", .label="游戏", .icon_idx=ICON_GAMES, .page=OS_PAGE_GAMES, .hidden=false, .cat="游戏" },
    { .id="settings",.label="\xe8\xae\xbe\xe7\xbd\xae",             .icon_idx=ICON_SETTINGS,  .page=OS_PAGE_SETTINGS,    .cat="\xe7\xb3\xbb\xe7\xbb\x9f" }, /* 设置 系统 */
    { .id="alarm", .label="闹钟", .icon_idx=ICON_ALARM, .page=OS_PAGE_ALARM, .hidden=false, .cat="程序" },
    { .id="memo",  .label="备忘录", .icon_idx=ICON_MEMO, .page=OS_PAGE_MEMO, .hidden=false, .cat="程序" }, /* 2026-12-17: 默认显示, 手机网页写备忘录要从这里进 */
    { .id="xiaozhi", .label="小智助手", .icon_idx=ICON_XIAOZHI, .page=OS_PAGE_MAIN, .hidden=false, .cat="程序" }, /* 独立入口: 进桌面并唤起语音监听 (web 端经 REM_VOICE) */
    { .id="storage", .label="\xe5\xad\x98\xe5\x82\xa8",             .icon_idx=ICON_STORAGE,  .page=OS_PAGE_STORAGE,     .hidden=true, .cat="\xe7\xa8\x8b\xe5\xba\x8f" }, /* 存储 程序 (已由闹钟替换首页位) */
    /* User-requested first-level launcher entry; no App Center setup needed. */
    { .id="bbk",     .label="\xe6\xad\xa5\xe6\xad\xa5\xe9\xab\x98", .icon_idx=ICON_BBK, .page=OS_PAGE_SELECT_GAME, .hidden=true, .cat="\xe5\xad\xa6\xe4\xb9\xa0" }, /* 步步高：从游戏收纳进入 */
    { .id="wallpaper", .label="壁纸", .icon_idx=ICON_WALLPAPER, .page=OS_PAGE_WALLPAPER, .hidden=true, .reveal=true, .cat="系统" },
    { .id="app_mgr", .label="\xe5\xba\x94\xe7\x94\xa8\xe4\xb8\xad\xe5\xbf\x83", .icon_idx=ICON_APP_MGR, .page=OS_PAGE_APP_MANAGER, .hidden=true, .reveal=true }, /* 应用中心 */
    { .id="pomodoro",  .label="番茄钟",   .icon_idx=ICON_POMODORO,  .page=OS_PAGE_POMODORO,  .hidden=true, .reveal=true, .cat="程序" }, /* 番茄钟 (隐藏应用) */
    { .id="wifiprobe", .label="无线探测", .icon_idx=ICON_WIFIPROBE, .page=OS_PAGE_WIFIPROBE, .hidden=true, .cat="运维" }, /* 无线探测 运维 */
    /* WiFi键盘 无独立入口: 仅由 设置→无线连接→连接WiFi→选网 后预填 SSID、只输密码 */
    /* 隐藏的引擎 (从「游戏」收纳进入，不随「显示隐藏应用」展开到桌面) */
    { .id="gb",      .label="GB",    .icon_idx=ICON_GB,  .page=OS_PAGE_GB_GAME,       .hidden=true, .cat="\xe6\xb8\xb8\xe6\x88\x8f" }, /* GB 游戏 */
    { .id="gbc",     .label="GBC",   .icon_idx=ICON_GBC, .page=OS_PAGE_GBC_GAME,      .hidden=true, .cat="\xe6\xb8\xb8\xe6\x88\x8f" }, /* GBC 游戏 */
    { .id="nes",     .label="NES",   .icon_idx=ICON_NES, .page=OS_PAGE_NES_GAME,      .hidden=true, .cat="\xe6\xb8\xb8\xe6\x88\x8f" }, /* NES 游戏 */
#if LINTOS_ENABLE_MD
    { .id="md",      .label="MD",    .icon_idx=ICON_MD, .page=OS_PAGE_MD_GAME,       .hidden=true, .cat="\xe6\xb8\xb8\xe6\x88\x8f" }, /* MD/Genesis 游戏 (Gwenesis) */
#endif

#if LINTOS_ENABLE_SMS
    { .id="sms",     .label="SMS",   .icon_idx=ICON_SMS, .page=OS_PAGE_SMS_GAME,      .hidden=true, .cat="\xe6\xb8\xb8\xe6\x88\x8f" }, /* SMS/GG 游戏 (SMSPlus, 独立图标 index37) */
#endif


#if LINTOS_ENABLE_LAVAX
    { .id="lavax",   .label="\xe6\x96\x87\xe6\x9b\xb2\xe6\x98\x9f", .icon_idx=ICON_WQX, .page=OS_PAGE_WQX,    .hidden=true, .cat="\xe6\xb8\xb8\xe6\x88\x8f" }, /* 文曲星 游戏 */
#endif

    { .id="vpet",    .label="\xe6\x9a\xb4\xe9\xbe\x99\xe6\x9c\xba", .icon_idx=ICON_VPET, .page=OS_PAGE_VPET,   .hidden=true, .cat="\xe6\xb8\xb8\xe6\x88\x8f" }, /* 暴龙机 游戏 (暴龙机图标) */
    /* ★ 2026-10-24 linit 删: 诺亚舟 9288T / NPE 引擎整块移除 (引擎组件已删) */

    /* 修改机: 默认不进主菜单, 仅软件管家"独立游戏"分类可见 (icon_idx=ICON_MODTOOL).
     * 用户需求: 不默认显示主菜单; 不开机启动. */
    { .id="modtool", .label="\xe4\xbf\xae\xe6\x94\xb9\xe6\x9c\xba", .icon_idx=ICON_MODTOOL, .page=OS_PAGE_MODTOOL, .hidden=true, .cat="\xe6\xb8\xb8\xe6\x88\x8f" }, /* 修改机 游戏 (ICON_MODTOOL) */
    /* 网络检测/无线探测/日志诊断/运维助手/电脑诊断/终端 已在上方"内置工具应用"区统一登记 */
    /* 商店可下载应用 (默认隐藏, 从应用管家"商店"下载后解隐加入主菜单) */
    { .id="fav",   .label="收藏夹", .icon_idx=ICON_FAV, .page=OS_PAGE_FAV, .hidden=true, .cat="程序" }, /* 收藏夹 程序 (ICON_FAV) */
    /* ★ 资源包类应用: requires 目录不存在就整条不显示 ⇒ 装了游戏数据才出现在"游戏"分类里。
     *   数据由商店资源包解压到 /sdcard/pal (见 am_store 的 asset 类型)。 */
#if LINTOS_ENABLE_PAL
    { .id="pal", .label="\xe4\xbb\x99\xe5\x89\x91\xe5\xa5\x87\xe4\xbe\xa0\xe4\xbc\xa0", .icon_idx=ICON_PAL, .page=OS_PAGE_PAL, .hidden=true, .cat="\xe6\xb8\xb8\xe6\x88\x8f", .requires="/sdcard/apps/app/pal" },
#endif
};
#define BUILTIN_APP_COUNT (sizeof(s_builtin_apps) / sizeof(s_builtin_apps[0]))

/* ========== 装配 ========== */
void apps_register_all(void)
{
    /* 崩溃定位: 打印"上次复位前 Lua 启动走到哪一步 + 本次复位原因" (RTC 保留内存) */
    uint32_t t_boot0 = (uint32_t)(esp_timer_get_time() / 1000);
    lua_probe_boot_report();
    uint32_t t_boot1 = (uint32_t)(esp_timer_get_time() / 1000);
    /* ★ 2026-11-01: 启动就扫描并注册 TF 卡/内置分区的 Lua 应用。
     *   不这么做的话，注册表里没有 "lua:xxx.lua"，主菜单的"添加到桌面"永远是空写。 */
    { extern void am_lua_register_boot(void); am_lua_register_boot(); }
    uint32_t t_boot2 = (uint32_t)(esp_timer_get_time() / 1000);
    /* ★ 2026-11-01: 扫描 /sdcard/apps/installed/ 下已安装的第三方 LPK 应用并注册。
     *   身份来自包内 manifest 的 app_id（不再是文件名），入口 = installed/<app_id>/<entry>。 */
    { extern int am_lpkg_scan(void); am_lpkg_scan(); }
    uint32_t t_boot3 = (uint32_t)(esp_timer_get_time() / 1000);
    ESP_LOGW("BOOTREG", "lua_probe=%lums lua_register=%lums lpkg_scan=%lums",
             (unsigned long)(t_boot1 - t_boot0), (unsigned long)(t_boot2 - t_boot1),
             (unsigned long)(t_boot3 - t_boot2));
/* 应用页模块 (每页一个 .c) */
    os_page_main_register();          /* 主菜单桌面 */
    os_page_select_game_register();   /* 选择文曲星游戏 */
    os_page_settings_register();      /* 设置 */
    os_page_games_register();         /* 游戏收纳 */
    os_page_gamepad_register();       /* 手柄配置 */
    os_page_book_register();          /* 电子书 */
    os_page_mp3_register();
    os_page_radio_register();           /* 网络电台 */
    os_page_wallpaper_register();     /* 壁纸设置 */
    os_page_app_manager_register();   /* 应用管家 (应用管理+商店合并) */
    os_page_storage_register();       /* 存储管理 */
    os_page_engine_register_all();    /* GB/GBC/NES/文曲星 游戏选择菜单页 */
    os_page_dialog_register();        /* 通用弹窗 (modal 覆盖页) */
    os_page_modtool_register();       /* 修改机 (内存搜索工具) */
    os_page_wifiprobe_register();     /* Wi-Fi 万用表 */
    os_page_pomodoro_register();      /* 番茄钟 */
    os_page_weather_clock_register();
    home_desktop_register();          /* Fused desktop voice service; no standalone app. */
    os_page_alarm_register();         /* 闹钟 */
    os_page_memo_register();          /* 备忘录 */
    os_page_fav_register();           /* 收藏夹 */
    os_page_lua_register();           /* Lua 单文件程序 */
#if LINTOS_ENABLE_PAL
    os_page_pal_register();           /* 仙剑奇侠传 */
#endif

/* 应用注册表 (主菜单/应用管理共用) */
    for (int i = 0; i < (int)BUILTIN_APP_COUNT; i++)
        os_app_register(&s_builtin_apps[i]);

    /* ==== 开机自检: 应用表里的每个 app, 它的页面是否真的注册了? ====
     * 2026-09-29 教训: 10 个 C 版工具应用加回应用表后, 对应的 os_page_*_register()
     * 还留在 `#if 0` 里 → 应用管家里看得到、点了一点反应都没有, 且只在日志里留一句
     * "push: page N not registered"。这里开机就报出来, 一眼定位。 */
    {
        int bad = 0;
        for (int i = 0; i < (int)BUILTIN_APP_COUNT; i++) {
            const os_app_t *a = &s_builtin_apps[i];
            /* a->page 是无符号枚举, 原来的 `< 0` 恒假(死代码)。这里改成真正的越界保护。 */
            if ((unsigned)a->page >= (unsigned)OS_PAGE_COUNT) continue;
            if (!os_page_registered((int)a->page)) {
                ESP_LOGD("OSAPP", "[自检] 应用 %s 的页面 %d 未注册 → 点它会打不开!",
                         a->id ? a->id : "?", (int)a->page);
                bad++;
            }
        }
        if (bad) ESP_LOGD("OSAPP", "[自检] 共 %d 个应用页面未注册, 请检查注册调用是否被条件编译关掉", bad);
        else     ESP_LOGI("OSAPP", "[自检] 内置应用页面注册完整 (%d 个)", (int)BUILTIN_APP_COUNT);
    }

    /* 注: 全局服务 (状态栏/修改机图标) 属 os 内核侧, 由 os_register_services() 注册,
     * 不在此处 —— 保证 apps 不反向依赖 os 内部服务实现. */
}

/* ★ 2026-10-30 P0-1: 供应用商店判断"某个 lua 文件是否已是固件内置应用"。
 *   背景: 商店 am_pkg_scan() 会扫已安装目录 store/apps/app 下的 (*.lua), 生成 id="pkg:calc.lua";
 *   而固件表里同一个应用的 id 是 "calc" —— 两套 id 无法互相匹配 ⇒ 商店里出现
 *   "中文(固件表) + 英文(文件名)"两条。这里提供按 id 的只读查询, 由商店调用方决定跳过。
 *   只读, 不改注册表, 不影响启动/卸载。 */
#include <string.h>
bool apps_builtin_has_id(const char *id)
{
    if (!id || !id[0]) return false;
    const int n = (int)(sizeof(s_builtin_apps) / sizeof(s_builtin_apps[0]));
    for (int i = 0; i < n; i++) {
        const char *bid = s_builtin_apps[i].id;
        if (bid && strcmp(bid, id) == 0) return true;
    }
    return false;
}

/* ★ 2026-11-03: 统一核心 am_app_core 按表枚举内置应用（只读）。
 *   与上面的 has_id() 同源同一张表，不存在第二份清单。 */
int apps_builtin_count(void)
{
    return (int)(sizeof(s_builtin_apps) / sizeof(s_builtin_apps[0]));
}

const os_app_t *apps_builtin_at(int i)
{
    if (i < 0 || i >= apps_builtin_count()) return NULL;
    return &s_builtin_apps[i];
}
