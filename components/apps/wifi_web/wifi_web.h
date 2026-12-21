/**
 * wifi_web.h — 网络设置网页（参考 MoInk：上电即热点，手机浏览器里选网络）。
 *
 * 前缀 /wifi/，开机后常驻（web_core 引用计数由本模块持有，不主动停）：
 *   GET  /wifi/              页面
 *   GET  /wifi/api/status    当前模式 / 热点 / 路由器连接状态
 *   GET  /wifi/api/scan      扫描结果；POST 同一路径 = 发起扫描
 *   POST /wifi/api/mode      {"mode":"ap"|"sta"} 切换热点 / 路由器模式（持久化）
 *   POST /wifi/api/connect   {"ssid":"...","pass":"..."} 连接路由器
 *
 * "/" 入口跳到本页（is_default）：手机连上热点后门户页直接落到这里。
 */
#ifndef WIFI_WEB_H
#define WIFI_WEB_H

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 启动并注册（幂等）。需要射频已开（STA 或 AP 任一），否则返回 ESP_ERR_INVALID_STATE。 */
esp_err_t wifi_web_start(void);

#ifdef __cplusplus
}
#endif

#endif /* WIFI_WEB_H */
