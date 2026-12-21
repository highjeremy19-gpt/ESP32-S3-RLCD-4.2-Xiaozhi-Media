/**
 * os_remote.c — 见 os_remote.h。队列长度 16，足够网页一次点几个键/开一个应用。
 */
#include "os_remote.h"
#include "input.h"
#include "wallpapers.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

enum { REM_KEY = 1, REM_PAGE, REM_VOICE };

/* 前置声明: 桌面语音服务 (components/apps/pages/home_desktop.cpp), 避免跨组件 include. */
void home_desktop_open_listen(ui_ctx_t *ctx);

typedef struct {
    uint8_t type;
    int     a;   /* key=os_action_t ; page=os_page_t */
} r_item_t;

#define REM_QUEUE_LEN 16
static QueueHandle_t s_q;

static void remote_queue_init(void)
{
    if (!s_q) s_q = xQueueCreate(REM_QUEUE_LEN, sizeof(r_item_t));
}

void os_remote_post_action(os_action_t act)
{
    remote_queue_init();
    if (!s_q) return;
    r_item_t m = { REM_KEY, (int)act };
    xQueueSend(s_q, &m, pdMS_TO_TICKS(20));
}

void os_remote_post_page(os_page_t page)
{
    remote_queue_init();
    if (!s_q) return;
    r_item_t m = { REM_PAGE, (int)page };
    xQueueSend(s_q, &m, pdMS_TO_TICKS(20));
}

void os_remote_post_voice(void)
{
    remote_queue_init();
    if (!s_q) return;
    r_item_t m = { REM_VOICE, 0 };
    xQueueSend(s_q, &m, pdMS_TO_TICKS(20));
}

void os_remote_dispatch(ui_ctx_t *ctx)
{
    if (!s_q) return;
    r_item_t m;
    while (xQueueReceive(s_q, &m, 0) == pdTRUE) {
        if (m.type == REM_KEY) {
            input_mark_activity();                 /* 远程按键也算"有人在用", 刷新空闲计时 */
            /* 屏保/休眠态下按键也要先退出屏保，否则动作被屏保盖住、看起来"按键不管用" */
            if (os_screensaver_active()) os_screensaver_reset();
            os_handle_action(ctx, (os_action_t)m.a);
        } else if (m.type == REM_PAGE) {
            input_mark_activity();
            /* 屏保/休眠态下远程打开应用: 先唤醒退出屏保, 再压页面, 否则页面被屏保盖住 */
            if (os_screensaver_active()) os_screensaver_reset();
            os_push(ctx, (os_page_t)m.a);
        } else if (m.type == REM_VOICE) {
            input_mark_activity();
            if (os_screensaver_active()) os_screensaver_reset();
            home_desktop_open_listen(ctx);
        }
    }
}
