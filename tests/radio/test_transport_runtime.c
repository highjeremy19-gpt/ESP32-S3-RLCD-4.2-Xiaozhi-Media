/* Deterministic HTTP-client boundary tests, no ESP target or Internet needed. */
#include "radio_transport.h"
#include "esp_http_client.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

struct fake_http_client { esp_http_client_config_t config; int status; size_t offset; const uint8_t *body;size_t size; };
static int64_t now;
static bool cancelled_flag, cancel_on_audio, timeout_only, invalid_redirect;
static int redirects_left, status, opens, cleanups, reads, infos;
static size_t received;
static const char *mime;
static const uint8_t mp3[] = {0xff, 0xfb, 0x90, 0x64, 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
static const uint8_t *body;
static size_t body_size;
static size_t chunk_size;
static int open_error;
static bool header_error, read_error;
static bool hls_fixture;
static uint8_t ts_fixture[564];
static const char hls_playlist[]="#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXTINF:2,\ntone.ts\n#EXT-X-ENDLIST\n";
static char last_log[512];
void radio_test_log(const char *level, const char *tag, const char *format, ...) {
    (void)level;assert(!strcmp(tag,"radio_transport"));
    va_list args;va_start(args,format);vsnprintf(last_log,sizeof(last_log),format,args);va_end(args);
    assert(!strstr(last_log,"https://") && !strstr(last_log,"http://"));
}

int esp_crt_bundle_attach(void *ctx) { (void)ctx; return 0; }
int64_t esp_timer_get_time(void) { now += 100000; return now; }
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config) {
    assert(config->crt_bundle_attach == esp_crt_bundle_attach);
    assert(config->disable_auto_redirect && config->timeout_ms <= 12000);
    struct fake_http_client *client = calloc(1, sizeof(*client)); assert(client);
    client->config = *config;
    client->body=body;client->size=body_size;
    if(hls_fixture){
        bool playlist=strstr(config->url,"list.m3u8")!=NULL;
        client->body=playlist?(const uint8_t *)hls_playlist:ts_fixture;
        client->size=playlist?strlen(hls_playlist):sizeof(ts_fixture);
    }
    return client;
}
int esp_http_client_set_header(esp_http_client_handle_t cl, const char *k, const char *v) {
    (void)cl; assert(!strcmp(k, "Icy-MetaData") && !strcmp(v, "1")); return 0;
}
int esp_http_client_set_timeout_ms(esp_http_client_handle_t cl, int n) { (void)cl; assert(n > 0 && n <= 12000); return 0; }
int esp_http_client_open(esp_http_client_handle_t cl, int n) { (void)cl; assert(n == 0); ++opens; return open_error; }
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t cl) {
    if(header_error){errno=ETIMEDOUT;return -ESP_ERR_HTTP_EAGAIN;}
    cl->status = redirects_left ? 302 : status;
    esp_http_client_event_t event = { .event_id = HTTP_EVENT_ON_HEADER, .user_data = cl->config.user_data,
        .header_key = "Content-Type", .header_value = (char *)(hls_fixture?
            (strstr(cl->config.url,"list.m3u8")?"application/vnd.apple.mpegurl":"application/octet-stream"):mime) };
    assert(cl->config.event_handler(&event) == ESP_OK); return 0;
}
int esp_http_client_get_status_code(esp_http_client_handle_t cl) { return cl->status; }
int esp_http_client_set_redirection(esp_http_client_handle_t cl) { (void)cl; --redirects_left; return 0; }
int esp_http_client_get_url(esp_http_client_handle_t cl, char *url, int size) {
    snprintf(url, (size_t)size, "%s", invalid_redirect ? "file:///test" : hls_fixture?cl->config.url:"https://example.org/live"); return 0;
}
int esp_http_client_read(esp_http_client_handle_t cl, char *buffer, int len) {
    ++reads;
    if(read_error){errno=ECONNRESET;return -1;}
    if (timeout_only || reads == 1) { errno = EAGAIN; return -ESP_ERR_HTTP_EAGAIN; }
    size_t n = cl->size - cl->offset;
    if (n > chunk_size) n = chunk_size;
    if (n > (size_t)len) n = (size_t)len;
    memcpy(buffer, cl->body + cl->offset, n); cl->offset += n; return (int)n;
}
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t cl) { return cl->offset == cl->size; }
int esp_http_client_close(esp_http_client_handle_t cl) { (void)cl; return 0; }
int esp_http_client_cleanup(esp_http_client_handle_t cl) { free(cl); ++cleanups; return 0; }

static bool is_cancelled(void *ctx) { (void)ctx; return cancelled_flag; }
static void info(void *ctx, radio_format_t format, int bitrate) {
    (void)ctx; (void)bitrate; assert(format == (hls_fixture?RADIO_FORMAT_TS:RADIO_FORMAT_MP3)); ++infos;
}
static bool audio(void *ctx, const uint8_t *bytes, size_t len) {
    (void)ctx; (void)bytes; assert(infos == 1); received += len;
    if (cancel_on_audio) cancelled_flag = true;
    return !cancelled_flag;
}
static const radio_transport_callbacks_t callbacks = { .cancelled = is_cancelled, .info = info, .audio = audio };
static void reset(void) {
    now = 0; cancelled_flag = cancel_on_audio = timeout_only = invalid_redirect = false;
    redirects_left = opens = cleanups = reads = infos = 0; received = 0;
    status = 200; mime = "audio/mpeg"; body = mp3; body_size = sizeof(mp3); chunk_size = 3;
    open_error=0;header_error=read_error=hls_fixture=false;last_log[0]=0;
}
int main(void) {
    reset(); assert(radio_transport_run("https://example.org/live", &callbacks, NULL) == RADIO_STREAM_OK);
    assert(received == sizeof(mp3) && cleanups == 1 && opens == 1 && reads > 2);
    reset(); cancelled_flag = true;
    assert(radio_transport_run("http://example.org/live", &callbacks, NULL) == RADIO_STREAM_CANCELLED);
    assert(opens == 0 && cleanups == 1);
    reset(); cancel_on_audio = true;
    assert(radio_transport_run("http://example.org/live", &callbacks, NULL) == RADIO_STREAM_CANCELLED);
    assert(cleanups == 1);
    reset(); body = (const uint8_t *)"#EXTM3U\n#EXT-X-VERSION:3\n"; body_size = strlen((const char *)body);
    assert(radio_transport_run("http://example.org/live", &callbacks, NULL) == RADIO_STREAM_INVALID);
    assert(infos == 0 && received == 0);
    reset(); mime = "application/vnd.apple.mpegurl";
    assert(radio_transport_run("http://example.org/live", &callbacks, NULL) == RADIO_STREAM_INVALID);
    assert(reads > 0);
    reset(); redirects_left = 2;
    assert(radio_transport_run("http://example.org/live", &callbacks, NULL) == RADIO_STREAM_OK);
    assert(opens == 3 && cleanups == 1);
    reset(); redirects_left = 1; invalid_redirect = true;
    assert(radio_transport_run("http://example.org/live", &callbacks, NULL) == RADIO_STREAM_INVALID);
    assert(opens == 1 && cleanups == 1);
    reset(); status = 503;
    assert(radio_transport_run("http://example.org/live", &callbacks, NULL) == RADIO_STREAM_HTTP);
    reset(); timeout_only = true;
    assert(radio_transport_run("http://example.org/live", &callbacks, NULL) == RADIO_STREAM_NETWORK);
    assert(cleanups == 1 && reads > 1 && reads < 200);
    reset();open_error=0x7002;
    assert(radio_transport_run("https://example.org/live?secret=hidden",&callbacks,NULL)==RADIO_STREAM_NETWORK);
    assert(strstr(last_log,"stage=open")&&strstr(last_log,"bytes=0")&&cleanups==1&&reads==0);
    reset();header_error=true;
    assert(radio_transport_run("https://example.org/live",&callbacks,NULL)==RADIO_STREAM_NETWORK);
    assert(strstr(last_log,"stage=headers")&&cleanups==1&&reads==0);
    reset();read_error=true;
    assert(radio_transport_run("https://example.org/live",&callbacks,NULL)==RADIO_STREAM_NETWORK);
    assert(strstr(last_log,"stage=read")&&strstr(last_log,"read=-1")&&cleanups==1);
    reset();hls_fixture=true;chunk_size=188;
    ts_fixture[0]=ts_fixture[188]=ts_fixture[376]=0x47;
    /* An embedded ADTS sync inside an incomplete TS probe must not select AAC. */
    ts_fixture[80]=0xff;ts_fixture[81]=0xf1;ts_fixture[82]=0x50;ts_fixture[83]=0x80;
    assert(radio_transport_run("https://example.org/list.m3u8",&callbacks,NULL)==RADIO_STREAM_OK);
    assert(infos==1&&received==sizeof(ts_fixture)&&opens==3&&cleanups==3);
    puts("radio HTTP adapter short-read/timeout/redirect/TLS/cancel/HLS tests passed");
    return 0;
}
