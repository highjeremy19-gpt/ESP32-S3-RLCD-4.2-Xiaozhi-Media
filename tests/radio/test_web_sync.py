#!/usr/bin/env python3
"""Compile real web synchronization paths; assert JSON work never holds gate."""
from pathlib import Path
import subprocess,tempfile
root=Path(__file__).resolve().parents[2]
s=(root/'components/services/radio/radio_web.c').read_text()
def function(name):
 a=s.index(name);a=s.rfind('static ',0,a);b=s.index('{',a);depth=1;e=b+1
 while depth:
  depth+=(s[e]=='{')-(s[e]=='}');e+=1
 return s[a:e]
helpers='\n'.join(function(n) for n in ['void search_release(', 'search_snapshot_t *search_snapshot_new(', 'search_snapshot_t *search_acquire('])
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
#define ESP_FAIL -1
#define HTTP_POST 1
#define CONFIG_HTTPD_WS_SUPPORT 1
#define pdMS_TO_TICKS(x) (x)
typedef struct {int method;} httpd_req_t;
typedef struct {uint32_t version;} radio_snapshot_t;
typedef struct search_snapshot {unsigned refs;char *json;} search_snapshot_t;
static search_snapshot_t *search_result;
static atomic_bool running=true,search_done=true,push_pending,active=true;
static atomic_uint search_version;
static bool search_pending,search_busy,locked,muted;
static char query[81];
static void *server;
static unsigned pushes,delays;static uint32_t catalog_rev=1;
uint32_t radio_catalog_revision(void){return catalog_rev;}
static void take(void){assert(!locked);locked=true;}
static void give(void){assert(locked);locked=false;}
static cJSON *parse_unlocked(const char *s){assert(!locked);return cJSON_Parse(s);}
static char *print_unlocked(const cJSON *o){assert(!locked);return cJSON_PrintUnformatted(o);}
#define cJSON_Parse parse_unlocked
#define cJSON_PrintUnformatted print_unlocked
static char *body(httpd_req_t *r){(void)r;return NULL;}
static int fail(httpd_req_t *r,const char *s){(void)r;(void)s;return -1;}
static int web_core_send_err(httpd_req_t *r,const char *status,const char *s){(void)r;(void)status;(void)s;return -1;}
static int send_owned(httpd_req_t *r,char *s){(void)r;assert(s);cJSON *j=cJSON_Parse(s);assert(j);assert(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(j,"stations"))==1);cJSON_Delete(j);free(s);return 0;}
''' + helpers + '\n' + function('esp_err_t search_api(') + r'''
static int audio_player_get_volume(void){return 96;}
static bool audio_player_is_muted(void){return muted;}
static bool radio_service_get_snapshot(radio_snapshot_t *s){s->version=5;return true;}
static char *status_json(void){return strdup(muted?"muted":"unmuted");}
static void push_work(void *arg){++pushes;free(arg);atomic_store(&push_pending,false);}
static int httpd_queue_work(void *h,void(*fn)(void*),void *arg){(void)h;fn(arg);return ESP_OK;}
static void vTaskDelay(unsigned ms){(void)ms;if(++delays==1)muted=true;else if(delays==2)++catalog_rev;else atomic_store(&running,false);}
static void finish_web(void){}
static void vTaskDeleteWithCaps(void *p){(void)p;}
''' + function('void web_worker(') + r'''
int main(void){
 search_result=search_snapshot_new(strdup("[{\"id\":\"old\"}]"));assert(search_result);
 bool busy;search_snapshot_t *held=search_acquire(&busy);assert(held&&!busy);
 take();search_snapshot_t *old=search_result;search_result=search_snapshot_new(strdup("[{\"id\":\"new\"}]"));give();
 search_release(old);assert(strstr(held->json,"old"));search_release(held);
 httpd_req_t req={0};assert(search_api(&req)==ESP_OK);
 take();old=search_result;search_result=NULL;give();search_release(old);
 web_worker(NULL);assert(pushes==3);assert(!atomic_load(&active));
 puts("web sync: retained immutable search snapshot, JSON outside gate, mute/catalog-only WS push PASS");
}
'''
cjson=Path('/root/esp/rlcd-release/managed_components/espressif__cjson/cJSON')
with tempfile.TemporaryDirectory(prefix='radio-web-sync-') as d:
 p=Path(d)/'test.c';p.write_text(program)
 subprocess.run(['cc','-std=gnu11','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-I'+str(cjson),str(p),str(cjson/'cJSON.c'),'-lm','-o',d+'/test'],check=True)
 subprocess.run([d+'/test'],check=True)
