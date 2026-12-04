/**
 * page_mp3.c — MP3 播放器 页面模块 (P3 迁移).
 *
 * 从 menu_system.c 的 render_mp3_player / mp3_* 迁移:
 *   - 左: 当前歌名、光盘、进度和播放控件
 *   - 右: 编号列表，待选行反色，播放曲目单独标记
 *   - 按键: 上下=选曲, 确认=播放/暂停/切歌, 左右=选择上一/下一曲,
 *           左键长按=切循环模式, BOOT 长按=后台/停止菜单
 *   - 触摸: 列表=点歌 / 光盘=播放暂停 / 进度条=点击跳转(seek) / 循环按钮=切模式
 *   - 播完按循环模式自动切歌 (单曲=重播本曲 / 列表=下一首 / 随机=随机一首)
 *   - 私有 state 全部 static 留本文件.
 *
 * 注: 文件列表用 opendir 直读 /sdcard/media/mp3 (并兼容旧的 /sdcard/mp3), 不依赖 menu 组件.
 */
#include "os.h"
#include "music_control.h"
#include "music_metadata.h"
#include "ui_common.h"
#include "audio_player.h"
#include "radio_app.h"
#include "radio_service.h"
#include "freertos/semphr.h"
#include "sd_scan.h"
#include "vibrator.h"       /* V1.4.x: 随音乐震动 */
#include "input.h"          /* input_get_touch_multi: 按钮"按下即触发" */
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_attr.h"
#include "svc_nvs.h"
#include "svc_cfg.h"
#include "mp3_icons.h" /* V1.5.x: 完美图标/音乐 5 组无图标 (32x32) */
#include "text_marquee.h"
#include "ui_scroll.h"   /* ★ 2026-10-24: 全项目统一跟手滚动 (见 docs/列表滚动规范.md) */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <strings.h>
#include <stdlib.h>

#define TAG "MP3"

#define MP3_DIR         "/sdcard/mp3"        /* 主目录 (linit 指定) */
/* ★ 2026-10-25 linit 指定: 主目录回到 /sdcard/mp3。
 *   /sdcard/media/mp3 作为兼容目录仍然扫(老包/老文件不丢), 播放按文件实际目录拼路径。 */
static const char *const s_mp3_dirs[] = { "/sdcard/mp3", "/sdcard/media/mp3" };
#define MP3_DIR_COUNT   ((int)(sizeof(s_mp3_dirs) / sizeof(s_mp3_dirs[0])))
#define MAX_MP3_FILES   MUSIC_TRACK_LIMIT
#define MP3_FNAME_LEN   128

/* ============ 私有状态 ============ */
static music_track_t *s_tracks = NULL; /* 按 16 首扩容，仅使用 PSRAM */
static int s_capacity = 0;
static int  s_count   = 0;

static int  s_current = 0;
static int  s_sel     = 0;         /* 列表选中 */
static ui_scroll_t s_sc;           /* ★ 统一跟手滚动 (LIST 模式, 行吸附) */
static bool s_sc_ready = false;    /* ui_scroll_config 只调一次 */
static bool s_in_player = false;   /* 已在播放 */
/* ★ 2026-11-22: "待切歌"目标下标（-1=无）。自然播完时先记在这里，
 *   等音频任务真正退完再切 —— 避免在任务收尾期同步 stop+play 把 UI 卡住，
 *   也避免 track_ended() 的 consume 语义把"要切歌"这件事丢掉。 */
static int  s_pending_next = -1;
static uint32_t s_music_playback_id = 0;
static int  s_last_cd_angle = 0;
static bool s_scanned = false;

/* Xiaozhi 语音控制与后台续播状态 (仅主任务访问, MCP 通过信号量交接) */
static SemaphoreHandle_t s_cmd_mutex = NULL;
static SemaphoreHandle_t s_cmd_done  = NULL;
static portMUX_TYPE      s_cmd_lock  = portMUX_INITIALIZER_UNLOCKED;
static bool s_cmd_pending = false;
static bool s_cmd_ok      = false;
static bool s_cmd_handoff = false;
static char s_cmd_action[24];
static char s_cmd_query[128];
static char s_cmd_reply[320];

static bool s_suspended_active      = false;
static bool s_suspended_was_playing = false;
static int  s_suspended_idx         = -1;
static int  s_suspended_progress    = 0;

static int  s_deferred_play_idx     = -1;
static int  s_deferred_seek         = -1;

static int      s_pending_seek          = -1;
static uint32_t s_pending_seek_ready_ms = 0;

static bool s_toast_pending = false;
static char s_toast_msg[96];
static bool s_bg_track_changed = false;

/* V1.5.x: 音量竖滑条状态 — 点击音量图标弹出竖条, 拖动圆点调音量.
 * s_vol_slider 仅在触碰滑条时置位 (render 绘制 + touch 拖动共用) */
static bool     s_vol_slider  = false;
static bool     s_vol_drag    = false;   /* 正在拖动圆点 */
static int      s_vol_drag_y  = 0;       /* 拖动起点 y 基准 (防单点误触改音量) */
static uint32_t s_vol_slider_close_ms = 0;   /* 滑条弹出时刻 (自动收起用, 见下) */

static uint32_t s_last_scan_ms = 0;
static int     s_logged_count  = -1;

/* 循环模式: 0=单曲循环 1=列表循环 2=随机 (按钮点击 / 左键长按 切换) */
#define MP3_LOOP_SINGLE 0
#define MP3_LOOP_LIST   1
#define MP3_LOOP_RANDOM 2
#define MP3_LOOP_N      3
static int  s_loop_mode = MP3_LOOP_LIST;

/* V1.4.x: 随音乐震动开关 (NVS mp3/vib_music 持久化, 首次渲染懒加载) */
static bool s_vib_music = false;
static bool s_vib_music_loaded = false;

/* 曲库洗牌顺序表 (Fisher-Yates 真洗牌, 一轮内不重复) */
static uint8_t s_shuffle_order[MAX_MP3_FILES];
static int     s_shuffle_count = 0;
static int     s_shuffle_pos   = 0;

/* 持久化偏好 (循环模式 + 上次播放文件名) 与睡眠定时器 */
static bool     s_prefs_loaded = false;
static char     s_last_played_file[MP3_FNAME_LEN] = {0};
static uint32_t s_sleep_end_ms = 0;     /* 0 = 未开启 */
static int      s_sleep_preset_idx = 0; /* 0=关, 1=15分, 2=30分, 3=45分, 4=60分, 5=90分, 6=120分 */

/* 无触摸双键机型 BOOT 单击/双击检测 (单击向下选曲, 双击向上选曲) */
#define MP3_BOOT_DBL_GAP_MS  260u
#define MP3_BOOT_DBL_MAX_MS  500u
static bool     s_boot_click_pending = false;
static uint32_t s_boot_click_ms      = 0;
/* 循环模式图标由完美图标素材提供 (mp3_icon_loop_*, 见 mp3_icons.h) */
static const char *s_loop_toast[MP3_LOOP_N] = {
    "\xe5\x8d\x95\xe6\x9b\xb2\xe5\xbe\xaa\xe7\x8e\xaf",   /* 单曲循环 */
    "\xe5\x88\x97\xe8\xa1\xa8\xe5\xbe\xaa\xe7\x8e\xaf",   /* 列表循环 */
    "\xe9\x9a\x8f\xe6\x9c\xba\xe6\x92\xad\xe6\x94\xbe",   /* 随机播放 */
};
/* (已删除废弃变量 s_loop_tip_t0: 循环提示已改用 os_dialog_toast 标准模板) */
/* 进度条几何 (render / touch 共用) */
#define MP3_BAR_X1          186
#define MP3_BAR_PAD_BOTTOM  10
#define MP3_BAR_H           8
#define MP3_BAR_Y           214
#define MP3_BAR_X0          14
#define MP3_LIST_X          204
#define MP3_LIST_W         (UI_SCREEN_W - MP3_LIST_X)
#define MP3_TITLE_W         184
#define MP3_ROW_TEXT_X     (MP3_LIST_X + 5)
#define MP3_ROW_MARKER_X   (UI_SCREEN_W - 19)
#define MP3_ROW_TEXT_W     (MP3_ROW_MARKER_X - MP3_ROW_TEXT_X - 8)
#define MP3_ROW_TITLE_W    (MP3_ROW_TEXT_W - 32) /* 三位编号和间距 */
/* ==== V1.5.x: 光盘几何 (仅光盘, 已删除频谱视图) ==== */
#define MP3_CD_CX           100
#define MP3_CD_CY           128
#define MP3_CD_R            76
/* ==== 左栏单排控件：音量 / 上曲 / 播放暂停 / 下曲 / 循环 ==== */
#define MP3_BTN_SZ   32           /* 图标显示尺寸 (无框, 直接用素材位图) */
#define MP3_BTN_CY          252
#define MP3_AUX_CY          MP3_BTN_CY
#define MP3_BTN_X0          20           /* 音量 */
#define MP3_BTN_X1          60           /* 上一首 */
#define MP3_BTN_X2          100          /* 播放/暂停 */
#define MP3_BTN_X3          140          /* 下一首 */
#define MP3_BTN_X4          180          /* 循环模式 */
#define MP3_BTN_GAP  8            /* 相邻图标中心间隔 */
/* 音量竖向滑条 (V3, linit 2026-10-16): 音量图标正上方细竖线 + 大圆球上下拖动.
 * 球外一圈棋盘点圈(发白) ⇒ 压在光盘上也不糊住底图. */
#define MP3_VOL_CX        MP3_BTN_X0
#define MP3_VOL_YT        96
#define MP3_VOL_YB        (MP3_AUX_CY - 44)
#define MP3_VOL_HW        5
#define MP3_VOL_DOT_R     12
#define MP3_VOL_HALO      6
#define MP3_VOL_TOUCH     22
/* 右栏列表与底部按键说明分离。 */
#define MP3_LIST_TOP     52
#define MP3_LIST_BOTTOM  272

/* Whole rows keep ensure-visible and idle row snapping on the same grid.
 * The renderer adds 2px above the first row; exclude that padding here. */
static int mp3_list_height(void)
{
    return ((MP3_LIST_BOTTOM - MP3_LIST_TOP - 2) / 26) * 26;
}

/* 屏幕 x -> 进度千分比 (0..1000) */
static int mp3_x_to_progress(int x)
{
    int x0 = MP3_BAR_X0, x1 = MP3_BAR_X1;
    if (x1 <= x0) return 0;
    int p = (x - x0) * 1000 / (x1 - x0);
    return (p < 0) ? 0 : (p > 1000 ? 1000 : p);
}
/* 命中: 进度条 (上下各扩 12px 热区, 便于手指点中) */
static bool mp3_in_bar_zone(int x, int y)
{
    return (x >= MP3_BAR_X0 - 4 && x <= MP3_BAR_X1 + 4 &&
            y >= MP3_BAR_Y - 12 && y <= MP3_BAR_Y + MP3_BAR_H + 12);
}
/* NVS 持久化: 循环模式 + 上次播放文件名 */
static void mp3_prefs_load(void)
{
    if (s_prefs_loaded) return;
    s_prefs_loaded = true;
    uint8_t mode = svc_cfg_get_u8("mp3", "loop", MP3_LOOP_LIST);
    if (mode < MP3_LOOP_N) s_loop_mode = mode;
    nvs_handle_t h;
    if (svc_nvs_open("mp3", NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(s_last_played_file);
        if (svc_nvs_get_str(h, "last_file", s_last_played_file, &len) != ESP_OK) {
            s_last_played_file[0] = '\0';
        }
        svc_nvs_close(h);
    }
}

static void mp3_save_loop_mode(void)
{
    svc_cfg_set_u8("mp3", "loop", (uint8_t)s_loop_mode);
}

static void mp3_save_last_track(const char *filename)
{
    if (!filename || !filename[0]) return;
    if (strcmp(s_last_played_file, filename) == 0) return;
    snprintf(s_last_played_file, sizeof(s_last_played_file), "%s", filename);
    nvs_handle_t h;
    if (svc_nvs_open("mp3", NVS_READWRITE, &h) == ESP_OK) {
        if (svc_nvs_set_str(h, "last_file", s_last_played_file) == ESP_OK) {
            svc_nvs_commit(h);
        }
        svc_nvs_close(h);
    }
}

/* 切换循环模式: 单曲 -> 列表 -> 随机 -> 单曲 (并持久化到 NVS) */
static void mp3_loop_mode_next(void) {
    s_loop_mode = (s_loop_mode + 1) % MP3_LOOP_N;
    mp3_save_loop_mode();
}

/* 按循环模式计算下一首索引 (随机模式使用 Fisher-Yates 真洗牌, 一轮内不重复) */
static int mp3_next_index(void) {
    if (s_count <= 1) return s_current;
    if (s_loop_mode == MP3_LOOP_SINGLE) return s_current;   /* 单曲循环: 重播本曲 */
    if (s_loop_mode == MP3_LOOP_RANDOM) {
        int lim = s_count < MAX_MP3_FILES ? s_count : MAX_MP3_FILES;
        if (s_shuffle_count != lim || s_shuffle_pos >= s_shuffle_count) {
            for (int i = 0; i < lim; i++) s_shuffle_order[i] = (uint8_t)i;
            for (int i = lim - 1; i > 0; i--) {
                int j = (int)(esp_random() % (uint32_t)(i + 1));
                uint8_t tmp = s_shuffle_order[i];
                s_shuffle_order[i] = s_shuffle_order[j];
                s_shuffle_order[j] = tmp;
            }
            /* 新一轮首位不与刚播完的曲目重复 */
            if (lim > 1 && s_shuffle_order[0] == s_current) {
                int j = 1 + (int)(esp_random() % (uint32_t)(lim - 1));
                uint8_t tmp = s_shuffle_order[0];
                s_shuffle_order[0] = s_shuffle_order[j];
                s_shuffle_order[j] = tmp;
            }
            s_shuffle_count = lim;
            s_shuffle_pos = 0;
        }
        int n = s_shuffle_order[s_shuffle_pos++];
        if (n == s_current && s_shuffle_pos < s_shuffle_count) {
            n = s_shuffle_order[s_shuffle_pos++];
        }
        return n;
    }
    return (s_current + 1) % s_count;                       /* 列表循环: 下一首 */
}

static void mp3_scan_files(void) {
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    if (s_scanned && s_count > 0) return;
    /* count==0 时 SD 可能重新挂载: 限频重扫 (1Hz), 避免每帧 opendir 刷爆 IO/日志 */
    if (s_count == 0 && (now - s_last_scan_ms) < 1000) return;
    s_last_scan_ms = now;
    s_count = 0;
    for (int d = 0; d < MP3_DIR_COUNT; d++) {
        DIR *dir = opendir(s_mp3_dirs[d]);
        if (!dir) continue;
        struct dirent *ent;
        while ((ent = readdir(dir)) != NULL && s_count < MAX_MP3_FILES) {
            const char *n = ent->d_name;
            if (n[0] == '.' && (n[1] == '_' || strcmp(n, ".DS_Store") == 0)) continue;
            const char *dot = strrchr(n, '.');
            if (!dot || strcasecmp(dot, ".mp3") != 0) continue;
            /* 同名去重: 两个目录都放同一首时只留一份(优先 /sdcard/mp3) */
            bool dup = false;
            for (int j = 0; j < s_count; j++) {
                if (strcmp(s_tracks[j].filename, n) == 0) { dup = true; break; }
            }
            if (dup) continue;
            if (strlen(n) >= MP3_FNAME_LEN) continue; /* 不截断真实路径 */
            if (s_count == s_capacity) {
                int capacity = s_capacity + 16;
                if (capacity > MAX_MP3_FILES) capacity = MAX_MP3_FILES;
                music_track_t *tracks = heap_caps_malloc(capacity * sizeof(*tracks), MALLOC_CAP_SPIRAM);
                if (!tracks) { ESP_LOGW(TAG, "MP3 曲库 PSRAM 不足，保留 %d 首", s_count); break; }
                if (s_count) memcpy(tracks, s_tracks, s_count * sizeof(*tracks));
                free(s_tracks);
                s_tracks = tracks;
                s_capacity = capacity;
            }
            char path[256];
            snprintf(path, sizeof(path), "%s/%s", s_mp3_dirs[d], n);
            FILE *file = fopen(path, "rb");
            music_track_read(&s_tracks[s_count], file, n);
            s_tracks[s_count].directory = (uint8_t)d;
            if (file) fclose(file);
            s_count++;
        }
        closedir(dir);
    }
    /* 按标题 (同名按文件名) 做稳定插入排序, 避免 FAT readdir 返回乱序 */
    for (int i = 1; i < s_count; i++) {
        music_track_t key = s_tracks[i];
        int j = i - 1;
        while (j >= 0) {
            int cmp = strcasecmp(s_tracks[j].title, key.title);
            if (cmp == 0) cmp = strcasecmp(s_tracks[j].filename, key.filename);
            if (cmp <= 0) break;
            s_tracks[j + 1] = s_tracks[j];
            j--;
        }
        s_tracks[j + 1] = key;
    }
    /* 空结果不缓存: TF 卡重新挂载后会再次重扫 (受上面 1Hz 限频保护);
     * 修复: 挂载U盘卸载后回音乐页, 之前 count=0 导致永不重扫 → "没找到TF卡". */
    s_scanned = (s_count > 0);
    if (s_count != s_logged_count) {
        ESP_LOGI(TAG, "MP3 扫描: %d 个文件", s_count);
        s_logged_count = s_count;
    }
}

/* 旋转光盘 (纯整数 + Q14 查表加速, 零 sinf/cosf/sqrtf) */
static void mp3_draw_cd(st7305_handle_t *lcd, int cx, int cy, int r, int angle_deg) {
    static const int16_t k_sin90[91] = {
            0,   286,   572,   857,  1143,  1428,  1713,  1997,  2280,  2563,
         2845,  3126,  3406,  3686,  3964,  4240,  4516,  4790,  5063,  5334,
         5604,  5872,  6138,  6402,  6664,  6924,  7182,  7438,  7692,  7943,
         8192,  8438,  8682,  8923,  9162,  9397,  9630,  9860, 10087, 10311,
        10531, 10749, 10963, 11174, 11381, 11585, 11786, 11982, 12176, 12365,
        12551, 12733, 12911, 13085, 13255, 13421, 13583, 13741, 13894, 14044,
        14189, 14330, 14466, 14598, 14726, 14849, 14968, 15082, 15191, 15296,
        15396, 15491, 15582, 15668, 15749, 15826, 15897, 15964, 16026, 16083,
        16135, 16182, 16225, 16262, 16294, 16322, 16344, 16362, 16374, 16382,
        16384,
    };
    const int SCREEN_W = UI_SCREEN_W, SCREEN_H = UI_SCREEN_H;

    /* 1. 实心黑盘 + 内圈实心白盘: 整数中点圆 + draw_hline (零浮点 sqrtf) */
    int radii[2] = { r, r * 2 / 5 };
    st7305_color_t colors[2] = { ST7305_COLOR_BLACK, ST7305_COLOR_WHITE };
    for (int pass = 0; pass < 2; pass++) {
        int rr = radii[pass];
        st7305_color_t col = colors[pass];
        int x = rr, y = 0, err = 1 - rr;
        while (x >= y) {
            int spans[4][3] = {
                { cy + y, cx - x, cx + x },
                { cy - y, cx - x, cx + x },
                { cy + x, cx - y, cx + y },
                { cy - x, cx - y, cx + y },
            };
            for (int k = 0; k < 4; k++) {
                int yy = spans[k][0];
                if (yy < 0 || yy >= SCREEN_H) continue;
                int x0 = spans[k][1], x1 = spans[k][2];
                if (x0 < 0) x0 = 0;
                if (x1 >= SCREEN_W) x1 = SCREEN_W - 1;
                if (x0 <= x1) draw_hline(lcd, x0, x1, yy, col);
            }
            y++;
            if (err < 0) {
                err += 2 * y + 1;
            } else {
                x--;
                err += 2 * (y - x + 1);
            }
        }
    }

    /* 2. 三个同心圆环 (center_ring / inner_ring / outer_rim): 整数中点圆 8 路对称 */
    int inner_r = r * 2 / 5;
    int center_ring_r = r / 5;
    int ring_r[3] = { center_ring_r, r / 7, r };
    st7305_color_t ring_col[3] = { ST7305_COLOR_BLACK, ST7305_COLOR_BLACK, ST7305_COLOR_WHITE };
    for (int pass = 0; pass < 3; pass++) {
        int x = ring_r[pass], y = 0, err = 1 - ring_r[pass];
        st7305_color_t col = ring_col[pass];
        while (x >= y) {
            int pts[8][2] = {
                { cx + x, cy + y }, { cx - x, cy + y }, { cx + x, cy - y }, { cx - x, cy - y },
                { cx + y, cy + x }, { cx - y, cy + x }, { cx + y, cy - x }, { cx - y, cy - x },
            };
            for (int k = 0; k < 8; k++) {
                int px = pts[k][0], py = pts[k][1];
                if (px >= 0 && px < SCREEN_W && py >= 0 && py < SCREEN_H)
                    st7305_draw_pixel(lcd, px, py, col);
            }
            y++;
            if (err < 0) {
                err += 2 * y + 1;
            } else {
                x--;
                err += 2 * (y - x + 1);
            }
        }
    }

    /* 3. 中心标签纹理散点 (Q14 查表, 仅遍历命中 hash<50 的点) */
    int ring_span = inner_r - center_ring_r;
    if (ring_span < 1) ring_span = 1;
    int base_deg = angle_deg % 360;
    if (base_deg < 0) base_deg += 360;
    for (int a = 0; a < 360; a++) {
        int hash = (a * 73 + 37) % 181;
        if (hash < 50) {
            int dot_r = center_ring_r + 1 + (hash % ring_span);
            int d = a + base_deg;
            if (d >= 360) d -= 360;
            int s_q14, c_q14;
            if (d <= 90)       { s_q14 =  k_sin90[d];       c_q14 =  k_sin90[90 - d]; }
            else if (d <= 180) { s_q14 =  k_sin90[180 - d]; c_q14 = -k_sin90[d - 90]; }
            else if (d <= 270) { s_q14 = -k_sin90[d - 180]; c_q14 = -k_sin90[270 - d]; }
            else               { s_q14 = -k_sin90[360 - d]; c_q14 =  k_sin90[d - 270]; }
            int px = cx + ((dot_r * c_q14) >> 14);
            int py = cy + ((dot_r * s_q14) >> 14);
            if (px >= 0 && px < SCREEN_W && py >= 0 && py < SCREEN_H)
                st7305_draw_pixel(lcd, px, py, ST7305_COLOR_BLACK);
        }
    }

    /* 4. 8 条旋转高光辐条 (Q14 查表) */
    for (int i = 0; i < 8; i++) {
        int d = (base_deg + i * 45) % 360;
        int s_q14, c_q14;
        if (d <= 90)       { s_q14 =  k_sin90[d];       c_q14 =  k_sin90[90 - d]; }
        else if (d <= 180) { s_q14 =  k_sin90[180 - d]; c_q14 = -k_sin90[d - 90]; }
        else if (d <= 270) { s_q14 = -k_sin90[d - 180]; c_q14 = -k_sin90[270 - d]; }
        else               { s_q14 = -k_sin90[360 - d]; c_q14 =  k_sin90[d - 270]; }
        int x1 = cx + (((inner_r + 4) * c_q14) >> 14);
        int y1 = cy + (((inner_r + 4) * s_q14) >> 14);
        int x2 = cx + (((r - 4) * c_q14) >> 14);
        int y2 = cy + (((r - 4) * s_q14) >> 14);
        int nx = (-s_q14 + (s_q14 < 0 ? -8192 : 8192)) / 16384;
        int ny = ( c_q14 + (c_q14 < 0 ? -8192 : 8192)) / 16384;
        int steps = abs(x2 - x1) + abs(y2 - y1);
        if (steps < 1) steps = 1;
        for (int s2 = 0; s2 <= steps; s2++) {
            int px = x1 + (x2 - x1) * s2 / steps;
            int py = y1 + (y2 - y1) * s2 / steps;
            for (int w = -1; w <= 1; w++) {
                int wx = px + nx * w;
                int wy = py + ny * w;
                if (wx >= 0 && wx < SCREEN_W && wy >= 0 && wy < SCREEN_H)
                    st7305_draw_pixel(lcd, wx, wy, ST7305_COLOR_WHITE);
            }
        }
    }
}

static int mp3_play_at(int idx) {
    if (idx < 0 || idx >= s_count) return -1;
    s_current = idx;
    s_suspended_active = false;
    s_suspended_was_playing = false;
    s_pending_seek = -1;
    char path[256];
    const char *base = (s_tracks[idx].directory < MP3_DIR_COUNT)
                       ? s_mp3_dirs[s_tracks[idx].directory] : MP3_DIR;
    snprintf(path, sizeof(path), "%s/%s", base, s_tracks[idx].filename);
    if (!radio_app_audio_acquire(1)) return -1;
    int ret = audio_player_play(path);
    if (ret != 0) radio_app_audio_release(1);
    if (ret == 0) {
        s_music_playback_id = audio_player_get_playback_id();
        s_in_player = true;
        mp3_save_last_track(s_tracks[idx].filename);
    } else {
        ESP_LOGD(TAG, "播放失败: %s", path);
    }
    return ret;
}

/* EOF belongs to the playlist only while no other audio client replaced/stopped it. */
static bool mp3_owns_playback(void) {
    return s_music_playback_id != 0 &&
           s_music_playback_id == audio_player_get_playback_id();
}

static text_marquee_t s_title_scroll;
static char s_title_text[164];
static int s_title_index = -1;
static uint32_t s_title_playback_id;

static bool mp3_update_title(uint32_t now, audio_state_t state)
{
    char title[sizeof(s_title_text)] = {0};
    if (mp3_owns_playback() && s_tracks && s_current >= 0 && s_current < s_count &&
        (state == AUDIO_STATE_PLAYING || state == AUDIO_STATE_PAUSED))
        music_track_label(&s_tracks[s_current], title, sizeof(title));
    if (strcmp(title, s_title_text) || s_title_index != s_current ||
        s_title_playback_id != s_music_playback_id) {
        snprintf(s_title_text, sizeof(s_title_text), "%s", title);
        s_title_index = s_current;
        s_title_playback_id = s_music_playback_id;
        text_marquee_reset(&s_title_scroll, now);
        return true;
    }
    return text_marquee_tick(&s_title_scroll, s_title_text, MP3_TITLE_W, ui_text16w, now);
}

static text_marquee_t s_list_title_scroll;
static char s_list_title[164];
static int s_list_title_index = -1;

static bool mp3_update_list_title(uint32_t now)
{
    char title[sizeof(s_list_title)] = {0};
    if (s_tracks && s_sel >= 0 && s_sel < s_count)
        music_track_label(&s_tracks[s_sel], title, sizeof(title));
    if (s_list_title_index != s_sel || strcmp(s_list_title, title)) {
        snprintf(s_list_title, sizeof(s_list_title), "%s", title);
        s_list_title_index = s_sel;
        text_marquee_reset(&s_list_title_scroll, now);
        return true;
    }
    if (s_sc.pressed || ui_scroll_dragging(&s_sc)) {
        text_marquee_reset(&s_list_title_scroll, now);
        return false;
    }
    return text_marquee_tick(&s_list_title_scroll, s_list_title, MP3_ROW_TITLE_W, ui_text16w, now);
}

static int mp3_play_from_progress(int idx, int seek) {
    int ret = mp3_play_at(idx);
    if (ret == 0 && seek > 0 && seek < 1000) {
        s_pending_seek = seek;
        s_pending_seek_ready_ms = os_millis() + 150u;
    }
    return ret;
}

/* Both the physical controls and voice resume use the saved suspended position. */
static int mp3_resume_at(int idx) {
    int seek = (s_suspended_active && s_suspended_idx == idx)
               ? s_suspended_progress : -1;
    return mp3_play_from_progress(idx, seek);
}

/* 通用 1bpp 位图绘制 (无框纯图标, 位=1 黑). mirror=true 时水平翻转(用于"下一首"图标).
 * 素材 mp3_icon_prev_32/mp3_icon_next_32 方向相同, next 需翻转后才符合"向右=下一首"直觉. */
static void mp3_blit_1bpp_color(st7305_handle_t *lcd, int x0, int y0,
                                int w, int h, const uint8_t *src, bool mirror, uint8_t color); /* 前向声明 */

/* 实心圆 (音量滑条圆点用) */
/* 前向: 定义在下方 */
static void mp3_fill_circle(st7305_handle_t *lcd, int cx, int cy, int r, st7305_color_t c);

/* 横向胶囊填充 (两端半圆): 中间矩形 + 左右整圆。
 * 2026-10-29 linit: 进度条要做成"两头圆"的胶囊, 不能只是矩形加一个圆球。 */
static void mp3_pill_fill(st7305_handle_t *lcd, int x0, int x1, int y0, int y1,
                          st7305_color_t c)
{
    int r = (y1 - y0 + 1) / 2;
    int cy = (y0 + y1) / 2;
    if (r <= 0 || x1 - x0 < 2 * r) { fill_rect(lcd, x0, y0, x1, y1, c); return; }
    fill_rect(lcd, x0 + r, y0, x1 - r, y1, c);
    mp3_fill_circle(lcd, x0 + r, cy, r, c);
    mp3_fill_circle(lcd, x1 - r, cy, r, c);
}

static void mp3_fill_circle(st7305_handle_t *lcd, int cx, int cy, int r, st7305_color_t c) {
    for (int y = -r; y <= r; y++) {
        int yy = cy + y;
        if (yy < 0 || yy >= UI_SCREEN_H) continue;
        int half = (int)sqrtf((float)(r * r - y * y));
        int x0 = cx - half, x1 = cx + half;
        if (x0 < 0) x0 = 0;
        if (x1 >= UI_SCREEN_W) x1 = UI_SCREEN_W - 1;
        for (int x = x0; x <= x1; x++) st7305_draw_pixel(lcd, x, yy, c);
    }
}

/* 无框图标: 在 (cx,cy) 中心按素材原始尺寸 1:1 绘制 (1=黑), 不做缩放/不画背景框.
 * 各图标尺寸不同, 用各自的 W/H 宏 (见 mp3_icons.h). mirror=true 水平翻转. */
static void mp3_draw_icon(st7305_handle_t *lcd, int cx, int cy,
                          int w, int h, const uint8_t *icon, bool mirror)
{
    mp3_blit_1bpp_color(lcd, cx - w / 2, cy - h / 2, w, h, icon, mirror, ST7305_COLOR_BLACK);
}
/* 循环模式对应图标 (单曲/列表/随机) 及其尺寸 */
static const uint8_t *mp3_loop_icon_bitmap(int mode, int *w, int *h)
{
    switch (mode) {
    case MP3_LOOP_SINGLE: *w = mp3_icon_loop_single_32_W; *h = mp3_icon_loop_single_32_H; return mp3_icon_loop_single_32;
    case MP3_LOOP_RANDOM: *w = mp3_icon_loop_random_32_W; *h = mp3_icon_loop_random_32_H; return mp3_icon_loop_random_32;
    default:              *w = mp3_icon_loop_list_32_W;   *h = mp3_icon_loop_list_32_H;   return mp3_icon_loop_list_32;
    }
}
/* 播放/暂停图标 (原素材 48x48) */
static const uint8_t *mp3_playpause_bitmap(void)
{
    return (audio_player_get_state() == AUDIO_STATE_PLAYING) ? mp3_icon_pause_48 : mp3_icon_play_48;
}
/* Match the ten volume steps: 0 mute, 1-3 low, 4-6 medium, 7-9 high. */
static const uint8_t *mp3_volume_icon_bitmap(void) {
    int step = audio_player_vol_to_step(audio_player_get_volume());
    if (audio_player_is_muted() || step <= 0) return mp3_icon_vol_mute_32;
    if (step <= 3) return mp3_icon_vol_low_32;
    if (step <= 6) return mp3_icon_vol_32;
    return mp3_icon_vol_high_32;
}
/* 光盘下方 5 个无框图标: 音量 / 上曲 / 播放暂停 / 下曲 / 循环.
 * 各图标按素材原始尺寸 1:1 绘制 (不缩放), 以各自按钮中心 (按钮行以光盘中心居中). */
static void mp3_draw_control_icons(st7305_handle_t *lcd)
{
    int w, h;
    mp3_draw_icon(lcd, MP3_BTN_X0, MP3_AUX_CY, mp3_icon_vol_32_W, mp3_icon_vol_32_H, mp3_volume_icon_bitmap(), false);
    mp3_draw_icon(lcd, MP3_BTN_X1, MP3_BTN_CY, mp3_icon_prev_32_W, mp3_icon_prev_32_H, mp3_icon_prev_32, false);
    mp3_draw_icon(lcd, MP3_BTN_X2, MP3_BTN_CY, mp3_icon_play_48_W, mp3_icon_play_48_H, mp3_playpause_bitmap(), false);
    mp3_draw_icon(lcd, MP3_BTN_X3, MP3_BTN_CY, mp3_icon_next_32_W, mp3_icon_next_32_H, mp3_icon_next_32, true);   /* 下一首: 水平翻转 */
    { const uint8_t *ic = mp3_loop_icon_bitmap(s_loop_mode, &w, &h);
      mp3_draw_icon(lcd, MP3_BTN_X4, MP3_AUX_CY, w, h, ic, false); }
}

/* ==== 音量竖向滑条: 细竖线 + 大圆球(上下拖动) + 球外棋盘点圈(发白) ==== */
static int mp3_vol_slider_dot_y(void)
{
    int vol = audio_player_get_volume();
    int range = MP3_VOL_YB - MP3_VOL_YT;
    return MP3_VOL_YB - (range * vol / 100);
}
static int mp3_slider_y_to_vol(int y)
{
    int range = MP3_VOL_YB - MP3_VOL_YT;
    int t = MP3_VOL_YB - y;
    int v = (range <= 0) ? 100 : (t * 100 / range);
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    return v;
}
static bool mp3_in_vol_slider(int x, int y)
{
    if (x < MP3_VOL_CX - MP3_VOL_TOUCH || x > MP3_VOL_CX + MP3_VOL_TOUCH) return false;
    if (y < MP3_VOL_YT - MP3_VOL_TOUCH || y > MP3_VOL_YB + MP3_VOL_TOUCH) return false;
    return true;
}
/* 50% 棋盘点: 1bpp 上当"半透明发白"用, 压在光盘上不糊底图 */
static inline void mp3_dither_px(st7305_handle_t *lcd, int x, int y)
{
    if (((x + y) & 1) == 0) st7305_draw_pixel(lcd, x, y, ST7305_COLOR_BLACK);
}
/* 胶囊(圆头长条)填色: 半径 r, 两端圆心 (cx,yt)/(cx,yb), 中间用横线扫.
 * ★ 逐行扫描保证圆头与杆是**同一条路径**, 接缝处不会差 1px ⇒ 源头和棍子看起来是一体的。*/
static void mp3_capsule_fill(st7305_handle_t *lcd, int cx, int yt, int yb, int r,
                             st7305_color_t c)
{
    for (int y = yt - r; y <= yb + r; y++) {
        int yy = y;
        if (yy < yt) yy = yt; else if (yy > yb) yy = yb;
        int d = y - yy;
        int half = (int)lroundf(sqrtf((float)(r * r - d * d)));
        draw_hline(lcd, cx - half, cx + half, y, c);
    }
}
/* 胶囊轮廓 (1px): 同一套几何, 每行只取最左/最右两个像素 */
static void mp3_capsule_stroke(st7305_handle_t *lcd, int cx, int yt, int yb, int r,
                               st7305_color_t c)
{
    for (int y = yt - r; y <= yb + r; y++) {
        int yy = y;
        if (yy < yt) yy = yt; else if (yy > yb) yy = yb;
        int d = y - yy;
        int half = (int)lroundf(sqrtf((float)(r * r - d * d)));
        st7305_draw_pixel(lcd, cx - half, y, c);
        st7305_draw_pixel(lcd, cx + half, y, c);
    }
}
/* 绘制音量竖向滑条 (linit 2026-10-21 定稿):
 *  ① 棍子 = **白芯 + 黑轮廓 + 外面 3px 白圈** 三层 (白圈宽度与黑色圆球的白圈一致)
 *  ② 圆球 = 黑芯 + 3px 白圈
 *  ③ 不再有"已选段黑填充" —— 中间的黑色长条已去掉 */
static void mp3_draw_vol_slider(st7305_handle_t *lcd)
{
    const int cx = MP3_VOL_CX;
    const int hw = MP3_VOL_HW;
    int dy = mp3_vol_slider_dot_y();

    /* ① 棍子三层: 外白圈(3px) → 黑轮廓 → 白芯 */
    mp3_capsule_fill(lcd, cx, MP3_VOL_YT, MP3_VOL_YB, hw + 3, ST7305_COLOR_WHITE);
    mp3_capsule_stroke(lcd, cx, MP3_VOL_YT, MP3_VOL_YB, hw, ST7305_COLOR_BLACK);
    mp3_capsule_fill(lcd, cx, MP3_VOL_YT, MP3_VOL_YB, hw - 1, ST7305_COLOR_WHITE);

    /* ② 圆球: 白圈固定 3px + 黑芯 */
    mp3_fill_circle(lcd, cx, dy, MP3_VOL_DOT_R + 3, ST7305_COLOR_WHITE);
    mp3_fill_circle(lcd, cx, dy, MP3_VOL_DOT_R, ST7305_COLOR_BLACK);
}

/* ============ V1.4.x: 随音乐震动 (保留能力, 由 NVS 控制; 图标按钮已从 UI 移除) ============ */
#define MP3_VIB_ICON_W 20
#define MP3_VIB_ICON_H 20
/* 1bpp 位图画到 (x0,y0), 支持指定颜色 (1bpp 屏反白显示用).
 * mirror=true 时水平镜像 (dx 读源列 w-1-dx), 用于"下一首"图标素材翻转. */
static void mp3_blit_1bpp_color(st7305_handle_t *lcd, int x0, int y0,
                                int w, int h, const uint8_t *src, bool mirror, uint8_t color) {
    int bpr = (w + 7) >> 3;
    for (int dy = 0; dy < h; dy++) {
        for (int dx = 0; dx < w; dx++) {
            int sx = mirror ? (w - 1 - dx) : dx;
            if (src[dy * bpr + (sx >> 3)] & (0x80u >> (sx & 7)))
                st7305_draw_pixel(lcd, x0 + dx, y0 + dy, color);
        }
    }
}
/* 切换随音乐震动: 应用 + 存 NVS + toast (按钮已从 UI 移除, 保留接口供 NVS/复启用) */
/* 首次渲染懒加载 NVS 开关值 */
static void mp3_vib_load(void)
{
    if (s_vib_music_loaded) return;
    s_vib_music_loaded = true;
    if (svc_cfg_get_u8("mp3", "vib_music", 0)) {
        s_vib_music = true;
        vibrator_music_mode(true);
    }
}

/* ============ 渲染 ============ */
static void p_mp3_render(ui_ctx_t *ctx)
{
    st7305_handle_t *lcd = ctx->lcd;
    if (!lcd) return;

    mp3_scan_files();
    mp3_vib_load();           /* V1.4.x: 首次渲染懒加载"随音乐震动"开关 */
    st7305_clear(lcd, ST7305_COLOR_WHITE);

    audio_state_t astate = audio_player_get_state();
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    int progress = audio_player_get_progress();

    /* 循环切换提示已改用 os_dialog_toast 标准模板 (1s 自动关, 任意键/触摸关) */

    mp3_update_list_title(now_ms);
    int highlight_idx = s_sel;
    if (highlight_idx < 0) highlight_idx = 0;

    /* === 右侧编号列表 === */
    int list_x = MP3_LIST_X, list_w = MP3_LIST_W, list_y = MP3_LIST_TOP;
    char count_label[40];
    snprintf(count_label, sizeof(count_label), "歌曲 %d 首", s_count);
    ui_text16_song(lcd, list_x + 8, 30, count_label, false);
    int list_h = mp3_list_height();
    int line_h = 26;
    int max_visible = list_h / line_h;
    /* ★★★ 2026-10-24 统一滚动: 列表偏移只由 ui_scroll 管（像素级跟手 + 惯性 + 回弹）。
     *   ★ 2026-11-23: 条目数变化改走 ui_scroll_update() —— 只软更新内容长度，
     *   不再 init 清掉进行中的拖动/惯性（原写法删歌/刷新列表时会把拖动打断）。 */
    if (!s_sc_ready) { ui_scroll_config(&s_sc, UI_SCROLL_LIST, 0); s_sc_ready = true; }
    ui_scroll_update(&s_sc, line_h, list_h, s_count * line_h);
    /* 不在这里 ensure_visible —— 否则用户把选中项拖出视野后会被拉回来, 拖不动。
     * 只在按键上下选择时由 p_mp3_action 把人拉回可见区。 */

    int off   = ui_scroll_offset(&s_sc);
    int first = off / line_h;
    int sub   = off % line_h;

    for (int i = 0; i <= max_visible; i++) {
        int idx = i + first;
        if (idx < 0) continue;
        if (idx >= s_count) break;
        int yy = list_y + 2 + i * line_h - sub;
        if (yy >= MP3_LIST_BOTTOM) break;          /* 越过列表底: 停 */
        if (yy < list_y || yy + line_h > MP3_LIST_BOTTOM) continue;       /* 顶部被裁: 跳过 */
        char disp[164];
        music_track_label(&s_tracks[idx], disp, sizeof(disp));
        bool row_inv = idx == highlight_idx;
        bool playing_row = mp3_owns_playback() && idx == s_current &&
                           (astate == AUDIO_STATE_PLAYING || astate == AUDIO_STATE_PAUSED);
        st7305_color_t row_color = row_inv ? ST7305_COLOR_WHITE : ST7305_COLOR_BLACK;
        if (row_inv) fill_rect(lcd, list_x + 2, yy + 2, list_x + list_w - 5, yy + 23, ST7305_COLOR_BLACK);
        char number[12];
        snprintf(number, sizeof(number), "%02d", idx + 1);
        char window[164];
        if (idx == highlight_idx) {
            text_marquee_window(&s_list_title_scroll, s_list_title, MP3_ROW_TITLE_W,
                                ui_text16w, window, sizeof(window));
        } else {
            snprintf(window, sizeof(window), "%s", disp);
            size_t n = strlen(window);
            if (ui_text16w(window) > MP3_ROW_TITLE_W) {
                while (n && ui_text16w(window) + ui_text16w("…") > MP3_ROW_TITLE_W) {
                    n = utf8_drop_last(window, n);
                    window[n] = '\0';
                }
                snprintf(window + n, sizeof(window) - n, "…");
            }
        }
        int number_w = ui_text16w(number);
        int group_w = number_w + 8 + ui_text16w(window);
        int group_x = MP3_ROW_TEXT_X + (MP3_ROW_TEXT_W - group_w) / 2;
        ui_text16_song(lcd, group_x, yy + 5, number, row_inv);
        ui_text16_song(lcd, group_x + number_w + 8, yy + 5, window, row_inv);
        if (playing_row) {
            if (astate == AUDIO_STATE_PAUSED) {
                fill_rect(lcd, MP3_ROW_MARKER_X, yy + 8, MP3_ROW_MARKER_X + 1, yy + 17, row_color);
                fill_rect(lcd, MP3_ROW_MARKER_X + 5, yy + 8, MP3_ROW_MARKER_X + 6, yy + 17, row_color);
            } else {
                for (int dx = 0; dx < 6; ++dx)
                    for (int dy = dx; dy <= 10 - dx; ++dy)
                        st7305_draw_pixel(lcd, MP3_ROW_MARKER_X + dx, yy + 7 + dy, row_color);
            }
        }
    }

    if (s_count == 0) {
        /* 空曲库提示放在右栏，保持 16px 字号。 */
        int msg_cx = list_x + list_w / 2;
        ui_text16_song_c(lcd, msg_cx, 100,
                  "\xe6\x9c\xaa\xe6\x89\xbe\xe5\x88\xb0 MP3 \xe6\x96\x87\xe4\xbb\xb6", false); /* 未找到 MP3 文件 */
        ui_text16_song_c(lcd, msg_cx, 126,
                  "\xe8\xaf\xb7\xe6\x94\xbe\xe5\x85\xa5 MP3\xe6\x96\x87\xe4\xbb\xb6", false);  /* 请放入 MP3文件 */
    }

    int visible_rows = list_h / line_h;
    if (s_count > visible_rows) {
        int rail_x = UI_SCREEN_W - 3;
        int thumb_h = list_h * visible_rows / s_count;
        if (thumb_h < 8) thumb_h = 8;
        int max_off = (s_count - visible_rows) * line_h;
        int bounded_off = off < 0 ? 0 : (off > max_off ? max_off : off);
        int thumb_y = list_y + (list_h - thumb_h) * bounded_off / max_off;
        fill_rect(lcd, rail_x, list_y, rail_x, list_y + list_h - 1, ST7305_COLOR_BLACK);
        fill_rect(lcd, rail_x - 2, thumb_y, rail_x, thumb_y + thumb_h - 1, ST7305_COLOR_BLACK);
    }

    /* === 左侧: 播放控件 === */
    int cd_cx = MP3_CD_CX, cd_cy = MP3_CD_CY, cd_r = MP3_CD_R;
    int angle = 0;
    if (mp3_owns_playback() && astate == AUDIO_STATE_PLAYING) {
        angle = (int)((now_ms / 200u) * 6u % 360u);
    } else if (mp3_owns_playback() && astate == AUDIO_STATE_PAUSED) {
        angle = s_last_cd_angle;
    } else {
        angle = 0;
    }
    s_last_cd_angle = angle;
    mp3_draw_cd(lcd, cd_cx, cd_cy, cd_r, angle);

    /* 实际播放曲目单独显示，浏览待选列表时不改变。 */
    if (mp3_owns_playback() && s_tracks && s_current >= 0 && s_current < s_count &&
        (astate == AUDIO_STATE_PLAYING || astate == AUDIO_STATE_PAUSED)) {
        char window[164];
        mp3_update_title(now_ms, astate);
        text_marquee_window(&s_title_scroll, s_title_text, MP3_TITLE_W, ui_text16w, window, sizeof(window));
        int x = ui_text16w(s_title_text) > MP3_TITLE_W ? 8 : MP3_CD_CX - ui_text16w(window) / 2;
        ui_text16_song(lcd, x, 30, window, false);
    }

    if (!mp3_owns_playback() ||
        (astate != AUDIO_STATE_PLAYING && astate != AUDIO_STATE_PAUSED)) progress = 0;
    if (progress < 0) progress = 0;
    if (progress > 1000) progress = 1000;

    /* === 左栏进度条和单排控件 === */
    int bar_y = MP3_BAR_Y, bar_h = MP3_BAR_H;
    int bar_x0 = MP3_BAR_X0, bar_x1 = MP3_BAR_X1;
    int bar_w = bar_x1 - bar_x0 + 1;
    int played_w = bar_w * progress / 1000;
    int pill_r = bar_h / 2;                       /* 4: 两端半圆半径 */
    int cy = bar_y + bar_h / 2;

    /* ★ 2026-10-29 linit: 进度条做成**两端圆角的胶囊**, 不是矩形 + 一个圆球。
     *   顺序: 黑胶囊(整条) → 白胶囊(内缩 1px) → 已播放段(左端圆, 右端平)。 */
    mp3_pill_fill(lcd, bar_x0, bar_x1, bar_y, bar_y + bar_h - 1, ST7305_COLOR_BLACK);
    mp3_pill_fill(lcd, bar_x0 + 1, bar_x1 - 1, bar_y + 1, bar_y + bar_h - 2, ST7305_COLOR_WHITE);
    if (played_w > 0) {
        int px = bar_x0 + played_w;
        if (px > bar_x1 - 1) px = bar_x1 - 1;
        if (px > bar_x0 + pill_r) {
            fill_rect(lcd, bar_x0 + pill_r, bar_y + 1, px, bar_y + bar_h - 2, ST7305_COLOR_BLACK);
            mp3_fill_circle(lcd, bar_x0 + pill_r, cy, pill_r - 1, ST7305_COLOR_BLACK);
        }
    }
    /* ★ 进度小圆球(linit 2026-10-16): 白圈+黑芯, 标在当前播放位置(比音量球小) */
    {
        int kx = bar_x0 + played_w;
        int ky = bar_y + bar_h / 2;
        if (kx < bar_x0) kx = bar_x0;
        if (kx > bar_x1) kx = bar_x1;
        mp3_fill_circle(lcd, kx, ky, 7, ST7305_COLOR_WHITE);
        mp3_fill_circle(lcd, kx, ky, 5, ST7305_COLOR_BLACK);
    }
    /* 进度条两端下方显示 mm:ss 已播/总时长 (8x12 小字, 不遮挡圆盘与底部图标) */
    if (mp3_owns_playback() &&
        (astate == AUDIO_STATE_PLAYING || astate == AUDIO_STATE_PAUSED)) {
        int elapsed_sec = 0, total_sec = 0;
        if (audio_player_get_time_sec(&elapsed_sec, &total_sec)) {
            char t_el[12], t_tot[12];
            int em = elapsed_sec / 60, es = elapsed_sec % 60;
            if (em > 99) em = 99;
            snprintf(t_el, sizeof(t_el), "%02d:%02d", em, es);
            if (total_sec > 0) {
                int tm = total_sec / 60, ts = total_sec % 60;
                if (tm > 99) tm = 99;
                snprintf(t_tot, sizeof(t_tot), "%02d:%02d", tm, ts);
            } else {
                snprintf(t_tot, sizeof(t_tot), "--:--");
            }
            const int ty = MP3_BAR_Y + MP3_BAR_H + 2;
            for (int i = 0; t_el[i]; i++)
                draw_ascii_small(lcd, MP3_BAR_X0 + i * 8, ty, t_el[i], false);
            int rx = MP3_BAR_X1 + 1 - (int)strlen(t_tot) * 8;
            for (int i = 0; t_tot[i]; i++)
                draw_ascii_small(lcd, rx + i * 8, ty, t_tot[i], false);
        }
    }
    /* 音量滑条 (若已弹出) 优先绘制在图标之前避免被覆盖 */
    if (s_vol_slider) mp3_draw_vol_slider(lcd);
    mp3_draw_control_icons(lcd);   /* 音量 / 上曲 / 播放暂停 / 下曲 / 循环 */
    for (int x = 0; x < UI_SCREEN_W; ++x) st7305_draw_pixel(lcd, x, 281, ST7305_COLOR_BLACK);
    ui_text16_song(lcd, 6, 283, "KEY 播放/暂停", false);
    ui_text16_song(lcd, 184, 283, "BOOT 选曲(双击上) 长按菜单", false);
}

/* Selection is independent of playback; CONFIRM commits the pending song. */
static void mp3_select_delta(ui_ctx_t *ctx, int delta) {
    if (s_count <= 0) return;
    s_sel = (s_sel + delta + s_count) % s_count;
    ui_scroll_ensure_visible(&s_sc, s_sel * 26, 26);
    ctx->needs_redraw = true;
}

/* ============ 按键 ============ */
/* MP3 退出两键确认: 后台(退页音乐续播) / 退出(停音乐退页).
 * 复用 os_dialog 小确认模板 (no_footer+small): 弹窗内非按钮区=忽略(不关闭),
 * 返回键=-1=取消(弹窗自动关, 留在播放器); 手柄 LEFT/RIGHT 切换, CONFIRM=当前选中.
 * audio_player 解码任务是独立的, 离开 MP3 页不会自动停 → "后台"天然成立. */
static void mp3_exit_cb(ui_ctx_t *ctx, int result, void *ud) {
    (void)ud;
    if (result == 0) {            /* 后台: 退出页面, 音乐继续播 */
        os_dialog_clear_all(ctx);
        os_pop(ctx);
    } else if (result == 1) {     /* 退出: 停音乐 + 退页 */
        audio_player_stop();
        os_dialog_clear_all(ctx);
        os_pop(ctx);
    }
    /* result==-1 (返回键/弹窗外取消): 不操作, dlg_finish_top 自动关弹窗留在播放器 */
}
static void mp3_menu_cb(ui_ctx_t *ctx, int result, void *ud);

static void mp3_vol_wheel_cb(ui_ctx_t *ctx, int result, void *ud) {
    (void)ud;
    if (result < 0) return;
    if (result == 0) {
        audio_player_set_muted(true);
    } else {
        if (audio_player_is_muted()) audio_player_set_muted(false);
        audio_player_set_volume(audio_player_vol_to_percent(result));
    }
    /* Return to the parent menu and refresh its displayed volume step. */
    os_dialog_pop(ctx);
    os_dlg_stack_t *parent = os_dialog_top_mut(ctx);
    if (parent && parent->cb == mp3_menu_cb && parent->count > 0)
        snprintf(parent->items[0], sizeof(parent->items[0]), "音量: %d档", result);
    ctx->needs_redraw = true;
}

static void mp3_open_vol_wheel(ui_ctx_t *ctx) {
    static const char *const labels[AUDIO_VOL_STEPS] = {
        "0(\xe9\x9d\x99\xe9\x9f\xb3)", "1", "2", "3", "4", "5", "6", "7", "8", "9"
    };
    int cur = audio_player_is_muted() ? 0 : audio_player_vol_to_step(audio_player_get_volume());
    os_dialog_wheel(ctx, labels, AUDIO_VOL_STEPS, cur, mp3_vol_wheel_cb);
}

static void mp3_rescan_keep_current(void) {
    char prev_name[MP3_FNAME_LEN] = {0};
    bool had_track = false;
    int ref_idx = s_in_player ? s_current : (s_suspended_active ? s_suspended_idx : s_sel);
    if (ref_idx >= 0 && ref_idx < s_count && s_tracks) {
        snprintf(prev_name, sizeof(prev_name), "%s", s_tracks[ref_idx].filename);
        had_track = true;
    }
    sd_wait_ready(1200, true);
    s_scanned = false;
    s_last_scan_ms = 0;
    s_shuffle_count = 0;
    s_shuffle_pos = 0;
    mp3_scan_files();
    if (had_track && s_count > 0 && s_tracks) {
        for (int i = 0; i < s_count; i++) {
            if (strcmp(s_tracks[i].filename, prev_name) == 0) {
                s_current = i;
                s_sel = i;
                break;
            }
        }
    }
    if (s_count > 0) {
        if (s_current >= s_count) s_current = 0;
        if (s_sel >= s_count) s_sel = s_current;
    } else {
        s_current = 0;
        s_sel = 0;
    }
    if (s_sc_ready) {
        ui_scroll_update(&s_sc, 26, mp3_list_height(), s_count * 26);
        ui_scroll_ensure_visible(&s_sc, s_sel * 26, 26);
    }
}

#define MP3_SLEEP_PRESET_N 7
static const int s_sleep_preset_mins[MP3_SLEEP_PRESET_N] = { 0, 15, 30, 45, 60, 90, 120 };
static const char *const s_sleep_preset_labels[MP3_SLEEP_PRESET_N] = {
    "关闭定时",
    "15 分钟",
    "30 分钟",
    "45 分钟",
    "60 分钟 (1小时)",
    "90 分钟 (1.5小时)",
    "120 分钟 (2小时)",
};

static void mp3_loop_menu_cb(ui_ctx_t *ctx, int result, void *ud) {
    (void)ud;
    if (result < 0 || result >= MP3_LOOP_N) return;
    s_loop_mode = result;
    mp3_save_loop_mode();
    os_dialog_pop(ctx);
    os_dlg_stack_t *parent = os_dialog_top_mut(ctx);
    if (parent && parent->cb == mp3_menu_cb && parent->count > 1) {
        snprintf(parent->items[1], sizeof(parent->items[1]), "循环: %s", s_loop_toast[s_loop_mode]);
    }
    os_dialog_toast(ctx, s_loop_toast[s_loop_mode]);
    ctx->needs_redraw = true;
}

static void mp3_open_loop_menu(ui_ctx_t *ctx) {
    os_dialog_list(ctx, "循环模式", s_loop_toast, MP3_LOOP_N, s_loop_mode, mp3_loop_menu_cb, NULL);
}

static void mp3_sleep_menu_cb(ui_ctx_t *ctx, int result, void *ud) {
    (void)ud;
    if (result < 0 || result >= MP3_SLEEP_PRESET_N) return;
    s_sleep_preset_idx = result;
    int mins = s_sleep_preset_mins[result];
    char msg[36];
    if (mins > 0) {
        uint32_t end_ms = os_millis() + (uint32_t)mins * 60000u;
        if (end_ms == 0) end_ms = 1;
        s_sleep_end_ms = end_ms;
        snprintf(msg, sizeof(msg), "睡眠定时: %d分钟", mins);
    } else {
        s_sleep_end_ms = 0;
        snprintf(msg, sizeof(msg), "睡眠定时已关闭");
    }
    os_dialog_pop(ctx);
    os_dlg_stack_t *parent = os_dialog_top_mut(ctx);
    if (parent && parent->cb == mp3_menu_cb && parent->count > 4) {
        if (mins > 0) {
            snprintf(parent->items[4], sizeof(parent->items[4]), "定时: 剩%d分", mins);
        } else {
            snprintf(parent->items[4], sizeof(parent->items[4]), "定时: 关");
        }
    }
    os_dialog_toast(ctx, msg);
    ctx->needs_redraw = true;
}

static void mp3_open_sleep_menu(ui_ctx_t *ctx) {
    int cur = (s_sleep_end_ms != 0 && s_sleep_preset_idx > 0 && s_sleep_preset_idx < MP3_SLEEP_PRESET_N)
              ? s_sleep_preset_idx : 0;
    os_dialog_list(ctx, "睡眠定时", s_sleep_preset_labels, MP3_SLEEP_PRESET_N, cur, mp3_sleep_menu_cb, NULL);
}

static void mp3_menu_cb(ui_ctx_t *ctx, int result, void *ud) {
    (void)ud;
    if (result < 0) return;
    if (result == 0) {
        /* Keep the music menu underneath the volume wheel. */
        mp3_open_vol_wheel(ctx);
    } else if (result == 1) {
        mp3_open_loop_menu(ctx);
    } else if (result == 2) {
        bool ok = audio_player_seek_delta_sec(15);
        os_dialog_pop(ctx);
        os_dialog_toast(ctx, ok ? "已快进 15 秒" : "当前不可快进");
        ctx->needs_redraw = true;
    } else if (result == 3) {
        bool ok = audio_player_seek_delta_sec(-15);
        os_dialog_pop(ctx);
        os_dialog_toast(ctx, ok ? "已快退 15 秒" : "当前不可快退");
        ctx->needs_redraw = true;
    } else if (result == 4) {
        mp3_open_sleep_menu(ctx);
    } else if (result == 5) {
        mp3_rescan_keep_current();
        char msg[32];
        snprintf(msg, sizeof(msg), "曲库已刷新: %d 首", s_count);
        os_dialog_pop(ctx);
        os_dialog_toast(ctx, msg);
        ctx->needs_redraw = true;
    } else if (result == 6) {
        os_dialog_clear_all(ctx);
        os_pop(ctx);              /* 后台续播 */
    } else if (result == 7) {
        s_sleep_end_ms = 0;
        s_sleep_preset_idx = 0;
        audio_player_stop();
        os_dialog_clear_all(ctx);
        os_pop(ctx);              /* 停止退出 */
    }
}

static void mp3_open_menu(ui_ctx_t *ctx) {
    static char s_loop_item[30];
    static char s_vol_item[30];
    static char s_sleep_item[30];
    int step = audio_player_is_muted() ? 0 : audio_player_vol_to_step(audio_player_get_volume());
    snprintf(s_loop_item, sizeof(s_loop_item), "\xe5\xbe\xaa\xe7\x8e\xaf: %s", s_loop_toast[s_loop_mode]); /* 循环: xxx */
    snprintf(s_vol_item, sizeof(s_vol_item), "\xe9\x9f\xb3\xe9\x87\x8f: %d\xe6\xa1\xa3", step); /* 音量: N档 */
    if (s_sleep_end_ms != 0) {
        int32_t rem_ms = (int32_t)(s_sleep_end_ms - os_millis());
        int rem_min = (rem_ms > 0) ? ((rem_ms + 59999) / 60000) : 1;
        snprintf(s_sleep_item, sizeof(s_sleep_item), "定时: 剩%d分", rem_min);
    } else {
        snprintf(s_sleep_item, sizeof(s_sleep_item), "定时: 关");
    }
    const char *items[8] = {
        s_vol_item,
        s_loop_item,
        "快进 +15秒",
        "快退 -15秒",
        s_sleep_item,
        "刷新曲库",
        "后台续播",
        "停止退出",
    };
    os_dialog_list(ctx, "音乐操作", items, 8, 0, mp3_menu_cb, NULL);
}

static void mp3_exit_confirm(ui_ctx_t *ctx) {
    audio_state_t st = audio_player_get_state();
    /* 无触摸双键机型：长按 BOOT 统一弹出音乐操作菜单（无论播放/暂停/空闲都可调循环/音量/退出） */
    if (!input_has_touch()) {
        mp3_open_menu(ctx);
        return;
    }
    /* 仅正在播放才弹 后台/退出 两键确认; 暂停或空闲(列表/播完)直接退出, 不弹无意义弹窗.
     * 用户偏好: 没在播放音乐时返回就直接走, 不必确认. */
    if (st == AUDIO_STATE_PLAYING) {
        os_dlg_stack_t dlg;
        memset(&dlg, 0, sizeof(dlg));
        snprintf(dlg.title, sizeof(dlg.title), "\xe9\x80\x80\xe5\x87\xba\xe9\x9f\xb3\xe4\xb9\x90?"); /* 退出音乐? */
        snprintf(dlg.items[0], sizeof(dlg.items[0]), "\xe5\x90\x8e\xe5\x8f\xb0");  /* 后台 */
        snprintf(dlg.items[1], sizeof(dlg.items[1]), "\xe9\x80\x80\xe5\x87\xba");  /* 退出 */
        dlg.count = 2;
        dlg.sel = 0;              /* 默认选中"后台" (不打断播放) */
        dlg.cb = mp3_exit_cb;
        dlg.ud = NULL;
        dlg.no_footer = true;     /* 小确认模板: 无底部"返回"行 */
        dlg.small = true;         /* 小自适应确认弹窗 */
        os_dialog_push(ctx, &dlg);
    } else {
        os_pop(ctx);
    }
}

static void p_mp3_action(ui_ctx_t *ctx, os_action_t a)
{
    bool is_boot_step = !input_has_touch() &&
                        (a == OS_ACTION_RIGHT || (os_is_two_key_nav() && a == OS_ACTION_DOWN));
    if (!is_boot_step && s_boot_click_pending) {
        s_boot_click_pending = false;
        if (a == OS_ACTION_CONFIRM) mp3_select_delta(ctx, 1);
    }

    switch (a) {
    case OS_ACTION_UP:
    case OS_ACTION_LEFT:
        mp3_select_delta(ctx, -1);
        break;
    case OS_ACTION_DOWN:
    case OS_ACTION_RIGHT:
        if (is_boot_step) {
            uint32_t now = os_millis();
            if (s_boot_click_pending && (uint32_t)(now - s_boot_click_ms) <= MP3_BOOT_DBL_MAX_MS) {
                s_boot_click_pending = false;
                mp3_select_delta(ctx, -1);   /* 双击 BOOT: 向上切换歌曲 */
            } else {
                s_boot_click_pending = true;
                s_boot_click_ms = now;
            }
        } else {
            mp3_select_delta(ctx, 1);
        }
        break;
    case OS_ACTION_LONG_LEFT:
        /* 左键长按切循环模式；先前的 LEFT 仅移动待选歌曲，不开始播放。 */
        mp3_loop_mode_next();
        os_dialog_toast(ctx, s_loop_toast[s_loop_mode]);   /* 标准提示模板 (1s 自动关) */
        ctx->needs_redraw = true;
        break;
    case OS_ACTION_CONFIRM:
        if (s_count == 0) break;
        if (s_sel != s_current || !s_in_player) {
            mp3_play_at(s_sel);          /* 选新歌 */
        } else {
            audio_state_t st = audio_player_get_state();
            if (st == AUDIO_STATE_PLAYING) audio_player_pause();
            else if (st == AUDIO_STATE_PAUSED) (radio_app_audio_acquire(1) ? (audio_player_resume(),0) : -1);
            else mp3_resume_at(s_sel);
        }
        ctx->needs_redraw = true;
        break;
    case OS_ACTION_LONG_PRESS:
        mp3_open_menu(ctx);
        break;
    case OS_ACTION_BACK:
        mp3_exit_confirm(ctx);   /* 三选: 取消(留页)/后台(续播)/关闭(停乐).
                                    HOME 由 os_core 直接 os_pop_to_main (音乐转后台), 此处不处理 */
        break;
    default:
        break;
    }
}

/* ============ 每帧轮询: 播放中持续重绘 + 音量滑条拖动 ============ */
/* 图标点击命中: 以按钮为中心 ±24px 见方 (图标 32 + 余量) */
static bool mp3_in_icon(int x, int y, int cx, int cy)
{
    int h = 24;
    return (x >= cx - h && x <= cx + h &&
            y >= cy - h && y <= cy + h);
}
/* 弹出/收起 音量滑条 */
static void mp3_vol_slider_toggle(ui_ctx_t *ctx)
{
    s_vol_slider = !s_vol_slider;
    s_vol_drag = false;
    s_vol_slider_close_ms = 0;
    ctx->needs_redraw = true;
}
/* 按下音量大图标 (touchez 调用) */
static void p_mp3_poll(ui_ctx_t *ctx)
{
    /* ★★★ 2026-10-24 统一滚动: 右侧列表区喂给 ui_scroll。
     *   一旦开始拖动, 即使手指滑出列表区也继续跟手（靠 s_sc.pressed 判断）。 */
    {
        int tx = 0, ty = 0;
        bool down = input_get_touch_pos(&tx, &ty);
        if (down && ((tx >= MP3_LIST_X && ty >= MP3_LIST_TOP && ty < MP3_LIST_BOTTOM) || s_sc.pressed)) {
            if (ui_scroll_touch_xy(&s_sc, tx, ty, down)) ctx->needs_redraw = true;
        } else if (!down && s_sc.pressed) {
            ui_scroll_touch_xy(&s_sc, tx, ty, false);
        }
        if (ui_scroll_poll(&s_sc)) ctx->needs_redraw = true;
    }

    audio_state_t st = audio_player_get_state();
    if (mp3_update_title((uint32_t)(esp_timer_get_time() / 1000), st))
        ctx->needs_redraw = true;

    /* 音量滑条拖动: 只有"真拖动"(位移 ≥4px)才改音量.
     * 修复: 点开滑条/单点触碰到滑条不应立刻把音量清成 0 (误触"一碰就哑"). */
    if (s_vol_slider) {
        tp_point_t pts[TP_MAX_POINTS];
        int n = 0;
        input_get_touch_multi(pts, &n);
        for (int i = 0; i < n; i++) {
            if (!pts[i].pressed) continue;
            int px = pts[i].x, py = pts[i].y;
            if (mp3_in_vol_slider(px, py)) {
int ddy = py - s_vol_drag_y;
                if (!s_vol_drag) {
                    s_vol_drag = true;      /* 记录起始基准, 本帧不改音量 */
                    s_vol_drag_y = py;
                } else if (ddy > 4 || ddy < -4) {  /* 真拖动才实时调音量 */
                    audio_player_set_volume(mp3_slider_y_to_vol(py));
                    s_vol_drag_y = py;
                    ctx->needs_redraw = true;
                }
                break;
            }
        }
    }

    /* 自然播完自动切歌已移至全局后台服务 music_background_tick() */
    if (s_bg_track_changed) {
        s_bg_track_changed = false;
        ctx->needs_redraw = true;
    }

    /* Voice/menu volume changes must redraw even while music is paused. */
    static const uint8_t *last_volume_icon = NULL;
    const uint8_t *volume_icon = mp3_volume_icon_bitmap();
    if (volume_icon != last_volume_icon) {
        last_volume_icon = volume_icon;
        ctx->needs_redraw = true;
    }

    /* 无触摸机型 BOOT 单击超时提交: 未在窗口内迎来第 2 次按键则向下选曲 */
    if (s_boot_click_pending) {
        uint32_t dt = (uint32_t)(os_millis() - s_boot_click_ms);
        if (dt > MP3_BOOT_DBL_MAX_MS || (dt >= MP3_BOOT_DBL_GAP_MS && !input_any_hw_pressed())) {
            s_boot_click_pending = false;
            mp3_select_delta(ctx, 1);
        }
    }

    static uint32_t last_animation_ms;
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    if (mp3_update_list_title(now_ms)) ctx->needs_redraw = true;
    if (mp3_owns_playback() && st == AUDIO_STATE_PLAYING && (uint32_t)(now_ms - last_animation_ms) >= 200u) {
        last_animation_ms = now_ms;
        ctx->needs_redraw = true;
    }
}

/* ============ 触摸: 5 个控制图标 / 滑条 / 进度条 / 列表 / 光盘 ============ */
static bool p_mp3_touch(ui_ctx_t *ctx, int x, int y)
{
    const int list_x = MP3_LIST_X, list_w = MP3_LIST_W, list_y = MP3_LIST_TOP, line_h = 26;
    int cd_dx = x - MP3_CD_CX, cd_dy = y - MP3_CD_CY;
    bool on_disc = cd_dx * cd_dx + cd_dy * cd_dy <= MP3_CD_R * MP3_CD_R;

    /* ★ 2026-10-24 统一滚动: 手指在列表上拖动时吃掉这一下 —— 不点选、不切歌。
     *   `true` 表示事件已消费, 上层不会再当点击处理。 */
    if (ui_scroll_dragging(&s_sc)) return true;

    /* 音量滑条区 (已打开): 点滑条圆点附近=拖动 (poll 持续调), 点图标区域外空白=收起 */
    if (s_vol_slider) {
        if (mp3_in_vol_slider(x, y)) {
            /* 只在按下时记录拖动起点, 不改音量; 实时调音量交给 poll 的位移门控 */
            if (!s_vol_drag) { s_vol_drag = true; s_vol_drag_y = y; }
            ctx->needs_redraw = true;
            return true;
        }
        /* 点击非滑条区域 → 收起滑条 (回到正常交互) */
        if (!mp3_in_icon(x, y, MP3_BTN_X0, MP3_AUX_CY)) {
            s_vol_slider = false;
            s_vol_drag = false;
            ctx->needs_redraw = true;
        }
    }

    /* 播放控制图标 (左栏单排): 优先级最高 */
    if (mp3_in_icon(x, y, MP3_BTN_X0, MP3_AUX_CY)) {   /* 音量: 弹出/收起滑条 */
        mp3_vol_slider_toggle(ctx);
        return true;
    }
    if (mp3_in_icon(x, y, MP3_BTN_X1, MP3_BTN_CY)) {   /* 上一首 */
        if (s_count > 0) {
            audio_player_stop();
            mp3_play_at((s_current - 1 + s_count) % s_count);
            s_sel = s_current;
            ui_scroll_ensure_visible(&s_sc, s_sel * 26, 26);
            ctx->needs_redraw = true;
        }
        return true;
    }
    if (mp3_in_icon(x, y, MP3_BTN_X2, MP3_BTN_CY)) {   /* 播放/暂停 */
        audio_state_t st = audio_player_get_state();
        if (st == AUDIO_STATE_PLAYING) audio_player_pause();
        else if (st == AUDIO_STATE_PAUSED) (radio_app_audio_acquire(1) ? (audio_player_resume(),0) : -1);
        else if (s_count > 0) { if (!s_in_player) s_current = s_sel; mp3_resume_at(s_current); }
        ctx->needs_redraw = true;
        return true;
    }
    if (mp3_in_icon(x, y, MP3_BTN_X3, MP3_BTN_CY)) {   /* 下一首 */
        if (s_count > 0) {
            audio_player_stop();
            mp3_play_at((s_current + 1) % s_count);
            s_sel = s_current;
            ui_scroll_ensure_visible(&s_sc, s_sel * 26, 26);
            ctx->needs_redraw = true;
        }
        return true;
    }
    if (mp3_in_icon(x, y, MP3_BTN_X4, MP3_AUX_CY)) {   /* 循环模式 */
        mp3_loop_mode_next();
        os_dialog_toast(ctx, s_loop_toast[s_loop_mode]);   /* 标准提示模板 (1s 自动关) */
        ctx->needs_redraw = true;
        return true;
    }

    if (mp3_in_bar_zone(x, y) && !on_disc) { /* 圆盘边缘优先播放/暂停，避免命中进度条扩展区域。 */
        int p = mp3_x_to_progress(x);
        audio_state_t st = audio_player_get_state();
        if (st == AUDIO_STATE_PLAYING || st == AUDIO_STATE_PAUSED) {
            audio_player_seek_to(p);
        } else if (s_count > 0) {
            if (!s_in_player) s_current = s_sel;
            if (mp3_play_at(s_current) == 0) audio_player_seek_to(p);
        }
        ctx->needs_redraw = true;
        return true;
    }

    /* 右侧列表: 点击行 → 选中并播放 */
    if (s_count > 0 && x >= list_x && x < list_x + list_w && y >= list_y && y < MP3_LIST_BOTTOM) {
        int off = ui_scroll_offset(&s_sc);
        int rel = y - (list_y + 2) + off;
        if (rel >= 0) {
            int idx = rel / line_h;
            int row_y = list_y + 2 + idx * line_h - off;
            if (idx < s_count && row_y >= list_y && row_y + line_h <= MP3_LIST_BOTTOM) {
                s_sel = idx;
                mp3_play_at(idx);
                ctx->needs_redraw = true;
                return true;
            }
        }
        return false;
    }

    /* 左侧光盘: 播放/暂停切换 */
    if (!on_disc) return false;
    audio_state_t st = audio_player_get_state();
    if (st == AUDIO_STATE_PLAYING) {
        audio_player_pause();
    } else if (st == AUDIO_STATE_PAUSED) {
        (radio_app_audio_acquire(1) ? (audio_player_resume(),0) : -1);
    } else if (s_count > 0) {
        if (!s_in_player) s_current = s_sel;
        mp3_resume_at(s_current);
    }
    ctx->needs_redraw = true;
    return true;
}

/* ============ 后台服务与小智语音控制 ============ */
static void mp3_set_playing_toast(int idx) {
    if (idx < 0 || idx >= s_count || !s_tracks) return;
    char title[64];
    music_track_label(&s_tracks[idx], title, sizeof(title));
    if (!title[0]) return;
    /* 裁剪长歌名以适配 toast 宽度 */
    size_t tl = strlen(title);
    if (tl > 36) {
        tl = utf8_align(title, 36);
        title[tl] = '\0';
    }
    snprintf(s_toast_msg, sizeof(s_toast_msg), "\xe6\xad\xa3\xe5\x9c\xa8\xe6\x92\xad\xe6\x94\xbe\xef\xbc\x9a%s", title); /* 正在播放：%s */
    s_toast_pending = true;
}

static void mp3_ensure_scanned_for_voice(void) {
    mp3_prefs_load();
    if (s_scanned && s_count > 0) return;
    sd_wait_ready(1200, true);
    s_last_scan_ms = 0; /* 允许立即扫描 */
    mp3_scan_files();
}

static void mp3_apply_mcp_command(void) {
    s_cmd_ok = false;
    s_cmd_handoff = false;
    s_cmd_reply[0] = '\0';

    const char *act = s_cmd_action;
    const char *qry = s_cmd_query;

    if (strcmp(act, "pause") == 0) {
        s_deferred_play_idx = -1;
        s_deferred_seek = -1;
        s_suspended_was_playing = false;
        if (audio_player_get_state() == AUDIO_STATE_PLAYING) {
            audio_player_pause();
        }
        snprintf(s_cmd_reply, sizeof(s_cmd_reply), "\xe5\xb7\xb2\xe6\x9a\x82\xe5\x81\x9c\xe9\x9f\xb3\xe4\xb9\x90"); /* 已暂停音乐 */
        s_cmd_ok = true;
        return;
    }

    if (strcmp(act, "stop") == 0) {
        s_deferred_play_idx = -1;
        s_deferred_seek = -1;
        s_suspended_active = false;
        s_suspended_was_playing = false;
        s_suspended_idx = -1;
        s_suspended_progress = 0;
        s_pending_next = -1;
        s_pending_seek = -1;
        s_in_player = false;
        audio_player_stop();
        snprintf(s_cmd_reply, sizeof(s_cmd_reply), "\xe5\xb7\xb2\xe5\x81\x9c\xe6\xad\xa2\xe9\x9f\xb3\xe4\xb9\x90"); /* 已停止音乐 */
        s_cmd_ok = true;
        return;
    }

    if (strcmp(act, "loop_single") == 0) {
        s_loop_mode = MP3_LOOP_SINGLE;
        mp3_save_loop_mode();
        snprintf(s_cmd_reply, sizeof(s_cmd_reply), "\xe5\xb7\xb2\xe5\x88\x87\xe6\x8d\xa2\xe4\xb8\xba\xe5\x8d\x95\xe6\x9b\xb2\xe5\xbe\xaa\xe7\x8e\xaf"); /* 已切换为单曲循环 */
        s_cmd_ok = true;
        return;
    }

    if (strcmp(act, "loop_list") == 0) {
        s_loop_mode = MP3_LOOP_LIST;
        mp3_save_loop_mode();
        snprintf(s_cmd_reply, sizeof(s_cmd_reply), "\xe5\xb7\xb2\xe5\x88\x87\xe6\x8d\xa2\xe4\xb8\xba\xe5\x88\x97\xe8\xa1\xa8\xe5\xbe\xaa\xe7\x8e\xaf"); /* 已切换为列表循环 */
        s_cmd_ok = true;
        return;
    }

    /* 其余指令需要本地曲库 */
    mp3_ensure_scanned_for_voice();
    if (s_count <= 0 || !s_tracks) {
        snprintf(s_cmd_reply, sizeof(s_cmd_reply),
                 "TF\xe5\x8d\xa1\xe4\xb8\xad\xe6\x9c\xaa\xe6\x89\xbe\xe5\x88\xb0\xe6\x9c\xac\xe5\x9c\xb0MP3\xe9\x9f\xb3\xe4\xb9\x90"); /* TF卡中未找到本地MP3音乐 */
        s_cmd_ok = false;
        return;
    }

    if (strcmp(act, "play") == 0) {
        int hits[6];
        int n = music_find_tracks(s_tracks, s_count, qry, hits, 6);
        if (n <= 0) {
            snprintf(s_cmd_reply, sizeof(s_cmd_reply),
                     "\xe6\x9c\xaa\xe6\x89\xbe\xe5\x88\xb0\xe5\x8c\x85\xe5\x90\xab\xe3\x80\x8a%s\xe3\x80\x8b\xe7\x9a\x84\xe6\x9c\xac\xe5\x9c\xb0\xe6\xad\x8c\xe6\x9b\xb2",
                     qry); /* 未找到包含《%s》的本地歌曲 */
            s_cmd_ok = false;
            return;
        }
        if (n > 1) {
            int show = n < 5 ? n : 5;
            size_t pos = (size_t)snprintf(s_cmd_reply, sizeof(s_cmd_reply),
                "\xe6\x89\xbe\xe5\x88\xb0%d\xe9\xa6\x96\xe5\x8c\xb9\xe9\x85\x8d\xe6\xad\x8c\xe6\x9b\xb2\xef\xbc\x8c\xe8\xaf\xb7\xe8\xaf\xa2\xe9\x97\xae\xe7\x94\xa8\xe6\x88\xb7\xe6\x92\xad\xe6\x94\xbe\xe5\x93\xaa\xe4\xb8\x80\xe9\xa6\x96\xef\xbc\x9a",
                n); /* 找到%d首匹配歌曲，请询问用户播放哪一首： */
            for (int i = 0; i < show && pos + 8 < sizeof(s_cmd_reply); i++) {
                char title[64];
                music_track_label(&s_tracks[hits[i]], title, sizeof(title));
                pos += (size_t)snprintf(s_cmd_reply + pos, sizeof(s_cmd_reply) - pos,
                                        "%s%s", i > 0 ? "\xe3\x80\x81" : "", title); /* 、 */
            }
            s_cmd_ok = true;
            s_cmd_handoff = false;
            return;
        }
        int idx = hits[0];
        char title[64];
        music_track_label(&s_tracks[idx], title, sizeof(title));
        s_deferred_play_idx = idx;
        s_deferred_seek = -1;
        s_cmd_handoff = true;
        s_cmd_ok = true;
        snprintf(s_cmd_reply, sizeof(s_cmd_reply),
                 "\xe5\x87\x86\xe5\xa4\x87\xe6\x92\xad\xe6\x94\xbe\xe3\x80\x8a%s\xe3\x80\x8b", title); /* 准备播放《%s》 */
        return;
    }

    if (strcmp(act, "random") == 0) {
        s_loop_mode = MP3_LOOP_RANDOM;
        mp3_save_loop_mode();
        int idx = 0;
        if (s_count > 1) {
            int cur = (s_current >= 0 && s_current < s_count) ? s_current : -1;
            do { idx = (int)(esp_random() % (uint32_t)s_count); } while (idx == cur);
        }
        char title[64];
        music_track_label(&s_tracks[idx], title, sizeof(title));
        s_deferred_play_idx = idx;
        s_deferred_seek = -1;
        s_cmd_handoff = true;
        s_cmd_ok = true;
        snprintf(s_cmd_reply, sizeof(s_cmd_reply),
                 "\xe5\x87\x86\xe5\xa4\x87\xe9\x9a\x8f\xe6\x9c\xba\xe6\x92\xad\xe6\x94\xbe\xe3\x80\x8a%s\xe3\x80\x8b", title); /* 准备随机播放《%s》 */
        return;
    }

    if (strcmp(act, "next") == 0) {
        if (s_current < 0 || s_current >= s_count) s_current = 0;
        int idx = (s_loop_mode == MP3_LOOP_RANDOM && s_count > 1)
                  ? mp3_next_index()
                  : ((s_current + 1) % s_count);
        char title[64];
        music_track_label(&s_tracks[idx], title, sizeof(title));
        s_deferred_play_idx = idx;
        s_deferred_seek = -1;
        s_cmd_handoff = true;
        s_cmd_ok = true;
        snprintf(s_cmd_reply, sizeof(s_cmd_reply),
                 "\xe5\x87\x86\xe5\xa4\x87\xe6\x92\xad\xe6\x94\xbe\xe4\xb8\x8b\xe4\xb8\x80\xe9\xa6\x96\xe3\x80\x8a%s\xe3\x80\x8b", title); /* 准备播放下一首《%s》 */
        return;
    }

    if (strcmp(act, "resume") == 0) {
        int idx = 0;
        int seek = -1;
        if (s_suspended_active && s_suspended_idx >= 0 && s_suspended_idx < s_count) {
            idx = s_suspended_idx;
            seek = s_suspended_progress;
        } else if (s_in_player && s_current >= 0 && s_current < s_count) {
            idx = s_current;
            seek = audio_player_get_progress();
        } else if (s_current >= 0 && s_current < s_count) {
            idx = s_current;
        }
        char title[64];
        music_track_label(&s_tracks[idx], title, sizeof(title));
        s_deferred_play_idx = idx;
        s_deferred_seek = seek;
        s_cmd_handoff = true;
        s_cmd_ok = true;
        snprintf(s_cmd_reply, sizeof(s_cmd_reply),
                 "\xe5\x87\x86\xe5\xa4\x87\xe7\xbb\xa7\xe7\xbb\xad\xe6\x92\xad\xe6\x94\xbe\xe3\x80\x8a%s\xe3\x80\x8b", title); /* 准备继续播放《%s》 */
        return;
    }

    snprintf(s_cmd_reply, sizeof(s_cmd_reply), "unknown music action");
}

bool music_control_mcp(const char *action, const char *query,
                       char *reply, size_t cap, bool *out_needs_handoff) {
    if (out_needs_handoff) *out_needs_handoff = false;
    if (!action || !reply || !cap || !s_cmd_mutex || !s_cmd_done) return false;
    if (xSemaphoreTake(s_cmd_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return false;
    xSemaphoreTake(s_cmd_done, 0);
    portENTER_CRITICAL(&s_cmd_lock);
    snprintf(s_cmd_action, sizeof(s_cmd_action), "%s", action);
    snprintf(s_cmd_query, sizeof(s_cmd_query), "%s", query ? query : "");
    s_cmd_pending = true;
    portEXIT_CRITICAL(&s_cmd_lock);

    bool done = xSemaphoreTake(s_cmd_done, pdMS_TO_TICKS(2000)) == pdTRUE;
    if (!done) {
        portENTER_CRITICAL(&s_cmd_lock);
        bool applied = !s_cmd_pending;
        s_cmd_pending = false;
        portEXIT_CRITICAL(&s_cmd_lock);
        if (applied) done = xSemaphoreTake(s_cmd_done, portMAX_DELAY) == pdTRUE;
    }
    bool ok = done && s_cmd_ok;
    if (out_needs_handoff) *out_needs_handoff = done && s_cmd_handoff;
    snprintf(reply, cap, "%s", done ? s_cmd_reply : "\xe9\x9f\xb3\xe4\xb9\x90\xe6\x9c\x8d\xe5\x8a\xa1\xe6\x9c\xaa\xe5\x93\x8d\xe5\xba\x94"); /* 音乐服务未响应 */
    xSemaphoreGive(s_cmd_mutex);
    return ok;
}

void music_suspend_for_xiaozhi(void) {
    audio_state_t st = audio_player_get_state();
    if (mp3_owns_playback() &&
        (st == AUDIO_STATE_PLAYING || st == AUDIO_STATE_PAUSED || s_pending_next >= 0)) {
        s_suspended_active = true;
        s_suspended_was_playing = (st == AUDIO_STATE_PLAYING || s_pending_next >= 0);
        if (s_pending_next >= 0 && s_pending_next < s_count) {
            s_suspended_idx = s_pending_next;
            s_suspended_progress = 0;
        } else {
            s_suspended_idx = (s_current >= 0 && s_current < s_count) ? s_current : 0;
            s_suspended_progress = audio_player_get_progress();
        }
        s_pending_next = -1;
        s_pending_seek = -1;
        audio_player_stop();
    }
    radio_app_audio_release(1);
}

void music_resume_after_xiaozhi(void) {
    bool explicit_play = s_deferred_play_idx >= 0 && s_deferred_play_idx < s_count;
    if (radio_app_active()) {
        if (explicit_play) {
            /* A successful voice music command replaces the older radio intent.
             * STOP cancels PCM independently of the HTTP worker's teardown. */
            radio_service_stop();
        } else {
            s_deferred_play_idx = -1;
            s_deferred_seek = -1;
            s_suspended_active = false;
            s_suspended_was_playing = false;
            radio_app_audio_release(1);
            return;
        }
    }
    int target = -1;
    int seek = -1;
    if (explicit_play) {
        target = s_deferred_play_idx;
        seek = s_deferred_seek;
        s_deferred_play_idx = -1;
        s_deferred_seek = -1;
        s_suspended_active = false;
        s_suspended_was_playing = false;
    } else if (s_suspended_active && s_suspended_was_playing &&
               s_suspended_idx >= 0 && s_suspended_idx < s_count) {
        target = s_suspended_idx;
        seek = s_suspended_progress;
        s_suspended_active = false;
        s_suspended_was_playing = false;
    } else {
        s_deferred_play_idx = -1;
        s_deferred_seek = -1;
        return;
    }

    audio_player_stop();
    if (mp3_play_from_progress(target, seek) == 0) {
        s_sel = s_current;
        s_bg_track_changed = true;
        mp3_set_playing_toast(s_current);
    }
}

void music_cancel_pending_playback(void) {
    s_deferred_play_idx = -1;
    s_deferred_seek = -1;
}

bool music_is_active_playback(void) {
    return mp3_owns_playback() &&
           (audio_player_get_state() == AUDIO_STATE_PLAYING || s_pending_next >= 0);
}

bool music_get_current_title(char *out, size_t cap) {
    if (!out || cap == 0) return false;
    out[0] = '\0';
    if (!music_is_active_playback()) return false;
    if (s_tracks && s_current >= 0 && s_current < s_count) {
        music_track_label(&s_tracks[s_current], out, cap);
        if (out[0]) return true;
    }
    const char *fn = audio_player_get_filename();
    if (fn && fn[0]) {
        const char *base = strrchr(fn, '/');
        music_normalize_title(base ? base + 1 : fn, out, cap);
        return out[0] != '\0';
    }
    return false;
}

bool music_take_toast(char *out, size_t cap) {
    if (!s_toast_pending || !out || cap == 0) return false;
    s_toast_pending = false;
    snprintf(out, cap, "%s", s_toast_msg);
    s_toast_msg[0] = '\0';
    return true;
}

void music_background_tick(void) {
    portENTER_CRITICAL(&s_cmd_lock);
    bool apply = s_cmd_pending;
    s_cmd_pending = false;
    portEXIT_CRITICAL(&s_cmd_lock);
    if (apply) {
        mp3_apply_mcp_command();
        xSemaphoreGive(s_cmd_done);
    }

    /* 睡眠定时到期: 自动停止播放并释放 I2S */
    if (s_sleep_end_ms != 0 && (int32_t)(os_millis() - s_sleep_end_ms) >= 0) {
        s_sleep_end_ms = 0;
        s_sleep_preset_idx = 0;
        s_pending_next = -1;
        s_pending_seek = -1;
        if (mp3_owns_playback() &&
            (audio_player_get_state() == AUDIO_STATE_PLAYING ||
             audio_player_get_state() == AUDIO_STATE_PAUSED)) {
            audio_player_stop();
            s_bg_track_changed = true;
            snprintf(s_toast_msg, sizeof(s_toast_msg), "睡眠定时已到，停止播放");
            s_toast_pending = true;
        }
    }

    if (!music_is_active_playback()) radio_app_audio_release(1);
    /* A replacement/explicit stop also invalidates queued next/seek work. */
    if (!mp3_owns_playback()) {
        s_pending_next = -1;
        s_pending_seek = -1;
    }

    /* 延迟 seek: 等 MP3 解码任务打开文件并进入 PLAYING 后再定位 */
    if (s_pending_seek >= 0) {
        audio_state_t st = audio_player_get_state();
        if (st == AUDIO_STATE_PLAYING) {
            if ((int32_t)(os_millis() - s_pending_seek_ready_ms) >= 0) {
                audio_player_seek_to(s_pending_seek);
                s_pending_seek = -1;
            }
        } else if (st == AUDIO_STATE_STOPPED || st == AUDIO_STATE_IDLE) {
            s_pending_seek = -1;
        }
    }

    /* 全局自然播完 → 按循环模式自动切下一首 (退出音乐页或屏保态同样生效) */
    if (mp3_owns_playback() && audio_player_track_ended()) {
        s_pending_next = (s_count > 0) ? mp3_next_index() : -1;
    }
    if (s_pending_next >= 0 && !audio_player_is_running()) {
        int nxt = s_pending_next;
        s_pending_next = -1;
        audio_player_stop();
        if (mp3_play_at(nxt) == 0) {
            s_sel = nxt;
            s_bg_track_changed = true;
        }
    }
}

static void mp3_service_tick(ui_ctx_t *ctx) {
    music_background_tick();
    if (ctx && !ctx->modal_active) {
        char toast[96];
        if (music_take_toast(toast, sizeof(toast))) {
            os_dialog_toast_ms(ctx, toast, 2500);
        }
    }
}

static const os_service_t s_mp3_service = {
    .name = "mp3",
    .tick = mp3_service_tick,
};

/* ============ 模块契约 ============ */
static void p_mp3_enter(ui_ctx_t *ctx)
{
    (void)ctx;
    s_boot_click_pending = false;
    mp3_prefs_load();
    /* 优先复用已缓存曲库，避免每次进页都全盘重扫 + 逐文件 fopen 解析 ID3；
     * 仅在未扫描或曲库为空时等待 SD 挂载并扫描（手动刷新走菜单"刷新曲库"）。 */
    if (!s_scanned || s_count == 0) {
        sd_wait_ready(1200, true);
        s_last_scan_ms = 0;
        mp3_scan_files();
    }
    if (s_count > 0 && s_tracks) {
        audio_state_t st = audio_player_get_state();
        if (mp3_owns_playback() && (st == AUDIO_STATE_PLAYING || st == AUDIO_STATE_PAUSED)) {
            s_in_player = true;
            if (s_current >= s_count) s_current = 0;
            s_sel = s_current;
        } else if (!s_in_player && s_last_played_file[0] != '\0') {
            /* 首次进页或重启后未播放时，自动定位到上次播放曲目 */
            for (int i = 0; i < s_count; i++) {
                if (strcmp(s_tracks[i].filename, s_last_played_file) == 0) {
                    s_current = i;
                    s_sel = i;
                    break;
                }
            }
        }
        if (s_current >= s_count) s_current = 0;
        if (s_sel >= s_count) s_sel = s_current;
    }
    if (!s_sc_ready) { ui_scroll_config(&s_sc, UI_SCROLL_LIST, 0); s_sc_ready = true; }
    ui_scroll_update(&s_sc, 26, mp3_list_height(), s_count * 26);
    ui_scroll_ensure_visible(&s_sc, s_sel * 26, 26);
}

static const os_module_t s_mod_mp3 = {
    .name      = "mp3",
    .page_id   = OS_PAGE_MP3_PLAYER,
    .on_enter  = p_mp3_enter,
    .render    = p_mp3_render,
    .action    = p_mp3_action,
    .poll      = p_mp3_poll,
    .touch     = p_mp3_touch,
    .fullscreen = false,
};

void os_page_mp3_register(void) {
    s_cmd_mutex = xSemaphoreCreateMutex();
    s_cmd_done  = xSemaphoreCreateBinary();
    os_register(&s_mod_mp3);
    os_register_service(&s_mp3_service);
}
