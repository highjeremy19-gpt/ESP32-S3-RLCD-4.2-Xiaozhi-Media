#include "radio_web.h"
#include "radio_catalog.h"
#include "radio_service.h"
#include "audio_player.h"
#include "wifi_manager.h"
#include "board_battery.h"
#include "web_core.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "mdns.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define BODY_MAX (96 * 1024)
#define SEARCH_MAX (48 * 1024)
static atomic_bool running, active, search_done;
static SemaphoreHandle_t gate;
static TaskHandle_t worker;
static TaskHandle_t search_worker;
static char query[81];
typedef struct search_snapshot { unsigned refs; char *json; } search_snapshot_t;
static search_snapshot_t *search_result;
static atomic_uint search_version;
static bool search_pending, search_busy;
static httpd_handle_t server;
static int ws_fds[4]={-1,-1,-1,-1};
static atomic_bool push_pending;
static atomic_bool close_complete;
static char ws_marker;
static bool mdns_service_owned;
static char mdns_host[MDNS_NAME_BUF_LEN];
static const char *TAG = "radio_web";
static void keep_ws_marker(void *ctx) { (void)ctx; }
extern const unsigned char page_start[] asm("_binary_radio_web_html_gz_start");
extern const unsigned char page_end[] asm("_binary_radio_web_html_gz_end");

static void take(void) { xSemaphoreTake(gate,portMAX_DELAY); }
static void give(void) { xSemaphoreGive(gate); }
static esp_err_t fail(httpd_req_t *r,const char *code)
{ return web_core_send_err(r,"400 Bad Request",code); }
/* Accept only our device authority, not a Host supplied by a rebound domain.
 * The shared server is HTTP; no forwarded-host/proto headers are trusted. */
static bool authority_matches(const char *host,const char *name)
{
    if(!name[0])return false;
    unsigned port=web_core_port();char expected[128];
    if(port==80&&!strcasecmp(host,name))return true;
    int n=snprintf(expected,sizeof(expected),"%s:%u",name,port);
    return n>0&&(size_t)n<sizeof(expected)&&!strcasecmp(host,expected);
}
static bool trusted_origin(httpd_req_t *r)
{
    char host[128],origin[160],ip[24]={0},local[128],expected[160];
    if(httpd_req_get_hdr_value_str(r,"Host",host,sizeof(host))!=ESP_OK||
       httpd_req_get_hdr_value_str(r,"Origin",origin,sizeof(origin))!=ESP_OK)return false;
    bool trusted=wifi_manager_get_ip(ip,sizeof(ip))&&authority_matches(host,ip);
    if(!trusted&&mdns_host[0]){
        int n=snprintf(local,sizeof(local),"%s.local",mdns_host);
        trusted=n>0&&(size_t)n<sizeof(local)&&authority_matches(host,local);
    }
    if(!trusted)return false;
    int n=snprintf(expected,sizeof(expected),"http://%s",host);
    return n>0&&(size_t)n<sizeof(expected)&&!strcmp(origin,expected);
}
static char *body(httpd_req_t *r)
{
    if(!trusted_origin(r))return NULL;
    char marker[4];
    if(httpd_req_get_hdr_value_str(r,"X-Radio-Request",marker,sizeof(marker))!=ESP_OK || strcmp(marker,"1"))return NULL;
    if(r->content_len<=0 || r->content_len>BODY_MAX)return NULL;
    char *p=calloc(r->content_len+1,1); if(!p)return NULL;
    size_t off=0; unsigned retries=0;
    while(off<r->content_len) {
        int n=httpd_req_recv(r,p+off,r->content_len-off);
        if(n==HTTPD_SOCK_ERR_TIMEOUT && retries++<2)continue;
        if(n<=0){free(p);return NULL;}off+=(size_t)n;
    }
    if(strlen(p)!=r->content_len){free(p);return NULL;}
    return p;
}
static char *status_json(void)
{
    radio_snapshot_t *s=calloc(1,sizeof(*s)); if(!s)return NULL;
    if(!radio_service_get_snapshot(s)){free(s);return NULL;}
    int rssi=0; (void)wifi_manager_get_ap_info(&rssi,NULL,NULL);
    cJSON *o=cJSON_CreateObject();if(!o){free(s);return NULL;}
    cJSON_AddStringToObject(o,"station_id",s->station_id);
    cJSON_AddStringToObject(o,"station_name",s->station_name);
    cJSON_AddStringToObject(o,"title",s->title);
    cJSON_AddNumberToObject(o,"state",s->state);
    cJSON_AddBoolToObject(o,"requested",s->requested);
    cJSON_AddNumberToObject(o,"version",s->version);
    cJSON_AddNumberToObject(o,"bitrate",s->bitrate_kbps);
    cJSON_AddStringToObject(o,"format",s->format==RADIO_FORMAT_MP3?"MP3":
        s->format==RADIO_FORMAT_AAC?"AAC":s->format==RADIO_FORMAT_HLS?"HLS":
        s->format==RADIO_FORMAT_TS?"TS/AAC":"");
    cJSON_AddNumberToObject(o,"volume",audio_player_get_volume());
    cJSON_AddBoolToObject(o,"muted",audio_player_is_muted());
    cJSON_AddNumberToObject(o,"rssi",rssi);
    board_battery_status_t battery;
    if(board_battery_read_cached(&battery)==ESP_OK)cJSON_AddNumberToObject(o,"battery",battery.percent);
    else cJSON_AddNullToObject(o,"battery");
    cJSON_AddNumberToObject(o,"error",s->error);
    cJSON_AddNumberToObject(o,"search_version",search_version);
    cJSON_AddNumberToObject(o,"catalog_revision",radio_catalog_revision());
    char *json=cJSON_PrintUnformatted(o);cJSON_Delete(o);free(s);return json;
}
static esp_err_t send_owned(httpd_req_t *r,char *text)
{
    if(!text)return web_core_send_err(r,"503 Service Unavailable","memory");
    esp_err_t err=web_core_send_json(r,text);free(text);return err;
}
static esp_err_t status(httpd_req_t *r)
{
    if(!atomic_load(&running))return web_core_send_err(r,"503 Service Unavailable","closing");
    return send_owned(r,status_json());
}
static esp_err_t page(httpd_req_t *r)
{
    if(!atomic_load(&running))return web_core_send_err(r,"503 Service Unavailable","closing");
    httpd_resp_set_type(r,"text/html; charset=utf-8");
    httpd_resp_set_hdr(r,"Content-Encoding","gzip");
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    httpd_resp_set_hdr(r,"X-Content-Type-Options","nosniff");
    return httpd_resp_send(r,(const char*)page_start,page_end-page_start);
}
static esp_err_t control_text(const char *text)
{
    cJSON *o=cJSON_Parse(text);if(!o)return ESP_ERR_INVALID_ARG;
    cJSON *v=cJSON_GetObjectItemCaseSensitive(o,"action");bool ok=false;
    if(cJSON_IsString(v)) {
        const char *a=v->valuestring;
        if(!strcmp(a,"play_id")){cJSON *id=cJSON_GetObjectItemCaseSensitive(o,"id");
            ok=cJSON_IsString(id)&&radio_catalog_play_id(id->valuestring);}
        else if(!strcmp(a,"volume")){cJSON *n=cJSON_GetObjectItemCaseSensitive(o,"value");
            if(cJSON_IsNumber(n)&&n->valuedouble>=0&&n->valuedouble<=100){
                audio_player_set_muted(n->valueint==0);
                if(n->valueint>0)audio_player_set_volume(n->valueint);
                ok=true;
            }}
        else if(!strcmp(a,"stop")){radio_service_stop();ok=true;}
        else {
            radio_command_t cmd;
            if(!strcmp(a,"prev"))cmd=RADIO_CMD_PREV;
            else if(!strcmp(a,"next"))cmd=RADIO_CMD_NEXT;
            else if(!strcmp(a,"play"))cmd=RADIO_CMD_PLAY;
            else if(!strcmp(a,"pause"))cmd=RADIO_CMD_PAUSE;
            else {cJSON_Delete(o);return ESP_ERR_INVALID_ARG;}
            ok=radio_service_submit(cmd,0);
        }
    }
    cJSON_Delete(o);return ok?ESP_OK:ESP_ERR_INVALID_ARG;
}
static esp_err_t control(httpd_req_t *r)
{
    if(!atomic_load(&running))return web_core_send_err(r,"503 Service Unavailable","closing");
    char *text=body(r);if(!text)return fail(r,"body");
    esp_err_t err=control_text(text);free(text);
    return err==ESP_OK?status(r):fail(r,"control");
}
static char *catalog_snapshot_json(void)
{
    uint32_t revision=0;char *text=radio_catalog_json_snapshot(&revision);
    if(!text)return NULL;
    cJSON *rows=cJSON_Parse(text);free(text);cJSON *o=cJSON_CreateObject();
    if(!rows||!o){cJSON_Delete(rows);cJSON_Delete(o);return NULL;}
    cJSON_AddNumberToObject(o,"revision",revision);cJSON_AddItemToObject(o,"stations",rows);
    text=cJSON_PrintUnformatted(o);cJSON_Delete(o);return text;
}
static bool catalog_revision(cJSON *o,uint32_t *revision)
{
    cJSON *v=cJSON_GetObjectItemCaseSensitive(o,"revision");
    if(!cJSON_IsNumber(v)||v->valuedouble<0||v->valuedouble>UINT32_MAX||
       v->valuedouble!=(double)(uint32_t)v->valuedouble)return false;
    *revision=(uint32_t)v->valuedouble;return true;
}
static esp_err_t catalog_result(httpd_req_t *r,esp_err_t err)
{
    if(err==ESP_OK)return send_owned(r,catalog_snapshot_json());
    return web_core_send_err(r,err==ESP_ERR_INVALID_STATE?"409 Conflict":
        err==ESP_ERR_INVALID_ARG?"400 Bad Request":"503 Service Unavailable",
        err==ESP_ERR_INVALID_STATE?"revision_conflict":"stations");
}
static esp_err_t station_api(httpd_req_t *r)
{
    if(!atomic_load(&running))return web_core_send_err(r,"503 Service Unavailable","closing");
    if(r->method==HTTP_GET)return send_owned(r,catalog_snapshot_json());
    char *text=body(r);if(!text)return fail(r,"body");
    cJSON *o=cJSON_Parse(text);free(text);uint32_t revision;
    cJSON *rows=cJSON_GetObjectItemCaseSensitive(o,"stations");
    if(!catalog_revision(o,&revision)||!cJSON_IsArray(rows)){cJSON_Delete(o);return fail(r,"revision/stations");}
    text=cJSON_PrintUnformatted(rows);cJSON_Delete(o);
    if(!text)return send_owned(r,NULL);
    esp_err_t err=radio_catalog_replace_json_if_revision(text,revision);free(text);
    return catalog_result(r,err);
}
static esp_err_t favorite_api(httpd_req_t *r)
{
    if(!atomic_load(&running))return web_core_send_err(r,"503 Service Unavailable","closing");
    char *text=body(r);if(!text)return fail(r,"body");
    esp_err_t err=radio_catalog_favorite_json(text);free(text);return catalog_result(r,err);
}
static esp_err_t import_api(httpd_req_t *r)
{
    if(!atomic_load(&running))return web_core_send_err(r,"503 Service Unavailable","closing");
    char *text=body(r);if(!text)return fail(r,"body");
    cJSON *o=cJSON_Parse(text);free(text);uint32_t revision;
    cJSON *m3u=cJSON_GetObjectItemCaseSensitive(o,"text");
    if(!catalog_revision(o,&revision)||!cJSON_IsString(m3u)){cJSON_Delete(o);return fail(r,"revision/text");}
    esp_err_t err=radio_catalog_import_m3u_if_revision(m3u->valuestring,revision);cJSON_Delete(o);
    return catalog_result(r,err);
}

/* One bounded job, owned by this worker, never network I/O in HTTP handlers. */
static char *search_fetch_once(const char *name,const char *host,int64_t deadline)
{
    char encoded[241],url[512];size_t off=0;
    for(const unsigned char *p=(const void*)name;*p;++p){
        static const char hex[]="0123456789ABCDEF";
        encoded[off++]='%';encoded[off++]=hex[*p>>4];encoded[off++]=hex[*p&15];
    }encoded[off]=0;
    snprintf(url,sizeof(url),"https://%s/json/stations/search?countrycode=CN&hidebroken=true&limit=24&order=votes&reverse=true&name=%s",host,encoded);
    esp_http_client_config_t cfg={.url=url,.timeout_ms=1000,.crt_bundle_attach=esp_crt_bundle_attach,
        .disable_auto_redirect=true,.buffer_size=2048,.user_agent="LinTOS-Radio/1"};
    esp_http_client_handle_t h=esp_http_client_init(&cfg);if(!h)return NULL;
    char *raw=calloc(SEARCH_MAX+1,1);size_t used=0;bool ok=false;
    if(raw && atomic_load(&running) && esp_http_client_open(h,0)==ESP_OK &&
       esp_http_client_fetch_headers(h)>=0 && esp_http_client_get_status_code(h)==200){
        while(atomic_load(&running)&&esp_timer_get_time()<deadline&&used<SEARCH_MAX){
            int n=esp_http_client_read(h,raw+used,SEARCH_MAX-used);
            if(n>0){used+=(size_t)n;continue;}
            if(n==0){ok=esp_http_client_is_complete_data_received(h);break;}
            if(n==-ESP_ERR_HTTP_EAGAIN)continue;
            break;
        }
    }
    esp_http_client_close(h);esp_http_client_cleanup(h);
    cJSON *results=ok?cJSON_Parse(raw):NULL;free(raw);
    cJSON *filtered=cJSON_CreateArray();
    if(cJSON_IsArray(results)&&filtered){
        cJSON *s;
        cJSON_ArrayForEach(s,results){
            cJSON *cn=cJSON_GetObjectItemCaseSensitive(s,"countrycode"),*u=cJSON_GetObjectItemCaseSensitive(s,"url_resolved");
            cJSON *codec=cJSON_GetObjectItemCaseSensitive(s,"codec");
            cJSON *check=cJSON_GetObjectItemCaseSensitive(s,"lastcheckok");
            cJSON *id=cJSON_GetObjectItemCaseSensitive(s,"stationuuid"),*label=cJSON_GetObjectItemCaseSensitive(s,"name");
            if(!cJSON_IsString(cn)||strcmp(cn->valuestring,"CN")||!cJSON_IsString(u)||
               !cJSON_IsString(codec)||!cJSON_IsString(id)||!cJSON_IsString(label)||
               !cJSON_IsNumber(check)||check->valueint!=1||
               !radio_transport_url_valid(u->valuestring)||
               (strcmp(codec->valuestring,"MP3")&&strcmp(codec->valuestring,"AAC")&&strcmp(codec->valuestring,"AAC+")))continue;
            cJSON *row=cJSON_CreateObject();
            cJSON_AddStringToObject(row,"id",id->valuestring);cJSON_AddStringToObject(row,"name",label->valuestring);
            cJSON_AddStringToObject(row,"url",u->valuestring);cJSON_AddStringToObject(row,"category","国内电台");
            cJSON_AddItemToArray(filtered,row);
        }
    }
    char *out=cJSON_IsArray(results)?cJSON_PrintUnformatted(filtered):NULL;
    cJSON_Delete(filtered);cJSON_Delete(results);return out;
}
static char *search_fetch(const char *name)
{
    int64_t deadline=esp_timer_get_time()+8000000;
    /* Official all.api DNS pool avoids binding the application to one mirror.
     * Keep an official documented endpoint as one bounded fallback. */
    char *result=search_fetch_once(name,"all.api.radio-browser.info",deadline);
    if(!result&&atomic_load(&running)&&esp_timer_get_time()+2000000<deadline)
        result=search_fetch_once(name,"de1.api.radio-browser.info",deadline);
    return result;
}
/* The gate protects pointer/ref ownership only. JSON parse/print and final
 * deallocation run outside it so search responses cannot stall WS delivery. */
static void search_release(search_snapshot_t *snapshot)
{
    if(!snapshot)return;
    take();bool last=--snapshot->refs==0;give();
    if(last){free(snapshot->json);free(snapshot);}
}
static search_snapshot_t *search_snapshot_new(char *json)
{
    if(!json)return NULL;
    search_snapshot_t *snapshot=malloc(sizeof(*snapshot));
    if(!snapshot){free(json);return NULL;}
    snapshot->refs=1;snapshot->json=json;return snapshot;
}
static search_snapshot_t *search_acquire(bool *busy)
{
    take();search_snapshot_t *snapshot=search_result;
    if(snapshot)++snapshot->refs;
    *busy=search_pending||search_busy;give();return snapshot;
}
static esp_err_t search_api(httpd_req_t *r)
{
    if(!atomic_load(&running))return web_core_send_err(r,"503 Service Unavailable","closing");
    if(r->method==HTTP_POST){
        char *text=body(r);if(!text)return fail(r,"body");
        cJSON *o=cJSON_Parse(text);free(text);cJSON *q=cJSON_GetObjectItemCaseSensitive(o,"q");
        if(!cJSON_IsString(q)||strlen(q->valuestring)>80){cJSON_Delete(o);return fail(r,"query");}
        search_snapshot_t *old=NULL;
        take();bool busy=search_pending||search_busy;
        if(!busy){strcpy(query,q->valuestring);search_pending=true;old=search_result;search_result=NULL;}
        give();search_release(old);cJSON_Delete(o);
        if(busy)return web_core_send_err(r,"409 Conflict","busy");
    }
    bool busy=false;search_snapshot_t *snapshot=search_acquire(&busy);
    cJSON *o=cJSON_CreateObject();
    cJSON *rows=snapshot?cJSON_Parse(snapshot->json):cJSON_CreateArray();
    search_release(snapshot);
    if(!o||!rows){cJSON_Delete(o);cJSON_Delete(rows);return send_owned(r,NULL);}
    cJSON_AddBoolToObject(o,"busy",busy);cJSON_AddItemToObject(o,"stations",rows);
    char *text=cJSON_PrintUnformatted(o);cJSON_Delete(o);return send_owned(r,text);
}
#if CONFIG_HTTPD_WS_SUPPORT
static esp_err_t ws(httpd_req_t *r)
{
    if(!atomic_load(&running))return ESP_FAIL;
    if(r->method==HTTP_GET){
        if(!trusted_origin(r))return ESP_FAIL;
        int fd=httpd_req_to_sockfd(r);bool accepted=false;take();
        for(size_t i=0;i<4;++i)if(ws_fds[i]==fd){accepted=true;break;}
        for(size_t i=0;i<4&&!accepted;++i)if(ws_fds[i]<0 ||
            httpd_sess_get_ctx(server,ws_fds[i])!=&ws_marker){ws_fds[i]=fd;accepted=true;break;}
        if(accepted)httpd_sess_set_ctx(server,fd,&ws_marker,keep_ws_marker);
        give();return accepted?ESP_OK:ESP_FAIL;
    }
    httpd_ws_frame_t frame={0};esp_err_t err=httpd_ws_recv_frame(r,&frame,0);
    if(err!=ESP_OK)return err;
    if(frame.type==HTTPD_WS_TYPE_CLOSE){
        take();
        for(size_t i=0;i<4;++i){
            if(ws_fds[i]==httpd_req_to_sockfd(r))ws_fds[i]=-1;
        }
        give();return ESP_OK;
    }
    if(frame.type!=HTTPD_WS_TYPE_TEXT||frame.len>512)return ESP_FAIL;
    char data[513]={0};frame.payload=(uint8_t*)data;
    if(httpd_ws_recv_frame(r,&frame,frame.len)!=ESP_OK)return ESP_FAIL;
    if(strlen(data)!=frame.len)return ESP_FAIL;
    return control_text(data);
}
static void push_work(void *arg)
{
    char *text=arg;
    if(atomic_load(&running)){
        int fds[4];take();memcpy(fds,ws_fds,sizeof(fds));give();
        httpd_ws_frame_t frame={.type=HTTPD_WS_TYPE_TEXT,.payload=(uint8_t*)text,.len=strlen(text)};
        for(size_t i=0;i<4&&atomic_load(&running);++i){
            /* Run on the HTTP task: a socket cannot close and be recycled for
             * another app between our session-identity check and this send. */
            if(fds[i]>=0&&httpd_sess_get_ctx(server,fds[i])==&ws_marker&&
               httpd_ws_get_fd_info(server,fds[i])==HTTPD_WS_CLIENT_WEBSOCKET)
                (void)httpd_ws_send_frame_async(server,fds[i],&frame);
        }
    }
    free(text);atomic_store(&push_pending,false);
}
static void close_work(void *arg)
{
    (void)arg;take();
    for(size_t i=0;i<4;++i){
        if(ws_fds[i]>=0&&httpd_sess_get_ctx(server,ws_fds[i])==&ws_marker)
            (void)httpd_sess_trigger_close(server,ws_fds[i]);
        ws_fds[i]=-1;
    }
    give();atomic_store(&close_complete,true);
}
#endif
static void finish_web(void);
static void search_task(void *unused)
{
    (void)unused;
    while(atomic_load(&running)){
        char q[81];take();bool pending=search_pending;
        if(pending){strcpy(q,query);search_pending=false;search_busy=true;}give();
        if(pending){search_snapshot_t *found=search_snapshot_new(search_fetch(q));
            take();search_snapshot_t *old=search_result;search_result=found;
            search_busy=false;++search_version;give();search_release(old);}
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    atomic_store(&search_done,true);vTaskDeleteWithCaps(NULL);
}
static void web_worker(void *unused)
{
    (void)unused;uint32_t version=UINT32_MAX,last_catalog=0;unsigned last_search=0;
    int last_volume=-1,last_muted=-1;
    while(atomic_load(&running)){
#if CONFIG_HTTPD_WS_SUPPORT
        radio_snapshot_t *s=malloc(sizeof(*s));
        int volume=audio_player_get_volume(),muted=audio_player_is_muted();
        unsigned current_search=search_version;uint32_t current_catalog=radio_catalog_revision();
        if(s&&!atomic_load(&push_pending)&&radio_service_get_snapshot(s)&&
           (s->version!=version||current_search!=last_search||volume!=last_volume||muted!=last_muted||current_catalog!=last_catalog)){
            char *text=status_json();
            if(text){atomic_store(&push_pending,true);
                if(httpd_queue_work(server,push_work,text)!=ESP_OK){free(text);atomic_store(&push_pending,false);}
                else {version=s->version;last_search=current_search;last_volume=volume;last_muted=muted;last_catalog=current_catalog;}
            }
        }free(s);
#else
        (void)version;(void)last_search;(void)last_volume;(void)last_muted;(void)last_catalog;
#endif
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    while(!atomic_load(&search_done))vTaskDelay(1);
    while(atomic_load(&push_pending))vTaskDelay(1);
    finish_web();
    atomic_store(&active,false);vTaskDeleteWithCaps(NULL);
}
static const httpd_uri_t uris[]={
    {.uri="/",.method=HTTP_GET,.handler=page},
    {.uri="/api/status",.method=HTTP_GET,.handler=status},
    {.uri="/api/control",.method=HTTP_POST,.handler=control},
    {.uri="/api/stations",.method=HTTP_GET,.handler=station_api},
    {.uri="/api/stations",.method=HTTP_POST,.handler=station_api},
    {.uri="/api/favorites",.method=HTTP_POST,.handler=favorite_api},
    {.uri="/api/import",.method=HTTP_POST,.handler=import_api},
    {.uri="/api/search",.method=HTTP_GET,.handler=search_api},
    {.uri="/api/search",.method=HTTP_POST,.handler=search_api},
#if CONFIG_HTTPD_WS_SUPPORT
    {.uri="/ws",.method=HTTP_GET,.handler=ws,.is_websocket=true},
#endif
};
static const web_app_t app={.name="radio",.prefix="/radio",.uris=uris,.n_uris=sizeof(uris)/sizeof(*uris)};
static esp_err_t advertise(void)
{
    mdns_host[0]=0;
    char hostname[MDNS_NAME_BUF_LEN]={0};
    esp_err_t err=mdns_hostname_get(hostname);
    if(err==ESP_ERR_INVALID_STATE){
        err=mdns_init();
        if(err==ESP_OK)err=mdns_hostname_set("rlcd-radio");
        if(err==ESP_OK)snprintf(hostname,sizeof(hostname),"rlcd-radio");
    }
    if(err!=ESP_OK)return err;
    mdns_txt_item_t txt[]={{"path","/radio/"}};
    err=mdns_service_add("LinTOS Radio","_rlcd-radio","_tcp",web_core_port(),txt,1);
    if(err==ESP_OK){mdns_service_owned=true;snprintf(mdns_host,sizeof(mdns_host),"%s",hostname);}
    return err;
}
esp_err_t radio_web_start(void)
{
    if(atomic_load(&active))return atomic_load(&running)?ESP_OK:ESP_ERR_INVALID_STATE;
    if(!gate)gate=xSemaphoreCreateMutex();
    if(!gate)return ESP_ERR_NO_MEM;
    esp_err_t err=web_core_start(0);if(err!=ESP_OK)return err;
    err=web_core_register(&app);if(err!=ESP_OK){web_core_stop();return err;}
    err=advertise();
    if(err!=ESP_OK)ESP_LOGW(TAG,"mDNS advertise failed: %s (IP access still available)",esp_err_to_name(err));
    server=web_core_handle();atomic_store(&running,true);atomic_store(&active,true);atomic_store(&search_done,false);
    if(xTaskCreatePinnedToCoreWithCaps(search_task,"radio_search",8192,NULL,2,&search_worker,0,
            MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)!=pdPASS){
        atomic_store(&running,false);finish_web();atomic_store(&active,false);return ESP_ERR_NO_MEM;
    }
    if(xTaskCreatePinnedToCoreWithCaps(web_worker,"radio_web",6144,NULL,2,&worker,0,
            MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)!=pdPASS){
        atomic_store(&running,false);
        while(!atomic_load(&search_done))vTaskDelay(1);
        finish_web();atomic_store(&active,false);return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
void radio_web_stop(void)
{
    atomic_store(&running,false);
}
static void finish_web(void)
{
#if CONFIG_HTTPD_WS_SUPPORT
    atomic_store(&close_complete,false);
    int64_t deadline=esp_timer_get_time()+2000000;
    esp_err_t qerr=ESP_FAIL;
    while(esp_timer_get_time()<deadline){
        qerr=httpd_queue_work(server,close_work,NULL);
        if(qerr==ESP_OK)break;
        vTaskDelay(1);
    }
    if(qerr==ESP_OK){
        while(!atomic_load(&close_complete)&&esp_timer_get_time()<deadline)vTaskDelay(1);
    } else {
        ESP_LOGW(TAG,"close_work queue timed out (%s)",esp_err_to_name(qerr));
    }
    if(!atomic_load(&close_complete)){
        ESP_LOGW(TAG,"close_work did not complete within 2s; forcing ws_fds reset");
        take();for(size_t i=0;i<4;++i)ws_fds[i]=-1;give();
    }
#endif
    (void)web_core_unregister(&app);
    if(mdns_service_owned){mdns_service_remove("_rlcd-radio","_tcp");mdns_service_owned=false;}
    mdns_host[0]=0;
    /* Only our WebSocket URI clients are tracked by the server path. Other
     * applications retain their own HTTP server reference and sockets. */
    take();search_pending=search_busy=false;search_snapshot_t *old=search_result;search_result=NULL;give();search_release(old);
    web_core_stop();server=NULL;worker=NULL;search_worker=NULL;
}
bool radio_web_is_running(void){return atomic_load(&active);}
void radio_web_get_url(char *out,size_t cap)
{
    if(!out||!cap)return;
    char ip[24]={0};
    bool has_ip=wifi_manager_get_ip(ip,sizeof(ip))&&ip[0];
    if(has_ip)
        snprintf(out,cap,"http://%s/radio/",ip);
    else if(mdns_service_owned&&mdns_host[0])
        snprintf(out,cap,"http://%s.local/radio/",mdns_host);
    else
        snprintf(out,cap,"/radio/");
}
