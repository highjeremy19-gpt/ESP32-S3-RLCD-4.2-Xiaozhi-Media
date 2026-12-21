/**
 * wifi_web.c — 网络设置网页：选热点(AP) / 路由器(STA) 模式，扫描并连接路由器。
 *
 * 安全约定与 memo_web / radio_web 相同：POST 必须带自定义头 "X-Wifi-Request: 1"，
 * 带 Origin 时必须与 Host 同源。
 */
#include "wifi_web.h"
#include "web_core.h"
#include "wifi_manager.h"
#include "svc_nvs.h"
#include "svc_cfg.h"
#include "wallpapers.h"
#include "os.h"
#include "os_remote.h"
#include "web_gamepad.h"
#include "audio_player.h"
#include "cJSON.h"
#include "esp_log.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char *TAG = "wifi_web";
#define BODY_MAX 1024
#define SCAN_WAIT_MS 6000

extern const unsigned char page_start[] asm("_binary_wifi_web_html_gz_start");
extern const unsigned char page_end[]   asm("_binary_wifi_web_html_gz_end");

static bool self_origin(httpd_req_t *r)
{
    char origin[160];
    if (httpd_req_get_hdr_value_str(r, "Origin", origin, sizeof(origin)) != ESP_OK) return true;
    char host[128];
    if (httpd_req_get_hdr_value_str(r, "Host", host, sizeof(host)) != ESP_OK) return false;
    char expected[160];
    int n = snprintf(expected, sizeof(expected), "http://%s", host);
    return n > 0 && (size_t)n < sizeof(expected) && !strcmp(origin, expected);
}

/* 读 JSON 请求体（需自定义头），失败返回 NULL。 */
static char *body(httpd_req_t *r)
{
    if (!self_origin(r)) return NULL;
    char marker[4];
    if (httpd_req_get_hdr_value_str(r, "X-Wifi-Request", marker, sizeof(marker)) != ESP_OK ||
        strcmp(marker, "1")) return NULL;
    if (r->content_len <= 0 || r->content_len > BODY_MAX) return NULL;
    char *p = calloc((size_t)r->content_len + 1, 1);
    if (!p) return NULL;
    size_t off = 0;
    unsigned retries = 0;
    while (off < r->content_len) {
        int n = httpd_req_recv(r, p + off, r->content_len - off);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && retries++ < 2) continue;
        if (n <= 0) { free(p); return NULL; }
        off += (size_t)n;
    }
    if (strlen(p) != (size_t)r->content_len) { free(p); return NULL; }
    return p;
}

/* ---- 网页自定义收藏应用：NVS 存逗号分隔的 app id ---- */
#define FAV_NS "web_fav"
#define FAV_KEY "ids"
#define FAV_MAX 24

static void fav_load(char *buf, size_t cap)
{
    buf[0] = '\0';
    nvs_handle_t h;
    if (svc_nvs_open(FAV_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = cap;
        if (svc_nvs_get_str(h, FAV_KEY, buf, &len) != ESP_OK) buf[0] = '\0';
        svc_nvs_close(h);
    }
}

static bool fav_has(const char *id)
{
    char buf[512];
    fav_load(buf, sizeof(buf));
    for (char *tok = strtok(buf, ","); tok; tok = strtok(NULL, ","))
        if (!strcmp(tok, id)) return true;
    return false;
}

static esp_err_t fav_set(const char *id, bool on)
{
    char buf[512];
    fav_load(buf, sizeof(buf));
    char ids[FAV_MAX][20];
    int n = 0;
    for (char *tok = strtok(buf, ","); tok && n < FAV_MAX; tok = strtok(NULL, ",")) {
        if (*tok && strcmp(tok, id) != 0) snprintf(ids[n++], sizeof(ids[0]), "%s", tok);
    }
    if (on && n < FAV_MAX) snprintf(ids[n++], sizeof(ids[0]), "%s", id);
    char out[512];
    out[0] = '\0';
    for (int i = 0; i < n; i++) {
        if (i) strcat(out, ",");
        strcat(out, ids[i]);
    }
    nvs_handle_t h;
    esp_err_t e = svc_nvs_open(FAV_NS, NVS_READWRITE, &h);
    if (e != ESP_OK) return e;
    e = svc_nvs_set_str(h, FAV_KEY, out);
    svc_nvs_close(h);
    return e;
}

static char *status_json(void)
{
    char ssid[36] = "", ip[24] = "", saved[36] = "", ap_ip[24] = "";
    if (wifi_manager_is_connected()) {
        wifi_manager_get_ssid(ssid, sizeof(ssid));
        wifi_manager_get_ip(ip, sizeof(ip));
    }
    wifi_manager_get_saved(saved, sizeof(saved), NULL, 0);
    wifi_manager_ap_get_ip(ap_ip, sizeof(ap_ip));
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddBoolToObject(o, "enabled", wifi_manager_is_enabled());
    cJSON_AddBoolToObject(o, "ap_mode", wifi_manager_ap_mode());
    cJSON_AddBoolToObject(o, "ap_on", wifi_manager_ap_is_on());
    cJSON_AddStringToObject(o, "ap_ssid", WIFI_SETUP_AP_SSID);
    cJSON_AddStringToObject(o, "ap_ip", ap_ip);
    cJSON_AddBoolToObject(o, "connected", wifi_manager_is_connected());
    cJSON_AddBoolToObject(o, "connecting", wifi_manager_is_connecting());
    cJSON_AddStringToObject(o, "ssid", ssid);
    cJSON_AddStringToObject(o, "ip", ip);
    cJSON_AddStringToObject(o, "saved_ssid", saved);
    cJSON_AddStringToObject(o, "status", wifi_manager_get_status());
    char city[48] = "";
    nvs_handle_t h;
    if (svc_nvs_open("weather_clock", NVS_READONLY, &h) == ESP_OK) {   /* 天气城市（天气时钟保存的） */
        size_t len = sizeof(city);
        svc_nvs_get_str(h, "city", city, &len);
        svc_nvs_close(h);
    }
    cJSON_AddStringToObject(o, "city", city);
    /* 系统设置（与设备设置页同一套 NVS 口径） */
    int32_t sleep_min = svc_cfg_get_i32("os_wp", "min", 1);
    int32_t shut_min  = wp_shut_mins_norm((int)svc_cfg_get_i32("os_wp", "wp_shut", 0));
    cJSON_AddNumberToObject(o, "sleep_min", sleep_min);
    cJSON_AddNumberToObject(o, "shut_min", shut_min);
    cJSON_AddBoolToObject(o, "eco", wp_eco_enabled());
    cJSON_AddBoolToObject(o, "touch_wake", wp_screensaver_touch_wake_enabled());
    cJSON_AddNumberToObject(o, "vol", audio_player_get_volume());
    cJSON_AddBoolToObject(o, "muted", audio_player_is_muted());
    cJSON_AddBoolToObject(o, "pad_running", web_gamepad_is_running());
    char *json = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return json;
}

static esp_err_t send_status(httpd_req_t *r)
{
    /* 开机时网页手柄可能没起来（STA 未走通回退 AP 也可能启动失败）；
       每次状态查询/按键时补一次重试，AP 直连分支是安全的。 */
    if (!web_gamepad_is_running()) (void)web_gamepad_start();
    char *json = status_json();
    if (!json) return web_core_send_err(r, "503 Service Unavailable", "memory");
    esp_err_t err = web_core_send_json(r, json);
    free(json);
    return err;
}

static esp_err_t page(httpd_req_t *r)
{
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_set_hdr(r, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_set_hdr(r, "X-Content-Type-Options", "nosniff");
    return httpd_resp_send(r, (const char *)page_start, page_end - page_start);
}

static esp_err_t scan(httpd_req_t *r)
{
    if (r->method == HTTP_POST) {
        wifi_manager_scan_start();
        char tmp[64];   /* 丢弃请求体 */
        while (r->content_len > 0) {
            int n = httpd_req_recv(r, tmp, sizeof(tmp));
            if (n <= 0) break;
        }
    } else if (!wifi_manager_is_scan_done() && wifi_manager_get_scan_count() == 0) wifi_manager_scan_start();

    /* POST 等一小会儿再返回，手机端一次请求就能拿到结果（超时则返回 done=false 让页面轮询）。 */
    uint32_t waited = 0;
    while (!wifi_manager_is_scan_done() && waited < SCAN_WAIT_MS) {
        vTaskDelay(pdMS_TO_TICKS(200));
        waited += 200;
    }
    cJSON *o = cJSON_CreateObject();
    if (!o) return web_core_send_err(r, "503 Service Unavailable", "memory");
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddBoolToObject(o, "done", wifi_manager_is_scan_done());
    cJSON *arr = cJSON_AddArrayToObject(o, "aps");
    int n = wifi_manager_get_scan_count();
    const wifi_ap_record_t *recs = wifi_manager_get_scan_records();
    if (arr) {
        for (int i = 0; i < n; i++) {
            char ssid[33] = "";
            if (recs) memcpy(ssid, recs[i].ssid, sizeof(recs[i].ssid));
            else wifi_manager_get_scan_ssid(i, ssid, sizeof(ssid));
            ssid[32] = '\0';
            if (!ssid[0]) continue;   /* 隐藏 SSID 不列 */
            cJSON *it = cJSON_CreateObject();
            if (!it) break;
            cJSON_AddStringToObject(it, "ssid", ssid);
            cJSON_AddNumberToObject(it, "rssi", recs ? recs[i].rssi : 0);
            cJSON_AddBoolToObject(it, "enc", recs ? recs[i].authmode != WIFI_AUTH_OPEN : true);
            cJSON_AddItemToArray(arr, it);
        }
    }
    char *json = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!json) return web_core_send_err(r, "503 Service Unavailable", "memory");
    esp_err_t err = web_core_send_json(r, json);
    free(json);
    return err;
}

static esp_err_t mode(httpd_req_t *r)
{
    char *text = body(r);
    if (!text) return web_core_send_err(r, "400 Bad Request", "body");
    cJSON *o = cJSON_Parse(text);
    free(text);
    if (!o) return web_core_send_err(r, "400 Bad Request", "json");
    cJSON *m = cJSON_GetObjectItemCaseSensitive(o, "mode");
    const char *v = cJSON_IsString(m) ? m->valuestring : "";
    esp_err_t err = ESP_OK;
    if (!strcmp(v, "ap")) {
        wifi_manager_set_ap_mode(true);
        err = wifi_manager_ap_start(WIFI_SETUP_AP_SSID, NULL, WIFI_SETUP_AP_CHANNEL,
                                    WIFI_SETUP_AP_MAX_CONN, true);
        ESP_LOGI(TAG, "网页切换: 热点模式 (%s)", esp_err_to_name(err));
        err = err == ESP_OK ? send_status(r) : web_core_send_err(r, "500 Internal Server Error", "ap");
    } else if (!strcmp(v, "sta")) {
        /* 切到路由器模式：关热点。手机若还连着热点，这个响应发完连接就断，页面会提前提示。 */
        wifi_manager_set_ap_mode(false);
        wifi_manager_ap_stop();
        ESP_LOGI(TAG, "网页切换: 路由器模式, 热点已关");
        err = send_status(r);
    } else {
        err = web_core_send_err(r, "400 Bad Request", "mode");
    }
    cJSON_Delete(o);
    return err;
}

static esp_err_t wifi_api_connect(httpd_req_t *r)
{
    char *text = body(r);
    if (!text) return web_core_send_err(r, "400 Bad Request", "body");
    cJSON *o = cJSON_Parse(text);
    free(text);
    if (!o) return web_core_send_err(r, "400 Bad Request", "json");
    cJSON *s = cJSON_GetObjectItemCaseSensitive(o, "ssid");
    cJSON *p = cJSON_GetObjectItemCaseSensitive(o, "pass");
    char ssid[33] = "", pass[65] = "";
    if (cJSON_IsString(s)) { strncpy(ssid, s->valuestring, sizeof(ssid) - 1); }
    if (cJSON_IsString(p)) { strncpy(pass, p->valuestring, sizeof(pass) - 1); }
    cJSON_Delete(o);
    if (!ssid[0]) return web_core_send_err(r, "400 Bad Request", "ssid");
    if (pass[0] && strlen(pass) < 8) return web_core_send_err(r, "400 Bad Request", "pass");
    wifi_manager_set_want_on(true);
    bool ok = wifi_manager_connect(ssid, pass);
    ESP_LOGI(TAG, "网页配网: ssid=%s 已发起=%d", ssid, ok);
    return web_core_send_json(r, ok ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"connect\"}");
}

/* 天气城市：交给天气时钟的查询队列（内置城市直接切，其他城市异步查坐标），结果异步落到 NVS，页面轮询 status.city 核对。 */
static esp_err_t city(httpd_req_t *r)
{
    char *text = body(r);
    if (!text) return web_core_send_err(r, "400 Bad Request", "body");
    cJSON *o = cJSON_Parse(text);
    free(text);
    if (!o) return web_core_send_err(r, "400 Bad Request", "json");
    cJSON *c = cJSON_GetObjectItemCaseSensitive(o, "city");
    char name[48] = "";
    if (cJSON_IsString(c)) { strncpy(name, c->valuestring, sizeof(name) - 1); }
    cJSON_Delete(o);
    if (!name[0]) return web_core_send_err(r, "400 Bad Request", "city");
    extern bool weather_clock_web_set_city(const char *city);
    bool ok = weather_clock_web_set_city(name);
    ESP_LOGI(TAG, "网页设置天气城市: %s (%s)", name, ok ? "已排队" : "失败");
    return web_core_send_json(r, ok ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"busy\"}");
}

/* ---- 系统设置：与设备设置页同一套 NVS 键，档位表同源 ---- */
static const int k_sleep_mins[] = { 0, 1, 2, 3, 5, 10, 15, 20, 30 };
static const int k_shut_mins[]  = { 0, 1, 3, 5, 10, 20, 30, 60, 120, 180, 360, 720 };

static bool in_table(int v, const int *t, int n)
{
    for (int i = 0; i < n; i++) if (t[i] == v) return true;
    return false;
}

static esp_err_t settings(httpd_req_t *r)
{
    if (r->method == HTTP_GET) {
        cJSON *o = cJSON_CreateObject();
        if (!o) return web_core_send_err(r, "503 Service Unavailable", "memory");
        cJSON_AddNumberToObject(o, "sleep_min", svc_cfg_get_i32("os_wp", "min", 1));
        cJSON_AddNumberToObject(o, "shut_min", wp_shut_mins_norm((int)svc_cfg_get_i32("os_wp", "wp_shut", 0)));
        cJSON_AddBoolToObject(o, "eco", wp_eco_enabled());
        cJSON_AddBoolToObject(o, "touch_wake", wp_screensaver_touch_wake_enabled());
        cJSON_AddNumberToObject(o, "vol", audio_player_get_volume());
        cJSON_AddBoolToObject(o, "muted", audio_player_is_muted());
        char *json = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
        if (!json) return web_core_send_err(r, "503 Service Unavailable", "memory");
        esp_err_t e = web_core_send_json(r, json);
        free(json);
        return e;
    }

    char *text = body(r);
    if (!text) return web_core_send_err(r, "400 Bad Request", "body");
    cJSON *o = cJSON_Parse(text);
    free(text);
    if (!o) return web_core_send_err(r, "400 Bad Request", "json");

    bool reload = false;
    /* 先处理开关：打开省电模式会把两档强制写成 1/3，所以时长字段后写覆盖它 */
    cJSON *e = cJSON_GetObjectItemCaseSensitive(o, "eco");
    if (cJSON_IsBool(e)) wp_eco_set_enabled(cJSON_IsTrue(e));
    cJSON *t = cJSON_GetObjectItemCaseSensitive(o, "touch_wake");
    if (cJSON_IsBool(t)) wp_screensaver_set_touch_wake(cJSON_IsTrue(t));

    cJSON *v = cJSON_GetObjectItemCaseSensitive(o, "vol");
    if (cJSON_IsNumber(v)) {
        int vol = v->valueint;
        if (vol < 0) vol = 0;
        if (vol > 100) vol = 100;
        audio_player_set_volume(vol);
    }
    cJSON *mt = cJSON_GetObjectItemCaseSensitive(o, "muted");
    if (cJSON_IsBool(mt)) audio_player_set_muted(cJSON_IsTrue(mt));

    cJSON *s = cJSON_GetObjectItemCaseSensitive(o, "sleep_min");
    if (cJSON_IsNumber(s)) {
        int v = s->valueint;
        if (!in_table(v, k_sleep_mins, (int)(sizeof(k_sleep_mins) / sizeof(*k_sleep_mins)))) {
            cJSON_Delete(o); return web_core_send_err(r, "400 Bad Request", "sleep_min");
        }
        svc_cfg_set_i32("os_wp", "min", v); reload = true;
    }
    cJSON *sh = cJSON_GetObjectItemCaseSensitive(o, "shut_min");
    if (cJSON_IsNumber(sh)) {
        int v = sh->valueint;
        if (!in_table(v, k_shut_mins, (int)(sizeof(k_shut_mins) / sizeof(*k_shut_mins)))) {
            cJSON_Delete(o); return web_core_send_err(r, "400 Bad Request", "shut_min");
        }
        svc_cfg_set_i32("os_wp", "wp_shut", v); reload = true;
    }
    if (reload) wp_screensaver_reload();
    cJSON_Delete(o);
    ESP_LOGI(TAG, "网页系统设置已保存 (reload=%d)", reload);
    return web_core_send_json(r, "{\"ok\":true}");
}

/* ---- 远程按键：投递到主循环队列串行派发 ---- */
static const struct { const char *n; os_action_t a; } k_actions[] = {
    {"up",     OS_ACTION_UP},
    {"down",   OS_ACTION_DOWN},
    {"left",   OS_ACTION_LEFT},
    {"right",  OS_ACTION_RIGHT},
    {"confirm",OS_ACTION_CONFIRM},
    {"back",   OS_ACTION_BACK},
    {"home",   OS_ACTION_HOME},
    {"fav",    OS_ACTION_KEY_FAV},
    {"lock",   OS_ACTION_POWER_LOCK},
    {"unlock", OS_ACTION_POWER_RELEASE},
};

static esp_err_t key(httpd_req_t *r)
{
    char *text = body(r);
    if (!text) return web_core_send_err(r, "400 Bad Request", "body");
    cJSON *o = cJSON_Parse(text);
    free(text);
    if (!o) return web_core_send_err(r, "400 Bad Request", "json");
    cJSON *a = cJSON_GetObjectItemCaseSensitive(o, "action");
    const char *v = cJSON_IsString(a) ? a->valuestring : "";
    os_action_t act = OS_ACTION_NONE;
    for (unsigned i = 0; i < sizeof(k_actions) / sizeof(*k_actions); i++)
        if (!strcmp(v, k_actions[i].n)) { act = k_actions[i].a; break; }
    cJSON_Delete(o);
    if (act == OS_ACTION_NONE) return web_core_send_err(r, "400 Bad Request", "action");
    if (!web_gamepad_is_running()) (void)web_gamepad_start();
    os_remote_post_action(act);
    return web_core_send_json(r, "{\"ok\":true}");
}

/* ---- 应用列表 / 远程打开 ---- */
static esp_err_t apps(httpd_req_t *r)
{
    cJSON *o = cJSON_CreateObject();
    if (!o) return web_core_send_err(r, "503 Service Unavailable", "memory");
    cJSON_AddNumberToObject(o, "current", os_current_page());
    cJSON *arr = cJSON_AddArrayToObject(o, "apps");
    int n = os_app_count();
    for (int i = 0; i < n; i++) {
        const os_app_t *ap = os_app_get(i);
        if (!ap || !ap->id) continue;
        cJSON *it = cJSON_CreateObject();
        if (!it) break;
        cJSON_AddStringToObject(it, "id", ap->id);
        cJSON_AddStringToObject(it, "label", ap->label ? ap->label : ap->id);
        cJSON_AddNumberToObject(it, "page", (int)ap->page);
        cJSON_AddBoolToObject(it, "visible", os_app_visible(ap));
        cJSON_AddStringToObject(it, "cat", ap->cat ? ap->cat : "");
        cJSON_AddBoolToObject(it, "fav", fav_has(ap->id));
        cJSON_AddItemToArray(arr, it);
    }
    char *json = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!json) return web_core_send_err(r, "503 Service Unavailable", "memory");
    esp_err_t e = web_core_send_json(r, json);
    free(json);
    return e;
}

static esp_err_t open_app(httpd_req_t *r)
{
    char *text = body(r);
    if (!text) return web_core_send_err(r, "400 Bad Request", "body");
    cJSON *o = cJSON_Parse(text);
    free(text);
    if (!o) return web_core_send_err(r, "400 Bad Request", "json");
    cJSON *id = cJSON_GetObjectItemCaseSensitive(o, "id");
    const char *v = cJSON_IsString(id) ? id->valuestring : "";
    const os_app_t *found = NULL;
    int n = os_app_count();
    for (int i = 0; i < n; i++) {
        const os_app_t *ap = os_app_get(i);
        if (ap && ap->id && !strcmp(v, ap->id)) { found = ap; break; }
    }
    cJSON_Delete(o);
    if (!found) return web_core_send_err(r, "404 Not Found", "id");
    if (!strcmp(found->id, "xiaozhi")) {
        /* 小智助手: 回桌面并直接进入语音监听 */
        os_remote_post_page(OS_PAGE_MAIN);
        os_remote_post_voice();
    } else {
        os_remote_post_page(found->page);
    }
    ESP_LOGI(TAG, "网页打开应用: %s", found->id);
    return web_core_send_json(r, "{\"ok\":true}");
}

/* ---- 收藏切换：{id, fav} ---- */
static esp_err_t fav(httpd_req_t *r)
{
    char *text = body(r);
    if (!text) return web_core_send_err(r, "400 Bad Request", "body");
    cJSON *o = cJSON_Parse(text);
    free(text);
    if (!o) return web_core_send_err(r, "400 Bad Request", "json");
    cJSON *id = cJSON_GetObjectItemCaseSensitive(o, "id");
    cJSON *fv = cJSON_GetObjectItemCaseSensitive(o, "fav");
    const char *v = cJSON_IsString(id) ? id->valuestring : "";
    bool on = cJSON_IsBool(fv) ? cJSON_IsTrue(fv) : true;
    const os_app_t *found = NULL;
    int n = os_app_count();
    for (int i = 0; i < n; i++) {
        const os_app_t *ap = os_app_get(i);
        if (ap && ap->id && !strcmp(v, ap->id)) { found = ap; break; }
    }
    cJSON_Delete(o);
    if (!found) return web_core_send_err(r, "404 Not Found", "id");
    if (fav_set(found->id, on) != ESP_OK) return web_core_send_err(r, "503 Service Unavailable", "fav");
    ESP_LOGI(TAG, "网页收藏 %s -> %d", found->id, on);
    return web_core_send_json(r, "{\"ok\":true}");
}

static const httpd_uri_t s_uris[] = {
    {.uri = "/",              .method = HTTP_GET,  .handler = page},
    {.uri = "/api/status",    .method = HTTP_GET,  .handler = send_status},
    {.uri = "/api/scan",      .method = HTTP_GET,  .handler = scan},
    {.uri = "/api/scan",      .method = HTTP_POST, .handler = scan},
    {.uri = "/api/mode",       .method = HTTP_POST, .handler = mode},
    {.uri = "/api/connect",   .method = HTTP_POST, .handler = wifi_api_connect},
    {.uri = "/api/city",      .method = HTTP_POST, .handler = city},
    {.uri = "/api/settings",   .method = HTTP_GET,  .handler = settings},
    {.uri = "/api/settings",   .method = HTTP_POST, .handler = settings},
    {.uri = "/api/key",       .method = HTTP_POST, .handler = key},
    {.uri = "/api/apps",      .method = HTTP_GET,  .handler = apps},
    {.uri = "/api/open",      .method = HTTP_POST, .handler = open_app},
    {.uri = "/api/fav",       .method = HTTP_POST, .handler = fav},
};
static const web_app_t s_app = {
    .name = "wifi", .prefix = "/wifi", .uris = s_uris, .n_uris = sizeof(s_uris) / sizeof(*s_uris),
    .is_default = true,
};
static atomic_bool s_running;

esp_err_t wifi_web_start(void)
{
    if (atomic_load(&s_running)) return ESP_OK;
    /* 没开射频（用户在设置里关了 Wi-Fi）就没有网络栈，网页无从谈起 */
    if (!web_core_is_running() && !wifi_manager_is_enabled()) return ESP_ERR_INVALID_STATE;
    esp_err_t err = web_core_start(0);
    if (err != ESP_OK) return err;
    err = web_core_register(&s_app);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "register failed: %s", esp_err_to_name(err));
        web_core_stop();
        return err;
    }
    atomic_store(&s_running, true);
    ESP_LOGI(TAG, "主页已就绪: http://%s/", wifi_manager_ap_is_on() ? "8.8.8.8" : "<设备IP>");
    return ESP_OK;
}
