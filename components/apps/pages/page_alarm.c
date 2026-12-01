/**
 * page_alarm.c — 闹钟应用 + 后台响铃服务 (400×300 单色 RLCD 双键优化 UI).
 *
 * 3 个视图状态:
 *   1. ALARM_VIEW_LIST — 单列闹钟列表 + [开]/[关] 胶囊 + 操作弹框
 *   2. ALARM_VIEW_EDIT — 3 列滚轮 (小时 / 分钟 / 重复周期) + 保存
 *   3. ALARM_VIEW_RING — 全屏高对比度响铃提醒 (大号时间 + 摇铃图标 + KEY 贪睡 / BOOT 关闭)
 *
 * 音频复用已嵌入的 4 首提示音 (chime_1..3, hourly_chime)，零额外 Flash 开销。
 */
#include "os.h"
#include "alarm_memo_store.h"
#include "audio_player.h"
#include "board_battery.h"
#include "music_control.h"
#include "os_notify.h"
#include "svc_time.h"
#include "ui_common.h"
#include "wifi_manager.h"
#include "esp_log.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define TAG "ALARM"

#define ALARM_SNOOZE_MS       (5u * 60u * 1000u)
#define ALARM_RING_MAX_MS     (60u * 1000u)
#define ALARM_RING_GAP_MS     4500u
#define ALARM_VISIBLE_ROWS    3

extern bool xiaozhi_prepare_notification(bool active);

extern const uint8_t _binary_alarm_classic_bell_wav_start[];
extern const uint8_t _binary_alarm_classic_bell_wav_end[];
extern const uint8_t _binary_alarm_morning_piano_wav_start[];
extern const uint8_t _binary_alarm_morning_piano_wav_end[];
extern const uint8_t _binary_alarm_music_box_wav_start[];
extern const uint8_t _binary_alarm_music_box_wav_end[];
extern const uint8_t _binary_alarm_morning_bird_wav_start[];
extern const uint8_t _binary_alarm_morning_bird_wav_end[];
extern const uint8_t _binary_alarm_nokia_tune_wav_start[];
extern const uint8_t _binary_alarm_nokia_tune_wav_end[];

typedef struct {
    const uint8_t *start;
    const uint8_t *end;
} alarm_wav_t;

static const alarm_wav_t s_tones[ALARM_TONE_COUNT] = {
    { _binary_alarm_classic_bell_wav_start, _binary_alarm_classic_bell_wav_end },
    { _binary_alarm_morning_piano_wav_start,_binary_alarm_morning_piano_wav_end },
    { _binary_alarm_music_box_wav_start,    _binary_alarm_music_box_wav_end },
    { _binary_alarm_morning_bird_wav_start, _binary_alarm_morning_bird_wav_end },
    { _binary_alarm_nokia_tune_wav_start,   _binary_alarm_nokia_tune_wav_end },
};

typedef enum {
    ALARM_VIEW_LIST = 0,
    ALARM_VIEW_EDIT = 1,
    ALARM_VIEW_RING = 2,
} alarm_view_t;

/* ---- UI 状态 ---- */
static alarm_view_t s_view = ALARM_VIEW_LIST;
static int  s_sel = 0;          /* 0..count (count == "+ 新建闹钟") */
static int  s_scroll = 0;
static bool s_menu_open = false;
static int  s_menu_sel = 0;
static const char *const s_menu_items[4] = { "开关切换", "编辑闹钟", "试听铃声", "删除闹钟" };

/* 编辑滚轮状态 */
static int  s_edit_index = -1;  /* -1 = 新建, >=0 = 编辑已有 */
static int  s_edit_hour = 7;
static int  s_edit_min = 30;
static int  s_edit_repeat = ALARM_REPEAT_DAILY;
static int  s_edit_tone = 0;
static int  s_edit_field = 0;   /* 0=时 1=分 2=重复 3=铃声 4=保存 */
static char s_edit_label[ALARM_LABEL_MAX] = "闹钟";

/* 响铃与贪睡状态 */
static bool         s_ringing = false;
static bool         s_auto_pushed = false;
static alarm_item_t s_ring_alarm;
static uint32_t     s_ring_start_ms = 0;
static uint32_t     s_ring_next_play_ms = 0;
static const uint8_t *s_playing_wav = NULL;
static bool         s_notif_held = false;
static bool         s_music_paused = false;

static bool         s_snooze_active = false;
static uint32_t     s_snooze_deadline_ms = 0;
static alarm_item_t s_snooze_alarm;

static uint32_t     s_last_gen = 0;
static int          s_last_min_drawn = -1;
static uint32_t     s_last_bell_anim_ms = 0;
static bool         s_bell_phase = false;

/* ==================== 声音播放辅助 ==================== */
static void alarm_stop_audio(void) {
    if (s_playing_wav) {
        audio_player_stop_wav_memory(s_playing_wav);
        s_playing_wav = NULL;
    }
    if (s_notif_held) {
        xiaozhi_prepare_notification(false);
        s_notif_held = false;
    }
    if (s_music_paused) {
        music_resume_after_xiaozhi();
        s_music_paused = false;
    }
}

static void alarm_play_tone_once(uint8_t tone_idx) {
    const alarm_wav_t *w = &s_tones[tone_idx % ALARM_TONE_COUNT];
    size_t len = (size_t)(w->end - w->start);
    if (len == 0) return;
    if (!s_notif_held) {
        if (!xiaozhi_prepare_notification(true)) return;
        s_notif_held = true;
    }
    if (s_playing_wav) {
        audio_player_stop_wav_memory(s_playing_wav);
        s_playing_wav = NULL;
    }
    if (audio_player_play_wav_memory(w->start, len) == 0) {
        s_playing_wav = w->start;
    } else if (!s_ringing && s_notif_held) {
        xiaozhi_prepare_notification(false);
        s_notif_held = false;
    }
}

static void alarm_begin_ring(const alarm_item_t *a) {
    if (!a) return;
    s_ring_alarm = *a;
    s_ringing = true;
    s_ring_start_ms = os_millis();
    s_ring_next_play_ms = s_ring_start_ms;
    s_snooze_active = false;
    s_view = ALARM_VIEW_RING;
    s_menu_open = false;

    if (music_is_active_playback()) {
        music_suspend_for_xiaozhi();
        s_music_paused = true;
    }
    if (xiaozhi_prepare_notification(true)) {
        s_notif_held = true;
        alarm_play_tone_once(a->tone);
        s_ring_next_play_ms = s_ring_start_ms + ALARM_RING_GAP_MS;
    }
    os_notify_vibrate(&VIB_PAT_SUCCESS);
    ESP_LOGI(TAG, "alarm ringing: %02d:%02d %s", a->hour, a->minute, a->label);
}

static void alarm_dismiss(ui_ctx_t *ctx, bool snooze) {
    alarm_stop_audio();
    s_ringing = false;
    if (snooze) {
        s_snooze_active = true;
        s_snooze_alarm = s_ring_alarm;
        s_snooze_deadline_ms = os_millis() + ALARM_SNOOZE_MS;
        if (ctx) os_dialog_toast(ctx, "已贪睡 5 分钟");
    } else {
        s_snooze_active = false;
    }
    s_view = ALARM_VIEW_LIST;
    if (s_auto_pushed && ctx) {
        s_auto_pushed = false;
        os_pop(ctx);
        return;
    }
    s_auto_pushed = false;
    if (ctx) ctx->needs_redraw = true;
}

/* ==================== 绘制辅助 (1bpp RLCD 精绘) ==================== */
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

static void draw_footer(st7305_handle_t *lcd, const char *left, const char *right) {
    draw_hline(lcd, 0, UI_SCREEN_W - 1, UI_SCREEN_H - 26, ST7305_COLOR_BLACK);
    ui_text16(lcd, 12, UI_SCREEN_H - 21, left, false);
    if (right && right[0]) {
        int rw = ui_text16w(right);
        ui_text16(lcd, UI_SCREEN_W - 12 - rw, UI_SCREEN_H - 21, right, false);
    }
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

static void draw_big_ascii(st7305_handle_t *lcd, int x, int y, char c, int scale, bool inv) {
    int idx = (c >= 0x20 && c <= 0x7E) ? (c - 0x20) : ('?' - 0x20);
    st7305_color_t fg = inv ? ST7305_COLOR_WHITE : ST7305_COLOR_BLACK;
    const uint8_t *bmp = FONT8X12[idx];
    for (int row = 0; row < 16; row++) {
        uint8_t bits = bmp[row];
        for (int col = 0; col < 8; col++) {
            if (!(bits & (1 << (7 - col)))) continue;
            fill_rect(lcd, x + col * scale, y + row * scale,
                      x + (col + 1) * scale - 1, y + (row + 1) * scale - 1, fg);
        }
    }
}

static void draw_big_text(st7305_handle_t *lcd, int x, int y, const char *s, int scale, bool inv) {
    for (int i = 0; s[i]; i++) {
        draw_big_ascii(lcd, x + i * 8 * scale, y, s[i], scale, inv);
    }
}

static void draw_big_text_centered(st7305_handle_t *lcd, int cx, int y, const char *s, int scale, bool inv) {
    int w = (int)strlen(s) * 8 * scale;
    draw_big_text(lcd, cx - w / 2, y, s, scale, inv);
}

static void draw_bell_icon(st7305_handle_t *lcd, int cx, int cy, bool tilted) {
    int dx = tilted ? 2 : -2;
    /* Top knob */
    fill_rect(lcd, cx - 3 + dx, cy - 22, cx + 3 + dx, cy - 17, ST7305_COLOR_BLACK);
    /* Dome */
    fill_rect(lcd, cx - 10 + dx, cy - 16, cx + 10 + dx, cy - 10, ST7305_COLOR_BLACK);
    fill_rect(lcd, cx - 14 + dx, cy - 9,  cx + 14 + dx, cy + 4,  ST7305_COLOR_BLACK);
    fill_rect(lcd, cx - 18 + dx, cy + 5,  cx + 18 + dx, cy + 10, ST7305_COLOR_BLACK);
    /* Clapper */
    fill_rect(lcd, cx - 4 - dx, cy + 12, cx + 4 - dx, cy + 17, ST7305_COLOR_BLACK);
    /* Sound waves */
    draw_vline(lcd, cx - 23, cy - 10, cy + 2, ST7305_COLOR_BLACK);
    draw_vline(lcd, cx - 27, cy - 6,  cy - 2, ST7305_COLOR_BLACK);
    draw_vline(lcd, cx + 23, cy - 10, cy + 2, ST7305_COLOR_BLACK);
    draw_vline(lcd, cx + 27, cy - 6,  cy - 2, ST7305_COLOR_BLACK);
}

static void draw_modal_menu(st7305_handle_t *lcd, const char *title,
                            const char *const *items, int count, int sel) {
    int mw = 216, item_h = 30;
    int mh = 34 + count * item_h + 10;
    int mx = (UI_SCREEN_W - mw) / 2;
    int my = (UI_SCREEN_H - mh) / 2;

    fill_rect(lcd, mx + 4, my + 4, mx + mw + 3, my + mh + 3, ST7305_COLOR_BLACK);
    draw_box(lcd, mx, my, mw, mh, true, false);
    fill_rect(lcd, mx, my, mx + mw - 1, my + 27, ST7305_COLOR_BLACK);
    ui_text16c(lcd, mx + mw / 2, my + 6, title, true);

    for (int i = 0; i < count; i++) {
        int iy = my + 34 + i * item_h;
        bool is_sel = (i == sel);
        if (is_sel) fill_rect(lcd, mx + 8, iy + 2, mx + mw - 9, iy + item_h - 3, ST7305_COLOR_BLACK);
        char line[48];
        snprintf(line, sizeof(line), "%s%s", is_sel ? "> " : "  ", items[i]);
        ui_text16(lcd, mx + 16, iy + 7, line, is_sel);
    }
}

/* ==================== 3 视图渲染 ==================== */
static void render_list(st7305_handle_t *lcd) {
    int cnt = alarm_store_count();
    int on_cnt = alarm_store_enabled_count();
    char title[40];
    snprintf(title, sizeof(title), "闹钟 (已开 %d)", on_cnt);
    draw_top_bar(lcd, title);

    if (s_sel > cnt) s_sel = cnt;
    if (s_sel < s_scroll) s_scroll = s_sel;
    if (s_sel < cnt && s_sel >= s_scroll + ALARM_VISIBLE_ROWS) {
        s_scroll = s_sel - ALARM_VISIBLE_ROWS + 1;
    }
    if (s_scroll > cnt - ALARM_VISIBLE_ROWS) s_scroll = cnt - ALARM_VISIBLE_ROWS;
    if (s_scroll < 0) s_scroll = 0;

    int start_y = 38;
    int row_h = 52;
    int shown = 0;

    if (cnt == 0) {
        draw_box(lcd, 12, start_y, UI_SCREEN_W - 24, 148, false, false);
        ui_text16c(lcd, UI_SCREEN_W / 2, start_y + 44, "还没有设置闹钟", false);
        ui_text16c(lcd, UI_SCREEN_W / 2, start_y + 74, "按 KEY 新建，或长按 KEY 对小智说", false);
        ui_text16c(lcd, UI_SCREEN_W / 2, start_y + 100, "“帮我定个明天 7 点半的闹钟”", false);
    } else {
        for (int i = s_scroll; i < cnt && shown < ALARM_VISIBLE_ROWS; i++, shown++) {
            alarm_item_t a;
            if (!alarm_store_get(i, &a)) continue;
            int y = start_y + shown * (row_h + 6);
            bool sel = (i == s_sel);
            draw_box(lcd, 10, y, UI_SCREEN_W - 20, row_h, sel, false);

            if (sel) ui_text16(lcd, 16, y + 18, ">", false);

            char tbuf[8];
            snprintf(tbuf, sizeof(tbuf), "%02d:%02d", a.hour, a.minute);
            draw_big_text(lcd, 32, y + 10, tbuf, 2, false);

            ui_text16(lcd, 124, y + 8, a.label, false);
            char sub[48];
            snprintf(sub, sizeof(sub), "%s · %s", alarm_repeat_label_zh(a.repeat), alarm_tone_label_zh(a.tone));
            ui_text16(lcd, 124, y + 29, sub, false);

            /* 右侧 [开]/[关] 胶囊 */
            int px = UI_SCREEN_W - 64, py = y + 14;
            draw_box(lcd, px, py, 44, 24, !a.enabled, a.enabled != 0);
            ui_text16c(lcd, px + 22, py + 4, a.enabled ? "开" : "关", a.enabled != 0);
        }
    }

    /* "+ 新建闹钟" 按钮 */
    int add_y = 224;
    bool add_sel = (s_sel == cnt);
    draw_box(lcd, 10, add_y, UI_SCREEN_W - 20, 34, add_sel, add_sel);
    ui_text16c(lcd, UI_SCREEN_W / 2, add_y + 9,
               add_sel ? "> + 新建闹钟" : "+ 新建闹钟", add_sel);

    draw_footer(lcd, "BOOT 下一项 · KEY 操作", "长按BOOT 返回");

    if (s_menu_open && s_sel < cnt) {
        alarm_item_t a;
        if (alarm_store_get(s_sel, &a)) {
            char mtitle[48];
            snprintf(mtitle, sizeof(mtitle), "%02d:%02d %s", a.hour, a.minute, a.label);
            draw_modal_menu(lcd, mtitle, s_menu_items, 4, s_menu_sel);
        }
    }
}

static void render_edit(st7305_handle_t *lcd) {
    draw_top_bar(lcd, s_edit_index < 0 ? "新建闹钟" : "编辑闹钟");

    const int xs[3] = { 32, 150, 266 };
    const int ws[3] = { 92, 92, 102 };
    const char *titles[3] = { "小时", "分钟", "重复周期" };

    /* 冒号 */
    draw_big_text(lcd, 130, 104, ":", 2, false);

    for (int i = 0; i < 3; i++) {
        bool active = (s_edit_field == i);
        int cx = xs[i] + ws[i] / 2;
        ui_text16c(lcd, cx, 48, titles[i], false);
        if (active) {
            ui_text16c(lcd, cx, 68, "^", false);
            ui_text16c(lcd, cx, 166, "v", false);
        }
        draw_box(lcd, xs[i], 88, ws[i], 70, active, active);
        if (i < 2) {
            char vbuf[8];
            snprintf(vbuf, sizeof(vbuf), "%02d", i == 0 ? s_edit_hour : s_edit_min);
            draw_big_text_centered(lcd, cx, 107, vbuf, 2, active);
        } else {
            ui_text16c(lcd, cx, 115, alarm_repeat_label_zh((uint8_t)s_edit_repeat), active);
        }
    }

    bool tone_active = (s_edit_field == 3);
    char info[64];
    snprintf(info, sizeof(info), tone_active ? "< 铃声：%s >" : "铃声：%s",
             alarm_tone_label_zh((uint8_t)s_edit_tone));
    draw_box(lcd, 56, 184, 288, 30, tone_active, tone_active);
    ui_text16c(lcd, UI_SCREEN_W / 2, 191, info, tone_active);

    bool save_active = (s_edit_field == 4);
    draw_box(lcd, 110, 224, 180, 34, save_active, save_active);
    ui_text16c(lcd, UI_SCREEN_W / 2, 233, save_active ? "> 保存闹钟" : "保存闹钟", save_active);

    draw_footer(lcd, "BOOT 切换数值/铃声 · KEY 下一项/保存", "长按BOOT 取消");
}

static void render_ring(st7305_handle_t *lcd) {
    draw_box(lcd, 8, 8, UI_SCREEN_W - 16, UI_SCREEN_H - 16, true, false);
    draw_bell_icon(lcd, UI_SCREEN_W / 2, 50, s_bell_phase);

    char tbuf[8];
    snprintf(tbuf, sizeof(tbuf), "%02d:%02d", s_ring_alarm.hour, s_ring_alarm.minute);
    draw_big_text_centered(lcd, UI_SCREEN_W / 2, 86, tbuf, 4, false);

    char lbuf[48];
    snprintf(lbuf, sizeof(lbuf), "闹钟：%s", s_ring_alarm.label[0] ? s_ring_alarm.label : "闹钟");
    draw_box(lcd, 110, 168, 180, 30, false, true);
    ui_text16c(lcd, UI_SCREEN_W / 2, 175, lbuf, true);

    char sub[64];
    snprintf(sub, sizeof(sub), "%s · %s", alarm_repeat_label_zh(s_ring_alarm.repeat),
             alarm_tone_label_zh(s_ring_alarm.tone));
    ui_text16c(lcd, UI_SCREEN_W / 2, 208, sub, false);

    draw_box(lcd, 24, 240, 168, 36, false, true);
    ui_text16c(lcd, 108, 250, "KEY  贪睡 5 分钟", true);

    draw_box(lcd, 208, 240, 168, 36, true, false);
    ui_text16c(lcd, 292, 250, "BOOT  关闭闹钟", false);
}

/* ==================== 页面生命周期与按键 ==================== */
static void p_alarm_render(ui_ctx_t *ctx) {
    if (!ctx || !ctx->lcd) return;
    st7305_clear(ctx->lcd, ST7305_COLOR_WHITE);
    if (s_ringing || s_view == ALARM_VIEW_RING) render_ring(ctx->lcd);
    else if (s_view == ALARM_VIEW_EDIT) render_edit(ctx->lcd);
    else render_list(ctx->lcd);
    st7305_flush(ctx->lcd);
}

static void p_alarm_action(ui_ctx_t *ctx, os_action_t a) {
    if (s_ringing || s_view == ALARM_VIEW_RING) {
        if (a == OS_ACTION_CONFIRM) {
            alarm_dismiss(ctx, true);   /* KEY = 贪睡 5 分钟 */
        } else if (a == OS_ACTION_DOWN || a == OS_ACTION_UP || a == OS_ACTION_LEFT ||
                   a == OS_ACTION_RIGHT || a == OS_ACTION_BACK || a == OS_ACTION_HOME) {
            alarm_dismiss(ctx, false);  /* BOOT / BACK = 关闭闹钟 */
        }
        return;
    }

    if (s_view == ALARM_VIEW_EDIT) {
        if (a == OS_ACTION_BACK || a == OS_ACTION_HOME) {
            if (s_playing_wav) {
                audio_player_stop_wav_memory(s_playing_wav);
                s_playing_wav = NULL;
            }
            s_view = ALARM_VIEW_LIST;
            ctx->needs_redraw = true;
            return;
        }
        if (a == OS_ACTION_DOWN || a == OS_ACTION_RIGHT) {
            if (s_edit_field == 0) s_edit_hour = (s_edit_hour + 1) % 24;
            else if (s_edit_field == 1) s_edit_min = (s_edit_min + 5) % 60;
            else if (s_edit_field == 2) s_edit_repeat = (s_edit_repeat + 1) % 4;
            else if (s_edit_field == 3) {
                s_edit_tone = (s_edit_tone + 1) % ALARM_TONE_COUNT;
                alarm_play_tone_once((uint8_t)s_edit_tone);
            } else {
                s_edit_field = 0;
            }
            ctx->needs_redraw = true;
            return;
        }
        if (a == OS_ACTION_UP || a == OS_ACTION_LEFT) {
            if (s_edit_field == 0) s_edit_hour = (s_edit_hour + 23) % 24;
            else if (s_edit_field == 1) s_edit_min = (s_edit_min + 55) % 60;
            else if (s_edit_field == 2) s_edit_repeat = (s_edit_repeat + 3) % 4;
            else if (s_edit_field == 3) {
                s_edit_tone = (s_edit_tone + ALARM_TONE_COUNT - 1) % ALARM_TONE_COUNT;
                alarm_play_tone_once((uint8_t)s_edit_tone);
            } else {
                s_edit_field = 3;
            }
            ctx->needs_redraw = true;
            return;
        }
        if (a == OS_ACTION_CONFIRM) {
            if (s_edit_field < 4) {
                s_edit_field++;
                if (s_edit_field == 3) alarm_play_tone_once((uint8_t)s_edit_tone);
            } else {
                if (s_playing_wav) {
                    audio_player_stop_wav_memory(s_playing_wav);
                    s_playing_wav = NULL;
                }
                if (s_edit_index < 0) {
                    int idx = alarm_store_add((uint8_t)s_edit_hour, (uint8_t)s_edit_min,
                                              (alarm_repeat_t)s_edit_repeat, s_edit_label,
                                              (uint8_t)s_edit_tone, NULL);
                    if (idx < 0) os_dialog_toast(ctx, "闹钟数量已达上限");
                    else { s_sel = idx; os_dialog_toast(ctx, "闹钟已保存"); }
                } else {
                    alarm_store_update(s_edit_index, (uint8_t)s_edit_hour, (uint8_t)s_edit_min,
                                       (alarm_repeat_t)s_edit_repeat, s_edit_label, (uint8_t)s_edit_tone);
                    os_dialog_toast(ctx, "闹钟已更新");
                }
                alarm_memo_store_flush_nvs();
                s_view = ALARM_VIEW_LIST;
            }
            ctx->needs_redraw = true;
        }
        return;
    }

    /* ALARM_VIEW_LIST */
    int cnt = alarm_store_count();
    if (s_menu_open) {
        if (a == OS_ACTION_BACK || a == OS_ACTION_HOME) {
            s_menu_open = false;
            ctx->needs_redraw = true;
            return;
        }
        if (a == OS_ACTION_DOWN || a == OS_ACTION_RIGHT) {
            s_menu_sel = (s_menu_sel + 1) % 4;
            ctx->needs_redraw = true;
            return;
        }
        if (a == OS_ACTION_UP || a == OS_ACTION_LEFT) {
            s_menu_sel = (s_menu_sel + 3) % 4;
            ctx->needs_redraw = true;
            return;
        }
        if (a == OS_ACTION_CONFIRM) {
            alarm_item_t item;
            if (alarm_store_get(s_sel, &item)) {
                if (s_menu_sel == 0) {
                    bool en = false;
                    alarm_store_toggle(s_sel, &en);
                    alarm_memo_store_flush_nvs();
                    os_dialog_toast(ctx, en ? "闹钟已开启" : "闹钟已关闭");
                } else if (s_menu_sel == 1) {
                    s_edit_index = s_sel;
                    s_edit_hour = item.hour;
                    s_edit_min = item.minute;
                    s_edit_repeat = item.repeat;
                    s_edit_tone = item.tone;
                    snprintf(s_edit_label, sizeof(s_edit_label), "%s", item.label);
                    s_edit_field = 0;
                    s_view = ALARM_VIEW_EDIT;
                } else if (s_menu_sel == 2) {
                    alarm_play_tone_once(item.tone);
                    os_dialog_toast(ctx, "试听铃声...");
                } else if (s_menu_sel == 3) {
                    alarm_store_delete(s_sel);
                    alarm_memo_store_flush_nvs();
                    if (s_sel > alarm_store_count()) s_sel = alarm_store_count();
                    os_dialog_toast(ctx, "已删除闹钟");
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
    if (a == OS_ACTION_DOWN || a == OS_ACTION_RIGHT) {
        s_sel = (s_sel + 1) % (cnt + 1);
        ctx->needs_redraw = true;
    } else if (a == OS_ACTION_UP || a == OS_ACTION_LEFT) {
        s_sel = (s_sel + cnt) % (cnt + 1);
        ctx->needs_redraw = true;
    } else if (a == OS_ACTION_CONFIRM) {
        if (s_sel >= cnt) {
            if (cnt >= ALARM_MAX_COUNT) {
                os_dialog_toast(ctx, "闹钟数量已达上限");
            } else {
                s_edit_index = -1;
                s_edit_hour = 7;
                s_edit_min = 30;
                s_edit_repeat = ALARM_REPEAT_DAILY;
                s_edit_tone = 0;
                snprintf(s_edit_label, sizeof(s_edit_label), "闹钟");
                s_edit_field = 0;
                s_view = ALARM_VIEW_EDIT;
            }
        } else {
            s_menu_open = true;
            s_menu_sel = 0;
        }
        ctx->needs_redraw = true;
    }
}

static void p_alarm_enter(ui_ctx_t *ctx) {
    alarm_memo_store_init();
    s_menu_open = false;
    s_view = s_ringing ? ALARM_VIEW_RING : ALARM_VIEW_LIST;
    s_last_gen = alarm_memo_store_generation();
    s_last_min_drawn = -1;
    if (ctx) ctx->needs_redraw = true;
}

static void p_alarm_exit(ui_ctx_t *ctx) {
    (void)ctx;
    if (!s_ringing) {
        alarm_stop_audio();
    }
    alarm_memo_store_flush_nvs();
}

static void p_alarm_poll(ui_ctx_t *ctx) {
    if (!ctx) return;
    uint32_t gen = alarm_memo_store_generation();
    if (gen != s_last_gen) {
        s_last_gen = gen;
        ctx->needs_redraw = true;
    }
    if (s_ringing) {
        uint32_t now = os_millis();
        if ((uint32_t)(now - s_last_bell_anim_ms) >= 450u) {
            s_last_bell_anim_ms = now;
            s_bell_phase = !s_bell_phase;
            ctx->needs_redraw = true;
        }
        return;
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

/* ==================== 全局后台响铃服务 ==================== */
bool alarm_is_ringing(void) {
    return s_ringing;
}

void alarm_background_tick(void) {
    alarm_memo_store_init();
    alarm_memo_store_flush_nvs();

    uint32_t now_ms = os_millis();
    if (s_ringing) {
        if ((uint32_t)(now_ms - s_ring_start_ms) >= ALARM_RING_MAX_MS) {
            ESP_LOGI(TAG, "alarm auto-stopped after 60s");
            alarm_stop_audio();
            s_ringing = false;
            return;
        }
        if ((int32_t)(now_ms - s_ring_next_play_ms) >= 0 && !audio_player_any_playing()) {
            if (!s_notif_held) s_notif_held = xiaozhi_prepare_notification(true);
            if (s_notif_held) {
                alarm_play_tone_once(s_ring_alarm.tone);
                os_notify_vibrate(&VIB_PAT_SUCCESS);
                s_ring_next_play_ms = now_ms + ALARM_RING_GAP_MS;
            }
        }
        return;
    }
    if (s_notif_held && !audio_player_any_playing() && audio_player_pcm_drained()) {
        alarm_stop_audio();
    }

    if (s_snooze_active && (int32_t)(now_ms - s_snooze_deadline_ms) >= 0) {
        alarm_begin_ring(&s_snooze_alarm);
        return;
    }

    static uint32_t s_last_check_ms = 0;
    if ((uint32_t)(now_ms - s_last_check_ms) < 500u) return;
    s_last_check_ms = now_ms;

    if (!svc_time_is_valid()) return;
    time_t now = time(NULL);
    struct tm lt;
    if (!localtime_r(&now, &lt)) return;

    alarm_item_t fired;
    if (alarm_store_check_trigger(lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday,
                                  lt.tm_wday, lt.tm_hour, lt.tm_min, &fired)) {
        alarm_begin_ring(&fired);
    }
}

static void alarm_service_tick(ui_ctx_t *ctx) {
    alarm_background_tick();
    if (s_ringing && ctx && ctx->current_page != OS_PAGE_ALARM) {
        os_dialog_clear_all(ctx);
        s_auto_pushed = true;
        os_push(ctx, OS_PAGE_ALARM);
    }
}

static const os_module_t s_mod_alarm = {
    .name         = "alarm",
    .page_id      = OS_PAGE_ALARM,
    .on_enter     = p_alarm_enter,
    .on_exit      = p_alarm_exit,
    .render       = p_alarm_render,
    .action       = p_alarm_action,
    .touch        = NULL,
    .poll         = p_alarm_poll,
    .fullscreen   = true,
    .exit_confirm = false,
    .keep_on_idle = true,
};

static const os_service_t s_alarm_service = {
    .name = "alarm",
    .tick = alarm_service_tick,
};

void os_page_alarm_register(void) {
    alarm_memo_store_init();
    os_register(&s_mod_alarm);
    os_register_service(&s_alarm_service);
}
