#ifndef ALARM_MEMO_STORE_H
#define ALARM_MEMO_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ALARM_MAX_COUNT  8
#define ALARM_TONE_COUNT 5
#define ALARM_LABEL_MAX  32
#define MEMO_MAX_COUNT   24
#define MEMO_TEXT_MAX    128
/* moink /api/todo 兼容层：4 条快照，单条 48 字节（与 C3 固件契约对齐） */
#define TODO_MAX_COUNT   4
#define TODO_TEXT_MAX    48

typedef enum {
    ALARM_REPEAT_ONCE = 0,
    ALARM_REPEAT_DAILY = 1,
    ALARM_REPEAT_WEEKDAYS = 2,
    ALARM_REPEAT_WEEKENDS = 3,
} alarm_repeat_t;

typedef struct {
    uint16_t id;
    uint8_t  hour;
    uint8_t  minute;
    uint8_t  repeat;   /* alarm_repeat_t */
    uint8_t  enabled;  /* 0/1 */
    uint8_t  tone;     /* 0..ALARM_TONE_COUNT-1 */
    uint8_t  reserved;
    char     label[ALARM_LABEL_MAX];
} alarm_item_t;

typedef struct {
    uint16_t id;
    uint8_t  done;     /* 0/1 */
    uint8_t  pinned;   /* 0/1 */
    char     date[8];  /* "MM-DD" */
    char     text[MEMO_TEXT_MAX];
} memo_item_t;

typedef struct {
    uint8_t done;                 /* 0/1 */
    char    text[TODO_TEXT_MAX];   /* UTF-8；空串 = 该槽未填 */
} todo_item_t;

/* Init & NVS flush (must only flush NVS from internal-RAM main task!) */
void alarm_memo_store_init(void);
void alarm_memo_store_flush_nvs(void);
uint32_t alarm_memo_store_generation(void);

/* ---- Alarm CRUD (thread-safe; never touches NVS directly) ---- */
int  alarm_store_count(void);
int  alarm_store_enabled_count(void);
bool alarm_store_get(int index, alarm_item_t *out);
int  alarm_store_add(uint8_t hour, uint8_t minute, alarm_repeat_t repeat,
                     const char *label, uint8_t tone, uint16_t *out_id);
bool alarm_store_update(int index, uint8_t hour, uint8_t minute,
                        alarm_repeat_t repeat, const char *label, uint8_t tone);
bool alarm_store_toggle(int index, bool *out_enabled);
bool alarm_store_delete(int index);
int  alarm_store_find_by_id(uint16_t id);

/* Pure trigger check: returns true if an enabled alarm matches the current minute
 * and has not already fired in this minute. Disables ONCE alarms automatically. */
bool alarm_store_check_trigger(int year, int mon, int mday, int wday,
                               int hour, int minute, alarm_item_t *out_fired);

const char *alarm_repeat_label_zh(uint8_t repeat);
const char *alarm_tone_label_zh(uint8_t tone);
alarm_repeat_t alarm_repeat_parse(const char *s);

/* ---- Memo CRUD (thread-safe; never touches NVS directly) ---- */
int  memo_store_count(void);
int  memo_store_pending_count(void);
bool memo_store_get(int index, memo_item_t *out);
int  memo_store_add(const char *text, const char *date_mmdd, bool pinned, uint16_t *out_id);
bool memo_store_toggle_done(int index, bool *out_done);
bool memo_store_toggle_pin(int index, bool *out_pinned);
bool memo_store_update(int index, const char *text);
bool memo_store_delete(int index);
int  memo_store_clear_done(void);
int  memo_store_find_by_id(uint16_t id);
/* 按给定 id 顺序重排本地备忘；未列入的条目排到末尾。ids 可为 NULL（n=0 时不改）。 */
bool memo_store_reorder(const uint16_t *ids, int n);

/* ---- Todo 快照（moink /api/todo 兼容层；APK 日历同步的设备端落点） ---- */
int       todo_store_count(void);                 /* 非空条数 0..TODO_MAX_COUNT */
bool      todo_store_get(int index, todo_item_t *out);
bool      todo_store_is_empty(void);
uint32_t  todo_store_generation(void);
/* 覆盖式写入：items 可为 NULL（清空）；n 越界自动截断；文本按 UTF-8 边界截到 47 字节。 */
void      todo_store_replace(const todo_item_t *items, int n);
/* 单条操作（网页备忘录回写）；index 为物理槽位 0..TODO_MAX_COUNT-1。 */
bool      todo_store_set_done(int index, bool done);
bool      todo_store_update(int index, const char *text);
bool      todo_store_delete(int index);
/* 按给定物理槽位顺序重排 todo 快照；未列入的条目保持原相对顺序排在末尾。 */
bool      todo_store_reorder(const int *slots, int n);

/* ---- Xiaozhi MCP handlers (thread-safe, PSRAM-stack safe) ---- */
bool alarm_control_mcp(const char *action, int id, int hour, int minute,
                       const char *repeat, const char *label,
                       char *reply, size_t cap);
bool memo_control_mcp(const char *action, int id, const char *text,
                      bool pinned, char *reply, size_t cap);

/* ---- Background alarm tick (called from os_service and main.c screensaver) ---- */
void alarm_background_tick(void);
bool alarm_is_ringing(void);

#ifdef ALARM_MEMO_HOST_TEST
void alarm_memo_store_reset_for_test(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* ALARM_MEMO_STORE_H */
