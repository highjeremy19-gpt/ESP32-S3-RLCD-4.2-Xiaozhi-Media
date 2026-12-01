#!/usr/bin/env python3
"""Compile actual control/body handlers with real cJSON and deterministic I/O."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'components/services/radio/radio_web.c').read_text()
def function(name):
    start = source.index(name)
    start = source.rfind('static ', 0, start)
    opening = source.index('{', start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]

program = r'''
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <assert.h>
#include "cJSON.h"
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_INVALID_ARG 1
#define BODY_MAX 98304
#define HTTPD_SOCK_ERR_TIMEOUT -3
typedef enum {RADIO_CMD_PLAY,RADIO_CMD_PLAY_INDEX,RADIO_CMD_NEXT,RADIO_CMD_PREV,RADIO_CMD_PAUSE,RADIO_CMD_STOP} radio_command_t;
typedef struct {size_t content_len;const char *data;size_t offset;const char *marker;bool timeout;const char *host,*origin;} httpd_req_t;
static char mdns_host[64]="rlcd-radio";
static unsigned web_core_port(void){return 80;}
static bool wifi_manager_get_ip(char *out,size_t cap){snprintf(out,cap,"192.168.1.42");return true;}
static unsigned submits,stops;static int volume;static bool muted=true;
static bool radio_catalog_play_id(const char *id){return !strcmp(id,"cnr-1");}
static void audio_player_set_volume(int v){volume=v;}
static void audio_player_set_muted(bool v){muted=v;}
static void radio_service_stop(void){++stops;}
static bool radio_service_submit(radio_command_t c,size_t i){(void)c;(void)i;++submits;return true;}
static int httpd_req_get_hdr_value_str(httpd_req_t *r,const char *key,char *out,size_t cap){
    const char *v=!strcmp(key,"Host")?r->host:!strcmp(key,"Origin")?r->origin:r->marker;
    if(!v||strlen(v)>=cap)return -1;strcpy(out,v);return ESP_OK;
}
static int httpd_req_recv(httpd_req_t *r,char *out,size_t len){
    if(r->timeout){r->timeout=false;return HTTPD_SOCK_ERR_TIMEOUT;}
    if(len>3)len=3;memcpy(out,r->data+r->offset,len);r->offset+=len;return (int)len;
}
''' + function('bool authority_matches(') + '\n' + function('bool trusted_origin(') + '\n' + function('char *body(') + '\n' + function('esp_err_t control_text(') + r'''
int main(void){
    audio_player_set_muted(true);
    assert(control_text("{\"action\":\"play\"}")==ESP_OK&&submits==1);
    assert(control_text("{\"action\":\"stop\"}")==ESP_OK&&stops==1);
    assert(control_text("{\"action\":\"play_id\",\"id\":\"cnr-1\"}")==ESP_OK);
    assert(control_text("{\"action\":\"play_id\",\"id\":\"missing\"}")==ESP_ERR_INVALID_ARG);
    assert(control_text("{\"action\":\"volume\",\"value\":65}")==ESP_OK&&volume==65);
    assert(!muted);
    assert(control_text("{\"action\":\"volume\",\"value\":0}")==ESP_OK&&volume==65&&muted);
    assert(control_text("{\"action\":\"volume\",\"value\":65}")==ESP_OK&&volume==65&&!muted);
    assert(control_text("{\"action\":\"volume\",\"value\":101}")==ESP_ERR_INVALID_ARG&&volume==65);
    assert(control_text("{\"action\":\"volume\",\"value\":-1}")==ESP_ERR_INVALID_ARG);
    assert(control_text("{\"action\":\"invalid\"}")==ESP_ERR_INVALID_ARG);
    assert(control_text("{}")==ESP_ERR_INVALID_ARG);
    httpd_req_t req={.content_len=7,.data="abcdefg",.marker="1",.timeout=true,.host="192.168.1.42",.origin="http://192.168.1.42"};
    char *p=body(&req);assert(p&&!strcmp(p,"abcdefg"));free(p);
    req.offset=0;req.marker=NULL;assert(!body(&req));req.marker="1";
    req.origin=NULL;assert(!body(&req));req.origin="null";assert(!body(&req));
    req.origin="http://evil.example";assert(!body(&req));
    req.host="evil.example";assert(!body(&req));
    req.origin="http://evil.example";assert(!body(&req));
    req.host="192.168.1.42:81";req.origin="http://192.168.1.42:81";assert(!body(&req));
    req.host="rlcd-radio.local";req.origin="http://rlcd-radio.local";p=body(&req);assert(p);free(p);
    req.offset=0;req.host="192.168.1.42:80";req.origin="http://192.168.1.42:80";p=body(&req);assert(p);free(p);
    req.offset=0;req.host="192.168.1.42";req.origin="http://192.168.1.42";
    req.marker="1";req.content_len=BODY_MAX+1;assert(!body(&req));
    req.content_len=3;req.data="a\0b";assert(!body(&req));
    puts("web handlers: commands, bounds, partial reads, trusted Host/Origin + CSRF marker and embedded NUL PASS");
}
'''
cjson = Path('/root/esp/rlcd-release/managed_components/espressif__cjson/cJSON')
with tempfile.TemporaryDirectory(prefix='lintos-radio-web-') as directory:
    test = Path(directory) / 'web.c'
    binary = Path(directory) / 'web'
    test.write_text(program)
    subprocess.run(['cc', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                    '-Wno-misleading-indentation', '-I'+str(cjson), str(test),
                    str(cjson/'cJSON.c'), '-lm', '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
