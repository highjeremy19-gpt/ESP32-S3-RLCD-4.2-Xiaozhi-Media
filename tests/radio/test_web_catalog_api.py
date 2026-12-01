#!/usr/bin/env python3
"""Compile production HTTP catalog handlers against deterministic catalog CAS."""
from pathlib import Path
import subprocess,tempfile
root=Path(__file__).resolve().parents[2]
s=(root/'components/services/radio/radio_web.c').read_text()
def function(name):
 a=s.index(name);a=s.rfind('static ',0,a);b=s.index('{',a);d=1;e=b+1
 while d:
  d+=(s[e]=='{')-(s[e]=='}');e+=1
 return s[a:e]
program=r'''#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdatomic.h>
#include "cJSON.h"
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_INVALID_ARG 1
#define ESP_ERR_INVALID_STATE 2
#define HTTP_GET 0
#define HTTP_POST 1
typedef struct {int method;const char *body;} httpd_req_t;
static atomic_bool running=true;
static uint32_t rev=7;
static unsigned replaces,favorites,imports;
static char *reply;static const char *status;
static int web_core_send_err(httpd_req_t *r,const char *s,const char *e){(void)r;status=s;free(reply);reply=strdup(e);return -1;}
static int fail(httpd_req_t *r,const char *s){return web_core_send_err(r,"400 Bad Request",s);}
static char *body(httpd_req_t *r){return strdup(r->body);}
static int send_owned(httpd_req_t *r,char *p){(void)r;assert(p);free(reply);reply=p;status="200 OK";return 0;}
static char *radio_catalog_json_snapshot(uint32_t *r){*r=rev;return strdup("[{\"id\":\"a\",\"name\":\"台\",\"url\":\"http://x/a.mp3\",\"note\":\"保留\"}]");}
static int radio_catalog_replace_json_if_revision(const char *s,uint32_t expected){if(expected!=rev)return ESP_ERR_INVALID_STATE;assert(s[0]=='[');++replaces;++rev;return ESP_OK;}
static int radio_catalog_favorite_json(const char *s){assert(s[0]=='{');++favorites;++rev;return ESP_OK;}
static int radio_catalog_import_m3u_if_revision(const char *s,uint32_t expected){if(expected!=rev)return ESP_ERR_INVALID_STATE;assert(strstr(s,"#EXTM3U"));++imports;++rev;return ESP_OK;}
'''+'\n'.join(function(n) for n in ['char *catalog_snapshot_json(', 'bool catalog_revision(', 'esp_err_t catalog_result(', 'esp_err_t station_api(', 'esp_err_t favorite_api(', 'esp_err_t import_api('])+r'''
int main(void){
 httpd_req_t r={.method=HTTP_GET};assert(station_api(&r)==ESP_OK);cJSON *j=cJSON_Parse(reply);assert(cJSON_GetObjectItem(j,"revision")->valueint==7);assert(cJSON_GetArraySize(cJSON_GetObjectItem(j,"stations"))==1);cJSON_Delete(j);
 r.method=HTTP_POST;r.body="[]";assert(station_api(&r)!=ESP_OK&&!replaces);
 r.body="{\"stations\":[]}";assert(station_api(&r)!=ESP_OK&&!replaces);
 r.body="{\"revision\":6,\"stations\":[]}";assert(station_api(&r)!=ESP_OK&&!replaces&&!strcmp(status,"409 Conflict"));
 r.body="{\"revision\":7.5,\"stations\":[]}";assert(station_api(&r)!=ESP_OK&&!replaces);
 r.body="{\"revision\":4294967296,\"stations\":[]}";assert(station_api(&r)!=ESP_OK&&!replaces);
 r.body="{\"revision\":7,\"stations\":[]}";assert(station_api(&r)==ESP_OK&&replaces==1&&rev==8);
 r.body="{\"id\":\"favorite\"}";assert(favorite_api(&r)==ESP_OK&&favorites==1&&rev==9);
 r.body="{\"revision\":8,\"text\":\"#EXTM3U\"}";assert(import_api(&r)!=ESP_OK&&!imports&&!strcmp(status,"409 Conflict"));
 r.body="{\"revision\":9,\"text\":\"#EXTM3U\"}";assert(import_api(&r)==ESP_OK&&imports==1&&rev==10);
 free(reply);puts("web catalog API: revision envelope, CAS/409, atomic favorites, versioned import PASS");
}
'''
cjson=Path('/root/esp/rlcd-release/managed_components/espressif__cjson/cJSON')
with tempfile.TemporaryDirectory(prefix='radio-web-catalog-') as d:
 p=Path(d)/'test.c';p.write_text(program)
 subprocess.run(['cc','-std=gnu11','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-I'+str(cjson),str(p),str(cjson/'cJSON.c'),'-lm','-o',d+'/test'],check=True)
 subprocess.run([d+'/test'],check=True)
