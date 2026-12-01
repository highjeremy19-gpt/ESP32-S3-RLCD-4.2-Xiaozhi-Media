"""Compile production start/stop/status functions against deterministic hardware stubs."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'components/services/web_gamepad/web_gamepad.c').read_text(encoding='utf-8')
def function(name):
    import re
    match = re.search(r'^(?:static )?(?:void|bool|esp_err_t|web_gamepad_status_t) ' + name + r'\([^;]*?\)\s*\{', source, re.M)
    assert match, name
    end, depth = match.end(), 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[match.start():end]

stub = r'''
#include "web_gamepad.h"
#include "connection_status.h"
#include <assert.h>
#include <stdio.h>
#define ESP_OK 0
#define ESP_ERR_INVALID_STATE 1
#define ESP_RETURN_ON_ERROR(expr,...) do { int e=(expr); if(e) return e; } while(0)
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGD(...) ((void)0)
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m) ((void)(m))
#define WEB_GAMEPAD_AP_SSID "pad"
#define WEB_GAMEPAD_AP_PASSWORD ""
#define WEB_GAMEPAD_AP_CHANNEL 6
#define WEB_GAMEPAD_AP_MAX_CONN 4
static int saved_mode, s_running_mode=-1, s_status_mux, s_pad_app, ap_stops, failure;
static uint8_t s_joypad_state;
static int64_t s_client_last_us, now=100;
static bool sta=true;
int web_gamepad_init_nvs(void) { return 0; }
int web_gamepad_svc_mode(void) { return saved_mode; }
bool wifi_manager_is_connected(void) { return sta; }
void wifi_manager_get_ip(char *p,int n) { (void)p;(void)n; }
int board_battery_init(void) { return 0; }
int web_core_start(int p) { (void)p; return failure; }
int web_core_register(void *p) { (void)p; return 0; }
void web_core_unregister(void *p) { (void)p; }
void web_core_stop(void) {}
void wifi_manager_low_latency_begin(void) {}
void wifi_manager_low_latency_end(void) {}
int wifi_manager_ap_start(const char *a,const char *b,int c,int d,bool e) {
 (void)a;(void)b;(void)c;(void)d;(void)e;return 0;
}
void wifi_manager_ap_stop(void) { ++ap_stops; }
int64_t esp_timer_get_time(void) { return now; }
'''
body = '\n'.join(function(name) for name in (
    'client_activity', 'set_running_mode', 'web_gamepad_start', 'web_gamepad_stop',
    'web_gamepad_status', 'web_gamepad_is_running', 'web_gamepad_is_connected'))
main = r'''
int main(void) {
 assert(web_gamepad_status().mode==-1);
 assert(web_gamepad_start()==0 && web_gamepad_status().mode==0);
 assert(!web_gamepad_is_connected()); /* AP association alone has no activity */
 saved_mode=1;
 assert(web_gamepad_status().mode==0); /* saved settings never change runtime mode */
 client_activity(now); assert(web_gamepad_is_connected());
 now+=15000000; assert(!web_gamepad_is_connected());
 web_gamepad_stop(); assert(ap_stops==1 && web_gamepad_status().mode==-1);
 assert(web_gamepad_start()==0 && web_gamepad_status().mode==1);
 assert(!web_gamepad_is_connected()); /* no stale client from previous session */
 saved_mode=0; web_gamepad_stop(); assert(ap_stops==1);
 failure=2; assert(web_gamepad_start()==2 && !web_gamepad_is_running());
 failure=0; saved_mode=1; sta=false;
 assert(web_gamepad_start()==1 && !web_gamepad_is_running());
 puts("web gamepad runtime mode/activity: PASS");
}
'''
with tempfile.TemporaryDirectory() as directory:
    temp = Path(directory)
    (temp/'esp_err.h').write_text('typedef int esp_err_t;\n')
    (temp/'test.c').write_text(stub + body + main, encoding='utf-8')
    subprocess.run(['gcc','-std=c11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
        '-I'+str(temp),'-I'+str(root/'components/services/web_gamepad/include'),
        '-I'+str(root/'components/libs/power_status/include'),str(temp/'test.c'),'-o',str(temp/'test')],check=True)
    subprocess.run([str(temp/'test')],check=True)
