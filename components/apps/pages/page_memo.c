/**
 * page_memo.c — 备忘录 / 待办应用 (400×300 单色 RLCD 双键优化 UI).
 *
 * 交互:
 *   - 主列表: 置顶 + 未完成 [ ] 排在顶部，已完成 [✓] 沉底并画删除线
 *   - BOOT 短按: 移动光标
 *   - KEY 短按: 打开操作菜单 (标记完成/查看全文/置顶/删除/清空已完成)
 *   - 长按 BOOT: 关闭弹窗或返回主桌面
 *   - 语音新增: 长按 KEY 对小智说 “记一下...” (通过 self.memo MCP 工具自动同步)
 */
#include "os.h"
#include "alarm_memo_store.h"
#include "board_battery.h"
#include "svc_time.h"
#include "ui_common.h"
#include "wifi_manager.h"
#include "memo_web.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define MEMO_VISIBLE_ROWS 4

static int  s_sel = 0;
static int  s_scroll = 0;
static bool s_menu_open = false;
static int  s_menu_sel = 0;
static bool s_detail_open = false;
static uint32_t s_last_gen = 0;
static int  s_last_min_drawn = -1;
static bool s_web_ok = false;      /* 手机网页服务已启动（进入页面时尝试）*/

static const char *const s_menu_items[5] = {
    "标记完成/未完成",
    "查看全文",
    "置顶/取消置顶",
    "删除备忘录",
    "清空已完成"
};

/* ==================== 绘制辅助 ==================== */
static void draw_wifi_16(st7305_handle_t *lcd, int x, int y, bool online) {
    /* 统一 16x16 三段实心扇形 Wi-Fi 位图（已连接 / 2px 斜线未连接） */
    static const uint8_t kStatusWifiOn16[32] = {
        0x00, 0x00, 0x00, 0x00, 0x07, 0xE0, 0x3F, 0xFC, 0x7F, 0xFE, 0xF0, 0x0F,
        0xC0, 0x03, 0x0F, 0xF0, 0x1F, 0xF8, 0x18, 0x18, 0x00, 0x00, 0x03, 0xC0,
        0x07, 0xE0, 0x03, 0xC0, 0x01, 0x80, 0x00, 0x00,
    };
    static const uint8_t kStatusWifiOff16[32] = {
        0x00, 0x00, 0x60, 0x00, 0x37, 0xE0, 0x1B, 0xFC, 0x6D, 0xFE, 0xF6, 0x0F,
        0xC3, 0x03, 0x0D, 0xB0, 0x1E, 0xD8, 0x18, 0x68, 0x00, 0x30, 0x03, 0xD8,
        0x07, 0xEC, 0x03, 0xC6, 0x01, 0x80, 0x00, 0x00,
    };
    const uint8_t *bmp = online ? kStatusWifiOn16 : kStatusWifiOff16;
    for (int row = 0; row < 16; row++) {
        uint16_t bits = ((uint16_t)bmp[row * 2] << 8) | bmp[row * 2 + 1];
        for (int col = 0; col < 16; col++) {
            if (bits & (0x8000u >> col)) ui_draw_pixel(lcd, x + col, y + row, ST7305_COLOR_BLACK);
        }
    }
}

static void draw_battery_24(st7305_handle_t *lcd, int x, int y, int pct) {
    /* 复用首页状态栏 24x12 电池几何 (21x12 1px 框 + 3x6 凸头 + 17x8 填充) */
    draw_rect_outline(lcd, x, y, x + 20, y + 11, ST7305_COLOR_BLACK);
    fill_rect(lcd, x + 21, y + 3, x + 23, y + 8, ST7305_COLOR_BLACK);
    if (pct < 0) {
        draw_ascii_small(lcd, x + 7, y + 1, '?', false);
        return;
    }
    if (pct > 100) pct = 100;
    int fw = (pct * 17 + 50) / 100;
    if (pct > 0 && fw < 2) fw = 2;
    if (fw > 17) fw = 17;
    if (fw > 0) fill_rect(lcd, x + 2, y + 2, x + 1 + fw, y + 9, ST7305_COLOR_BLACK);
}

static void draw_top_bar(st7305_handle_t *lcd, const char *title) {
    fill_rect(lcd, 0, 0, UI_SCREEN_W - 1, 29, ST7305_COLOR_WHITE);
    ui_text16(lcd, 12, 7, title, false);

    char tbuf[12] = "--:--";
    if (svc_time_is_valid()) {
        time_t now = time(NULL);
        struct tm lt;
        if (localtime_r(&now, &lt)) {
            snprintf(tbuf, sizeof(tbuf), "%02d:%02d", lt.tm_hour, lt.tm_min);
        }
    }
    ui_text16c(lcd, UI_SCREEN_W / 2, 7, tbuf, false);

    draw_wifi_16(lcd, 338, 7, wifi_manager_is_connected());
    board_battery_status_t bat;
    int pct = (board_battery_read_cached(&bat) == ESP_OK) ? (int)bat.percent : -1;
    draw_battery_24(lcd, 360, 9, pct);

    draw_hline(lcd, 0, UI_SCREEN_W - 1, 29, ST7305_COLOR_BLACK);
}

static void draw_box(st7305_handle_t *lcd, int x, int y, int w, int h, bool thick, bool filled) {
    if (filled) {
        fill_rect(lcd, x, y, x + w - 1, y + h - 1, ST7305_COLOR_BLACK);
    } else {
        fill_rect(lcd, x, y, x + w - 1, y + h - 1, ST7305_COLOR_WHITE);
        draw_rect_outline(lcd, x, y, x + w - 1, y + h - 1, ST7305_COLOR_BLACK);
        if (thick) {
            draw_rect_outline(lcd, x + 1, y + 1, x + w - 2, y + h - 2, ST7305_COLOR_BLACK);
        }
    }
}

static void clip_utf8_to_width(const char *src, char *out, size_t out_cap, int max_px) {
    if (!src || !out || out_cap < 4) return;
    int w = 0;
    size_t i = 0, o = 0;
    while (src[i] && o + 4 < out_cap) {
        unsigned char c = (unsigned char)src[i];
        size_t clen = 1;
        int cw = 8;
        if (c >= 0xF0) { clen = 4; cw = 16; }
        else if (c >= 0xE0) { clen = 3; cw = 16; }
        else if (c >= 0xC0) { clen = 2; cw = 16; }

        if (w + cw > max_px) {
            if (o + 3 < out_cap) {
                out[o++] = '.';
                out[o++] = '.';
                out[o++] = '.';
            }
            break;
        }
        for (size_t k = 0; k < clen && src[i + k] && o + 1 < out_cap; k++) {
            out[o++] = src[i + k];
        }
        i += clen;
        w += cw;
    }
    out[o] = '\0';
}

static void draw_modal_menu(st7305_handle_t *lcd) {
    int mw = 220, item_h = 30;
    int mh = 34 + 5 * item_h + 10;
    int mx = (UI_SCREEN_W - mw) / 2;
    int my = (UI_SCREEN_H - mh) / 2;

    fill_rect(lcd, mx + 4, my + 4, mx + mw + 3, my + mh + 3, ST7305_COLOR_BLACK);
    draw_box(lcd, mx, my, mw, mh, true, false);
    fill_rect(lcd, mx, my, mx + mw - 1, my + 27, ST7305_COLOR_BLACK);
    ui_text16c(lcd, mx + mw / 2, my + 6, "备忘录操作", true);

    for (int i = 0; i < 5; i++) {
        int iy = my + 34 + i * item_h;
        bool is_sel = (i == s_menu_sel);
        if (is_sel) fill_rect(lcd, mx + 8, iy + 2, mx + mw - 9, iy + item_h - 3, ST7305_COLOR_BLACK);
        char line[48];
        snprintf(line, sizeof(line), "%s%s", is_sel ? "> " : "  ", s_menu_items[i]);
        ui_text16(lcd, mx + 16, iy + 7, line, is_sel);
    }
}

static void draw_detail_modal(st7305_handle_t *lcd, const memo_item_t *m) {
    int mw = 336, mh = 180;
    int mx = (UI_SCREEN_W - mw) / 2;
    int my = (UI_SCREEN_H - mh) / 2;

    fill_rect(lcd, mx + 4, my + 4, mx + mw + 3, my + mh + 3, ST7305_COLOR_BLACK);
    draw_box(lcd, mx, my, mw, mh, true, false);
    fill_rect(lcd, mx, my, mx + mw - 1, my + 27, ST7305_COLOR_BLACK);

    char hdr[48];
    snprintf(hdr, sizeof(hdr), "备忘全文 · %s %s", m->date[0] ? m->date : "--",
             m->done ? "[已完成]" : "[待办]");
    ui_text16(lcd, mx + 12, my + 6, hdr, true);

    /* 16px 逐行换行显示 */
    int x0 = mx + 14, max_w = mw - 28, y = my + 38;
    const char *p = m->text;
    while (*p && y <= my + mh - 42) {
        char line[64];
        int lw = 0;
        size_t o = 0;
        while (*p && o + 4 < sizeof(line)) {
            if (*p == '\n') { p++; break; }
            unsigned char c = (unsigned char)*p;
            size_t clen = 1;
            int cw = 8;
            if (c >= 0xF0) { clen = 4; cw = 16; }
            else if (c >= 0xE0) { clen = 3; cw = 16; }
            else if (c >= 0xC0) { clen = 2; cw = 16; }
            if (lw + cw > max_w) break;
            for (size_t k = 0; k < clen && *p; k++) line[o++] = *p++;
            lw += cw;
        }
        line[o] = '\0';
        ui_text16(lcd, x0, y, line, false);
        y += 22;
    }

    draw_hline(lcd, mx + 8, mx + mw - 9, my + mh - 28, ST7305_COLOR_BLACK);
    ui_text16c(lcd, UI_SCREEN_W / 2, my + mh - 22, "按 KEY 或 BOOT 关闭全文", false);
}

/* ==================== 页面渲染 ==================== */
static void p_memo_render(ui_ctx_t *ctx) {
    if (!ctx || !ctx->lcd) return;
    st7305_handle_t *lcd = ctx->lcd;
    st7305_clear(lcd, ST7305_COLOR_WHITE);

    int cnt = memo_store_count();
    int pending = memo_store_pending_count();
    char title[44];
    snprintf(title, sizeof(title), "备忘录 (待办 %d/%d)", pending, cnt);
    draw_top_bar(lcd, title);

    if (cnt == 0) {
        s_sel = 0;
        s_scroll = 0;
        draw_box(lcd, 12, 42, UI_SCREEN_W - 24, 180, false, false);
        ui_text16c(lcd, UI_SCREEN_W / 2, 86, "备忘录为空", false);
        ui_text16c(lcd, UI_SCREEN_W / 2, 118, "长按 KEY 唤醒小智语音添加，例如：", false);
        ui_text16c(lcd, UI_SCREEN_W / 2, 146, "“记一下明天下午 3 点开会”", false);
    } else {
        if (s_sel >= cnt) s_sel = cnt - 1;
        if (s_sel < 0) s_sel = 0;
        if (s_sel < s_scroll) s_scroll = s_sel;
        if (s_sel >= s_scroll + MEMO_VISIBLE_ROWS) s_scroll = s_sel - MEMO_VISIBLE_ROWS + 1;
        if (s_scroll > cnt - MEMO_VISIBLE_ROWS) s_scroll = cnt - MEMO_VISIBLE_ROWS;
        if (s_scroll < 0) s_scroll = 0;

        int start_y = 38;
        int row_h = 44;
        for (int row = 0; row < MEMO_VISIBLE_ROWS && (s_scroll + row) < cnt; row++) {
            int idx = s_scroll + row;
            memo_item_t m;
            if (!memo_store_get(idx, &m)) continue;
            int y = start_y + row * (row_h + 4);
            bool sel = (idx == s_sel);
            draw_box(lcd, 10, y, UI_SCREEN_W - 20, row_h, sel, false);

            if (sel) ui_text16(lcd, 15, y + 14, ">", false);

            /* 复选框 */
            int cbx = 32, cby = y + 14;
            draw_rect_outline(lcd, cbx, cby, cbx + 14, cby + 14, ST7305_COLOR_BLACK);
            if (m.done) fill_rect(lcd, cbx + 3, cby + 3, cbx + 11, cby + 11, ST7305_COLOR_BLACK);

            char prefixed[MEMO_TEXT_MAX + 8];
            snprintf(prefixed, sizeof(prefixed), "%s%s", m.pinned ? "* " : "", m.text);
            char clipped[MEMO_TEXT_MAX + 8];
            clip_utf8_to_width(prefixed, clipped, sizeof(clipped), 266);
            ui_text16(lcd, 54, y + 14, clipped, false);

            if (m.done) {
                int tw = ui_text16w(clipped);
                if (tw > 266) tw = 266;
                draw_hline(lcd, 54, 54 + tw, y + 22, ST7305_COLOR_BLACK);
            }

            if (m.date[0]) {
                int dw = ui_text16w(m.date);
                ui_text16(lcd, UI_SCREEN_W - 18 - dw, y + 14, m.date, false);
            }
        }
    }

    /* 底部提示条：手机网页可用时显示访问地址，否则提示语音新增 */
    char url[64];
    if (s_web_ok && memo_web_get_url(url, sizeof(url))) {
        draw_box(lcd, 10, 230, UI_SCREEN_W - 20, 38, false, false);
        ui_text16c(lcd, UI_SCREEN_W / 2, 233, "手机连同一网络，浏览器打开：", false);
        ui_text16c(lcd, UI_SCREEN_W / 2, 251, url, false);
    } else {
        draw_box(lcd, 10, 234, UI_SCREEN_W - 20, 28, false, false);
        ui_text16c(lcd, UI_SCREEN_W / 2, 240, "语音新增：长按 KEY 对小智说 “记一下…”", false);
    }

    /* 双键页脚 */
    draw_hline(lcd, 0, UI_SCREEN_W - 1, UI_SCREEN_H - 26, ST7305_COLOR_BLACK);
    ui_text16(lcd, 12, UI_SCREEN_H - 21, "BOOT 下一条 · KEY 操作菜单", false);
    int rw = ui_text16w("长按BOOT 返回");
    ui_text16(lcd, UI_SCREEN_W - 12 - rw, UI_SCREEN_H - 21, "长按BOOT 返回", false);

    if (s_menu_open && cnt > 0) {
        draw_modal_menu(lcd);
    } else if (s_detail_open && cnt > 0) {
        memo_item_t m;
        if (memo_store_get(s_sel, &m)) draw_detail_modal(lcd, &m);
    }

    st7305_flush(lcd);
}

/* ==================== 按键与生命周期 ==================== */
static void p_memo_action(ui_ctx_t *ctx, os_action_t a) {
    int cnt = memo_store_count();

    if (s_detail_open) {
        if (a != OS_ACTION_NONE) {
            s_detail_open = false;
            ctx->needs_redraw = true;
        }
        return;
    }

    if (s_menu_open) {
        if (a == OS_ACTION_BACK || a == OS_ACTION_HOME) {
            s_menu_open = false;
            ctx->needs_redraw = true;
            return;
        }
        if (a == OS_ACTION_DOWN || a == OS_ACTION_RIGHT) {
            s_menu_sel = (s_menu_sel + 1) % 5;
            ctx->needs_redraw = true;
            return;
        }
        if (a == OS_ACTION_UP || a == OS_ACTION_LEFT) {
            s_menu_sel = (s_menu_sel + 4) % 5;
            ctx->needs_redraw = true;
            return;
        }
        if (a == OS_ACTION_CONFIRM) {
            if (cnt > 0 && s_sel < cnt) {
                if (s_menu_sel == 0) {
                    bool done = false;
                    memo_store_toggle_done(s_sel, &done);
                    alarm_memo_store_flush_nvs();
                    os_dialog_toast(ctx, done ? "已标记完成" : "已恢复待办");
                } else if (s_menu_sel == 1) {
                    s_menu_open = false;
                    s_detail_open = true;
                    ctx->needs_redraw = true;
                    return;
                } else if (s_menu_sel == 2) {
                    bool pin = false;
                    memo_store_toggle_pin(s_sel, &pin);
                    alarm_memo_store_flush_nvs();
                    os_dialog_toast(ctx, pin ? "已置顶" : "已取消置顶");
                } else if (s_menu_sel == 3) {
                    memo_store_delete(s_sel);
                    alarm_memo_store_flush_nvs();
                    if (s_sel >= memo_store_count() && s_sel > 0) s_sel--;
                    os_dialog_toast(ctx, "已删除备忘录");
                } else if (s_menu_sel == 4) {
                    int n = memo_store_clear_done();
                    alarm_memo_store_flush_nvs();
                    s_sel = 0;
                    s_scroll = 0;
                    char msg[32];
                    snprintf(msg, sizeof(msg), n > 0 ? "已清空 %d 条完成项" : "没有已完成项", n);
                    os_dialog_toast(ctx, msg);
                }
            }
            s_menu_open = false;
            ctx->needs_redraw = true;
        }
        return;
    }

    if (a == OS_ACTION_BACK || a == OS_ACTION_HOME) {
        os_pop(ctx);
        return;
    }
    if (cnt == 0) return;

    if (a == OS_ACTION_DOWN || a == OS_ACTION_RIGHT) {
        s_sel = (s_sel + 1) % cnt;
        ctx->needs_redraw = true;
    } else if (a == OS_ACTION_UP || a == OS_ACTION_LEFT) {
        s_sel = (s_sel + cnt - 1) % cnt;
        ctx->needs_redraw = true;
    } else if (a == OS_ACTION_CONFIRM) {
        s_menu_open = true;
        s_menu_sel = 0;
        ctx->needs_redraw = true;
    }
}

static void p_memo_enter(ui_ctx_t *ctx) {
    alarm_memo_store_init();
    s_menu_open = false;
    s_detail_open = false;
    s_last_gen = alarm_memo_store_generation();
    s_last_min_drawn = -1;
    /* 手机网页服务：已连 Wi-Fi 或 AP 手柄服务在跑时启动，页面底部显示访问地址 */
    s_web_ok = (memo_web_start() == ESP_OK);
    if (s_web_ok) memo_web_hold_idle(true);
    if (ctx) ctx->needs_redraw = true;
}

static void p_memo_exit(ui_ctx_t *ctx) {
    (void)ctx;
    alarm_memo_store_flush_nvs();
    if (s_web_ok) memo_web_hold_idle(false);
    s_web_ok = false;
}

static void p_memo_poll(ui_ctx_t *ctx) {
    if (!ctx) return;
    uint32_t gen = alarm_memo_store_generation();
    if (gen != s_last_gen) {
        s_last_gen = gen;
        /* 手机网页的改动在 httpd 任务里只改内存；这里在主任务落盘 NVS */
        alarm_memo_store_flush_nvs();
        ctx->needs_redraw = true;
    }
    if (svc_time_is_valid()) {
        time_t now = time(NULL);
        struct tm lt;
        if (localtime_r(&now, &lt) && lt.tm_min != s_last_min_drawn) {
            s_last_min_drawn = lt.tm_min;
            ctx->needs_redraw = true;
        }
    }
}

static const os_module_t s_mod_memo = {
    .name         = "memo",
    .page_id      = OS_PAGE_MEMO,
    .on_enter     = p_memo_enter,
    .on_exit      = p_memo_exit,
    .render       = p_memo_render,
    .action       = p_memo_action,
    .touch        = NULL,
    .poll         = p_memo_poll,
    .fullscreen   = true,
    .exit_confirm = false,
    .keep_on_idle = true,
};

void os_page_memo_register(void) {
    alarm_memo_store_init();
    os_register(&s_mod_memo);
}
