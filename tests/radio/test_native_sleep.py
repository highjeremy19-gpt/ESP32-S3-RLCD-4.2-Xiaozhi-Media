"""Exercise actual menu callbacks and foreground/background expiry navigation."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
text = (ROOT / "components/apps/pages/page_radio.c").read_text(encoding="utf-8")

def function(signature):
    start = text.index(signature)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end] + "\n"

source = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "radio_service.h"
#include "radio_catalog.h"
enum {OS_PAGE_MAIN,OS_PAGE_RADIO,OS_PAGE_OTHER};
typedef struct {int current_page;bool needs_redraw;} ui_ctx_t;
static radio_snapshot_t snapshot;
static bool list_mode,statusbar,fail_timer;
static atomic_bool open_requested;
static uint32_t seen_sleep_expirations,shown_sleep_minutes;
static int homes,cleared,stops,toasts,wheel_count,wheel_index;
static unsigned timer_minutes=999;
static bool ready=true;
'''
source += r'''
bool radio_service_get_snapshot(radio_snapshot_t *out){*out=snapshot;return true;}
bool radio_service_set_sleep_timer(unsigned minutes){timer_minutes=minutes;return !fail_timer;}
void radio_service_stop(void){++stops;timer_minutes=0;}
static void os_dialog_clear_all(ui_ctx_t *ctx){(void)ctx;++cleared;}
static void os_pop_to_main(ui_ctx_t *ctx){ctx->current_page=OS_PAGE_MAIN;++homes;}
static void os_dialog_toast(ui_ctx_t *ctx,const char *s){(void)ctx;(void)s;++toasts;}
static void os_statusbar_show(bool show){statusbar=show;}
static void os_dialog_wheel(ui_ctx_t *ctx,const char *const *labels,int count,int index,
                           void (*cb)(ui_ctx_t *,int,void *)){
    (void)ctx;(void)cb;wheel_count=count;wheel_index=index;
    if(count==9){assert(strstr(labels[1],"15"));assert(strstr(labels[8],"120"));}
}
static void stations_open(ui_ctx_t *ctx){(void)ctx;}
static void volume_cb(ui_ctx_t *ctx,int result,void *ud){(void)ctx;(void)result;(void)ud;}
static void management_open(ui_ctx_t *ctx){(void)ctx;}
bool audio_player_is_muted(void){return false;}
static int audio_player_vol_to_step(int n){return n;}
static int audio_player_get_volume(void){return 5;}
size_t radio_catalog_count(void){return 0;}
bool radio_catalog_get(size_t i,radio_catalog_station_t *out){(void)i;(void)out;return false;}
bool radio_catalog_play_id(const char *id){(void)id;return false;}
bool radio_service_submit(radio_command_t cmd,size_t index){(void)cmd;(void)index;return true;}
'''
for signature in (
        "static const char *state_name(", "static void sleep_cb(", "static void menu_cb(",
        "static void sleep_tick(", "bool radio_control_mcp("):
    source += function(signature)
source += r'''
int main(void){
    ui_ctx_t ctx={.current_page=OS_PAGE_RADIO};
    menu_cb(&ctx,5,0);assert(wheel_count==9 && wheel_index==0);
    snapshot.sleep_remaining_seconds=7199;
    menu_cb(&ctx,5,0);assert(wheel_index==8);
    sleep_cb(&ctx,-1,0);assert(timer_minutes==999 && !cleared);
    sleep_cb(&ctx,1,0);assert(timer_minutes==15 && cleared==1);
    sleep_cb(&ctx,8,0);assert(timer_minutes==120);
    sleep_cb(&ctx,0,0);assert(!timer_minutes);
    fail_timer=true;sleep_cb(&ctx,2,0);assert(toasts==1);
    fail_timer=false;sleep_cb(&ctx,2,0);
    menu_cb(&ctx,0,0);assert(homes==1 && !stops && timer_minutes==30);
    ctx.current_page=OS_PAGE_RADIO;menu_cb(&ctx,3,0);
    assert(homes==2 && stops==1 && !timer_minutes);
    ctx.current_page=OS_PAGE_RADIO;list_mode=true;open_requested=true;
    snapshot.sleep_remaining_seconds=0;snapshot.sleep_expirations=1;
    sleep_tick(&ctx);
    assert(homes==3 && !list_mode && statusbar && !open_requested);
    sleep_tick(&ctx);assert(homes==3);
    ctx.current_page=OS_PAGE_OTHER;snapshot.sleep_expirations=2;
    sleep_tick(&ctx);assert(homes==3 && ctx.current_page==OS_PAGE_OTHER);
    char reply[256];
    assert(radio_control_mcp("sleep","15",reply,sizeof(reply)) && timer_minutes==15);
    assert(radio_control_mcp("sleep","120",reply,sizeof(reply)) && timer_minutes==120);
    assert(!radio_control_mcp("sleep","121",reply,sizeof(reply)) && timer_minutes==120);
    assert(!radio_control_mcp("sleep","14",reply,sizeof(reply)));
    assert(!radio_control_mcp("sleep","30garbage",reply,sizeof(reply)));
    assert(!radio_control_mcp("sleep","99999999999999999",reply,sizeof(reply)));
    assert(!radio_control_mcp("sleep",NULL,reply,sizeof(reply)));
    assert(radio_control_mcp("cancel_sleep","",reply,sizeof(reply)) && !timer_minutes);
    snapshot.sleep_remaining_seconds=1800;
    assert(radio_control_mcp("status","",reply,sizeof(reply)) && strstr(reply,"30"));
    fail_timer=true;assert(!radio_control_mcp("sleep","30",reply,sizeof(reply)));
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    c = Path(tmp) / "test.c"
    exe = Path(tmp) / "test"
    c.write_text(source, encoding="utf-8")
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
        "-fsanitize=address,undefined", "-I"+str(ROOT/"tests/radio/service_fakes"),
        "-I"+str(ROOT/"components/services/radio"),
        "-I"+str(ROOT/"components/services/audio_focus"), str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("native sleep: menu bounds/cancel, background retention, foreground expiry and early stop PASS")
