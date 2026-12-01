#include "alarm_memo_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef ALARM_MEMO_HOST_TEST
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "svc_nvs.h"
#include "svc_time.h"
#include "esp_log.h"
#define AM_TAG "ALARM_MEMO"
#endif

#define AM_NVS_NS       "alarm_memo"
#define AM_NVS_ALARMS   "alarms_v1"
#define AM_NVS_MEMOS    "memos_v1"
#define AM_BLOB_MAGIC   0x414D3031u /* "AM01" */

typedef struct {
    uint32_t     magic;
    uint32_t     count;
    uint32_t     next_id;
    alarm_item_t items[ALARM_MAX_COUNT];
} alarm_blob_t;

typedef struct {
    uint32_t    magic;
    uint32_t    count;
    uint32_t    next_id;
    memo_item_t items[MEMO_MAX_COUNT];
} memo_blob_t;

static alarm_item_t s_alarms[ALARM_MAX_COUNT];
static int          s_alarm_count = 0;
static uint32_t     s_alarm_next_id = 1;
static bool         s_alarms_dirty = false;

static memo_item_t  s_memos[MEMO_MAX_COUNT];
static int          s_memo_count = 0;
static uint32_t     s_memo_next_id = 1;
static bool         s_memos_dirty = false;

static bool         s_inited = false;
static uint32_t     s_generation = 1;
static int64_t      s_last_fired_key = -1;
static uint16_t     s_last_fired_mask = 0; /* bitmask of alarm indices fired in s_last_fired_key */

#ifndef ALARM_MEMO_HOST_TEST
static SemaphoreHandle_t s_lock = NULL;
static inline void am_lock(void)   { if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY); }
static inline void am_unlock(void) { if (s_lock) xSemaphoreGive(s_lock); }
#else
static inline void am_lock(void)   {}
static inline void am_unlock(void) {}
#endif

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    snprintf(dst, cap, "%s", src);
}

static void sort_alarms_locked(void) {
    for (int i = 1; i < s_alarm_count; i++) {
        alarm_item_t key = s_alarms[i];
        int key_m = (int)key.hour * 60 + (int)key.minute;
        int j = i - 1;
        while (j >= 0 && ((int)s_alarms[j].hour * 60 + (int)s_alarms[j].minute) > key_m) {
            s_alarms[j + 1] = s_alarms[j];
            j--;
        }
        s_alarms[j + 1] = key;
    }
}

static void sort_memos_locked(void) {
    /* Order: incomplete+pinned -> incomplete -> done; newer id first within same bucket */
    for (int i = 1; i < s_memo_count; i++) {
        memo_item_t key = s_memos[i];
        int j = i - 1;
        while (j >= 0) {
            const memo_item_t *a = &s_memos[j];
            bool swap = false;
            if (a->done != key.done) swap = (a->done > key.done);
            else if (a->pinned != key.pinned) swap = (a->pinned < key.pinned);
            else swap = (a->id < key.id);
            if (!swap) break;
            s_memos[j + 1] = s_memos[j];
            j--;
        }
        s_memos[j + 1] = key;
    }
}

static void format_today_mmdd(char out[8]) {
#ifndef ALARM_MEMO_HOST_TEST
    if (svc_time_is_valid()) {
        time_t now = time(NULL);
        struct tm lt;
        if (localtime_r(&now, &lt)) {
            snprintf(out, 8, "%02d-%02d", lt.tm_mon + 1, lt.tm_mday);
            return;
        }
    }
#endif
    copy_str(out, 8, "--");
}

void alarm_memo_store_init(void) {
    if (s_inited) return;
#ifndef ALARM_MEMO_HOST_TEST
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
#endif
    am_lock();
    if (!s_inited) {
        s_inited = true;
#ifndef ALARM_MEMO_HOST_TEST
        nvs_handle_t h;
        if (svc_nvs_open(AM_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
            alarm_blob_t ab;
            size_t len = sizeof(ab);
            if (svc_nvs_get_blob(h, AM_NVS_ALARMS, &ab, &len) == ESP_OK &&
                len == sizeof(ab) && ab.magic == AM_BLOB_MAGIC &&
                ab.count <= ALARM_MAX_COUNT) {
                memcpy(s_alarms, ab.items, sizeof(alarm_item_t) * ab.count);
                s_alarm_count = (int)ab.count;
                s_alarm_next_id = ab.next_id ? ab.next_id : 1;
                sort_alarms_locked();
            }
            memo_blob_t mb;
            len = sizeof(mb);
            if (svc_nvs_get_blob(h, AM_NVS_MEMOS, &mb, &len) == ESP_OK &&
                len == sizeof(mb) && mb.magic == AM_BLOB_MAGIC &&
                mb.count <= MEMO_MAX_COUNT) {
                memcpy(s_memos, mb.items, sizeof(memo_item_t) * mb.count);
                s_memo_count = (int)mb.count;
                s_memo_next_id = mb.next_id ? mb.next_id : 1;
                sort_memos_locked();
            }
            svc_nvs_close(h);
        }
        ESP_LOGI(AM_TAG, "loaded alarms=%d memos=%d", s_alarm_count, s_memo_count);
#endif
    }
    am_unlock();
}

void alarm_memo_store_flush_nvs(void) {
#ifndef ALARM_MEMO_HOST_TEST
    if (!s_inited) return;
    bool save_a = false, save_m = false;
    alarm_blob_t ab;
    memo_blob_t mb;

    am_lock();
    if (s_alarms_dirty) {
        memset(&ab, 0, sizeof(ab));
        ab.magic = AM_BLOB_MAGIC;
        ab.count = (uint32_t)s_alarm_count;
        ab.next_id = s_alarm_next_id;
        memcpy(ab.items, s_alarms, sizeof(alarm_item_t) * s_alarm_count);
        s_alarms_dirty = false;
        save_a = true;
    }
    if (s_memos_dirty) {
        memset(&mb, 0, sizeof(mb));
        mb.magic = AM_BLOB_MAGIC;
        mb.count = (uint32_t)s_memo_count;
        mb.next_id = s_memo_next_id;
        memcpy(mb.items, s_memos, sizeof(memo_item_t) * s_memo_count);
        s_memos_dirty = false;
        save_m = true;
    }
    am_unlock();

    if (!save_a && !save_m) return;
    nvs_handle_t h;
    if (svc_nvs_open(AM_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (save_a) (void)svc_nvs_set_blob(h, AM_NVS_ALARMS, &ab, sizeof(ab));
    if (save_m) (void)svc_nvs_set_blob(h, AM_NVS_MEMOS, &mb, sizeof(mb));
    (void)svc_nvs_commit(h);
    svc_nvs_close(h);
#endif
}

uint32_t alarm_memo_store_generation(void) {
    am_lock();
    uint32_t g = s_generation;
    am_unlock();
    return g;
}

const char *alarm_repeat_label_zh(uint8_t repeat) {
    switch (repeat) {
        case ALARM_REPEAT_DAILY:    return "每天";
        case ALARM_REPEAT_WEEKDAYS: return "工作日";
        case ALARM_REPEAT_WEEKENDS: return "周末";
        default:                    return "仅一次";
    }
}

const char *alarm_tone_label_zh(uint8_t tone) {
    switch (tone % ALARM_TONE_COUNT) {
        case 0: return "经典双铃";
        case 1: return "晨光钢琴";
        case 2: return "复古八音盒";
        case 3: return "林间鸟鸣";
        default: return "诺基亚经典";
    }
}

alarm_repeat_t alarm_repeat_parse(const char *s) {
    if (!s || !s[0]) return ALARM_REPEAT_ONCE;
    if (strcmp(s, "daily") == 0 || strcmp(s, "每天") == 0) return ALARM_REPEAT_DAILY;
    if (strcmp(s, "weekdays") == 0 || strcmp(s, "工作日") == 0) return ALARM_REPEAT_WEEKDAYS;
    if (strcmp(s, "weekends") == 0 || strcmp(s, "周末") == 0) return ALARM_REPEAT_WEEKENDS;
    return ALARM_REPEAT_ONCE;
}

/* ==================== Alarm CRUD ==================== */
int alarm_store_count(void) {
    am_lock();
    int n = s_alarm_count;
    am_unlock();
    return n;
}

int alarm_store_enabled_count(void) {
    am_lock();
    int c = 0;
    for (int i = 0; i < s_alarm_count; i++) if (s_alarms[i].enabled) c++;
    am_unlock();
    return c;
}

bool alarm_store_get(int index, alarm_item_t *out) {
    if (!out) return false;
    am_lock();
    bool ok = (index >= 0 && index < s_alarm_count);
    if (ok) *out = s_alarms[index];
    am_unlock();
    return ok;
}

int alarm_store_find_by_id(uint16_t id) {
    am_lock();
    int idx = -1;
    for (int i = 0; i < s_alarm_count; i++) {
        if (s_alarms[i].id == id) { idx = i; break; }
    }
    am_unlock();
    return idx;
}

int alarm_store_add(uint8_t hour, uint8_t minute, alarm_repeat_t repeat,
                    const char *label, uint8_t tone, uint16_t *out_id) {
    if (hour > 23 || minute > 59) return -1;
    am_lock();
    if (s_alarm_count >= ALARM_MAX_COUNT) {
        am_unlock();
        return -1;
    }
    alarm_item_t item;
    memset(&item, 0, sizeof(item));
    item.id = (uint16_t)(s_alarm_next_id++ & 0xFFFFu);
    if (item.id == 0) item.id = (uint16_t)(s_alarm_next_id++ & 0xFFFFu);
    item.hour = hour;
    item.minute = minute;
    item.repeat = (uint8_t)repeat;
    item.enabled = 1;
    item.tone = (uint8_t)(tone % ALARM_TONE_COUNT);
    copy_str(item.label, sizeof(item.label), (label && label[0]) ? label : "闹钟");
    s_alarms[s_alarm_count++] = item;
    sort_alarms_locked();
    int idx = 0;
    for (int i = 0; i < s_alarm_count; i++) {
        if (s_alarms[i].id == item.id) { idx = i; break; }
    }
    s_alarms_dirty = true;
    s_generation++;
    if (out_id) *out_id = item.id;
    am_unlock();
    return idx;
}

bool alarm_store_update(int index, uint8_t hour, uint8_t minute,
                        alarm_repeat_t repeat, const char *label, uint8_t tone) {
    if (hour > 23 || minute > 59) return false;
    am_lock();
    if (index < 0 || index >= s_alarm_count) { am_unlock(); return false; }
    s_alarms[index].hour = hour;
    s_alarms[index].minute = minute;
    s_alarms[index].repeat = (uint8_t)repeat;
    s_alarms[index].tone = (uint8_t)(tone % ALARM_TONE_COUNT);
    if (label && label[0]) copy_str(s_alarms[index].label, sizeof(s_alarms[index].label), label);
    sort_alarms_locked();
    s_alarms_dirty = true;
    s_generation++;
    am_unlock();
    return true;
}

bool alarm_store_toggle(int index, bool *out_enabled) {
    am_lock();
    if (index < 0 || index >= s_alarm_count) { am_unlock(); return false; }
    s_alarms[index].enabled = s_alarms[index].enabled ? 0 : 1;
    if (out_enabled) *out_enabled = (s_alarms[index].enabled != 0);
    s_alarms_dirty = true;
    s_generation++;
    am_unlock();
    return true;
}

bool alarm_store_delete(int index) {
    am_lock();
    if (index < 0 || index >= s_alarm_count) { am_unlock(); return false; }
    for (int i = index; i + 1 < s_alarm_count; i++) s_alarms[i] = s_alarms[i + 1];
    s_alarm_count--;
    s_alarms_dirty = true;
    s_generation++;
    am_unlock();
    return true;
}

static bool repeat_matches_wday(uint8_t repeat, int wday) {
    /* wday: 0=Sunday, 1=Monday..5=Friday, 6=Saturday */
    switch (repeat) {
        case ALARM_REPEAT_ONCE:
        case ALARM_REPEAT_DAILY:    return true;
        case ALARM_REPEAT_WEEKDAYS: return (wday >= 1 && wday <= 5);
        case ALARM_REPEAT_WEEKENDS: return (wday == 0 || wday == 6);
        default:                    return true;
    }
}

bool alarm_store_check_trigger(int year, int mon, int mday, int wday,
                               int hour, int minute, alarm_item_t *out_fired) {
    int64_t key = ((int64_t)year * 10000LL + (int64_t)mon * 100LL + (int64_t)mday) * 10000LL
                  + (int64_t)hour * 100LL + (int64_t)minute;
    bool fired = false;
    am_lock();
    if (key != s_last_fired_key) {
        s_last_fired_key = key;
        s_last_fired_mask = 0;
    }
    for (int i = 0; i < s_alarm_count; i++) {
        if (!s_alarms[i].enabled) continue;
        if (s_last_fired_mask & (uint16_t)(1u << i)) continue;
        if (s_alarms[i].hour == (uint8_t)hour && s_alarms[i].minute == (uint8_t)minute &&
            repeat_matches_wday(s_alarms[i].repeat, wday)) {
            s_last_fired_mask |= (uint16_t)(1u << i);
            if (out_fired) *out_fired = s_alarms[i];
            if (s_alarms[i].repeat == ALARM_REPEAT_ONCE) {
                s_alarms[i].enabled = 0;
                s_alarms_dirty = true;
                s_generation++;
            }
            fired = true;
            break;
        }
    }
    am_unlock();
    return fired;
}

/* ==================== Memo CRUD ==================== */
int memo_store_count(void) {
    am_lock();
    int n = s_memo_count;
    am_unlock();
    return n;
}

int memo_store_pending_count(void) {
    am_lock();
    int c = 0;
    for (int i = 0; i < s_memo_count; i++) if (!s_memos[i].done) c++;
    am_unlock();
    return c;
}

bool memo_store_get(int index, memo_item_t *out) {
    if (!out) return false;
    am_lock();
    bool ok = (index >= 0 && index < s_memo_count);
    if (ok) *out = s_memos[index];
    am_unlock();
    return ok;
}

int memo_store_find_by_id(uint16_t id) {
    am_lock();
    int idx = -1;
    for (int i = 0; i < s_memo_count; i++) {
        if (s_memos[i].id == id) { idx = i; break; }
    }
    am_unlock();
    return idx;
}

int memo_store_add(const char *text, const char *date_mmdd, bool pinned, uint16_t *out_id) {
    if (!text || !text[0]) return -1;
    am_lock();
    if (s_memo_count >= MEMO_MAX_COUNT) {
        /* Evict oldest completed item if full, otherwise reject */
        int evict = -1;
        for (int i = s_memo_count - 1; i >= 0; i--) {
            if (s_memos[i].done) { evict = i; break; }
        }
        if (evict < 0) { am_unlock(); return -1; }
        for (int i = evict; i + 1 < s_memo_count; i++) s_memos[i] = s_memos[i + 1];
        s_memo_count--;
    }
    memo_item_t item;
    memset(&item, 0, sizeof(item));
    item.id = (uint16_t)(s_memo_next_id++ & 0xFFFFu);
    if (item.id == 0) item.id = (uint16_t)(s_memo_next_id++ & 0xFFFFu);
    item.done = 0;
    item.pinned = pinned ? 1 : 0;
    if (date_mmdd && date_mmdd[0]) copy_str(item.date, sizeof(item.date), date_mmdd);
    else format_today_mmdd(item.date);
    copy_str(item.text, sizeof(item.text), text);
    s_memos[s_memo_count++] = item;
    sort_memos_locked();
    int idx = 0;
    for (int i = 0; i < s_memo_count; i++) {
        if (s_memos[i].id == item.id) { idx = i; break; }
    }
    s_memos_dirty = true;
    s_generation++;
    if (out_id) *out_id = item.id;
    am_unlock();
    return idx;
}

bool memo_store_toggle_done(int index, bool *out_done) {
    am_lock();
    if (index < 0 || index >= s_memo_count) { am_unlock(); return false; }
    s_memos[index].done = s_memos[index].done ? 0 : 1;
    if (out_done) *out_done = (s_memos[index].done != 0);
    sort_memos_locked();
    s_memos_dirty = true;
    s_generation++;
    am_unlock();
    return true;
}

bool memo_store_toggle_pin(int index, bool *out_pinned) {
    am_lock();
    if (index < 0 || index >= s_memo_count) { am_unlock(); return false; }
    s_memos[index].pinned = s_memos[index].pinned ? 0 : 1;
    if (out_pinned) *out_pinned = (s_memos[index].pinned != 0);
    sort_memos_locked();
    s_memos_dirty = true;
    s_generation++;
    am_unlock();
    return true;
}

bool memo_store_delete(int index) {
    am_lock();
    if (index < 0 || index >= s_memo_count) { am_unlock(); return false; }
    for (int i = index; i + 1 < s_memo_count; i++) s_memos[i] = s_memos[i + 1];
    s_memo_count--;
    s_memos_dirty = true;
    s_generation++;
    am_unlock();
    return true;
}

int memo_store_clear_done(void) {
    am_lock();
    int removed = 0;
    int dst = 0;
    for (int i = 0; i < s_memo_count; i++) {
        if (s_memos[i].done) removed++;
        else s_memos[dst++] = s_memos[i];
    }
    s_memo_count = dst;
    if (removed > 0) {
        s_memos_dirty = true;
        s_generation++;
    }
    am_unlock();
    return removed;
}

/* ==================== Xiaozhi MCP Handlers ==================== */
bool alarm_control_mcp(const char *action, int id, int hour, int minute,
                       const char *repeat, const char *label,
                       char *reply, size_t cap) {
    if (!action || !reply || cap < 32) return false;
    alarm_memo_store_init();

    if (strcmp(action, "add") == 0) {
        if (hour < 0 || hour > 23 || minute < 0 || minute > 59) {
            snprintf(reply, cap, "无效的时间，请提供0-23点和0-59分");
            return false;
        }
        uint16_t new_id = 0;
        alarm_repeat_t rep = alarm_repeat_parse(repeat);
        if (alarm_store_add((uint8_t)hour, (uint8_t)minute, rep, label, 0, &new_id) < 0) {
            snprintf(reply, cap, "闹钟数量已达上限(%d个)", ALARM_MAX_COUNT);
            return false;
        }
        snprintf(reply, cap, "已添加闹钟 #%u: %02d:%02d (%s) %s",
                 (unsigned)new_id, hour, minute, alarm_repeat_label_zh((uint8_t)rep),
                 (label && label[0]) ? label : "闹钟");
        return true;
    }

    if (strcmp(action, "list") == 0) {
        int n = alarm_store_count();
        if (n == 0) {
            snprintf(reply, cap, "当前没有闹钟");
            return true;
        }
        size_t pos = (size_t)snprintf(reply, cap, "共%d个闹钟:", n);
        for (int i = 0; i < n && pos + 24 < cap; i++) {
            alarm_item_t a;
            if (!alarm_store_get(i, &a)) continue;
            pos += (size_t)snprintf(reply + pos, cap - pos, " #%u %02d:%02d(%s,%s,%s);",
                                    (unsigned)a.id, a.hour, a.minute,
                                    alarm_repeat_label_zh(a.repeat),
                                    a.enabled ? "开" : "关", a.label);
        }
        return true;
    }

    if (strcmp(action, "delete") == 0 || strcmp(action, "toggle") == 0) {
        int idx = -1;
        if (id > 0) idx = alarm_store_find_by_id((uint16_t)id);
        else if (hour >= 0 && hour <= 23 && minute >= 0 && minute <= 59) {
            int n = alarm_store_count();
            for (int i = 0; i < n; i++) {
                alarm_item_t a;
                if (alarm_store_get(i, &a) && a.hour == hour && a.minute == minute) {
                    idx = i;
                    break;
                }
            }
        }
        if (idx < 0) {
            snprintf(reply, cap, "未找到对应的闹钟");
            return false;
        }
        alarm_item_t a;
        alarm_store_get(idx, &a);
        if (strcmp(action, "delete") == 0) {
            alarm_store_delete(idx);
            snprintf(reply, cap, "已删除 %02d:%02d %s 闹钟", a.hour, a.minute, a.label);
        } else {
            bool en = false;
            alarm_store_toggle(idx, &en);
            snprintf(reply, cap, "已%s %02d:%02d %s 闹钟", en ? "开启" : "关闭", a.hour, a.minute, a.label);
        }
        return true;
    }

    snprintf(reply, cap, "不支持的闹钟操作");
    return false;
}

bool memo_control_mcp(const char *action, int id, const char *text,
                      bool pinned, char *reply, size_t cap) {
    if (!action || !reply || cap < 32) return false;
    alarm_memo_store_init();

    if (strcmp(action, "add") == 0) {
        if (!text || !text[0]) {
            snprintf(reply, cap, "备忘录内容不能为空");
            return false;
        }
        uint16_t new_id = 0;
        if (memo_store_add(text, NULL, pinned, &new_id) < 0) {
            snprintf(reply, cap, "备忘录已满(%d条)，请先清理已完成项", MEMO_MAX_COUNT);
            return false;
        }
        snprintf(reply, cap, "已记录备忘 #%u: %s", (unsigned)new_id, text);
        return true;
    }

    if (strcmp(action, "list") == 0) {
        int n = memo_store_count();
        int pending = memo_store_pending_count();
        if (n == 0) {
            snprintf(reply, cap, "备忘录为空");
            return true;
        }
        size_t pos = (size_t)snprintf(reply, cap, "待办%d条(共%d条):", pending, n);
        for (int i = 0; i < n && pos + 24 < cap; i++) {
            memo_item_t m;
            if (!memo_store_get(i, &m)) continue;
            pos += (size_t)snprintf(reply + pos, cap - pos, " #%u[%s]%s;",
                                    (unsigned)m.id, m.done ? "已完成" : "待办", m.text);
        }
        return true;
    }

    if (strcmp(action, "done") == 0 || strcmp(action, "delete") == 0) {
        int idx = -1;
        if (id > 0) {
            idx = memo_store_find_by_id((uint16_t)id);
        } else if (text && text[0]) {
            int n = memo_store_count();
            for (int i = 0; i < n; i++) {
                memo_item_t m;
                if (memo_store_get(i, &m) && strstr(m.text, text) != NULL) {
                    idx = i;
                    break;
                }
            }
        }
        if (idx < 0) {
            snprintf(reply, cap, "未找到对应的备忘录");
            return false;
        }
        memo_item_t m;
        memo_store_get(idx, &m);
        if (strcmp(action, "done") == 0) {
            bool is_done = false;
            memo_store_toggle_done(idx, &is_done);
            snprintf(reply, cap, "备忘 #%u 已标记为%s", (unsigned)m.id, is_done ? "已完成" : "待办");
        } else {
            memo_store_delete(idx);
            snprintf(reply, cap, "已删除备忘 #%u", (unsigned)m.id);
        }
        return true;
    }

    if (strcmp(action, "clear_done") == 0) {
        int removed = memo_store_clear_done();
        snprintf(reply, cap, "已清空 %d 条已完成备忘", removed);
        return true;
    }

    snprintf(reply, cap, "不支持的备忘录操作");
    return false;
}

#ifdef ALARM_MEMO_HOST_TEST
void alarm_memo_store_reset_for_test(void) {
    s_alarm_count = 0;
    s_alarm_next_id = 1;
    s_alarms_dirty = false;
    s_memo_count = 0;
    s_memo_next_id = 1;
    s_memos_dirty = false;
    s_inited = true;
    s_generation = 1;
    s_last_fired_key = -1;
    s_last_fired_mask = 0;
}
#endif
