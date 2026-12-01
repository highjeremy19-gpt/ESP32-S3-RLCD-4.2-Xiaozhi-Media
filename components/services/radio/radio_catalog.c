#include "radio_catalog.h"
#include "radio_service.h"
#include "radio_transport.h"
#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>

#ifndef CATALOG_PATH
#define CATALOG_PATH "/store/radio_stations.json"
#endif
#define CATALOG_BYTES (96 * 1024)
static SemaphoreHandle_t mutex;
static radio_catalog_station_t *stations;
static size_t count;
static uint32_t revision=1;

static bool field(cJSON *obj, const char *key, char *dst, size_t cap, bool required)
{
    cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!v) { dst[0] = 0; return !required; }
    if (!cJSON_IsString(v) || !v->valuestring || strlen(v->valuestring) >= cap ||
        (required && !v->valuestring[0])) return false;
    for (const unsigned char *p = (void *)v->valuestring; *p; ++p)
        if (*p < 32 || *p == 127) return false;
    strcpy(dst, v->valuestring); return true;
}

static radio_catalog_station_t *parse(const char *text, size_t *n, bool require_enabled)
{
    if (!text || strlen(text) > CATALOG_BYTES) return NULL;
    cJSON *root = cJSON_Parse(text);
    int length = cJSON_GetArraySize(root);
    if (!cJSON_IsArray(root) || length < 1 || length > RADIO_CATALOG_MAX) {
        cJSON_Delete(root); return NULL;
    }
    radio_catalog_station_t *out = calloc((size_t)length, sizeof(*out));
    if (!out) { cJSON_Delete(root); return NULL; }
    bool any_enabled=false;
    for (int i = 0; i < length; ++i) {
        cJSON *item = cJSON_GetArrayItem(root, i);
        radio_catalog_station_t *s = &out[i];
        cJSON *enabled=cJSON_GetObjectItemCaseSensitive(item,"enabled");
        if(enabled && !cJSON_IsBool(enabled))goto bad;
        s->disabled=enabled && cJSON_IsFalse(enabled);
        any_enabled=any_enabled||!s->disabled;
        if (!cJSON_IsObject(item) || !field(item,"id",s->id,sizeof(s->id),true) ||
            !field(item,"name",s->name,sizeof(s->name),true) ||
            !field(item,"url",s->url,sizeof(s->url),true) ||
            !field(item,"category",s->category,sizeof(s->category),false) ||
            !field(item,"note",s->note,sizeof(s->note),false) ||
            !radio_transport_url_valid(s->url))
            goto bad;
        for (int j = 0; j < i; ++j) if (!strcmp(out[j].id, s->id)) goto bad;
    }
    if(require_enabled&&!any_enabled)goto bad;
    *n = (size_t)length; cJSON_Delete(root); return out;
bad:
    free(out); cJSON_Delete(root); return NULL;
}

static char *encode(const radio_catalog_station_t *items, size_t n)
{
    cJSON *array = cJSON_CreateArray();
    if (!array) return NULL;
    for (size_t i = 0; i < n; ++i) {
        cJSON *obj = cJSON_CreateObject();
        if (!obj || !cJSON_AddStringToObject(obj,"id",items[i].id) ||
            !cJSON_AddStringToObject(obj,"name",items[i].name) ||
            !cJSON_AddStringToObject(obj,"url",items[i].url) ||
            !cJSON_AddStringToObject(obj,"category",items[i].category) ||
            !cJSON_AddStringToObject(obj,"note",items[i].note) ||
            !cJSON_AddBoolToObject(obj,"enabled",!items[i].disabled)) {
            cJSON_Delete(obj); cJSON_Delete(array); return NULL;
        }
        cJSON_AddItemToArray(array,obj);
    }
    char *text = cJSON_PrintUnformatted(array); cJSON_Delete(array); return text;
}

static radio_catalog_station_t *parse_disk(const char *text,size_t *n,uint32_t *loaded_revision)
{
    cJSON *root=cJSON_Parse(text);
    if(!root)return NULL;
    if(cJSON_IsArray(root)){
        cJSON_Delete(root);radio_catalog_station_t *out=parse(text,n,true);
        if(out && loaded_revision)*loaded_revision=1;
        return out;
    }
    cJSON *schema=cJSON_GetObjectItemCaseSensitive(root,"schema_version");
    cJSON *rev=cJSON_GetObjectItemCaseSensitive(root,"revision");
    cJSON *list=cJSON_GetObjectItemCaseSensitive(root,"stations");
    radio_catalog_station_t *out=NULL;
    if(cJSON_IsObject(root) && cJSON_IsNumber(schema) && schema->valuedouble==1 &&
       cJSON_IsNumber(rev) && rev->valuedouble>=1 && rev->valuedouble<=UINT32_MAX &&
       rev->valuedouble==(double)(uint32_t)rev->valuedouble && cJSON_IsArray(list)){
        char *array=cJSON_PrintUnformatted(list);
        if(array)out=parse(array,n,true);
        free(array);
        if(out && loaded_revision)*loaded_revision=(uint32_t)rev->valuedouble;
    }
    cJSON_Delete(root);return out;
}

static char *encode_disk(const char *array,uint32_t rev)
{
    cJSON *root=cJSON_CreateObject(),*list=cJSON_Parse(array);
    if(!root || !list || !cJSON_AddNumberToObject(root,"schema_version",1) ||
       !cJSON_AddNumberToObject(root,"revision",rev)){
        cJSON_Delete(root);cJSON_Delete(list);return NULL;
    }
    cJSON_AddItemToObject(root,"stations",list);
    char *text=cJSON_PrintUnformatted(root);cJSON_Delete(root);return text;
}

static radio_catalog_station_t *load_file(const char *path, size_t *out_count, bool *existed,uint32_t *loaded_revision)
{
    if (existed) *existed = false;
    FILE *file = fopen(path, "rb");
    if (!file) {
        if (existed && errno != ENOENT) *existed = true;
        return NULL;
    }
    if (existed) *existed = true;
    radio_catalog_station_t *loaded = NULL;
    if (!fseek(file, 0, SEEK_END)) {
        long len = ftell(file);
        if (len > 0 && len <= CATALOG_BYTES && !fseek(file, 0, SEEK_SET)) {
            char *text = calloc((size_t)len + 1, 1);
            if (text && fread(text, 1, (size_t)len, file) == (size_t)len)
                loaded = parse_disk(text, out_count, loaded_revision);
            free(text);
        }
    }
    fclose(file);
    return loaded;
}

esp_err_t radio_catalog_init(void)
{
    if (mutex) return ESP_OK;
    mutex = xSemaphoreCreateMutex();
    if (!mutex) return ESP_ERR_NO_MEM;
    bool main_existed = false, bak_existed = false;
    stations = load_file(CATALOG_PATH, &count, &main_existed,&revision);
    if (!stations) stations = load_file(CATALOG_PATH ".bak", &count, &bak_existed,&revision);
    if (!stations) {
        /* Corrupt user data is preserved rather than overwritten. */
        if (main_existed || bak_existed) { vSemaphoreDelete(mutex); mutex = NULL; return ESP_FAIL; }
        stations = calloc(1, sizeof(*stations));
        if (!stations) { vSemaphoreDelete(mutex); mutex = NULL; return ESP_ERR_NO_MEM; }
        strcpy(stations[0].id, "cnr-1"); strcpy(stations[0].name, "中国之声");
        strcpy(stations[0].category, "新闻");
        strcpy(stations[0].url, "https://lhttp.qtfm.cn/live/15318317/64k.mp3");
        count = 1;
    }
    return ESP_OK;
}

size_t radio_catalog_count(void)
{
    if (!mutex) return 0;
    xSemaphoreTake(mutex,portMAX_DELAY); size_t n=count; xSemaphoreGive(mutex); return n;
}
bool radio_catalog_get(size_t index, radio_catalog_station_t *out)
{
    if (!mutex || !out) return false;
    xSemaphoreTake(mutex,portMAX_DELAY); bool ok=index<count;
    if (ok) *out=stations[index];
    xSemaphoreGive(mutex); return ok;
}
bool radio_catalog_play_id(const char *id)
{
    if (!mutex || !id) return false;
    xSemaphoreTake(mutex,portMAX_DELAY); bool ok=false;
    for(size_t i=0;i<count;++i) if(!stations[i].disabled && !strcmp(id,stations[i].id)) {
        ok=radio_service_submit(RADIO_CMD_PLAY_INDEX,i); break;
    }
    xSemaphoreGive(mutex); return ok;
}
char *radio_catalog_json(void)
{return radio_catalog_json_snapshot(NULL);}
uint32_t radio_catalog_revision(void)
{
    if(!mutex)return 0;
    xSemaphoreTake(mutex,portMAX_DELAY);uint32_t value=revision;xSemaphoreGive(mutex);return value;
}
char *radio_catalog_json_snapshot(uint32_t *out_revision)
{
    if (!mutex) return NULL;
    xSemaphoreTake(mutex,portMAX_DELAY); char *json=encode(stations,count);
    if(out_revision)*out_revision=revision;
    xSemaphoreGive(mutex); return json;
}
/* Catalog mutex held across validation, durable write and service handoff. */
static esp_err_t replace_locked(const char *json)
{
    if (!mutex) return ESP_ERR_INVALID_STATE;
    if(revision==UINT32_MAX)return ESP_ERR_INVALID_STATE;
    size_t n=0; radio_catalog_station_t *next=parse(json,&n,true);
    if (!next) return ESP_ERR_INVALID_ARG;
    radio_station_t *refs=calloc(RADIO_CATALOG_MAX,sizeof(*refs));
    char *array=encode(next,n);
    char *canonical=array?encode_disk(array,revision+1):NULL;free(array);
    if (!refs || !canonical) { free(refs);free(canonical);free(next);return ESP_ERR_NO_MEM; }
    if(strlen(canonical)>CATALOG_BYTES){free(refs);free(canonical);free(next);return ESP_ERR_INVALID_ARG;}
    for(size_t i=0;i<n;++i) refs[i]=(radio_station_t){next[i].id,next[i].name,next[i].url,next[i].disabled};
    FILE *f=fopen(CATALOG_PATH ".tmp","wb"); bool saved=false;
    if(f) { size_t len=strlen(canonical); saved=fwrite(canonical,1,len,f)==len;
        if(fflush(f))saved=false;
        if(fclose(f))saved=false; }
    if(saved) {
        size_t verified_n=0;
        uint32_t verified_revision=0;
        radio_catalog_station_t *verified=load_file(CATALOG_PATH ".tmp",&verified_n,NULL,&verified_revision);
        if(!verified || verified_n!=n || verified_revision!=revision+1) saved=false;
        free(verified);
    }
    esp_err_t err=saved ? ESP_OK : ESP_FAIL;
    bool moved=false;
    struct stat st;
    if(err==ESP_OK && stat(CATALOG_PATH,&st)==0){
        /* SPIFFS VFS implements stat() but not access(); rename cannot replace
         * an existing target, so keep the previous file as .bak across commit. */
        if(unlink(CATALOG_PATH ".bak") && errno!=ENOENT)err=ESP_FAIL;
        if(err==ESP_OK){moved=rename(CATALOG_PATH,CATALOG_PATH ".bak")==0;
            if(!moved)err=ESP_FAIL;}
    }
    bool committed=false;
    if(err==ESP_OK){committed=rename(CATALOG_PATH ".tmp",CATALOG_PATH)==0;if(!committed)err=ESP_FAIL;}
    /* Do not disturb audible playback until filesystem commit succeeds.
     * A rejected service replacement leaves its previous table untouched. */
    if(err==ESP_OK)err=radio_service_replace_stations(refs,n);
    if(err!=ESP_OK && saved) {
        if(committed)(void)unlink(CATALOG_PATH);
        if(moved)(void)rename(CATALOG_PATH ".bak",CATALOG_PATH);
        err=ESP_FAIL;
    }
    if(err==ESP_OK) { free(stations);stations=next;count=n;next=NULL;++revision; }
    else unlink(CATALOG_PATH ".tmp");
    free(refs);free(canonical);free(next);return err;
}

esp_err_t radio_catalog_replace_json_if_revision(const char *json,uint32_t expected)
{
    if(!mutex)return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(mutex,portMAX_DELAY);
    esp_err_t err=expected==revision?replace_locked(json):ESP_ERR_INVALID_STATE;
    xSemaphoreGive(mutex);return err;
}
esp_err_t radio_catalog_replace_json(const char *json)
{
    if(!mutex)return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(mutex,portMAX_DELAY);esp_err_t err=replace_locked(json);
    xSemaphoreGive(mutex);return err;
}
esp_err_t radio_catalog_favorite_json(const char *text)
{
    if(!mutex)return ESP_ERR_INVALID_STATE;
    if(!text || strlen(text)>CATALOG_BYTES)return ESP_ERR_INVALID_ARG;
    /* Reuse full station validation, then merge against the latest locked list. */
    cJSON *obj=cJSON_Parse(text),*array=cJSON_CreateArray();
    if(!obj || !array){cJSON_Delete(obj);cJSON_Delete(array);return ESP_ERR_INVALID_ARG;}
    cJSON_AddItemToArray(array,obj);char *one=cJSON_PrintUnformatted(array);cJSON_Delete(array);
    size_t n=0;radio_catalog_station_t *item=one?parse(one,&n,false):NULL;free(one);
    if(!item)return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(mutex,portMAX_DELAY);
    esp_err_t err=ESP_OK;
    for(size_t i=0;i<count;++i)if(!strcmp(stations[i].id,item->id)||!strcmp(stations[i].url,item->url))goto done;
    if(count>=RADIO_CATALOG_MAX){err=ESP_ERR_INVALID_ARG;goto done;}
    radio_catalog_station_t *merged=malloc((count+1)*sizeof(*merged));
    if(!merged){err=ESP_ERR_NO_MEM;goto done;}
    memcpy(merged,stations,count*sizeof(*merged));merged[count]=*item;
    char *json=encode(merged,count+1);free(merged);
    err=json?replace_locked(json):ESP_ERR_NO_MEM;free(json);
done:
    xSemaphoreGive(mutex);free(item);return err;
}

static esp_err_t import_m3u(const char *text, uint32_t expected, bool conditional)
{
    if(!text || strlen(text)>CATALOG_BYTES || strstr(text,"#EXT-X-"))return ESP_ERR_INVALID_ARG;
    char *copy=strdup(text); cJSON *array=cJSON_CreateArray();
    if(!copy || !array){free(copy);cJSON_Delete(array);return ESP_ERR_NO_MEM;}
    char name[96]="", *save=NULL; unsigned n=0;
    for(char *line=strtok_r(copy,"\r\n",&save);line;line=strtok_r(NULL,"\r\n",&save)) {
        while(*line==' ' || *line=='\t')++line;
        if(!strncmp(line,"#EXTINF:",8)) { char *comma=strchr(line,',');
            snprintf(name,sizeof(name),"%s",comma?comma+1:""); }
        else if(*line && *line!='#') {
            if(++n>RADIO_CATALOG_MAX){cJSON_Delete(array);free(copy);return ESP_ERR_INVALID_ARG;}
            char id[64];snprintf(id,sizeof(id),"import-%u",n);
            cJSON *s=cJSON_CreateObject();cJSON_AddStringToObject(s,"id",id);
            cJSON_AddStringToObject(s,"name",*name?name:id);cJSON_AddStringToObject(s,"url",line);
            cJSON_AddItemToArray(array,s);name[0]=0;
        }
    }
    char *json=cJSON_PrintUnformatted(array);cJSON_Delete(array);free(copy);
    esp_err_t err=json?(conditional?radio_catalog_replace_json_if_revision(json,expected):radio_catalog_replace_json(json)):ESP_ERR_NO_MEM;free(json);return err;
}
esp_err_t radio_catalog_import_m3u(const char *text){return import_m3u(text,0,false);}
esp_err_t radio_catalog_import_m3u_if_revision(const char *text,uint32_t expected){return import_m3u(text,expected,true);}
