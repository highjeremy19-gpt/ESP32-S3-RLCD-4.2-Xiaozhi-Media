/**
 * memo_web.c — 手机网页写备忘录。
 *
 * 与 radio_web 相同的安全约定：
 *   · POST 必须带自定义头 "X-Memo-Request: 1"（跨站表单带不了自定义头，挡掉 CSRF）；
 *   · 若请求带 Origin，必须与 Host 同源（只接受本机页面发出的请求）；
 *   · 请求体上限 BODY_MAX，只收 JSON 文本。
 *
 * ⚠ 本模块不直接写 NVS：备忘录的落盘只能在主任务（内部 RAM 栈）执行，
 *   由备忘录页面的 poll 检测到数据版本变化后调用 alarm_memo_store_flush_nvs()。
 */
#include "memo_web.h"
#include "alarm_memo_store.h"
#include "web_core.h"
#include "wifi_manager.h"
#include "wallpapers.h"   /* wp_idle_hold：页面占住空闲计时 */
#include "cJSON.h"
#include "esp_log.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define BODY_MAX 2048
static const char *TAG = "memo_web";
static atomic_bool s_running;

extern const unsigned char page_start[] asm("_binary_memo_web_html_gz_start");
extern const unsigned char page_end[]   asm("_binary_memo_web_html_gz_end");

/* 同源校验：非浏览器客户端不带 Origin，放行；带了就必须等于 "http://<Host>"。 */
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

static char *body(httpd_req_t *r)
{
    if (!self_origin(r)) return NULL;
    char marker[4];
    if (httpd_req_get_hdr_value_str(r, "X-Memo-Request", marker, sizeof(marker)) != ESP_OK ||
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

static char *list_json(void)
{
    alarm_memo_store_init();
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddNumberToObject(o, "gen", alarm_memo_store_generation());
    cJSON_AddNumberToObject(o, "max", MEMO_MAX_COUNT);
    cJSON_AddNumberToObject(o, "text_max", MEMO_TEXT_MAX - 1);
    cJSON *arr = cJSON_AddArrayToObject(o, "items");
    if (arr) {
        /* 先列 APK 日历同步过来的日程快照（todo） */
        for (int i = 0; i < TODO_MAX_COUNT; i++) {
            todo_item_t t;
            if (!todo_store_get(i, &t)) continue;
            cJSON *it = cJSON_CreateObject();
            if (!it) break;
            cJSON_AddNumberToObject(it, "id", 1000 + i);
            cJSON_AddNumberToObject(it, "slot", i);
            cJSON_AddStringToObject(it, "src", "todo");
            cJSON_AddStringToObject(it, "text", t.text);
            cJSON_AddBoolToObject(it, "done", t.done != 0);
            cJSON_AddBoolToObject(it, "pinned", false);
            cJSON_AddStringToObject(it, "date", "");
            cJSON_AddItemToArray(arr, it);
        }
        /* 再列本地备忘 */
        int n = memo_store_count();
        for (int i = 0; i < n; i++) {
            memo_item_t m;
            if (!memo_store_get(i, &m)) continue;
            cJSON *it = cJSON_CreateObject();
            if (!it) break;
            cJSON_AddNumberToObject(it, "id", m.id);
            cJSON_AddStringToObject(it, "src", "memo");
            cJSON_AddStringToObject(it, "text", m.text);
            cJSON_AddBoolToObject(it, "done", m.done != 0);
            cJSON_AddBoolToObject(it, "pinned", m.pinned != 0);
            cJSON_AddStringToObject(it, "date", m.date);
            cJSON_AddItemToArray(arr, it);
        }
    }
    char *json = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return json;
}

static esp_err_t send_list(httpd_req_t *r)
{
    char *json = list_json();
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

static esp_err_t list(httpd_req_t *r)
{
    if (!atomic_load(&s_running)) return web_core_send_err(r, "503 Service Unavailable", "closing");
    return send_list(r);
}

/* 返回 ESP_OK 表示已处理并发送响应。 */
static esp_err_t do_action(httpd_req_t *r, const char *text)
{
    cJSON *o = cJSON_Parse(text);
    if (!o) return web_core_send_err(r, "400 Bad Request", "json");
    cJSON *a = cJSON_GetObjectItemCaseSensitive(o, "action");
    const char *act = cJSON_IsString(a) ? a->valuestring : "";
    cJSON *idv = cJSON_GetObjectItemCaseSensitive(o, "id");
    int id = cJSON_IsNumber(idv) ? (int)idv->valuedouble : 0;
    cJSON *tv = cJSON_GetObjectItemCaseSensitive(o, "text");
    const char *memo_text = cJSON_IsString(tv) ? tv->valuestring : "";
    cJSON *pv = cJSON_GetObjectItemCaseSensitive(o, "pinned");
    cJSON *srcv = cJSON_GetObjectItemCaseSensitive(o, "src");
    const char *src = cJSON_IsString(srcv) ? srcv->valuestring : "memo";
    cJSON *slotv = cJSON_GetObjectItemCaseSensitive(o, "slot");
    int slot = cJSON_IsNumber(slotv) ? (int)slotv->valuedouble : -1;
    bool is_todo = !strcmp(src, "todo");

    alarm_memo_store_init();
    esp_err_t err = ESP_OK;
    if (!strcmp(act, "add")) {
        if (!memo_text[0]) {
            err = web_core_send_err(r, "400 Bad Request", "empty");
        } else {
            /* 超长文本按 UTF-8 边界截断到 MEMO_TEXT_MAX-1 字节，避免页面误以为保存成功而设备端截坏。 */
            size_t len = strlen(memo_text);
            char buf[MEMO_TEXT_MAX];
            if (len > MEMO_TEXT_MAX - 1) {
                len = MEMO_TEXT_MAX - 1;
                while (len > 0 && (memo_text[len] & 0xC0) == 0x80) len--;   /* 不切断多字节字符 */
                memcpy(buf, memo_text, len);
                buf[len] = '\0';
                memo_text = buf;
            }
            uint16_t new_id = 0;
            if (memo_store_add(memo_text, NULL, cJSON_IsBool(pv) && cJSON_IsTrue(pv), &new_id) < 0)
                err = web_core_send_err(r, "409 Conflict", "full");
        }
    } else if (is_todo) {
        /* APK 日程快照：勾选 / 编辑 / 删除回写到对应槽位 */
        if (slot < 0 || slot >= TODO_MAX_COUNT) {
            err = web_core_send_err(r, "404 Not Found", "notfound");
        } else if (!strcmp(act, "toggle_done")) {
            todo_item_t cur;
            if (!todo_store_get(slot, &cur)) {
                err = web_core_send_err(r, "404 Not Found", "notfound");
            } else if (!todo_store_set_done(slot, cur.done == 0)) {
                err = web_core_send_err(r, "503 Service Unavailable", "update");
            }
        } else if (!strcmp(act, "edit")) {
            if (!memo_text[0]) {
                err = web_core_send_err(r, "400 Bad Request", "empty");
            } else {
                size_t len = strlen(memo_text);
                char buf[TODO_TEXT_MAX];
                if (len > TODO_TEXT_MAX - 1) {
                    len = TODO_TEXT_MAX - 1;
                    while (len > 0 && (memo_text[len] & 0xC0) == 0x80) len--;
                    memcpy(buf, memo_text, len);
                    buf[len] = '\0';
                    memo_text = buf;
                }
                if (!todo_store_update(slot, memo_text))
                    err = web_core_send_err(r, "503 Service Unavailable", "update");
            }
        } else if (!strcmp(act, "delete")) {
            if (!todo_store_delete(slot))
                err = web_core_send_err(r, "404 Not Found", "notfound");
        } else if (!strcmp(act, "toggle_pin")) {
            err = web_core_send_err(r, "400 Bad Request", "unsupported");
        } else {
            err = web_core_send_err(r, "400 Bad Request", "action");
        }
    } else if (!strcmp(act, "reorder")) {
        cJSON *arr = cJSON_GetObjectItemCaseSensitive(o, "ids");
        uint16_t ids[MEMO_MAX_COUNT];
        int n = 0;
        if (cJSON_IsArray(arr)) {
            cJSON *it = NULL;
            cJSON_ArrayForEach(it, arr) {
                if (n >= MEMO_MAX_COUNT) break;
                if (cJSON_IsNumber(it)) ids[n++] = (uint16_t)it->valuedouble;
            }
        }
        if (!memo_store_reorder(ids, n)) {
            err = web_core_send_err(r, "503 Service Unavailable", "reorder");
        } else {
            /* 日程同步条目（id = 1000 + slot）也支持拖动排序 */
            cJSON *tarr = cJSON_GetObjectItemCaseSensitive(o, "todo_ids");
            int slots[TODO_MAX_COUNT];
            int tn = 0;
            if (cJSON_IsArray(tarr)) {
                cJSON *it = NULL;
                cJSON_ArrayForEach(it, tarr) {
                    if (tn >= TODO_MAX_COUNT) break;
                    if (!cJSON_IsNumber(it)) continue;
                    int slot = (int)it->valuedouble - 1000;
                    if (slot >= 0 && slot < TODO_MAX_COUNT) slots[tn++] = slot;
                }
            }
            if (tn > 0 && !todo_store_reorder(slots, tn))
                err = web_core_send_err(r, "503 Service Unavailable", "reorder_todo");
        }
    } else if (!strcmp(act, "toggle_done") || !strcmp(act, "toggle_pin") || !strcmp(act, "delete")) {
        int idx = memo_store_find_by_id((uint16_t)id);
        if (idx < 0) {
            err = web_core_send_err(r, "404 Not Found", "notfound");
        } else {
            bool out = false;
            if (!strcmp(act, "toggle_done")) memo_store_toggle_done(idx, &out);
            else if (!strcmp(act, "toggle_pin")) memo_store_toggle_pin(idx, &out);
            else memo_store_delete(idx);
        }
    } else if (!strcmp(act, "edit")) {
        int idx = memo_store_find_by_id((uint16_t)id);
        if (idx < 0) {
            err = web_core_send_err(r, "404 Not Found", "notfound");
        } else if (!memo_text[0]) {
            err = web_core_send_err(r, "400 Bad Request", "empty");
        } else {
            size_t len = strlen(memo_text);
            char buf[MEMO_TEXT_MAX];
            if (len > MEMO_TEXT_MAX - 1) {
                len = MEMO_TEXT_MAX - 1;
                while (len > 0 && (memo_text[len] & 0xC0) == 0x80) len--;
                memcpy(buf, memo_text, len);
                buf[len] = '\0';
                memo_text = buf;
            }
            if (!memo_store_update(idx, memo_text))
                err = web_core_send_err(r, "503 Service Unavailable", "update");
        }
    } else if (!strcmp(act, "clear_done")) {
        memo_store_clear_done();
        for (int i = 0; i < TODO_MAX_COUNT; i++) {
            todo_item_t cur;
            if (todo_store_get(i, &cur) && cur.done) todo_store_set_done(i, false);
        }
    } else {
        err = web_core_send_err(r, "400 Bad Request", "action");
    }
    cJSON_Delete(o);
    return err;
}

static esp_err_t action(httpd_req_t *r)
{
    if (!atomic_load(&s_running)) return web_core_send_err(r, "503 Service Unavailable", "closing");
    char *text = body(r);
    if (!text) return web_core_send_err(r, "400 Bad Request", "body");
    esp_err_t err = do_action(r, text);
    free(text);
    return err == ESP_OK ? send_list(r) : err;
}

static const httpd_uri_t s_uris[] = {
    {.uri = "/",           .method = HTTP_GET,  .handler = page},
    {.uri = "/api/list",   .method = HTTP_GET,  .handler = list},
    {.uri = "/api/action", .method = HTTP_POST, .handler = action},
};
static const web_app_t s_app = {
    .name = "memo", .prefix = "/memo", .uris = s_uris, .n_uris = sizeof(s_uris) / sizeof(*s_uris),
};

esp_err_t memo_web_start(void)
{
    if (atomic_load(&s_running)) return ESP_OK;
    /* 局域网模式要 STA 就绪才有 lwIP；热点(AP)模式或 AP 手柄模式下服务已在运行，直接挂上去。 */
    if (!web_core_is_running() && !wifi_manager_is_connected() && !wifi_manager_ap_is_on()) return ESP_ERR_INVALID_STATE;
    esp_err_t err = web_core_start(0);
    if (err != ESP_OK) return err;
    err = web_core_register(&s_app);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "register failed: %s", esp_err_to_name(err));
        web_core_stop();
        return err;
    }
    atomic_store(&s_running, true);
    char url[80] = "";
    memo_web_get_url(url, sizeof(url));
    ESP_LOGI(TAG, "手机备忘录已就绪: %s", url);
    return ESP_OK;
}

void memo_web_stop(void)
{
    if (!atomic_exchange(&s_running, false)) return;
    (void)web_core_unregister(&s_app);
    web_core_stop();
}

bool memo_web_is_running(void) { return atomic_load(&s_running); }

void memo_web_hold_idle(bool on)
{
    /* 备忘录页面打开期间占住空闲计时：手机操作时设备收不到按键，否则 1 分钟就进屏保、再到点自动关机。 */
    wp_idle_hold(on);
}

bool memo_web_get_url(char *out, size_t cap)
{
    if (!out || cap == 0) return false;
    out[0] = '\0';
    char ip[24] = "";
    if (wifi_manager_get_ip(ip, sizeof(ip)) && ip[0])
        snprintf(out, cap, "http://%s/memo/", ip);
    else if (web_core_is_running())
        snprintf(out, cap, "http://8.8.8.8/memo/");   /* AP 手柄模式的网关地址 */
    else
        return false;
    return true;
}
