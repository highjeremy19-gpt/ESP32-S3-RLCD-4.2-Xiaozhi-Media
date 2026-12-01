#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/syscall.h>
#include "radio_catalog.h"
#include "radio_service.h"
#include "service_fake.h"
static bool replace_ok=true;
static unsigned replaces;
static size_t active_count;
static bool fail_commit;
int spiffs_rename(const char *src,const char *dst){
    if(fail_commit&&strstr(src,".tmp")){fail_commit=false;errno=EIO;return -1;}
    if(access(dst,F_OK)==0){errno=EEXIST;return -1;}
    return (int)syscall(SYS_rename,src,dst);
}
SemaphoreHandle_t xSemaphoreCreateMutex(void){return calloc(1,sizeof(struct {bool held;}));}
int xSemaphoreTake(SemaphoreHandle_t m,uint32_t t){(void)t;assert(!m->held);m->held=true;return 1;}
int xSemaphoreGive(SemaphoreHandle_t m){assert(m->held);m->held=false;return 1;}
void vSemaphoreDelete(SemaphoreHandle_t m){free(m);}
esp_err_t radio_service_replace_stations(const radio_station_t *s,size_t n)
{assert(s&&n);++replaces;if(!replace_ok)return ESP_ERR_INVALID_STATE;active_count=n;return ESP_OK;}
bool radio_service_submit(radio_command_t command,size_t index)
{return command==RADIO_CMD_PLAY_INDEX&&index<active_count;}
int main(int argc,char **argv){
    assert(radio_catalog_init()==ESP_OK);assert(radio_catalog_count()==1);
    radio_catalog_station_t station;assert(radio_catalog_get(0,&station));
    if(argc>1 && !strcmp(argv[1],"--legacy")){
        assert(!strcmp(station.name,"Legacy")&&radio_catalog_revision()==1);
        assert(radio_catalog_replace_json_if_revision("[{\"id\":\"legacy\",\"name\":\"Legacy\",\"url\":\"http://example.com/old.mp3\"}]",1)==ESP_OK);
        assert(radio_catalog_revision()==2);puts("catalog: legacy array loads and upgrades schema PASS");return 0;
    }
    if(argc>1){
        assert(!strcmp(station.name,"导入台"));
        FILE *r=fopen("expected_revision.txt","r");unsigned expected=0;assert(r&&fscanf(r,"%u",&expected)==1);fclose(r);
        assert(radio_catalog_revision()==expected);
        assert(radio_catalog_replace_json_if_revision("[]",1)==ESP_ERR_INVALID_STATE);
        puts("catalog: backup recovery preserves revision and rejects stale client PASS");return 0;
    }
    char *initial=radio_catalog_json();assert(initial);
    const char *valid="[{\"id\":\"one\",\"name\":\"电台一\",\"url\":\"https://example.com/a.mp3\"},{\"id\":\"two\",\"name\":\"电台二\",\"url\":\"http://example.com/a.aac\"}]";
    assert(radio_catalog_replace_json(valid)==ESP_OK&&active_count==2);
    uint32_t rev;char *snapshot=radio_catalog_json_snapshot(&rev);assert(snapshot&&rev==2);free(snapshot);
    unsigned before=replaces;
    assert(radio_catalog_replace_json_if_revision(initial,rev-1)==ESP_ERR_INVALID_STATE);
    assert(replaces==before && radio_catalog_count()==2);
    const char *favorite="{\"id\":\"three\",\"name\":\"第三台\",\"url\":\"https://example.com/three.mp3\",\"enabled\":false}";
    assert(radio_catalog_favorite_json(favorite)==ESP_OK && radio_catalog_count()==3);
    snapshot=radio_catalog_json_snapshot(&rev);assert(rev==3 && strstr(snapshot,"\"enabled\":false"));free(snapshot);
    assert(radio_catalog_get(2,&station)&&station.disabled&&!radio_catalog_play_id("three"));
    assert(radio_catalog_favorite_json(favorite)==ESP_OK && radio_catalog_count()==3);
    snapshot=radio_catalog_json_snapshot(&rev);assert(rev==3);free(snapshot);
    assert(radio_catalog_replace_json_if_revision(valid,2)==ESP_ERR_INVALID_STATE);
    assert(radio_catalog_replace_json_if_revision(valid,3)==ESP_OK);
    assert(radio_catalog_play_id("two")&&!radio_catalog_play_id("missing"));
    assert(radio_catalog_replace_json("[]")==ESP_ERR_INVALID_ARG);
    assert(radio_catalog_replace_json("[{\"id\":\"off\",\"name\":\"Off\",\"url\":\"https://example.com/off\",\"enabled\":false}]")==ESP_ERR_INVALID_ARG);
    assert(radio_catalog_replace_json("[{\"id\":\"x\",\"name\":\"X\",\"url\":\"file:///a.mp3\"}]")==ESP_ERR_INVALID_ARG);
    assert(radio_catalog_replace_json("[{\"id\":\"x\",\"name\":\"X\",\"url\":\"https://example.com/live.m3u8\"}]")==ESP_OK);
    assert(radio_catalog_replace_json(valid)==ESP_OK);
    replace_ok=false;assert(radio_catalog_replace_json(initial)!=ESP_OK);
    assert(radio_catalog_count()==2);replace_ok=true;
    before=replaces;fail_commit=true;assert(radio_catalog_replace_json(initial)!=ESP_OK);
    assert(replaces==before && "failed persistence must not interrupt playback");
    assert(radio_catalog_count()==2&&active_count==2);
    assert(radio_catalog_import_m3u("#EXTM3U\n#EXTINF:-1,导入台\nhttp://example.com/stream.mp3\n")==ESP_OK);
    assert(radio_catalog_count()==1&&radio_catalog_get(0,&station));assert(!strcmp(station.name,"导入台"));
    assert(radio_catalog_import_m3u("#EXTM3U\n#EXT-X-TARGETDURATION:10\nhttp://example.com/a.ts")==ESP_ERR_INVALID_ARG);
    FILE *f=fopen("stations.json","rb");assert(f);char persisted[2048]={0};assert(fread(persisted,1,sizeof(persisted)-1,f));fclose(f);
    assert(strstr(persisted,"导入台")&&strstr(persisted,"\"schema_version\":1")&&strstr(persisted,"\"revision\":"));free(initial);
    f=fopen("expected_revision.txt","w");assert(f);fprintf(f,"%u",radio_catalog_revision());fclose(f);
    puts("catalog: validation, replace, rollback, M3U and persistence PASS");return 0;
}
