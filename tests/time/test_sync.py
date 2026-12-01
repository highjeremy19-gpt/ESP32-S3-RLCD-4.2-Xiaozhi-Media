"""Compile the actual time service with host clock, NVS and SNTP adapters."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory() as temp:
    out = Path(temp)
    (out / 'esp_log.h').write_text('''#pragma once
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
''')
    (out / 'esp_timer.h').write_text('''#pragma once
#include <stdint.h>
int64_t esp_timer_get_time(void);
''')
    (out / 'nvs.h').write_text('''#pragma once
#include <stddef.h>
typedef int nvs_handle_t;
typedef int esp_err_t;
#define ESP_OK 0
#define NVS_READONLY 0
#define NVS_READWRITE 1
#define ESP_ERR_NVS_NOT_FOUND 1
static inline int nvs_open(const char *s,int m,nvs_handle_t *h){return ESP_ERR_NVS_NOT_FOUND;}
static inline int nvs_get_blob(int h,const char *s,void *p,size_t *n){return 1;}
static inline int nvs_set_blob(int h,const char *s,const void *p,size_t n){return 0;}
static inline int nvs_commit(int h){return 0;}
static inline void nvs_close(int h){}
static inline const char *esp_err_to_name(int e){return "stub";}
''')
    (out / 'nvs_flash.h').write_text('#pragma once\n')
    (out / 'esp_sntp.h').write_text('#pragma once\n')
    (out / 'esp_netif_sntp.h').write_text('''#pragma once
#include <stdbool.h>
#include <sys/time.h>
typedef struct {void (*sync_cb)(struct timeval *); bool wait_for_sync,start;} esp_sntp_config_t;
#define ESP_SNTP_SERVER_LIST(...) 0
#define ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(...) ((esp_sntp_config_t){0})
int esp_netif_sntp_init(const esp_sntp_config_t *cfg);
int esp_netif_sntp_start(void);
void esp_netif_sntp_deinit(void);
''')
    (out / 'test.c').write_text('''#include <assert.h>
#include <time.h>
#include <sys/time.h>
#include "esp_netif_sntp.h"
#include "svc_time.h"
static int64_t us=1000000;
static time_t epoch=1795824000;
static int starts, stops, fail_start;
static void (*callback)(struct timeval *);
int64_t esp_timer_get_time(void){return us;}
time_t fake_time(time_t *p){if(p)*p=epoch;return epoch;}
int fake_settimeofday(const struct timeval *tv,const struct timezone *tz){epoch=tv->tv_sec;return 0;}
int esp_netif_sntp_init(const esp_sntp_config_t *cfg){callback=cfg->sync_cb;return 0;}
int esp_netif_sntp_start(void){starts++;return fail_start;}
void esp_netif_sntp_deinit(void){stops++;}
static void respond(time_t t){struct timeval tv={.tv_sec=t};epoch=t;callback(&tv);}
int main(void){
 svc_time_init();
 svc_time_ntp_sync();
 assert(starts==1);
 us+=31000000;
 assert(svc_time_state()==TIME_SYNC_FAILED);
 us+=301000000;
 svc_time_ntp_sync();assert(starts==2);
 respond(epoch-86400); // Provisional trust must survive a failed attempt and auto retry.
 assert(svc_time_state()==TIME_NETWORK_VALID);
 starts=0;
 assert(svc_time_ntp_refresh());
 assert(svc_time_state()==TIME_SYNCING);
 assert(svc_time_ntp_refresh()); // Coalesce double click without another SNTP start.
 assert(starts==1);
 respond(epoch-86400); // Explicit refresh must repair a wrong local date.
 assert(svc_time_state()==TIME_NETWORK_VALID);
 uint32_t count=0;svc_time_ntp_status(&count,0);assert(count==2);
 time_t corrected=epoch;
 respond(corrected+1); // A subsequent periodic reply uses the corrected baseline.
 assert(svc_time_state()==TIME_NETWORK_VALID);
 respond(epoch+86400); // Explicit large-offset permission must not leak to later replies.
 assert(svc_time_state()==TIME_SYNC_FAILED);assert(epoch==corrected+1);
 us+=1000000;
 svc_time_ntp_sync();assert(starts==1); // Automatic failure cooldown remains intact.
 assert(svc_time_ntp_refresh());assert(starts==2);
 us+=31000000;
 assert(svc_time_state()==TIME_SYNC_FAILED);assert(stops>0);
 assert(svc_time_ntp_refresh());assert(starts==3); // Retry bypasses failure cooldown.
 respond(100);assert(svc_time_state()==TIME_SYNC_FAILED);assert(epoch>100);
 fail_start=1;
 assert(!svc_time_ntp_refresh());assert(svc_time_state()==TIME_SYNC_FAILED);
 fail_start=0;
 assert(svc_time_ntp_refresh());respond(epoch+86400);
 assert(svc_time_state()==TIME_NETWORK_VALID);
 svc_time_ntp_status(&count,0);assert(count==4);
 assert(svc_time_set_from_gps(epoch+1));
 int before=starts;
 assert(svc_time_ntp_refresh());assert(starts==before); // GPS keeps priority.
 return 0;
}
''')
    binary = out / 'test'
    subprocess.run(['cc', '-std=gnu11', '-Dtime=fake_time', '-Dsettimeofday=fake_settimeofday',
                    '-I', str(out), '-I', str(root / 'components/services/svc_time/include'),
                    str(out / 'test.c'), str(root / 'components/services/svc_time/svc_time.c'),
                    str(root / 'components/services/svc_time/time_logic.c'), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

    settings = (root / 'components/apps/pages/page_settings.c').read_text(encoding='utf-8')
    def function(name):
        start = settings.index('static void ' + name + '(')
        brace = settings.index('{', start)
        depth = 1
        end = brace + 1
        while depth:
            depth += (settings[end] == '{') - (settings[end] == '}')
            end += 1
        return settings[start:end]
    (out / 'ui.c').write_text('''#include <assert.h>
#include <stdbool.h>
#include <string.h>
#include "svc_time.h"
typedef struct {int current_page;} ui_ctx_t;
static bool s_time_sync_pending,s_edit_valid=true,online,start_ok=true;
static time_state_t state;
static int requests,saves,activity;
static char toast[160];
bool wifi_manager_is_connected(void){return online;}
void wifi_manager_note_net_activity(void){activity++;}
bool svc_time_ntp_refresh(void){requests++;return start_ok;}
time_state_t svc_time_state(void){return state;}
void svc_rtc_save_now(void){saves++;}
void os_dialog_toast(ui_ctx_t *ctx,const char *msg){strcpy(toast,msg);}
''' + function('settings_time_sync_poll') + '\n' + function('settings_time_sync_start') + '''
int main(void){
 ui_ctx_t ctx={.current_page=999}; // Settings runs inside the modal dialog page.
 settings_time_sync_start(&ctx);assert(requests==0);assert(strstr(toast,"Wi-Fi"));
 online=true;settings_time_sync_start(&ctx);assert(s_time_sync_pending);assert(activity==1);
 state=TIME_SYNCING;settings_time_sync_poll(&ctx);assert(s_time_sync_pending);
 state=TIME_NETWORK_VALID;settings_time_sync_poll(&ctx);
 assert(!s_time_sync_pending&&!s_edit_valid&&saves==1);assert(strstr(toast,"已刷新"));
 settings_time_sync_start(&ctx);state=TIME_SYNC_FAILED;settings_time_sync_poll(&ctx);
 assert(!s_time_sync_pending&&saves==1);assert(strstr(toast,"失败"));
 start_ok=false;settings_time_sync_start(&ctx);assert(!s_time_sync_pending);
 return 0;
}
''', encoding='utf-8')
    subprocess.run(['cc', '-std=gnu11', '-I', str(root / 'components/services/svc_time/include'),
                    str(out / 'ui.c'), '-o', str(out / 'ui')], check=True)
    subprocess.run([str(out / 'ui')], check=True)
print('time sync service tests passed')
