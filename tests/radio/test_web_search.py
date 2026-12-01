#!/usr/bin/env python3
"""Run the real network-result filter against chunked HTTP and hostile rows."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root/'components/services/radio/radio_web.c').read_text()
start = source.index('static char *search_fetch_once(')
end = source.index('/* The gate protects pointer/ref ownership', start)
functions = source[start:end]
program = r'''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include "cJSON.h"
#define SEARCH_MAX 49152
#define ESP_OK 0
#define ESP_ERR_HTTP_EAGAIN 11
static atomic_bool running=true;
static int64_t clock_us;
static unsigned opens,closes;
static bool first_failure;
static const char *payload;
typedef struct {const char *url;int timeout_ms;void (*crt_bundle_attach)(void);bool disable_auto_redirect;int buffer_size;const char *user_agent;} esp_http_client_config_t;
static void esp_crt_bundle_attach(void){}
typedef struct {size_t offset;} *esp_http_client_handle_t;
static int64_t esp_timer_get_time(void){return ++clock_us;}
static esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *cfg){
    assert(cfg->crt_bundle_attach==esp_crt_bundle_attach&&cfg->disable_auto_redirect);
    assert(strstr(cfg->url,"countrycode=CN&hidebroken=true&limit=24"));
    assert(strstr(cfg->url,"name=%E9%9F%B3%E4%B9%90"));
    ++opens;return calloc(1,sizeof(struct {size_t offset;}));
}
static int esp_http_client_open(esp_http_client_handle_t h,int len){(void)h;(void)len;if(first_failure){first_failure=false;return -1;}return 0;}
static int esp_http_client_fetch_headers(esp_http_client_handle_t h){(void)h;return (int)strlen(payload);}
static int esp_http_client_get_status_code(esp_http_client_handle_t h){(void)h;return 200;}
static int esp_http_client_read(esp_http_client_handle_t h,char *out,int len){
    size_t n=strlen(payload)-h->offset;if(n>(size_t)len)n=(size_t)len;if(n>7)n=7;
    memcpy(out,payload+h->offset,n);h->offset+=n;return (int)n;
}
static bool esp_http_client_is_complete_data_received(esp_http_client_handle_t h){return h->offset==strlen(payload);}
static void esp_http_client_close(esp_http_client_handle_t h){(void)h;}
static void esp_http_client_cleanup(esp_http_client_handle_t h){++closes;free(h);}
static bool radio_transport_url_valid(const char *u){return !strncmp(u,"https://",8)||!strncmp(u,"http://",7);}
''' + functions + r'''
int main(void){
 payload="["
 "{\"countrycode\":\"CN\",\"stationuuid\":\"good\",\"name\":\"音乐\",\"url_resolved\":\"https://example.com/a.mp3\",\"codec\":\"MP3\",\"lastcheckok\":1},"
 "{\"countrycode\":\"US\",\"stationuuid\":\"foreign\",\"name\":\"X\",\"url_resolved\":\"http://example.com/a.mp3\",\"codec\":\"MP3\",\"lastcheckok\":1},"
 "{\"countrycode\":\"CN\",\"stationuuid\":\"hls\",\"name\":\"X\",\"url_resolved\":\"https://example.com/a.m3u8\",\"codec\":\"AAC\",\"hls\":1,\"lastcheckok\":1},"
 "{\"countrycode\":\"CN\",\"stationuuid\":\"broken\",\"name\":\"X\",\"url_resolved\":\"http://example.com/a.mp3\",\"codec\":\"MP3\",\"lastcheckok\":0}"
 "]";
 first_failure=true;char *text=search_fetch("音乐");assert(text);
 cJSON *rows=cJSON_Parse(text);assert(cJSON_GetArraySize(rows)==2);
 assert(!strcmp(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(rows,0),"id")->valuestring,"good"));
 assert(!strcmp(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(rows,1),"id")->valuestring,"hls"));
 cJSON_Delete(rows);free(text);assert(opens==2&&closes==2);
 atomic_store(&running,false);assert(!search_fetch("音乐"));assert(opens==closes);
 puts("web search: TLS config, HLS inclusion and CN/codec/broken filtering, partial reads, fallback and cancellation PASS");
}
'''
cjson=Path('/root/esp/rlcd-release/managed_components/espressif__cjson/cJSON')
with tempfile.TemporaryDirectory(prefix='lintos-search-') as directory:
    test=Path(directory)/'search.c';binary=Path(directory)/'search'
    test.write_text(program)
    subprocess.run(['cc','-std=gnu11','-Wall','-Wextra','-Werror','-I'+str(cjson),str(test),str(cjson/'cJSON.c'),'-lm','-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
