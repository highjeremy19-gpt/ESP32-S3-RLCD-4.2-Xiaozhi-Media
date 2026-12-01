/**
 * page_book.c — 电子书页面模块（书库单列列表 + 阅读时双键翻页）.
 *
 * 按键规则（蓝牙/网页手柄连接时同样保留双键可用）：
 *   - 书库 / 目录 / 菜单：BOOT 短按(RIGHT/DOWN)=下一项(首尾循环)，KEY 短按(CONFIRM)=进入/确认，BOOT 长按(BACK)=返回上一级
 *   - 阅读正文（方向固定，不随屏幕旋转互换）：BOOT 短按(RIGHT/DOWN)=下一页，KEY 短按(CONFIRM/LEFT/UP)=上一页，BOOT 长按(BACK)=打开阅读菜单
 *   - 字号/字体/跳转进度滚轮：BOOT 短按=下一档(首尾循环)，KEY 短按=保存，BOOT 长按=取消
 */
#include "os.h"
#include "book_nav_policy.h"
#include "ui_common.h"
#include "book_reader.h"
#include "font_book.h"
#include "sd_scan.h"
#include "input.h"
#include "favorites.h"

#include "svc_nvs.h"
#include "svc_cfg.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include <dirent.h>
#include <sys/stat.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>

#define TAG "PBOOK"
#define BOOK_ROOT "/sdcard/books"
#define BNS "os_book"
#define BOOK_MAX_ITEMS 128
#define BOOK_STACK_MAX 6
#define BOOK_OPEN_HINT_MS 2500u
#define BOOK_MENU_GUARD_MS 180u

static bool is_book_file(const char *name) {
    if (!name || name[0] == '.') return false;
    size_t len = strlen(name);
    if (len < 5) return false;
    const char *e = name + len - 4;
    return (strcasecmp(e, ".txt") == 0) ||
           (strcasecmp(e, ".epub") == 0) ||
           (strcasecmp(e, ".fb2") == 0);
}

static const char *path_basename(const char *p) {
    if (!p) return "";
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static void strip_book_ext(const char *name, char *out, size_t cap) {
    if (!out || cap == 0) return;
    snprintf(out, cap, "%s", name ? name : "");
    char *dot = strrchr(out, '.');
    if (dot && (strcasecmp(dot, ".txt") == 0 || strcasecmp(dot, ".epub") == 0 || strcasecmp(dot, ".fb2") == 0)) {
        *dot = '\0';
    }
}

/* ==================== 阅读设置 (复用原 NVS 命名空间 os_book) ==================== */
static int  s_bs_fontsize = 1;      /* 0=16 1=24 2=32 3=48 */
static int  s_bs_font     = 0;      /* 0=内置 1=TF 字体 */
static char s_bs_tfname[64] = {0};
static int  s_bs_pagenum  = 1;      /* 显示进度 */
static int  s_bs_margin   = 1;      /* 0=收窄 1=中等 2=加宽 */
static int  s_bs_lineh    = 1;      /* 0=紧凑 1=标准 2=宽松 */
static int  s_bs_gap      = 1;      /* 0=紧凑 1=标准 2=宽松 */
static int  s_bs_indent   = 1;      /* 段落缩进 */
static int  s_bs_rot      = 2;      /* 0=上 1=下 2=左 3=右 (默认左) */
static int  s_bs_vib      = 1;      /* 震动 */

static const char *bs_font_path(void) {
    static char p[96];
    if (s_bs_font >= 1 && s_bs_tfname[0]) {
        snprintf(p, sizeof(p), "/sdcard/fonts/%.63s", s_bs_tfname);
        return p;
    }
    return "";
}

static void bs_load(void) {
    nvs_handle_t h;
    if (svc_nvs_open(BNS, NVS_READONLY, &h) == ESP_OK) {
        int32_t v;
        if (svc_nvs_get_i32(h, "fs", &v) == ESP_OK)
            s_bs_fontsize = (v < 0) ? 1 : (v > 3) ? 3 : (int)v;
        {
            char nm[64] = {0};
            size_t nl = sizeof(nm);
            if (svc_nvs_get_str(h, "ftn", nm, &nl) == ESP_OK && nm[0]) {
                snprintf(s_bs_tfname, sizeof(s_bs_tfname), "%.63s", nm);
                s_bs_font = 1;
            } else {
                s_bs_tfname[0] = 0;
                s_bs_font = 0;
            }
        }
        if (svc_nvs_get_i32(h, "pn", &v) == ESP_OK && v >= 0 && v <= 1) s_bs_pagenum = (int)v;
        if (svc_nvs_get_i32(h, "mg", &v) == ESP_OK && v >= 0 && v <= 2) s_bs_margin = (int)v;
        if (svc_nvs_get_i32(h, "lh", &v) == ESP_OK && v >= 0 && v <= 2) s_bs_lineh = (int)v;
        if (svc_nvs_get_i32(h, "gp", &v) == ESP_OK && v >= 0 && v <= 2) s_bs_gap = (int)v;
        if (svc_nvs_get_i32(h, "in", &v) == ESP_OK && v >= 0 && v <= 1) s_bs_indent = (int)v;
        if (svc_nvs_get_i32(h, "rt", &v) == ESP_OK && v >= 0 && v <= 3) s_bs_rot = (int)v;
        if (svc_nvs_get_i32(h, "vb", &v) == ESP_OK && v >= 0 && v <= 1) s_bs_vib = (int)v;
        if (svc_nvs_get_i32(h, "rot_ver", &v) != ESP_OK) s_bs_rot = 2;
        svc_nvs_close(h);
    }
}

static void bs_save(void) {
    svc_cfg_set_i32(BNS, "fs", s_bs_fontsize);
    svc_cfg_set_i32(BNS, "ft", s_bs_font);
    nvs_handle_t h;
    if (svc_nvs_open(BNS, NVS_READWRITE, &h) == ESP_OK) {
        svc_nvs_set_str(h, "ftn", s_bs_tfname);
        svc_nvs_commit(h);
        svc_nvs_close(h);
    }
    svc_cfg_set_i32(BNS, "pn", s_bs_pagenum);
    svc_cfg_set_i32(BNS, "mg", s_bs_margin);
    svc_cfg_set_i32(BNS, "lh", s_bs_lineh);
    svc_cfg_set_i32(BNS, "gp", s_bs_gap);
    svc_cfg_set_i32(BNS, "in", s_bs_indent);
    svc_cfg_set_i32(BNS, "rt", s_bs_rot);
    svc_cfg_set_i32(BNS, "vb", s_bs_vib);
    svc_cfg_set_i32(BNS, "rot_ver", 1);
}

static void bs_apply(void) {
    const char *fp = bs_font_path();
    if (fp[0]) {
        if (!font_book_select_file(fp)) {
            ESP_LOGW(TAG, "字体不可用 %s: %s → 回退内置", fp, font_book_error());
            s_bs_font = 0;
            s_bs_tfname[0] = 0;
            bs_save();
            font_book_select_embedded(0, font_book_size_px_for("", s_bs_fontsize));
        }
    } else {
        font_book_select_embedded(0, font_book_size_px_for("", s_bs_fontsize));
    }
    int sz_idx = (s_bs_fontsize < 0) ? 0 : s_bs_fontsize;
    book_reader_set_settings(false, 1, false, s_bs_pagenum != 0, s_bs_rot,
                             0, sz_idx, s_bs_margin, s_bs_lineh, s_bs_gap, s_bs_indent);
    book_reader_set_page_vib(s_bs_vib != 0);
}

static const char *bs_fs_name(void) {
    static char b[10];
    snprintf(b, sizeof(b), "%dpx", font_book_size_px_for(bs_font_path(), s_bs_fontsize));
    return b;
}
static const char *bs_font_name(void) {
    static char d[24];
    if (s_bs_tfname[0]) return font_book_short_name(s_bs_tfname, d, sizeof(d));
    return "\xe5\x86\x85\xe7\xbd\xae\xe5\xad\x97\xe4\xbd\x93"; /* 内置字体 */
}
static const char *bs_on_off(int v) { return v ? "\xe5\xbc\x80" : "\xe5\x85\xb3"; }
static const char *bs_mg_name(void) {
    return (s_bs_margin == 0) ? "\xe6\x94\xb6\xe7\xaa\x84" : (s_bs_margin == 2) ? "\xe5\x8a\xa0\xe5\xae\xbd" : "\xe4\xb8\xad\xe7\xad\x89";
}
static const char *bs_lh_name(void) {
    return (s_bs_lineh == 0) ? "\xe7\xb4\xa7\xe5\x87\x91" : (s_bs_lineh == 2) ? "\xe5\xae\xbd\xe6\x9d\xbe" : "\xe6\xa0\x87\xe5\x87\x86";
}
static const char *bs_gap_name(void) {
    return (s_bs_gap == 0) ? "\xe7\xb4\xa7\xe5\x87\x91" : (s_bs_gap == 2) ? "\xe5\xae\xbd\xe6\x9d\xbe" : "\xe6\xa0\x87\xe5\x87\x86";
}
static const char *bs_rot_name(void) {
    switch (s_bs_rot) { case 1: return "\xe4\xb8\x8b"; case 2: return "\xe5\xb7\xa6"; case 3: return "\xe5\x8f\xb3"; default: return "\xe4\xb8\x8a"; }
}
static int rot_next_cw(int rot) {
    static const int seq[4] = { 0, 2, 1, 3 };
    int i = 0;
    while (i < 4 && seq[i] != (rot & 3)) i++;
    return seq[(i + 1) & 3];
}

/* ==================== 屏幕旋转缓冲 ==================== */
static uint8_t *s_book_pfb  = NULL;
static uint8_t *s_book_flip = NULL;

static void book_rotation_off(ui_ctx_t *ctx) {
    if (ctx && ctx->lcd) st7305_set_rotation(ctx->lcd, 0, NULL);
    ui_set_portrait(false);
    if (ctx) ctx->map_touch = NULL;
}

static void book_rotation_ensure(ui_ctx_t *ctx) {
    int rot = s_bs_rot & 3;
    bool portrait = (rot == 2 || rot == 3);
    ui_set_rotation_mode(rot);
    if (portrait && !s_book_pfb)
        s_book_pfb = heap_caps_malloc(40 * 400, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (rot == 1 && !s_book_flip)
        s_book_flip = heap_caps_malloc(15000, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ctx && ctx->lcd)
        st7305_set_rotation(ctx->lcd, rot, portrait ? s_book_pfb : s_book_flip);
    input_set_screen_rotation(rot);
    if (ctx) ctx->map_touch = NULL;
}

/* ==================== 异步 TF 字体加载 ==================== */
static char s_tf_fonts[24][64];
static int  s_tf_font_n = 0;
static bool s_tf_font_dirty = true;
static volatile int s_font_load_st = 0;
static volatile int s_font_load_gen = 0;
static char s_font_load_path[128];
static char s_font_load_name[64];

static void tf_font_scan(void) {
    if (!s_tf_font_dirty) return;
    s_tf_font_dirty = false;
    s_tf_font_n = 0;
    DIR *d = opendir("/sdcard/fonts");
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && s_tf_font_n < 24) {
        if (e->d_name[0] == '.') continue;
        size_t l = strlen(e->d_name);
        if (l > 4 && strcasecmp(e->d_name + l - 4, ".lbf") == 0) {
            snprintf(s_tf_fonts[s_tf_font_n++], sizeof(s_tf_fonts[0]), "%.*s",
                     (int)sizeof(s_tf_fonts[0]) - 1, e->d_name);
        }
    }
    closedir(d);
}

static void font_load_task(void *arg) {
    int gen = (int)(intptr_t)arg;
    bool ok = font_book_select_file(s_font_load_path);
    s_font_load_st = (gen == s_font_load_gen) ? (ok ? 2 : 3) : 0;
    vTaskDelete(NULL);
}

static bool font_wait_render(ui_ctx_t *ctx, os_dlg_stack_t *d, void *ud) {
    (void)ud;
    st7305_handle_t *lcd = ctx->lcd;
    const int w = 240, h = 108;
    int x = (ui_screen_w() - w) / 2, y = (ui_screen_h() - h) / 2;
    fill_rect(lcd, x, y, x + w - 1, y + h - 1, ST7305_COLOR_WHITE);
    draw_dialog_frame(lcd, x, y, w, h, 2);
    ui_text16c(lcd, x + w / 2, y + 10, d->title, false);
    int pct = font_book_load_percent();
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int bx = x + 20, by = y + 38, bw = w - 40, bh = 18;
    draw_rect_outline(lcd, bx, by, bx + bw - 1, by + bh - 1, ST7305_COLOR_BLACK);
    int fillw = (bw - 4) * pct / 100;
    if (fillw > 0) fill_rect(lcd, bx + 2, by + 2, bx + 2 + fillw - 1, by + bh - 3, ST7305_COLOR_BLACK);
    char buf[32];
    snprintf(buf, sizeof(buf), "\xe8\xbd\xbd\xe5\x85\xa5\xe5\xad\x97\xe4\xbd\x93 %d%%", pct);
    ui_text16c(lcd, x + w / 2, by + bh + 6, buf, false);
    return true;
}

static bool font_wait_key(ui_ctx_t *ctx, os_dlg_stack_t *d, os_action_t a, void *ud) {
    (void)ctx; (void)d; (void)a; (void)ud;
    return true;
}

static void book_open_settings_menu(ui_ctx_t *ctx, int sel);

static void font_wait_poll(ui_ctx_t *ctx, os_dlg_stack_t *d, void *ud) {
    (void)d; (void)ud;
    if (s_font_load_st == 1) { ctx->needs_redraw = true; return; }
    if (s_font_load_st == 2) {
        s_bs_font = 1;
        snprintf(s_bs_tfname, sizeof(s_bs_tfname), "%s", s_font_load_name);
        int cnt = font_book_size_count();
        if (cnt > 0 && s_bs_fontsize >= cnt) s_bs_fontsize = cnt - 1;
        bs_save(); bs_apply();
    } else if (s_font_load_st == 3) {
        ESP_LOGW(TAG, "字体加载失败: %s", font_book_error());
    }
    s_font_load_st = 0;
    os_dialog_pop(ctx);
    ctx->needs_redraw = true;
}

static void font_wait_push(ui_ctx_t *ctx) {
    os_dlg_stack_t dlg;
    memset(&dlg, 0, sizeof(dlg));
    snprintf(dlg.title, sizeof(dlg.title), "\xe5\xad\x97\xe4\xbd\x93");
    dlg.count = 1;
    dlg.sel = -1;
    dlg.no_footer = true;
    dlg.on_render = font_wait_render;
    dlg.on_key    = font_wait_key;
    dlg.on_poll   = font_wait_poll;
    os_dialog_push(ctx, &dlg);
}

/* ==================== 单列书库数据结构 (PSRAM 分配) ==================== */
typedef enum {
    BK_VIEW_HOME = 0,
    BK_VIEW_RECENT,
    BK_VIEW_FAV,
    BK_VIEW_ALL,
    BK_VIEW_FOLDER,
} bk_view_t;

typedef struct {
    char name[96];
    char path[192];
    bool is_dir;
    int  pct;   /* -1=未读, 0..100 */
} bk_entry_t;

typedef struct {
    bk_view_t view;
    char dir[192];
    int  sel;
    int  scroll;
} bk_frame_t;

typedef struct {
    bk_entry_t items[BOOK_MAX_ITEMS];
    int count;
} bk_list_buf_t;

static bk_list_buf_t *s_list = NULL;
static bk_frame_t s_stack[BOOK_STACK_MAX];
static int s_depth = 0;
static char s_recent_path[192] = {0};
static int  s_recent_pct = -1;

static bool s_reader_open = false;
static bool s_last_hint_active = false;
static uint32_t s_menu_guard_until_ms = 0;

static bk_list_buf_t *list_buf_get(void) {
    if (!s_list) {
        s_list = heap_caps_calloc(1, sizeof(bk_list_buf_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_list) s_list = heap_caps_calloc(1, sizeof(bk_list_buf_t), MALLOC_CAP_8BIT);
    }
    return s_list;
}
static void list_buf_free(void) {
    if (s_list) { heap_caps_free(s_list); s_list = NULL; }
}

static bool file_exists(const char *path) {
    if (!path || !path[0]) return false;
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static void book_recent_load(void) {
    s_recent_path[0] = '\0';
    s_recent_pct = -1;
    nvs_handle_t h;
    if (svc_nvs_open(BNS, NVS_READONLY, &h) == ESP_OK) {
        size_t sz = sizeof(s_recent_path);
        if (svc_nvs_get_str(h, "last_path", s_recent_path, &sz) != ESP_OK)
            s_recent_path[0] = '\0';
        svc_nvs_close(h);
    }
    if (s_recent_path[0] && file_exists(s_recent_path)) {
        s_recent_pct = book_reader_peek_progress_pct(s_recent_path);
        if (s_recent_pct < 0) s_recent_pct = 0;
    } else {
        s_recent_path[0] = '\0';
    }
}

static int cmp_entry(const void *a, const void *b) {
    const bk_entry_t *ea = (const bk_entry_t *)a;
    const bk_entry_t *eb = (const bk_entry_t *)b;
    if (ea->is_dir != eb->is_dir) return ea->is_dir ? -1 : 1;
    return strcasecmp(ea->name, eb->name);
}

static void scan_books_recursive(const char *dir, bk_list_buf_t *buf, int depth) {
    if (!buf || buf->count >= BOOK_MAX_ITEMS || depth > 3) return;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && buf->count < BOOK_MAX_ITEMS) {
        if (e->d_name[0] == '.') continue;
        char full[256];
        int n = snprintf(full, sizeof(full), "%s/%s", dir, e->d_name);
        if (n <= 0 || (size_t)n >= sizeof(full)) continue;
        struct stat st;
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            scan_books_recursive(full, buf, depth + 1);
        } else if (S_ISREG(st.st_mode) && is_book_file(e->d_name)) {
            bk_entry_t *it = &buf->items[buf->count++];
            memset(it, 0, sizeof(*it));
            strip_book_ext(e->d_name, it->name, sizeof(it->name));
            snprintf(it->path, sizeof(it->path), "%s", full);
            it->is_dir = false;
            it->pct = book_reader_peek_progress_pct(full);
        }
    }
    closedir(d);
}

static void shelf_rebuild(void) {
    bk_list_buf_t *buf = list_buf_get();
    if (!buf) return;
    buf->count = 0;
    bk_frame_t *cur = &s_stack[s_depth];

    if (cur->view == BK_VIEW_HOME) {
        if (s_recent_path[0]) {
            bk_entry_t *it = &buf->items[buf->count++];
            memset(it, 0, sizeof(*it));
            char title[64];
            strip_book_ext(path_basename(s_recent_path), title, sizeof(title));
            snprintf(it->name, sizeof(it->name), "\xe7\xbb\xa7\xe7\xbb\xad\xe9\x98\x85\xe8\xaf\xbb: %s", title);
            snprintf(it->path, sizeof(it->path), "%s", s_recent_path);
            it->pct = s_recent_pct;
        }
        static const char *const kHomeLabels[5] = {
            "\xe6\x9c\x80\xe8\xbf\x91\xe9\x98\x85\xe8\xaf\xbb", /* 最近阅读 */
            "\xe6\x88\x91\xe7\x9a\x84\xe6\x94\xb6\xe8\x97\x8f", /* 我的收藏 */
            "\xe5\x85\xa8\xe9\x83\xa8\xe4\xb9\xa6\xe7\xb1\x8d", /* 全部书籍 */
            "\xe6\x96\x87\xe4\xbb\xb6\xe5\xa4\xb9",             /* 文件夹 */
            "\xe9\x98\x85\xe8\xaf\xbb\xe8\xae\xbe\xe7\xbd\xae", /* 阅读设置 */
        };
        for (int i = 0; i < 5; i++) {
            bk_entry_t *it = &buf->items[buf->count++];
            memset(it, 0, sizeof(*it));
            snprintf(it->name, sizeof(it->name), "%s", kHomeLabels[i]);
            it->pct = -1;
        }
    } else if (cur->view == BK_VIEW_RECENT) {
        if (s_recent_path[0]) {
            bk_entry_t *it = &buf->items[buf->count++];
            memset(it, 0, sizeof(*it));
            strip_book_ext(path_basename(s_recent_path), it->name, sizeof(it->name));
            snprintf(it->path, sizeof(it->path), "%s", s_recent_path);
            it->pct = s_recent_pct;
        }
    } else if (cur->view == BK_VIEW_FAV) {
        favorites_prune_missing();
        int fc = 0;
        const char *const *fl = favorites_list(FAV_ENGINE_BOOK, &fc);
        for (int i = 0; i < fc && buf->count < BOOK_MAX_ITEMS; i++) {
            if (!fl[i] || !file_exists(fl[i])) continue;
            bk_entry_t *it = &buf->items[buf->count++];
            memset(it, 0, sizeof(*it));
            strip_book_ext(path_basename(fl[i]), it->name, sizeof(it->name));
            snprintf(it->path, sizeof(it->path), "%s", fl[i]);
            it->pct = book_reader_peek_progress_pct(fl[i]);
        }
    } else if (cur->view == BK_VIEW_ALL) {
        scan_books_recursive(BOOK_ROOT, buf, 0);
        if (buf->count > 1) qsort(buf->items, (size_t)buf->count, sizeof(bk_entry_t), cmp_entry);
    } else if (cur->view == BK_VIEW_FOLDER) {
        const char *dir = cur->dir[0] ? cur->dir : BOOK_ROOT;
        DIR *d = opendir(dir);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL && buf->count < BOOK_MAX_ITEMS) {
                if (e->d_name[0] == '.') continue;
                char full[256];
                int n = snprintf(full, sizeof(full), "%s/%s", dir, e->d_name);
                if (n <= 0 || (size_t)n >= sizeof(full)) continue;
                struct stat st;
                if (stat(full, &st) != 0) continue;
                if (S_ISDIR(st.st_mode)) {
                    bk_entry_t *it = &buf->items[buf->count++];
                    memset(it, 0, sizeof(*it));
                    snprintf(it->name, sizeof(it->name), "[%s]", e->d_name);
                    snprintf(it->path, sizeof(it->path), "%s", full);
                    it->is_dir = true;
                    it->pct = -1;
                } else if (S_ISREG(st.st_mode) && is_book_file(e->d_name)) {
                    bk_entry_t *it = &buf->items[buf->count++];
                    memset(it, 0, sizeof(*it));
                    strip_book_ext(e->d_name, it->name, sizeof(it->name));
                    snprintf(it->path, sizeof(it->path), "%s", full);
                    it->is_dir = false;
                    it->pct = book_reader_peek_progress_pct(full);
                }
            }
            closedir(d);
            if (buf->count > 1) qsort(buf->items, (size_t)buf->count, sizeof(bk_entry_t), cmp_entry);
        }
    }

    if (buf->count <= 0) {
        cur->sel = 0;
        cur->scroll = 0;
    } else {
        if (cur->sel < 0) cur->sel = 0;
        if (cur->sel >= buf->count) cur->sel = buf->count - 1;
    }
}

static void shelf_push(bk_view_t view, const char *dir) {
    if (s_depth + 1 >= BOOK_STACK_MAX) return;
    s_depth++;
    memset(&s_stack[s_depth], 0, sizeof(bk_frame_t));
    s_stack[s_depth].view = view;
    if (dir) snprintf(s_stack[s_depth].dir, sizeof(s_stack[s_depth].dir), "%s", dir);
    shelf_rebuild();
}

static bool shelf_pop(void) {
    if (s_depth <= 0) return false;
    s_depth--;
    shelf_rebuild();
    return true;
}

/* ==================== 阅读设置弹窗 (书库 & 阅读内共用) ==================== */
static int s_settings_sel_cache = 0;

static void bs_size_wheel_cb(ui_ctx_t *ctx, int result, void *ud) {
    (void)ud;
    if (result < 0) return;
    s_bs_fontsize = result;
    bs_save(); bs_apply();
    os_dialog_pop(ctx); /* 关滚轮 */
    os_dialog_pop(ctx); /* 关旧设置列表 */
    book_open_settings_menu(ctx, 0);
}

static void bs_font_wheel_cb(ui_ctx_t *ctx, int result, void *ud) {
    (void)ud;
    if (result < 0) return;
    if (result == 0) {
        s_bs_font = 0;
        s_bs_tfname[0] = '\0';
        bs_save(); bs_apply();
        os_dialog_pop(ctx);
        os_dialog_pop(ctx);
        book_open_settings_menu(ctx, 1);
        return;
    }
    int fi = result - 1;
    if (fi < 0 || fi >= s_tf_font_n) return;
    char path[128];
    snprintf(path, sizeof(path), "/sdcard/fonts/%s", s_tf_fonts[fi]);
    if (font_book_is_cached(path)) {
        if (font_book_select_file(path)) {
            s_bs_font = 1;
            snprintf(s_bs_tfname, sizeof(s_bs_tfname), "%s", s_tf_fonts[fi]);
            int cnt = font_book_size_count();
            if (cnt > 0 && s_bs_fontsize >= cnt) s_bs_fontsize = cnt - 1;
            bs_save(); bs_apply();
        }
        os_dialog_pop(ctx);
        os_dialog_pop(ctx);
        book_open_settings_menu(ctx, 1);
        return;
    }
    if (s_font_load_st == 1) return;
    snprintf(s_font_load_path, sizeof(s_font_load_path), "%s", path);
    snprintf(s_font_load_name, sizeof(s_font_load_name), "%s", s_tf_fonts[fi]);
    s_font_load_st = 1;
    os_dialog_pop(ctx); /* 先关滚轮，再推加载进度窗 */
    font_wait_push(ctx);
    if (xTaskCreatePinnedToCore(font_load_task, "fontload", 4096,
                                (void *)(intptr_t)s_font_load_gen, 2, NULL, 0) != pdPASS) {
        s_font_load_st = 0;
        os_dialog_pop(ctx);
        if (font_book_select_file(path)) {
            s_bs_font = 1;
            snprintf(s_bs_tfname, sizeof(s_bs_tfname), "%s", s_tf_fonts[fi]);
            bs_save(); bs_apply();
        }
    }
}

static void book_settings_cb(ui_ctx_t *ctx, int result, void *ud) {
    (void)ud;
    if (result < 0) return;
    s_settings_sel_cache = result;
    if (result == 0) {
        static char s_sz_disp[8][10];
        static const char *s_sz_ptrs[8];
        int px[8];
        int n = font_book_size_options_for(bs_font_path(), px, 8);
        if (n <= 0) { px[0] = 24; n = 1; }
        for (int i = 0; i < n; i++) {
            snprintf(s_sz_disp[i], sizeof(s_sz_disp[i]), "%dpx", px[i]);
            s_sz_ptrs[i] = s_sz_disp[i];
        }
        int cur = (s_bs_fontsize < 0) ? 0 : (s_bs_fontsize >= n ? n - 1 : s_bs_fontsize);
        os_dialog_wheel(ctx, s_sz_ptrs, n, cur, bs_size_wheel_cb);
        return;
    }
    if (result == 1) {
        static char s_ft_disp[24][24];
        static const char *s_ft_ptrs[25];
        tf_font_scan();
        int n = 0, sel = 0;
        s_ft_ptrs[n++] = "\xe5\x86\x85\xe7\xbd\xae\xe5\xad\x97\xe4\xbd\x93";
        for (int i = 0; i < s_tf_font_n && n < 25; i++) {
            font_book_short_name(s_tf_fonts[i], s_ft_disp[i], sizeof(s_ft_disp[i]));
            s_ft_ptrs[n++] = s_ft_disp[i];
            if (s_bs_tfname[0] && strcmp(s_bs_tfname, s_tf_fonts[i]) == 0) sel = i + 1;
        }
        os_dialog_wheel(ctx, s_ft_ptrs, n, sel, bs_font_wheel_cb);
        return;
    }
    switch (result) {
    case 2: s_bs_margin = (s_bs_margin + 1) % 3; break;
    case 3: s_bs_lineh  = (s_bs_lineh + 1) % 3; break;
    case 4: s_bs_gap    = (s_bs_gap + 1) % 3; break;
    case 5: s_bs_indent ^= 1; break;
    case 6: s_bs_pagenum ^= 1; break;
    case 7: s_bs_rot = rot_next_cw(s_bs_rot); break;
    case 8: s_bs_vib ^= 1; break;
    default: break;
    }
    bs_save(); bs_apply();
    os_dialog_pop(ctx);
    book_open_settings_menu(ctx, result);
}

static void book_open_settings_menu(ui_ctx_t *ctx, int sel) {
    static char rows[9][36];
    static const char *ptrs[9];
    snprintf(rows[0], sizeof(rows[0]), "\xe5\xad\x97\xe5\x8f\xb7: %s", bs_fs_name());
    snprintf(rows[1], sizeof(rows[1]), "\xe5\xad\x97\xe4\xbd\x93: %s", bs_font_name());
    snprintf(rows[2], sizeof(rows[2]), "\xe8\xbe\xb9\xe8\xb7\x9d: %s", bs_mg_name());
    snprintf(rows[3], sizeof(rows[3]), "\xe8\xa1\x8c\xe8\xb7\x9d: %s", bs_lh_name());
    snprintf(rows[4], sizeof(rows[4]), "\xe5\xad\x97\xe8\xb7\x9d: %s", bs_gap_name());
    snprintf(rows[5], sizeof(rows[5]), "\xe7\xbc\xa9\xe8\xbf\x9b: %s", bs_on_off(s_bs_indent));
    snprintf(rows[6], sizeof(rows[6]), "\xe8\xbf\x9b\xe5\xba\xa6: %s", bs_on_off(s_bs_pagenum));
    snprintf(rows[7], sizeof(rows[7]), "\xe6\x97\x8b\xe8\xbd\xac: %s", bs_rot_name());
    snprintf(rows[8], sizeof(rows[8]), "\xe9\x9c\x87\xe5\x8a\xa8: %s", bs_on_off(s_bs_vib));
    for (int i = 0; i < 9; i++) ptrs[i] = rows[i];
    if (sel < 0 || sel >= 9) sel = 0;
    os_dialog_list(ctx, "\xe9\x98\x85\xe8\xaf\xbb\xe8\xae\xbe\xe7\xbd\xae", ptrs, 9, sel, book_settings_cb, NULL);
}

/* ==================== 阅读菜单 / 分组目录 / 跳转进度 / 书签 ==================== */
static uint32_t s_toc_group = 0;
static int s_bm_act_idx = -1;

static void book_open_toc_group(ui_ctx_t *ctx, uint32_t group, int sel);

static void book_toc_cb(ui_ctx_t *ctx, int result, void *ud) {
    (void)ud;
    if (result < 0) return;
    uint32_t total = book_reader_chapter_count();
    int kind = BOOK_TOC_ENTRY_CHAP;
    uint32_t chap_idx = 0;
    if (!book_toc_entry_decode(total, BOOK_TOC_GROUP_SIZE, s_toc_group, result, &kind, &chap_idx)) return;
    if (kind == BOOK_TOC_ENTRY_PREV) {
        os_dialog_pop(ctx);
        book_open_toc_group(ctx, s_toc_group > 0 ? s_toc_group - 1 : 0, 0);
    } else if (kind == BOOK_TOC_ENTRY_NEXT) {
        os_dialog_pop(ctx);
        book_open_toc_group(ctx, s_toc_group + 1, 0);
    } else {
        book_reader_jump_chapter(chap_idx);
        os_dialog_clear_all(ctx);
        s_menu_guard_until_ms = os_millis() + BOOK_MENU_GUARD_MS;
        ctx->needs_redraw = true;
    }
}

static void book_open_toc_group(ui_ctx_t *ctx, uint32_t group, int sel) {
    uint32_t total = book_reader_chapter_count();
    if (total == 0) {
        os_dialog_toast(ctx, book_reader_index_done()
            ? "\xe6\x9c\xac\xe4\xb9\xa6\xe6\x97\xa0\xe7\xab\xa0\xe8\x8a\x82\xe7\x9b\xae\xe5\xbd\x95"
            : "\xe7\x9b\xae\xe5\xbd\x95\xe6\x9e\x84\xe5\xbb\xba\xe4\xb8\xad\xef\xbc\x8c\xe8\xaf\xb7\xe7\xa8\x8d\xe5\x80\x99");
        return;
    }
    bool hp = false, hn = false;
    uint32_t st = 0, cc = 0;
    uint32_t cnt = book_toc_group_entries(total, BOOK_TOC_GROUP_SIZE, group, &hp, &hn, &st, &cc);
    if (cnt == 0) return;
    s_toc_group = st / BOOK_TOC_GROUP_SIZE;

    static char s_toc_rows[BOOK_TOC_GROUP_SIZE + 2][44];
    static const char *s_toc_ptrs[BOOK_TOC_GROUP_SIZE + 2];
    int n = 0;
    if (hp) {
        snprintf(s_toc_rows[n], sizeof(s_toc_rows[0]), "<< \xe4\xb8\x8a\xe4\xb8\x80\xe7\xbb\x84 (%lu-%lu)",
                 (unsigned long)(st - BOOK_TOC_GROUP_SIZE + 1), (unsigned long)st);
        s_toc_ptrs[n] = s_toc_rows[n]; n++;
    }
    for (uint32_t i = 0; i < cc; i++) {
        char ch[40] = {0};
        book_reader_chapter_get(st + i, ch, sizeof(ch), NULL);
        snprintf(s_toc_rows[n], sizeof(s_toc_rows[0]), "%s", ch[0] ? ch : "...");
        s_toc_ptrs[n] = s_toc_rows[n]; n++;
    }
    if (hn) {
        uint32_t ns = st + cc + 1;
        uint32_t ne = st + cc + BOOK_TOC_GROUP_SIZE;
        if (ne > total) ne = total;
        snprintf(s_toc_rows[n], sizeof(s_toc_rows[0]), "\xe4\xb8\x8b\xe4\xb8\x80\xe7\xbb\x84 (%lu-%lu) >>",
                 (unsigned long)ns, (unsigned long)ne);
        s_toc_ptrs[n] = s_toc_rows[n]; n++;
    }
    char title[40];
    snprintf(title, sizeof(title), "\xe7\x9b\xae\xe5\xbd\x95 (%lu-%lu/%lu)",
             (unsigned long)(st + 1), (unsigned long)(st + cc), (unsigned long)total);
    if (sel < 0 || sel >= n) sel = 0;
    os_dialog_list(ctx, title, s_toc_ptrs, n, sel, book_toc_cb, NULL);
}

static void book_jump_pct_cb(ui_ctx_t *ctx, int result, void *ud) {
    (void)ud;
    if (result < 0) return;
    int pct = result * 5;
    book_reader_jump_percent(pct);
    os_dialog_clear_all(ctx);
    s_menu_guard_until_ms = os_millis() + BOOK_MENU_GUARD_MS;
    ctx->needs_redraw = true;
}

static void book_open_bm_list(ui_ctx_t *ctx);

static void book_bm_act_cb(ui_ctx_t *ctx, int result, void *ud) {
    (void)ud;
    if (result == 0) {
        book_reader_bm_jump(s_bm_act_idx);
        os_dialog_clear_all(ctx);
        s_menu_guard_until_ms = os_millis() + BOOK_MENU_GUARD_MS;
        ctx->needs_redraw = true;
    } else if (result == 1) {
        book_reader_bm_delete(s_bm_act_idx);
        os_dialog_pop(ctx); /* 关二级菜单 */
        os_dialog_pop(ctx); /* 关旧书签列表 */
        if (book_reader_bm_count() > 0) book_open_bm_list(ctx);
        os_dialog_toast(ctx, "\xe5\xb7\xb2\xe5\x88\xa0\xe9\x99\xa4\xe4\xb9\xa6\xe7\xad\xbe");
    }
}

static void book_bm_list_cb(ui_ctx_t *ctx, int result, void *ud) {
    (void)ud;
    if (result < 0 || result >= book_reader_bm_count()) return;
    s_bm_act_idx = result;
    static const char *const acts[2] = {
        "\xe8\xb7\xb3\xe8\xbd\xac\xe5\x88\xb0\xe6\xad\xa4\xe4\xb9\xa6\xe7\xad\xbe", /* 跳转到此书签 */
        "\xe5\x88\xa0\xe9\x99\xa4\xe6\xad\xa4\xe4\xb9\xa6\xe7\xad\xbe",             /* 删除此书签 */
    };
    os_dialog_list(ctx, "\xe4\xb9\xa6\xe7\xad\xbe\xe6\x93\x8d\xe4\xbd\x9c", acts, 2, 0, book_bm_act_cb, NULL);
}

static void book_open_bm_list(ui_ctx_t *ctx) {
    int n = book_reader_bm_count();
    if (n <= 0) {
        os_dialog_toast(ctx, "\xe6\x9a\x82\xe6\x97\xa0\xe4\xb9\xa6\xe7\xad\xbe");
        return;
    }
    static char s_bm_rows[8][40];
    static const char *s_bm_ptrs[8];
    if (n > 8) n = 8;
    for (int i = 0; i < n; i++) {
        char t[32] = {0};
        uint32_t pg = 0;
        book_reader_bm_get(i, t, sizeof(t), &pg);
        snprintf(s_bm_rows[i], sizeof(s_bm_rows[0]), "%s", t[0] ? t : "...");
        s_bm_ptrs[i] = s_bm_rows[i];
    }
    os_dialog_list(ctx, "\xe4\xb9\xa6\xe7\xad\xbe\xe5\x88\x97\xe8\xa1\xa8", s_bm_ptrs, n, 0, book_bm_list_cb, NULL);
}

static void book_close_to_shelf(ui_ctx_t *ctx) {
    book_reader_save_now();
    book_reader_close();
    s_reader_open = false;
    s_last_hint_active = false;
    ctx->fullscreen = false;
    bs_load();
    book_recent_load();
    shelf_rebuild();
    s_menu_guard_until_ms = os_millis() + BOOK_MENU_GUARD_MS;
    ctx->needs_redraw = true;
}

static void book_read_menu_cb(ui_ctx_t *ctx, int result, void *ud) {
    (void)ud;
    if (result <= 0) { /* 取消 或 0=继续阅读 */
        s_menu_guard_until_ms = os_millis() + BOOK_MENU_GUARD_MS;
        return;
    }
    if (result == 1) { /* 章节目录 */
        uint32_t total = book_reader_chapter_count();
        int cur_ch = book_reader_current_chapter_index();
        int row = 0;
        uint32_t g = book_toc_group_for_chapter((uint32_t)(cur_ch < 0 ? 0 : cur_ch), total, BOOK_TOC_GROUP_SIZE, &row);
        book_open_toc_group(ctx, g, row);
        return;
    }
    if (result == 2) { /* 跳转进度 */
        static const char *const pcts[21] = {
            "0%","5%","10%","15%","20%","25%","30%","35%","40%","45%","50%",
            "55%","60%","65%","70%","75%","80%","85%","90%","95%","100%"
        };
        int cur = book_pct_wheel_step_for(book_reader_current_percent());
        os_dialog_wheel(ctx, pcts, 21, cur, book_jump_pct_cb);
        return;
    }
    if (result == 3) { /* 添加/取消收藏 */
        const char *p = book_reader_path();
        if (p && p[0]) {
            bool now_fav = favorites_toggle(FAV_ENGINE_BOOK, p);
            os_dialog_pop(ctx);
            os_dialog_toast(ctx, now_fav ? "\xe5\xb7\xb2\xe5\x8a\xa0\xe5\x85\xa5\xe6\x94\xb6\xe8\x97\x8f"
                                         : "\xe5\xb7\xb2\xe5\x8f\x96\xe6\xb6\x88\xe6\x94\xb6\xe8\x97\x8f");
        }
        return;
    }
    if (result == 4) { /* 添加书签 */
        int r = book_reader_bm_add();
        os_dialog_pop(ctx);
        os_dialog_toast(ctx, (r > 0) ? "\xe5\xb7\xb2\xe6\xb7\xbb\xe5\x8a\xa0\xe4\xb9\xa6\xe7\xad\xbe"
                           : (r == 0) ? "\xe5\xbd\x93\xe5\x89\x8d\xe9\xa1\xb5\xe5\xb7\xb2\xe6\x9c\x89\xe4\xb9\xa6\xe7\xad\xbe"
                                      : "\xe4\xb9\xa6\xe7\xad\xbe\xe5\xb7\xb2\xe6\xbb\xa1(8\xe6\x9d\xa1)");
        return;
    }
    if (result == 5) { /* 书签列表 */
        book_open_bm_list(ctx);
        return;
    }
    if (result == 6) { /* 阅读设置 */
        book_open_settings_menu(ctx, 0);
        return;
    }
    if (result == 7) { /* 返回书库 (唯一关闭书籍入口) */
        os_dialog_clear_all(ctx);
        book_close_to_shelf(ctx);
    }
}

static void book_open_read_menu(ui_ctx_t *ctx) {
    book_reader_clear_open_hint();
    const char *p = book_reader_path();
    bool is_fav = (p && p[0]) ? favorites_contains(FAV_ENGINE_BOOK, p) : false;
    static char s_toc_lbl[28];
    static char s_pct_lbl[28];
    static char s_bm_lbl[28];
    snprintf(s_toc_lbl, sizeof(s_toc_lbl), "\xe7\xab\xa0\xe8\x8a\x82\xe7\x9b\xae\xe5\xbd\x95 (%lu)",
             (unsigned long)book_reader_chapter_count());
    snprintf(s_pct_lbl, sizeof(s_pct_lbl), "\xe8\xb7\xb3\xe8\xbd\xac\xe8\xbf\x9b\xe5\xba\xa6 (%d%%)",
             book_reader_current_percent());
    snprintf(s_bm_lbl, sizeof(s_bm_lbl), "\xe4\xb9\xa6\xe7\xad\xbe\xe5\x88\x97\xe8\xa1\xa8 (%d)",
             book_reader_bm_count());
    const char *items[8] = {
        "\xe7\xbb\xa7\xe7\xbb\xad\xe9\x98\x85\xe8\xaf\xbb", /* 继续阅读 */
        s_toc_lbl,
        s_pct_lbl,
        is_fav ? "\xe5\x8f\x96\xe6\xb6\x88\xe6\x94\xb6\xe8\x97\x8f" : "\xe6\xb7\xbb\xe5\x8a\xa0\xe6\x94\xb6\xe8\x97\x8f",
        "\xe6\xb7\xbb\xe5\x8a\xa0\xe4\xb9\xa6\xe7\xad\xbe", /* 添加书签 */
        s_bm_lbl,
        "\xe9\x98\x85\xe8\xaf\xbb\xe8\xae\xbe\xe7\xbd\xae", /* 阅读设置 */
        "\xe8\xbf\x94\xe5\x9b\x9e\xe4\xb9\xa6\xe5\xba\x93", /* 返回书库 */
    };
    os_dialog_list(ctx, "\xe9\x98\x85\xe8\xaf\xbb\xe8\x8f\x9c\xe5\x8d\x95", items, 8, 0, book_read_menu_cb, NULL);
}

/* ==================== 打开书籍 ==================== */
static void book_open_file(ui_ctx_t *ctx, const char *path) {
    if (!path || !path[0]) return;
    bs_apply();
    if (book_reader_open(path)) {
        s_reader_open = true;
        ctx->fullscreen = true;
        book_reader_show_open_hint(BOOK_OPEN_HINT_MS);
        s_last_hint_active = true;
        s_menu_guard_until_ms = os_millis() + BOOK_MENU_GUARD_MS;
        ESP_LOGI(TAG, "打开书籍: %s", path);
    } else {
        os_dialog_toast(ctx, "\xe6\x96\x87\xe4\xbb\xb6\xe6\x8d\x9f\xe5\x9d\x8f");
    }
}

/* ==================== 单列书库渲染 ==================== */
static const char *shelf_title(const bk_frame_t *f) {
    switch (f->view) {
    case BK_VIEW_HOME:   return "\xe7\x94\xb5\xe5\xad\x90\xe4\xb9\xa6"; /* 电子书 */
    case BK_VIEW_RECENT: return "\xe6\x9c\x80\xe8\xbf\x91\xe9\x98\x85\xe8\xaf\xbb";
    case BK_VIEW_FAV:    return "\xe6\x88\x91\xe7\x9a\x84\xe6\x94\xb6\xe8\x97\x8f";
    case BK_VIEW_ALL:    return "\xe5\x85\xa8\xe9\x83\xa8\xe4\xb9\xa6\xe7\xb1\x8d";
    case BK_VIEW_FOLDER: return f->dir[0] ? path_basename(f->dir) : "\xe6\x96\x87\xe4\xbb\xb6\xe5\xa4\xb9";
    default:             return "\xe7\x94\xb5\xe5\xad\x90\xe4\xb9\xa6";
    }
}

static const char *shelf_empty_tip(const bk_frame_t *f) {
    switch (f->view) {
    case BK_VIEW_RECENT: return "\xe6\x9a\x82\xe6\x97\xa0\xe9\x98\x85\xe8\xaf\xbb\xe8\xae\xb0\xe5\xbd\x95";
    case BK_VIEW_FAV:    return "\xe6\x9a\x82\xe6\x97\xa0\xe6\x94\xb6\xe8\x97\x8f(\xe9\x98\x85\xe8\xaf\xbb\xe8\x8f\x9c\xe5\x8d\x95\xe5\x8f\xaf\xe6\xb7\xbb\xe5\x8a\xa0)";
    case BK_VIEW_FOLDER: return "\xe8\xaf\xa5\xe7\x9b\xae\xe5\xbd\x95\xe6\x9a\x82\xe6\x97\xa0\xe4\xb9\xa6\xe7\xb1\x8d";
    default:             return "\xe4\xb9\xa6\xe5\xba\x93\xe4\xb8\xba\xe7\xa9\xba(/sdcard/books)";
    }
}

static void clip_utf8_16px(const char *src, int max_w, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!src || max_w <= 0) return;
    if (ui_text16w(src) <= max_w) {
        snprintf(out, cap, "%s", src);
        return;
    }
    int limit = max_w - 16; /* 预留 ".." 宽度 */
    if (limit < 8) limit = 8;
    size_t pos = 0;
    int w = 0;
    const unsigned char *p = (const unsigned char *)src;
    while (*p && pos + 5 < cap) {
        size_t clen = 1;
        int cw = 8;
        if (*p >= 0xF0) { clen = 4; cw = 16; }
        else if (*p >= 0xE0) { clen = 3; cw = 16; }
        else if (*p >= 0xC0) { clen = 2; cw = 16; }
        if (w + cw > limit) break;
        for (size_t k = 0; k < clen && p[k]; k++) out[pos++] = (char)p[k];
        p += clen;
        w += cw;
    }
    if (pos + 3 < cap) { out[pos++] = '.'; out[pos++] = '.'; }
    out[pos] = '\0';
}

static void book_shelf_render(ui_ctx_t *ctx) {
    st7305_handle_t *lcd = ctx->lcd;
    if (!lcd) return;
    bk_list_buf_t *buf = list_buf_get();
    bk_frame_t *cur = &s_stack[s_depth];
    const int sw = ui_screen_w();
    const int sh = ui_screen_h();
    const int top_y = 28;
    const int row_h = 32;
    const int foot_h = 34;
    const int foot_y = sh - foot_h;

    /* 标题栏 */
    if (ui_text16_ready()) ui_text16(lcd, 10, top_y, shelf_title(cur), false);
    else draw_text(lcd, 10, top_y, shelf_title(cur), false);
    int list_y = top_y + 22;
    draw_hline(lcd, 8, sw - 9, list_y, ST7305_COLOR_BLACK);
    draw_hline(lcd, 8, sw - 9, list_y + 1, ST7305_COLOR_BLACK);
    list_y += 5;

    /* 底栏按键提示 */
    draw_hline(lcd, 8, sw - 9, foot_y, ST7305_COLOR_BLACK);
    const char *fl1 = "BOOT\xe4\xb8\x8b\xe4\xb8\x80\xe9\xa1\xb9  KEY\xe8\xbf\x9b\xe5\x85\xa5"; /* BOOT下一项 KEY进入 */
    const char *fl2 = "\xe9\x95\xbf\xe6\x8c\x89" "BOOT\xe8\xbf\x94\xe5\x9b\x9e";             /* 长按BOOT返回 */
    if (ui_text16_ready()) {
        ui_text16c(lcd, sw / 2, foot_y + 2,  fl1, false);
        ui_text16c(lcd, sw / 2, foot_y + 18, fl2, false);
    } else {
        draw_text_centered(lcd, foot_y + 4, fl1, false);
    }

    int avail_h = foot_y - list_y - 2;
    int max_vis = avail_h / row_h;
    if (max_vis < 1) max_vis = 1;

    if (!buf || buf->count == 0) {
        const char *tip = shelf_empty_tip(cur);
        int cy = list_y + avail_h / 2 - 12;
        if (ui_text16_ready()) ui_text16c(lcd, sw / 2, cy, tip, false);
        else draw_text_centered(lcd, cy, tip, false);
        return;
    }

    if (cur->sel < cur->scroll) cur->scroll = cur->sel;
    if (cur->sel >= cur->scroll + max_vis) cur->scroll = cur->sel - max_vis + 1;
    if (cur->scroll < 0) cur->scroll = 0;

    int end = cur->scroll + max_vis;
    if (end > buf->count) end = buf->count;
    for (int i = cur->scroll; i < end; i++) {
        int ry = list_y + (i - cur->scroll) * row_h;
        bool sel = (i == cur->sel);
        if (sel) fill_rect(lcd, 6, ry + 1, sw - 7, ry + row_h - 2, ST7305_COLOR_BLACK);

        char pct_s[10] = {0};
        int pct_w = 0;
        if (buf->items[i].pct >= 0) {
            snprintf(pct_s, sizeof(pct_s), "%d%%", buf->items[i].pct);
            pct_w = (ui_text16_ready() ? ui_text16w(pct_s) : text_width(pct_s)) + 10;
        }
        char line[112];
        snprintf(line, sizeof(line), "%s%s", sel ? "> " : "  ", buf->items[i].name);
        int max_w = sw - 22 - pct_w;
        if (max_w < 32) max_w = 32;
        if (ui_text16_ready()) {
            char clipped[112];
            clip_utf8_16px(line, max_w, clipped, sizeof(clipped));
            ui_text16(lcd, 10, ry + (row_h - 16) / 2, clipped, sel);
            if (pct_s[0]) ui_text16(lcd, sw - 10 - ui_text16w(pct_s), ry + (row_h - 16) / 2, pct_s, sel);
        } else {
            draw_text_capped(lcd, 10, ry + 4, line, sel, max_w);
            if (pct_s[0]) draw_text(lcd, sw - 10 - text_width(pct_s), ry + 4, pct_s, sel);
        }
    }
}

/* ==================== 模块生命周期与事件 ==================== */
static void p_book_enter(ui_ctx_t *ctx) {
    s_tf_font_dirty = true;
    bs_load();
    book_recent_load();
    s_depth = 0;
    memset(&s_stack[0], 0, sizeof(bk_frame_t));
    s_stack[0].view = BK_VIEW_HOME;
    shelf_rebuild();
    book_rotation_ensure(ctx);
    ctx->needs_redraw = true;
}

static void p_book_exit(ui_ctx_t *ctx) {
    list_buf_free();
    if (s_reader_open) {
        book_reader_save_now();
        book_reader_close();
        s_reader_open = false;
        ctx->fullscreen = false;
    }
    book_rotation_off(ctx);
    input_set_screen_rotation(0);
    s_font_load_gen++;
    if (s_font_load_st == 1) s_font_load_st = 0;
    font_book_release_all();
}

static void p_book_render(ui_ctx_t *ctx) {
    st7305_handle_t *lcd = ctx->lcd;
    if (!lcd) return;
    if (s_reader_open && book_reader_is_open()) {
        book_rotation_off(ctx);
        book_reader_render(lcd);
        ctx->fullscreen = true;
        return;
    }
    if (s_reader_open) {
        book_close_to_shelf(ctx);
    }
    book_rotation_ensure(ctx);
    ctx->fullscreen = false;
    st7305_clear(lcd, ST7305_COLOR_WHITE);
    book_shelf_render(ctx);
}

static void p_book_action(ui_ctx_t *ctx, os_action_t a) {
    /* 防长按松手/刚关菜单残余动作误触发翻页 */
    if (s_menu_guard_until_ms && (int32_t)(os_millis() - s_menu_guard_until_ms) < 0) {
        return;
    }
    s_menu_guard_until_ms = 0;

    if (s_reader_open) {
        if (a == OS_ACTION_BACK) {
            book_open_read_menu(ctx);
            ctx->needs_redraw = true;
            return;
        }
        /* 固定正文翻页方向，不随屏幕旋转互换，且蓝牙/网页手柄连接时同样保持双键可用 */
        if (a == OS_ACTION_RIGHT || a == OS_ACTION_DOWN) {
            if (!book_reader_step_page(+1)) {
                os_dialog_toast(ctx, "\xe5\xb7\xb2\xe6\x98\xaf\xe6\x9c\x80\xe5\x90\x8e\xe4\xb8\x80\xe9\xa1\xb5");
            }
            ctx->needs_redraw = true;
            return;
        }
        if (a == OS_ACTION_CONFIRM || a == OS_ACTION_LEFT || a == OS_ACTION_UP) {
            if (!book_reader_step_page(-1)) {
                os_dialog_toast(ctx, "\xe5\xb7\xb2\xe6\x98\xaf\xe7\xac\xac\xe4\xb8\x80\xe9\xa1\xb5");
            }
            ctx->needs_redraw = true;
            return;
        }
        return;
    }

    bk_list_buf_t *buf = list_buf_get();
    bk_frame_t *cur = &s_stack[s_depth];
    int n = buf ? buf->count : 0;

    if (a == OS_ACTION_DOWN || a == OS_ACTION_RIGHT) {
        if (n > 0) cur->sel = book_nav_wrap(cur->sel, +1, n);
        ctx->needs_redraw = true;
        return;
    }
    if (a == OS_ACTION_UP || a == OS_ACTION_LEFT) {
        if (n > 0) cur->sel = book_nav_wrap(cur->sel, -1, n);
        ctx->needs_redraw = true;
        return;
    }
    if (a == OS_ACTION_BACK) {
        if (shelf_pop()) {
            ctx->needs_redraw = true;
        } else {
            os_request_exit_confirm(ctx);
        }
        return;
    }
    if (a == OS_ACTION_CONFIRM) {
        if (n <= 0) {
            if (shelf_pop()) ctx->needs_redraw = true;
            return;
        }
        if (cur->view == BK_VIEW_HOME) {
            int offset = s_recent_path[0] ? 1 : 0;
            if (offset && cur->sel == 0) {
                book_open_file(ctx, s_recent_path);
            } else {
                int idx = cur->sel - offset;
                if (idx == 0) shelf_push(BK_VIEW_RECENT, NULL);
                else if (idx == 1) shelf_push(BK_VIEW_FAV, NULL);
                else if (idx == 2) shelf_push(BK_VIEW_ALL, NULL);
                else if (idx == 3) shelf_push(BK_VIEW_FOLDER, BOOK_ROOT);
                else if (idx == 4) book_open_settings_menu(ctx, 0);
            }
            ctx->needs_redraw = true;
            return;
        }
        bk_entry_t *it = &buf->items[cur->sel];
        if (it->is_dir) {
            shelf_push(BK_VIEW_FOLDER, it->path);
        } else {
            book_open_file(ctx, it->path);
        }
        ctx->needs_redraw = true;
    }
}

static void p_book_poll(ui_ctx_t *ctx) {
    if (s_reader_open) {
        bool active = book_reader_open_hint_active();
        if (s_last_hint_active && !active) {
            s_last_hint_active = false;
            ctx->needs_redraw = true;
        }
        if (book_reader_poll()) ctx->needs_redraw = true;
    }
}

static const os_module_t s_mod_book = {
    .name       = "book",
    .page_id    = OS_PAGE_BOOK,
    .on_enter   = p_book_enter,
    .on_exit    = p_book_exit,
    .render     = p_book_render,
    .action     = p_book_action,
    .touch      = NULL,
    .poll       = p_book_poll,
    .fullscreen = false,
};

void os_page_book_register(void) { os_register(&s_mod_book); }
