/**
 * memo_web.h — 手机网页写备忘录（参考 MoInk：浏览器端输入文字，设备只负责接收保存）。
 *
 * 复用全系统唯一的 HTTP 服务（web_core），前缀 /memo：
 *   GET  /memo/            手机页面（内嵌 gzip 单文件 HTML）
 *   GET  /memo/api/list    备忘录列表 JSON
 *   POST /memo/api/action  增 / 完成 / 置顶 / 删除 / 清空已完成
 *
 * 开机后常驻（随网络设置页一起启动），手机随时可写；备忘录页面只负责"占住空闲计时"。
 */
#ifndef MEMO_WEB_H
#define MEMO_WEB_H

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 启动（幂等）。需要设备已连上 Wi-Fi（局域网模式），或网页服务已在运行（AP 手柄模式）。
 * 失败返回 ESP_ERR_INVALID_STATE，页面据此只显示语音提示。 */
esp_err_t memo_web_start(void);

/* 停止并注销本应用（不会关闭其他模块正在用的 HTTP 服务）。 */
void memo_web_stop(void);

bool memo_web_is_running(void);

/* 备忘录页面进入时 on=true（手机操作期间不进屏保），退出时 on=false。 */
void memo_web_hold_idle(bool on);

/* 写出手机访问地址，如 "http://192.168.1.8/memo/"；未联网时返回 false。 */
bool memo_web_get_url(char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* MEMO_WEB_H */
