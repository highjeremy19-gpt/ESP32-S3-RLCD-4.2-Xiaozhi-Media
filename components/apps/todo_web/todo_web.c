/**
 * todo_web.c — moink /api/todo 兼容层，见 todo_web.h。
 *
 * 与 memo_web 的区别：本层对接的是外部安卓 APK（moink 协议），
 * 请求是普通表单编码、不带 X-Memo-Request 头；局域网内直连，不做 CSRF 头校验。
 * 本模块只改内存快照，NVS 落盘复用 alarm_memo_store 的主任务刷新链路。
 */
#include "todo_web.h"
#include "alarm_memo_store.h"
#include "web_core.h"
#include "wifi_manager.h"

#include "esp_log.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BODY_MAX 1024
static const char *TAG = "todo_web";
static atomic_bool s_running;

/* ---------------- 表单解析（application/x-www-form-urlencoded） ---------------- */

static int hex_nib(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode(const char *src, char *dst, size_t cap)
{
    if (!dst || cap == 0) return;
    size_t o = 0;
    for (const char *p = src; *p && o + 1 < cap; p++) {
        if (*p == '%' && p[1] && p[2]) {
            int hi = hex_nib(p[1]);
            int lo = hex_nib(p[2]);
            if (hi >= 0 && lo >= 0) {
                dst[o++] = (char)((hi << 4) | lo);
                p += 2;
                continue;
            }
        }
        dst[o++] = (*p == '+') ? ' ' : *p;
    }
    dst[o] = '\0';
}

static bool kv_get(const char *body, const char *key, char *out, size_t cap)
{
    if (!body || !key || !out || cap == 0) return false;
    out[0] = '\0';
    const char *p = body;
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t seg = amp ? (size_t)(amp - p) : strlen(p);
        const char *eq = strchr(p, '=');
        size_t klen = (!eq || eq >= p + seg) ? seg : (size_t)(eq - p);
        if (klen == strlen(key) && !strncmp(p, key, klen)) {
            const char *v = eq ? eq + 1 : p + seg;
            size_t vlen = seg - (size_t)(v - p);
            char tmp[128];
            if (vlen >= sizeof(tmp)) vlen = sizeof(tmp) - 1;
            memcpy(tmp, v, vlen);
            tmp[vlen] = '\0';
            url_decode(tmp, out, cap);
            return true;
        }
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

static char *read_body(httpd_req_t *r)
{
    if (r->content_len <= 0 || r->content_len > BODY_MAX) return NULL;
    char *p = calloc((size_t)r->content_len + 1, 1);
    if (!p) return NULL;
    size_t off = 0;
    unsigned retries = 0;
    while (off < (size_t)r->content_len) {
        int n = httpd_req_recv(r, p + off, (size_t)r->content_len - off);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && retries++ < 2) continue;
        if (n <= 0) { free(p); return NULL; }
        off += (size_t)n;
    }
    if (strlen(p) != (size_t)r->content_len) { free(p); return NULL; }
    return p;
}

/* ---------------- 响应 ---------------- */

static void json_esc(char *dst, size_t cap, const char *src)
{
    size_t o = 0;
    for (const char *p = src; *p && o + 8 < cap; p++) {
        const unsigned char ch = (unsigned char)*p;
        if (ch == '"' || ch == '\\') { dst[o++] = '\\'; dst[o++] = (char)ch; }
        else if (ch < 0x20) { o += (size_t)snprintf(dst + o, cap - o, "\\u%04x", ch); }
        else { dst[o++] = (char)ch; }
    }
    dst[o] = '\0';
}

static esp_err_t send_list(httpd_req_t *r)
{
    char out[1024];
    size_t o = 0;
    o += (size_t)snprintf(out + o, sizeof(out) - o,
                           "{\"ok\":true,\"n\":%d,\"items\":[", TODO_MAX_COUNT);
    for (int i = 0; i < TODO_MAX_COUNT && o + 40 < sizeof(out); i++) {
        todo_item_t it;
        bool has = todo_store_get(i, &it);
        char esc[TODO_TEXT_MAX * 2 + 4];
        json_esc(esc, sizeof(esc), has ? it.text : "");
        o += (size_t)snprintf(out + o, sizeof(out) - o,
                               "%s{\"t\":\"%s\",\"d\":%d}",
                               i ? "," : "", esc, (has && it.done) ? 1 : 0);
    }
    o += (size_t)snprintf(out + o, sizeof(out) - o, "]}");
    httpd_resp_set_type(r, "application/json");
    return httpd_resp_send(r, out, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t todo_handler(httpd_req_t *r)
{
    if (r->method == HTTP_POST) {
        char *body = read_body(r);
        if (body) {
            char v[32];
            int n = 0;
            if (kv_get(body, "n", v, sizeof(v))) n = atoi(v);
            if (n < 0) n = 0;
            if (n > TODO_MAX_COUNT) n = TODO_MAX_COUNT;

            todo_item_t slate[TODO_MAX_COUNT];
            memset(slate, 0, sizeof(slate));
            for (int i = 0; i < n; i++) {
                char key[8], t[TODO_TEXT_MAX + 8], d[8] = "0";
                snprintf(key, sizeof(key), "t%d", i);
                if (!kv_get(body, key, t, sizeof(t)) || !t[0]) continue;
                snprintf(key, sizeof(key), "d%d", i);
                kv_get(body, key, d, sizeof(d));
                slate[i].done = (uint8_t)(atoi(d) != 0 ? 1 : 0);
                snprintf(slate[i].text, sizeof(slate[i].text), "%s", t);
            }
            todo_store_replace(slate, n);
            ESP_LOGI(TAG, "todo: n=%d synced", n);
            free(body);
        }
        /* apply=1 不在此强制跳转页面；日程页下一次轮询渲染即会带上新快照。 */
    }
    return send_list(r);
}

static const httpd_uri_t s_uris[] = {
    {.uri = "/todo", .method = HTTP_GET,  .handler = todo_handler},
    {.uri = "/todo", .method = HTTP_POST, .handler = todo_handler},
};
static const web_app_t s_app = {
    .name = "todo", .prefix = "/api", .uris = s_uris,
    .n_uris = sizeof(s_uris) / sizeof(*s_uris),
};

esp_err_t todo_web_start(void)
{
    if (atomic_load(&s_running)) return ESP_OK;
    if (!web_core_is_running() && !wifi_manager_is_connected() && !wifi_manager_ap_is_on())
        return ESP_ERR_INVALID_STATE;
    esp_err_t err = web_core_start(0);
    if (err != ESP_OK) return err;
    err = web_core_register(&s_app);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "register failed: %s", esp_err_to_name(err));
        web_core_stop();
        return err;
    }
    atomic_store(&s_running, true);
    ESP_LOGI(TAG, "todo 兼容层已就绪: /api/todo");
    return ESP_OK;
}

void todo_web_stop(void)
{
    if (!atomic_exchange(&s_running, false)) return;
    (void)web_core_unregister(&s_app);
    web_core_stop();
}

bool todo_web_is_running(void) { return atomic_load(&s_running); }
