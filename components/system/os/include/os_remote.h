/**
 * os_remote.h — 跨任务远程事件队列（网页 / 串口等外部上下文投递 UI 事件，主循环串行派发）。
 *
 * 背景: os_handle_action() / os_push() 必须在 UI 主循环上下文调用，httpd 任务里直接
 * 调会踩栈/锁的竞态。这里只做生产者入队，主循环每帧调 os_remote_dispatch(ctx) 消费。
 */
#ifndef OS_REMOTE_H
#define OS_REMOTE_H

#include "os.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 投递一个按键动作（线程安全；队列满时丢弃）。 */
void os_remote_post_action(os_action_t act);

/* 投递打开页面（线程安全；队列满时丢弃）。 */
void os_remote_post_page(os_page_t page);

/* 投递「唤起小智语音监听」（线程安全；队列满时丢弃）。 */
void os_remote_post_voice(void);

/* 主循环每帧调用：把队列里的事件串行交给 os 内核。 */
void os_remote_dispatch(ui_ctx_t *ctx);

#ifdef __cplusplus
}
#endif

#endif /* OS_REMOTE_H */
