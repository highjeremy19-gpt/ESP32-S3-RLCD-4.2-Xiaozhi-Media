#include "radio_transport.h"
#include "radio_icy.h"
#include "radio_hls.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

bool radio_transport_url_valid(const char *url)
{
    if (!url || strlen(url) >= 1024) return false;
    const char *authority = NULL;
    if (!strncasecmp(url, "https://", 8)) authority = url + 8;
    else if (!strncasecmp(url, "http://", 7)) authority = url + 7;
    else return false;
    const char *end = authority + strcspn(authority, "/?#");
    if (authority == end) return false;
    for (const char *p = url; *p; ++p)
        if ((unsigned char)*p <= 0x20 || (unsigned char)*p == 0x7f) return false;
    for (const char *p = authority; p < end; ++p)
        if (*p == '@' || *p == '\\') return false;
    return true;
}

static bool mime_is(const char *mime, const char *expected)
{
    if (!mime) return false;
    size_t n = strlen(expected);
    return !strncasecmp(mime, expected, n) && (!mime[n] || mime[n] == ';' || mime[n] == ' ');
}

static bool looks_like_text_payload(const uint8_t *p, size_t len)
{
    if (!p || !len || (p[0] != '<' && p[0] != '{' && p[0] != '[')) return false;
    size_t check = len < 16 ? len : 16;
    for (size_t i = 0; i < check; ++i) {
        unsigned char c = p[i];
        if (c == '\r' || c == '\n' || c == '\t') continue;
        if (c < 0x20 || c >= 0x7f) return false;
    }
    return true;
}

radio_format_t radio_transport_probe(const char *mime, const uint8_t *p, size_t len)
{
    if (p && len >= 3 && !memcmp(p, "\xef\xbb\xbf", 3)) { p += 3; len -= 3; }
    while (p && len && isspace(*p)) { ++p; --len; }
    if (mime_is(mime, "application/vnd.apple.mpegurl") || mime_is(mime, "application/x-mpegurl") ||
        mime_is(mime, "audio/x-mpegurl") || (p && len >= 7 && !memcmp(p, "#EXTM3U", 7)))
        return RADIO_FORMAT_HLS;
    if (looks_like_text_payload(p, len)) return RADIO_FORMAT_UNKNOWN;
    if (p && len >= 377 && p[0] == 0x47 && p[188] == 0x47 && p[376] == 0x47)
        return RADIO_FORMAT_TS;
    if (mime_is(mime, "video/mp2t")) return RADIO_FORMAT_TS;
    if (p && len && p[0] == 0x47 && len < 377) return RADIO_FORMAT_UNKNOWN;
    /* Trust explicit audio MIME types once playlists, error pages and TS are ruled out.
     * Live MP3 streams often join mid-frame, where random payload bytes can match an
     * ADTS sync pattern before the first MPEG frame header arrives. */
    if (mime_is(mime, "audio/mpeg") || mime_is(mime, "audio/mp3")) return RADIO_FORMAT_MP3;
    if (mime_is(mime, "audio/aac") || mime_is(mime, "audio/aacp")) return RADIO_FORMAT_AAC;
    /* Binary ID3 artwork may contain bytes resembling another codec's sync
     * word. Do not sniff inside an ID3 tag; let the selected parser skip it. */
    if (p && len >= 3 && !memcmp(p, "ID3", 3)) {
        if (len < 10) return RADIO_FORMAT_UNKNOWN;
        for (size_t i = 6; i < 10; ++i) if (p[i] & 0x80) return RADIO_FORMAT_UNKNOWN;
        size_t tag_size = 10 + ((size_t)p[6] << 21) + ((size_t)p[7] << 14) + ((size_t)p[8] << 7) + p[9];
        if (p[5] & 0x10) tag_size += 10;
        if (tag_size > len) return RADIO_FORMAT_UNKNOWN;
        p += tag_size; len -= tag_size;
    }
    /* ADTS before MPEG: their sync words overlap. */
    for (size_t i = 0; p && i + 3 < len; ++i) {
        if (p[i] != 0xff) continue;
        if ((p[i + 1] & 0xf6) == 0xf0 && ((p[i + 2] >> 2) & 0xf) < 13)
            return RADIO_FORMAT_AAC;
        if ((p[i + 1] & 0xe0) == 0xe0 && ((p[i + 1] >> 3) & 3) != 1 &&
            ((p[i + 1] >> 1) & 3) != 0 && (p[i + 2] >> 4) != 0 &&
            (p[i + 2] >> 4) != 15 && ((p[i + 2] >> 2) & 3) != 3)
            return RADIO_FORMAT_MP3;
    }
    return RADIO_FORMAT_UNKNOWN;
}

#ifndef RADIO_TRANSPORT_HOST_TEST
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <errno.h>
#include <stdio.h>
static const char *TAG = "radio_transport";

typedef struct {
    const radio_transport_callbacks_t *callbacks;
    void *ctx;
    char mime[96];
    uint32_t metaint;
    int bitrate;
    bool announced;
    uint8_t probe[4096];
    size_t probe_len;
} transport_t;

static bool is_cancelled(transport_t *stream)
{
    return stream->callbacks->cancelled && stream->callbacks->cancelled(stream->ctx);
}

static esp_err_t header_event(esp_http_client_event_t *event)
{
    transport_t *stream = event->user_data;
    if (!stream || event->event_id != HTTP_EVENT_ON_HEADER) return ESP_OK;
    if (!strcasecmp(event->header_key, "Content-Type"))
        snprintf(stream->mime, sizeof(stream->mime), "%s", event->header_value);
    else if (!strcasecmp(event->header_key, "icy-metaint")) {
        char *end;
        unsigned long n = strtoul(event->header_value, &end, 10);
        if (!*end && n > 0 && n <= 16 * 1024 * 1024) stream->metaint = (uint32_t)n;
    } else if (!strcasecmp(event->header_key, "icy-br")) {
        char *end;
        long n = strtol(event->header_value, &end, 10);
        if (!*end && n > 0 && n <= 1000) stream->bitrate = (int)n;
    }
    return ESP_OK;
}

static bool announce_audio(void *ctx, const uint8_t *bytes, size_t len)
{
    transport_t *stream = ctx;
    if (is_cancelled(stream)) return false;
    if (stream->announced) return stream->callbacks->audio(stream->ctx, bytes, len);
    size_t copy = sizeof(stream->probe) - stream->probe_len;
    if (copy > len) copy = len;
    memcpy(stream->probe + stream->probe_len, bytes, copy);
    stream->probe_len += copy;
    /* Wait for enough bytes to distinguish playlists and invalid text even if
     * the network happens to split the first few characters across reads. */
    if (stream->probe_len < 16) return true;
    radio_format_t format = radio_transport_probe(stream->mime, stream->probe, stream->probe_len);
    if (format == RADIO_FORMAT_HLS) return false;
    if (format == RADIO_FORMAT_UNKNOWN && stream->probe_len < sizeof(stream->probe)) return true;
    if (format == RADIO_FORMAT_UNKNOWN) return false;
    stream->announced = true;
    if (stream->callbacks->info) stream->callbacks->info(stream->ctx, format, stream->bitrate);
    if (!stream->callbacks->audio(stream->ctx, stream->probe, stream->probe_len)) return false;
    return len == copy || stream->callbacks->audio(stream->ctx, bytes + copy, len - copy);
}

static bool proxy_cancelled(void *ctx) { return is_cancelled(ctx); }
static void proxy_title(void *ctx, const char *title)
{
    transport_t *stream = ctx;
    if (!is_cancelled(stream) && stream->callbacks->title) stream->callbacks->title(stream->ctx, title);
}

static radio_stream_result_t run_http(const char *url,
    const radio_transport_callbacks_t *callbacks, void *ctx, char **playlist,
    char resolved[1024], bool *is_hls)
{
    if (!radio_transport_url_valid(url) || !callbacks || !callbacks->audio) return RADIO_STREAM_INVALID;
    const int64_t started = esp_timer_get_time();
    const char *stage = "init";
    size_t received_bytes = 0;
    int status = -1, last_read = 0, last_errno = 0;
    char *text = NULL;
    size_t text_size = 0;
    transport_t *stream = calloc(1, sizeof(*stream));
    radio_icy_t *icy = calloc(1, sizeof(*icy));
    uint8_t *buffer = malloc(2048);
    if (!stream || !icy || !buffer) {
        ESP_LOGW(TAG, "allocation failed before HTTP init");
        free(stream); free(icy); free(buffer); return RADIO_STREAM_NO_MEMORY;
    }
    stream->callbacks = callbacks; stream->ctx = ctx;
    esp_http_client_config_t config = {
        .url = url, .timeout_ms = 12000, .buffer_size = 4096,
        .disable_auto_redirect = true, .max_redirection_count = 5,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .user_agent = "LinTOS-Radio/1.0", .event_handler = header_event,
        .user_data = stream,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    radio_stream_result_t result = client ? RADIO_STREAM_NETWORK : RADIO_STREAM_NO_MEMORY;
    if (!client) { ESP_LOGW(TAG, "HTTP client allocation failed"); goto done; }
    ESP_LOGI(TAG, "connect protocol=%s", !strncasecmp(url,"https://",8) ? "https" : "http");
#ifdef CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN
    ESP_LOGI(TAG, "TLS input record limit=%d", CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN);
#endif
    esp_http_client_set_header(client, "Icy-MetaData", "1");
    const int64_t deadline = esp_timer_get_time() + 12000000;
    for (unsigned redirects = 0; redirects <= 5; ++redirects) {
        if (is_cancelled(stream)) { result = RADIO_STREAM_CANCELLED; goto close; }
        int64_t remaining = deadline - esp_timer_get_time();
        if (remaining <= 0) goto close;
        esp_http_client_set_timeout_ms(client, (int)((remaining + 999) / 1000));
        stream->mime[0] = 0; stream->metaint = 0; stream->bitrate = 0;
        stage = "open";
        esp_err_t open_result = esp_http_client_open(client, 0);
        if (open_result != ESP_OK) {
            last_errno = errno;
            ESP_LOGW(TAG, "HTTP open failed err=0x%x errno=%d", (unsigned)open_result, last_errno);
            goto close;
        }
        remaining = deadline - esp_timer_get_time();
        if (remaining <= 0) goto close;
        esp_http_client_set_timeout_ms(client, (int)((remaining + 999) / 1000));
        stage = "headers";
        int64_t header_length = esp_http_client_fetch_headers(client);
        if (header_length < 0) {
            last_errno = errno;
            ESP_LOGW(TAG, "HTTP headers failed ret=%lld errno=%d", (long long)header_length, last_errno);
            goto close;
        }
        status = esp_http_client_get_status_code(client);
        ESP_LOGI(TAG, "headers status=%d length=%lld mime=%.95s metaint=%lu bitrate=%d",
            status, (long long)header_length, stream->mime, (unsigned long)stream->metaint, stream->bitrate);
        if (status >= 300 && status <= 399) {
            if (redirects == 5 || esp_http_client_set_redirection(client) != ESP_OK) {
                result = RADIO_STREAM_HTTP; goto close;
            }
            char redirect_url[1024];
            if (esp_http_client_get_url(client, redirect_url, sizeof(redirect_url)) != ESP_OK ||
                !radio_transport_url_valid(redirect_url)) { result = RADIO_STREAM_INVALID; goto close; }
            esp_http_client_close(client);
            continue;
        }
        if (status != 200) { stage = "status"; result = RADIO_STREAM_HTTP; goto close; }
        if (resolved && esp_http_client_get_url(client,resolved,1024) != ESP_OK) goto close;
        if (!playlist && radio_transport_probe(stream->mime, NULL, 0) == RADIO_FORMAT_HLS) {
            if(is_hls)*is_hls=true;
            result = RADIO_STREAM_UNSUPPORTED; goto close;
        }
        break;
    }
    if (esp_timer_get_time() > deadline) goto close;
    /* Real-time 64 kbps HTTPS streams need >2s for a full 16 KiB TLS record;
     * 250 ms caused mid-record TLS read timeouts and repeated reconnects. */
    esp_http_client_set_timeout_ms(client, 2500);
    radio_icy_init(icy, stream->metaint);
    const radio_transport_callbacks_t filtered = {
        .cancelled = proxy_cancelled, .audio = announce_audio, .title = proxy_title,
    };
    int64_t last_data = esp_timer_get_time();
    stage = "read";
    for (;;) {
        if (is_cancelled(stream)) { result = RADIO_STREAM_CANCELLED; break; }
        errno = 0;
        int n = esp_http_client_read(client, (char *)buffer, playlist ? 2048 : 1024);
        last_read = n;
        last_errno = errno;
        if (n > 0) {
            received_bytes += (size_t)n;
            last_data = esp_timer_get_time();
            if(playlist) {
                if(text_size+(size_t)n>64*1024||memchr(buffer,0,(size_t)n)) {
                    result=RADIO_STREAM_INVALID;break;
                }
                char *next=realloc(text,text_size+(size_t)n+1);
                if(!next){result=RADIO_STREAM_NO_MEMORY;break;}
                text=next;memcpy(text+text_size,buffer,(size_t)n);text_size+=(size_t)n;text[text_size]=0;
                continue;
            }
            if (!radio_icy_feed(icy, buffer, (size_t)n, &filtered, stream)) {
                stage = stream->announced ? "audio_callback" : "format_probe";
                result = is_cancelled(stream) || stream->announced ? RADIO_STREAM_CANCELLED : RADIO_STREAM_UNSUPPORTED;
                if(is_hls && radio_transport_probe(stream->mime,stream->probe,stream->probe_len)==RADIO_FORMAT_HLS)
                    *is_hls=true;
                break;
            }
            continue;
        }
        if (n == 0 && esp_http_client_is_complete_data_received(client)) {
            result = (playlist ? text_size>0 : stream->announced) ? RADIO_STREAM_OK : RADIO_STREAM_UNSUPPORTED; break;
        }
        if (n == 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != ETIMEDOUT) break;
        if (n < 0 && n != -ESP_ERR_HTTP_EAGAIN && errno != EAGAIN && errno != EWOULDBLOCK && errno != ETIMEDOUT)
            break;
        /* A live source can return a timeout without completing the body. */
        if (esp_timer_get_time() - last_data >= 12000000) break;
    }
close:
    if (is_cancelled(stream)) result = RADIO_STREAM_CANCELLED;
    ESP_LOGI(TAG, "end result=%d stage=%s status=%d bytes=%zu read=%d errno=%d elapsed_ms=%lld",
        (int)result, stage, status, received_bytes, last_read, last_errno,
        (long long)((esp_timer_get_time() - started) / 1000));
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
done:
    if(playlist && result==RADIO_STREAM_OK){*playlist=text;text=NULL;}
    free(text);
    free(buffer); free(icy); free(stream);
    return result;
}

static radio_stream_result_t hls_fetch(const char *url,const radio_transport_callbacks_t *cb,
    void *ctx,char **text,char resolved[1024])
{
    return run_http(url,cb,ctx,text,resolved,NULL);
}

static bool hls_wait(unsigned ms,const radio_transport_callbacks_t *cb,void *ctx)
{
    while(ms){
        if(cb->cancelled&&cb->cancelled(ctx))return false;
        unsigned part=ms>50?50:ms;
        vTaskDelay(pdMS_TO_TICKS(part));ms-=part;
    }
    return !(cb->cancelled&&cb->cancelled(ctx));
}

radio_stream_result_t radio_transport_run(const char *url,
    const radio_transport_callbacks_t *callbacks,void *ctx)
{
    bool hls=false;
    radio_stream_result_t result=run_http(url,callbacks,ctx,NULL,NULL,&hls);
    if(hls&&result==RADIO_STREAM_UNSUPPORTED)
        return radio_hls_run(url,callbacks,ctx,hls_fetch,hls_wait);
    return result;
}
#endif
