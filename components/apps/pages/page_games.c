/* Lightweight emulator launcher. Existing pages own ROM discovery and lifecycle. */
#include "os.h"
#include "apps_pages.h"
#include "input.h"
#include "ui_common.h"
#include <stdio.h>
#include <string.h>

static const os_app_t *s_platforms[8];
static int s_platform_n, s_game_focus;

static void games_enter(ui_ctx_t *ctx) {
    static const char *const ids[] = {"gb", "gbc", "nes", "bbk", "vpet", "md", "sms", "lavax"};
    const char *selected = s_platform_n > 0 ? s_platforms[s_game_focus]->id : NULL;
    s_platform_n = 0;
    s_game_focus = 0;
    for (int k = 0; k < (int)(sizeof(ids) / sizeof(ids[0])); ++k) {
        for (int i = 0; i < os_app_count(); ++i) {
            const os_app_t *a = os_app_get(i);
            if (!a || !a->id || strcmp(a->id, ids[k]) != 0 || !os_page_registered(a->page)) continue;
            if (selected && strcmp(selected, a->id) == 0) s_game_focus = s_platform_n;
            s_platforms[s_platform_n++] = a;
            break;
        }
    }
    ctx->needs_redraw = true;
}

static void games_render(ui_ctx_t *ctx) {
    if (!ctx->lcd) return;
    st7305_clear(ctx->lcd, ST7305_COLOR_WHITE);
    ui_text16(ctx->lcd, 12, 31, "游戏", false);
    draw_hline(ctx->lcd, 0, 399, 56, ST7305_COLOR_BLACK);
    int base = s_game_focus / 6 * 6;
    for (int i = base; i < s_platform_n && i < base + 6; ++i) {
        int cell = i - base, cx = 67 + cell % 3 * 133, y = 65 + cell / 3 * 101;
        const os_app_t *a = s_platforms[i];
        draw_main_icon_stretched(ctx->lcd, cx, y + 32, 64, 64, a->icon_idx);
        if (i == s_game_focus) {
            int w = ui_text16w(a->label);
            fill_rect(ctx->lcd, cx - w / 2 - 6, y + 65, cx + w / 2 + 6, y + 85, ST7305_COLOR_BLACK);
        }
        ui_text16c(ctx->lcd, cx, y + 67, a->label, i == s_game_focus);
    }
    if (!s_platform_n) ui_text16c(ctx->lcd, 200, 135, "暂无可用模拟器", false);
    draw_hline(ctx->lcd, 0, 399, 275, ST7305_COLOR_BLACK);
    char position[20];
    snprintf(position, sizeof(position), "%d/%d", s_platform_n ? s_game_focus + 1 : 0, s_platform_n);
    ui_text16(ctx->lcd, 10, 280, position, false);
    ui_text16(ctx->lcd, 85, 280, "BOOT 切换  KEY 进入  返回退出", false);
}

static void games_action(ui_ctx_t *ctx, os_action_t a) {
    if (a == OS_ACTION_BACK || a == OS_ACTION_HOME) { os_pop(ctx); return; }
    if (!s_platform_n) return;
    switch (a) {
    case OS_ACTION_LEFT: s_game_focus = (s_game_focus + s_platform_n - 1) % s_platform_n; break;
    case OS_ACTION_RIGHT: s_game_focus = (s_game_focus + 1) % s_platform_n; break;
    case OS_ACTION_UP: s_game_focus = (s_game_focus + s_platform_n - 3 % s_platform_n) % s_platform_n; break;
    case OS_ACTION_DOWN:
        s_game_focus = (s_game_focus + (os_is_two_key_nav() ? 1 : 3)) % s_platform_n;
        break;
    case OS_ACTION_CONFIRM: os_push(ctx, s_platforms[s_game_focus]->page); return;
    default: return;
    }
    ctx->needs_redraw = true;
}

static bool games_touch(ui_ctx_t *ctx, int x, int y) {
    int base = s_game_focus / 6 * 6;
    for (int i = base; i < s_platform_n && i < base + 6; ++i) {
        int cell = i - base, x0 = cell % 3 * 133, y0 = 60 + cell / 3 * 101;
        if (x >= x0 && x < x0 + 133 && y >= y0 && y < y0 + 96) {
            s_game_focus = i;
            games_action(ctx, OS_ACTION_CONFIRM);
            return true;
        }
    }
    return false;
}

static const os_module_t s_mod_games = {
    .name = "games", .page_id = OS_PAGE_GAMES, .on_enter = games_enter,
    .render = games_render, .action = games_action, .touch = games_touch, .fullscreen = false,
};

void os_page_games_register(void) { os_register(&s_mod_games); }
