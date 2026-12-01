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
bool memo_store_delete(int index);
int  memo_store_clear_done(void);
int  memo_store_find_by_id(uint16_t id);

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
