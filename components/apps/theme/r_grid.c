/**
 * r_grid.c — 主题引擎 "grid" (4×3 宫格桌面 + 选中加粗线框).
 *
 * 400×300 单色反射屏:
 *   - 顶部 0..24px 留给全局状态栏 (svc_statusbar)
 *   - 主区 y=28..276, x=10..390: 4 列 × 3 行 = 12 宫格/页 (每格 89×78px)
 *   - 每格: 44×44 缩放主图标 + 16px 居中中文标签
 *   - 选中态: 3px 加粗圆角线框 (白底黑框, 1-bit 反射屏清爽醒目)
 *   - 底栏 y=280..298: 多页时显示居中页码圆点
 *   - 导航: BOOT(右)逐格顺移自动翻页; 手柄上下左右自由移动; KEY/A 进入
 */
#include "os.h"
#include "os_theme.h"
#include "theme_renderer.h"
#include "ui_common.h"
#include "font_zh16.h"
#include "vibrator.h"
#include "esp_log.h"
#include "esp_timer.h"
#include <stdio.h>
#include <string.h>

#define GRID_COLS      4
#define GRID_ROWS      3
#define GRID_PER_PAGE  (GRID_COLS * GRID_ROWS)

#define GRID_PAD_X     10
#define GRID_TOP_Y     28
#define GRID_GAP_X     8
#define GRID_GAP_Y     6
#define GRID_CELL_W    89   /* 10 + 4*89 + 3*8 + 10 = 400 */
#define GRID_CELL_H    78   /* 28 + 3*78 + 2*6 = 274 */
#define GRID_ICON_SZ   44

#define HOST_COUNT() (os_theme_host() ? os_theme_host()->count() : 0)

static int s_selected = 0;
static int s_focus_x = GRID_PAD_X, s_focus_y = GRID_TOP_Y, s_camera;
static int s_from_x, s_from_y, s_from_camera, s_to_x, s_to_y, s_to_camera;
static uint32_t s_anim_start, s_anim_ms;
static bool s_animating;

static void grid_snap(void) {
    s_focus_x = GRID_PAD_X + s_selected % GRID_COLS * (GRID_CELL_W + GRID_GAP_X);
    s_focus_y = GRID_TOP_Y + s_selected % GRID_PER_PAGE / GRID_COLS * (GRID_CELL_H + GRID_GAP_Y);
    s_camera = s_selected / GRID_PER_PAGE * UI_SCREEN_W;
    s_animating = false;
}

static void grid_plot(st7305_handle_t *lcd, int x, int y, st7305_color_t color) {
    if ((unsigned)x < UI_SCREEN_W && y >= GRID_TOP_Y && y < 276)
        st7305_draw_pixel(lcd, x, y, color);
}

/* Integer cubic ease-out: no allocation, frame buffer or float table. */
static int grid_lerp(int from, int to, uint32_t elapsed, uint32_t duration) {
    if (elapsed >= duration) return to;
    int inv = (int)((duration - elapsed) * 1024 / duration);
    int eased = 1024 - (inv * inv / 1024) * inv / 1024;
    return from + (to - from) * eased / 1024;
}

static void grid_sample(uint32_t now) {
    if (!s_animating) return;
    uint32_t elapsed = now - s_anim_start;
    s_focus_x = grid_lerp(s_from_x, s_to_x, elapsed, s_anim_ms);
    s_focus_y = grid_lerp(s_from_y, s_to_y, elapsed, s_anim_ms);
    s_camera = grid_lerp(s_from_camera, s_to_camera, elapsed, s_anim_ms);
    if (elapsed >= s_anim_ms) s_animating = false;
}

static void grid_animate(ui_ctx_t *ctx) {
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    grid_sample(now); /* Retarget from the displayed position during rapid key presses. */
    s_to_x = GRID_PAD_X + s_selected % GRID_COLS * (GRID_CELL_W + GRID_GAP_X);
    s_to_y = GRID_TOP_Y + s_selected % GRID_PER_PAGE / GRID_COLS * (GRID_CELL_H + GRID_GAP_Y);
    s_to_camera = s_selected / GRID_PER_PAGE * UI_SCREEN_W;
    bool page_turn = s_camera != s_to_camera;
    if (page_turn) { s_focus_x = s_to_x; s_focus_y = s_to_y; }
    s_from_x = s_focus_x; s_from_y = s_focus_y; s_from_camera = s_camera;
    s_anim_start = now;
    s_anim_ms = page_turn ? 220 : 180;
    s_animating = s_from_x != s_to_x || s_from_y != s_to_y || s_from_camera != s_to_camera;
    ctx->needs_redraw = true;
}

static void grid_poll(ui_ctx_t *ctx) {
    if (!s_animating) return;
    grid_sample((uint32_t)(esp_timer_get_time() / 1000));
    ctx->needs_redraw = true; /* Includes the exact final frame, then polling goes idle. */
}

static inline int grid_utf8_len(unsigned char c)
{
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

static int grid_label_w(const char *s)
{
    int w = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; ) {
        int n = grid_utf8_len(*p);
        w += (n == 3) ? 16 : 8;
        p += n;
    }
    return w;
}

static void grid_draw_label16(st7305_handle_t *lcd, int cx, int y, int max_w, const char *s, bool bold)
{
    if (!s || !s[0]) return;
    int total_w = grid_label_w(s);
    if (total_w > max_w) total_w = max_w;
    int x = cx - total_w / 2;
    int x_end = cx + max_w / 2;

    for (const unsigned char *p = (const unsigned char *)s; *p; ) {
        int n = grid_utf8_len(*p);
        int cw = (n == 3) ? 16 : 8;
        if (x + cw > x_end) break;
        if (n == 3) {
            if (font_zh16_ready()) {
                int idx = font_zh16_find_utf8((const char *)p);
                const uint8_t *bm = (idx >= 0) ? font_zh16_get_bitmap_by_index(idx) : NULL;
                if (bm) {
                    for (int dy = 0; dy < 16; dy++) {
                        uint8_t b0 = bm[dy * 2];
                        uint8_t b1 = bm[dy * 2 + 1];
                        for (int dx = 0; dx < 8; dx++) {
                            if (b0 & (0x80 >> dx)) {
                                grid_plot(lcd, x + dx, y + dy, ST7305_COLOR_BLACK);
                                if (bold) grid_plot(lcd, x + dx + 1, y + dy, ST7305_COLOR_BLACK);
                            }
                            if (b1 & (0x80 >> dx)) {
                                grid_plot(lcd, x + 8 + dx, y + dy, ST7305_COLOR_BLACK);
                                if (bold) grid_plot(lcd, x + 8 + dx + 1, y + dy, ST7305_COLOR_BLACK);
                            }
                        }
                    }
                }
            }
            x += 16;
        } else {
            unsigned char ch = *p;
            if (ch >= 0x20 && ch <= 0x7e && FONT8X12) {
                for (int dy = 0; dy < 16; dy++) {
                    uint8_t bits = FONT8X12[ch - 0x20][dy];
                    for (int dx = 0; dx < 8; dx++) {
                        if (bits & (0x80 >> dx)) {
                            grid_plot(lcd, x + dx, y + dy, ST7305_COLOR_BLACK);
                            if (bold) grid_plot(lcd, x + dx + 1, y + dy, ST7305_COLOR_BLACK);
                        }
                    }
                }
            }
            x += 8;
        }
        p += n;
    }
}

static void grid_draw_rect_outline(st7305_handle_t *lcd, int x0, int y0, int x1, int y1, int radius)
{
    for (int x = x0 + radius; x <= x1 - radius; x++) {
        grid_plot(lcd, x, y0, ST7305_COLOR_BLACK);
        grid_plot(lcd, x, y1, ST7305_COLOR_BLACK);
    }
    for (int y = y0 + radius; y <= y1 - radius; y++) {
        grid_plot(lcd, x0, y, ST7305_COLOR_BLACK);
        grid_plot(lcd, x1, y, ST7305_COLOR_BLACK);
    }
    int x = radius, y = 0, error = 1 - radius;
    while (x >= y) {
        int lx = x0 + radius, rx = x1 - radius;
        int ty = y0 + radius, by = y1 - radius;
        grid_plot(lcd, lx - x, ty - y, ST7305_COLOR_BLACK);
        grid_plot(lcd, lx - y, ty - x, ST7305_COLOR_BLACK);
        grid_plot(lcd, rx + x, ty - y, ST7305_COLOR_BLACK);
        grid_plot(lcd, rx + y, ty - x, ST7305_COLOR_BLACK);
        grid_plot(lcd, lx - x, by + y, ST7305_COLOR_BLACK);
        grid_plot(lcd, lx - y, by + x, ST7305_COLOR_BLACK);
        grid_plot(lcd, rx + x, by + y, ST7305_COLOR_BLACK);
        grid_plot(lcd, rx + y, by + x, ST7305_COLOR_BLACK);
        ++y;
        if (error < 0) error += 2 * y + 1;
        else { --x; error += 2 * (y - x) + 1; }
    }
}

static void grid_render(ui_ctx_t *ctx)
{
    st7305_handle_t *lcd = ctx->lcd;
    if (!lcd) return;

    const os_theme_t *th = os_theme_get();
    if (th->draw_bg) th->draw_bg(ctx, lcd);
    else             st7305_clear(lcd, th->bg_color);

    const theme_host_t *host = os_theme_host();
    int total = host ? host->count() : 0;
    if (total <= 0) { s_selected = 0; grid_snap(); return; }
    if (s_selected < 0 || s_selected >= total) {
        s_selected = s_selected < 0 ? 0 : total - 1;
        grid_snap();
    }
    if (s_camera > (total - 1) / GRID_PER_PAGE * UI_SCREEN_W) grid_snap();

    int page = s_selected / GRID_PER_PAGE;
    int pages = (total + GRID_PER_PAGE - 1) / GRID_PER_PAGE;
    grid_sample((uint32_t)(esp_timer_get_time() / 1000));
    /* At most two visible pages. Text/borders clip horizontally during the slide. */
    int first_page = s_camera / UI_SCREEN_W;
    for (int p = first_page; p < pages && p <= first_page + 1; ++p) {
      int offset = p * UI_SCREEN_W - s_camera;
      if (offset >= UI_SCREEN_W) continue;
      for (int i = 0; i < GRID_PER_PAGE; i++) {
        int idx = p * GRID_PER_PAGE + i;
        if (idx >= total) break;

        int col = i % GRID_COLS;
        int row = i / GRID_COLS;
        int x0 = GRID_PAD_X + col * (GRID_CELL_W + GRID_GAP_X) + offset;
        int y0 = GRID_TOP_Y + row * (GRID_CELL_H + GRID_GAP_Y);
        int x1 = x0 + GRID_CELL_W - 1;
        int y1 = y0 + GRID_CELL_H - 1;
        int cx = (x0 + x1) / 2;
        bool sel = (idx == s_selected);

        grid_draw_rect_outline(lcd, x0, y0, x1, y1, 9);

        /* 图标 (44×44) + 16px 中文标签 */
        draw_main_icon_stretched(lcd, cx, y0 + 29, GRID_ICON_SZ, GRID_ICON_SZ,
                                 host->icon_idx(idx));
        grid_draw_label16(lcd, cx, y1 - 20, GRID_CELL_W - 8, host->label(idx), sel);
      }
    }
    int fx = s_focus_x + page * UI_SCREEN_W - s_camera;
    for (int border = 0; border < 3; ++border) {
        grid_draw_rect_outline(lcd, fx + border, s_focus_y + border,
            fx + GRID_CELL_W - 1 - border, s_focus_y + GRID_CELL_H - 1 - border, 9 - border);
    }

    /* 底栏分隔线 + 页码 + 按键说明 (y=276..299) */
    for (int x = 0; x < UI_SCREEN_W; x++) {
        st7305_draw_pixel(lcd, x, 276, ST7305_COLOR_BLACK);
    }
    char pstr[16];
    snprintf(pstr, sizeof(pstr), "%d/%d", page + 1, pages);
    ui_text16(lcd, 10, 280, pstr, false);

    static const char *k_hint = "BOOT:切换 KEY:进入 长按KEY:小智";
    int hw = grid_label_w(k_hint);
    /* Footer lies outside the animated clipping region. */
    ui_text16(lcd, UI_SCREEN_W - 10 - hw, 280, k_hint, false);
}

static bool grid_action(ui_ctx_t *ctx, os_action_t a)
{
    int total = HOST_COUNT();
    if (total <= 0) return true;
    if (s_selected >= total) s_selected = total - 1;
    if (s_selected < 0) s_selected = 0;
    int old_selected = s_selected;

    switch (a) {
    case OS_ACTION_LEFT:
        s_selected = (s_selected - 1 + total) % total;
        vibrator_sem(VIB_SEM_TICK);
        ctx->needs_redraw = true;
        break;
    case OS_ACTION_RIGHT:
        s_selected = (s_selected + 1) % total;
        vibrator_sem(VIB_SEM_TICK);
        ctx->needs_redraw = true;
        break;
    case OS_ACTION_UP:
        if (s_selected >= GRID_COLS) {
            s_selected -= GRID_COLS;
        } else {
            int last_row = ((total - 1) / GRID_COLS) * GRID_COLS;
            int cand = last_row + (s_selected % GRID_COLS);
            s_selected = (cand < total) ? cand : (total - 1);
        }
        ctx->needs_redraw = true;
        break;
    case OS_ACTION_DOWN:
        if (s_selected + GRID_COLS < total) {
            s_selected += GRID_COLS;
        } else {
            s_selected = s_selected % GRID_COLS;
            if (s_selected >= total) s_selected = 0;
        }
        ctx->needs_redraw = true;
        break;
    case OS_ACTION_CONFIRM:
        os_theme_host()->launch(ctx, s_selected);
        break;
    case OS_ACTION_BACK:
    case OS_ACTION_HOME:
        break;
    default:
        break;
    }
    if (s_selected != old_selected) grid_animate(ctx);
    return true;
}

static bool grid_touch(ui_ctx_t *ctx, int x, int y)
{
    int total = HOST_COUNT();
    if (total <= 0) return false;
    grid_sample((uint32_t)(esp_timer_get_time() / 1000));
    int first_page = s_camera / UI_SCREEN_W;
    for (int idx = first_page * GRID_PER_PAGE; idx < (first_page + 2) * GRID_PER_PAGE; ++idx) {
        if (idx >= total) break;
        int i = idx % GRID_PER_PAGE;
        int col = i % GRID_COLS;
        int row = i / GRID_COLS;
        int x0 = GRID_PAD_X + col * (GRID_CELL_W + GRID_GAP_X) + idx / GRID_PER_PAGE * UI_SCREEN_W - s_camera;
        int y0 = GRID_TOP_Y + row * (GRID_CELL_H + GRID_GAP_Y);
        if (x >= x0 && x < x0 + GRID_CELL_W && y >= y0 && y < y0 + GRID_CELL_H) {
            s_selected = idx;
            grid_snap();
            ctx->needs_redraw = true;
            os_theme_host()->launch(ctx, idx);
            return true;
        }
    }
    return false;
}

static void grid_enter(ui_ctx_t *ctx)
{
    int total = HOST_COUNT();
    if (total <= 0) s_selected = 0;
    else if (s_selected >= total) s_selected = total - 1;
    grid_snap();
    ctx->needs_redraw = true;
}

const theme_renderer_t r_grid = {
    .id     = "grid",
    .enter  = grid_enter,
    .exit   = NULL,
    .render = grid_render,
    .poll   = grid_poll,
    .action = grid_action,
    .touch  = grid_touch,
};
