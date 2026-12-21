/**
 * todo_web.h — moink /api/todo 兼容层（手机 APK 日历同步落点）。
 *
 * 复用全系统唯一的 HTTP 服务（web_core），前缀 /api：
 *   GET  /api/todo  → {"ok":true,"n":4,"items":[{"t":"..","d":0}, ...]}
 *   POST /api/todo  → 表单 n=<条数> + t0..t3（URL 编码 UTF-8）+ d0..d3（1/0）[+apply=1]
 *
 * 协议与四色屏 C3 固件对齐：覆盖式先清空再按序写，最多 4 条、单条 48 字节。
 * 快照独立存放，不改动用户备忘录；日程页优先展示 todo 快照，为空时回退备忘录。
 * 开机后常驻（随网络设置页一起启动）。
 */
#ifndef TODO_WEB_H
#define TODO_WEB_H

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t todo_web_start(void);
void      todo_web_stop(void);
bool      todo_web_is_running(void);

#ifdef __cplusplus
}
#endif

#endif /* TODO_WEB_H */
