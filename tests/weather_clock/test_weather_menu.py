"""Check the menu contract and execute the real manual time-sync handlers."""
from pathlib import Path
import subprocess
import tempfile
root = Path(__file__).resolve().parents[2]
source = (root/'components/apps/pages/page_weather_clock.cpp').read_text(encoding='utf-8')

def function(signature):
    start=source.index(signature)
    pos=source.index('{',start)+1
    depth=1
    while depth:
        depth+=(source[pos]=='{')-(source[pos]=='}')
        pos+=1
    return source[start:pos]

prefix=r'''
#include <cassert>
#include <string>
struct ui_ctx_t {};
bool time_sync_pending=false,connected=false,started=true,changed=false;
int starts=0,saves=0,activity=0;
enum time_state_t { TIME_SYNCING,TIME_NETWORK_VALID,TIME_GPS_VALID,TIME_SYNC_FAILED };
time_state_t state=TIME_SYNCING;
std::string toast;
bool wifi_manager_is_connected(){return connected;}
void wifi_manager_note_net_activity(){++activity;}
bool svc_time_ntp_refresh(){++starts;return started;}
time_state_t svc_time_state(){return state;}
void svc_rtc_save_now(){++saves;}
void os_dialog_toast(ui_ctx_t*,const char *msg){toast=msg;}
'''
test=r'''
int main(){
 ui_ctx_t ctx;
 time_sync_start(&ctx);assert(starts==0&&!time_sync_pending);
 connected=true;time_sync_start(&ctx);assert(starts==1&&time_sync_pending&&activity==1);
 time_sync_start(&ctx);assert(starts==1); // Coalesce repeated clicks.
 time_sync_poll(&ctx);assert(time_sync_pending&&saves==0);
 state=TIME_SYNC_FAILED;time_sync_poll(&ctx);assert(!time_sync_pending&&saves==0);
 started=false;time_sync_start(&ctx);assert(!time_sync_pending);
 started=true;time_sync_start(&ctx);state=TIME_NETWORK_VALID;time_sync_poll(&ctx);
 assert(!time_sync_pending&&saves==1&&changed);
}
'''
with tempfile.TemporaryDirectory() as temp:
    path=Path(temp)/'test.cpp'
    path.write_text(prefix+function('void time_sync_start(')+function('void time_sync_poll(')+test,encoding='utf-8')
    binary=Path(temp)/'test'
    subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror',str(path),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
menu=function('void open_clock_menu(')
assert '{"同步时间","同步天气","选择页面","天气城市","提醒与声音"}' in menu
assert '"数据状态"' not in source
assert '"整点提醒：%s"' in source and '"07:00–22:00"' not in source
assert '"音量设置 %d%%"' in source
assert 'pending_sound=chime_index' in source
print('Weather menu order and manual sync offline/busy/start failure/result checks passed')

bridge_prefix=r'''
#include "weather_mcp.h"
#include <atomic>
#include <cassert>
#include <cstring>
using namespace weather_clock;
struct Guard {Guard(){} ~Guard(){}};
Model *model=nullptr;bool model_mutex=false;
std::atomic<bool> cached_time_valid{true};
'''
bridge_test=r'''
int main(){
 char reply[320];
 assert(!weather_clock_get_weather_mcp(reply,sizeof(reply)));
 Model cache{};model=&cache;model_mutex=true;
 std::strcpy(cache.city,"杭州");
 assert(!weather_clock_get_weather_mcp(reply,sizeof(reply))&&std::strstr(reply,"杭州"));
 cache.weather.valid=true;cache.weather.temperature=18.5f;cache.weather_at=std::time(nullptr);
 assert(weather_clock_get_weather_mcp(reply,sizeof(reply)));
 assert(std::strstr(reply,"杭州")&&std::strstr(reply,"18.5"));
 cache.weather={};std::strcpy(cache.city,"上海");
 assert(!weather_clock_get_weather_mcp(reply,sizeof(reply))&&std::strstr(reply,"上海"));
}
'''
bridge=function('extern "C" bool weather_clock_get_weather_mcp(')
assert 'ensure_model' not in bridge and 'svc_' not in bridge and 'netc_' not in bridge
with tempfile.TemporaryDirectory() as temp:
    path=Path(temp)/'bridge.cpp'
    path.write_text(bridge_prefix+bridge+bridge_test,encoding='utf-8')
    binary=Path(temp)/'bridge'
    subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror',
                    '-I'+str(root/'components/apps/pages/weather_clock'),str(path),
                    str(root/'components/apps/pages/weather_clock/weather_core.cpp'),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
print('Weather MCP reads the shared cache without NVS/network access; city switches clear old data')

sound_prefix=r'''
#include <atomic>
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>
struct ui_ctx_t {};
using Callback=void(*)(ui_ctx_t*,int,void*);
struct Dialog {int count,sel;Callback cb;std::vector<std::string> items;};
std::vector<Dialog> dialogs;
bool handled=false,muted=false,hourly_enabled=false;
int chime_index=0,pending_sound=-1,volume=60;
std::atomic<int> sound_to_save{-1};
constexpr int AUDIO_VOL_STEPS=10;
void load_sound_settings(){}
void toggle_hourly_chime(){hourly_enabled=!hourly_enabled;sound_to_save=(hourly_enabled?0x80:0)|chime_index;}
void os_dialog_mark_handled(ui_ctx_t*){handled=true;}
void os_dialog_pop(ui_ctx_t*){assert(!dialogs.empty());dialogs.pop_back();handled=true;}
void os_dialog_list(ui_ctx_t*,const char*,const char *const *items,int n,int selected,Callback cb,void*){
 assert(dialogs.size()<4);std::vector<std::string> copied;for(int i=0;i<n;++i)copied.emplace_back(items[i]);dialogs.push_back({n,selected,cb,copied});handled=true;
}
void os_dialog_wheel(ui_ctx_t *ctx,const char *const *items,int n,int selected,Callback cb){os_dialog_list(ctx,"",items,n,selected,cb,nullptr);}
int audio_player_vol_to_percent(int i){return i==9?100:i*10;}
int audio_player_vol_to_step(int i){return i==100?9:i/10;}
int audio_player_get_volume(){return volume;}
void audio_player_set_volume(int i){volume=i;}
bool audio_player_is_muted(){return muted;}
void audio_player_set_muted(bool i){muted=i;}
void os_dialog_toast(ui_ctx_t*,const char*){}
void choose(ui_ctx_t *ctx,int result){auto cb=dialogs.back().cb;handled=false;cb(ctx,result,nullptr);if(!handled)os_dialog_pop(ctx);}
'''
sound_test=r'''
int main(){
 ui_ctx_t ctx;open_sound_menu(&ctx);assert(dialogs.size()==1&&dialogs.back().count==4);
 assert((dialogs.back().items==std::vector<std::string>{"整点提醒：关","铃声：整点报时音","音量设置 60%","试听当前铃声"}));
 choose(&ctx,0);assert(hourly_enabled&&sound_to_save==0x80&&dialogs.size()==1);
 choose(&ctx,1);assert(dialogs.size()==2);
 assert((dialogs.back().items==std::vector<std::string>{"整点报时音","清脆提示音","柔和铃声","轻快和弦"}));choose(&ctx,3);
 assert(chime_index==3&&sound_to_save==0x83&&pending_sound==-1&&dialogs.size()==1&&dialogs.back().sel==1);
 choose(&ctx,3);assert(pending_sound==3&&chime_index==3&&dialogs.size()==1);
 pending_sound=-1;muted=true;choose(&ctx,3);assert(pending_sound==-1);
 choose(&ctx,2);choose(&ctx,-1);assert(volume==60&&muted&&dialogs.size()==1);
 choose(&ctx,2);choose(&ctx,9);assert(volume==100&&!muted&&dialogs.size()==1&&dialogs.back().sel==2);
 choose(&ctx,1);choose(&ctx,-1);assert(chime_index==3&&dialogs.size()==1);
 choose(&ctx,-1);assert(dialogs.empty());
}
'''
sound_helpers=source[source.index('const char *const chime_names[]='):source.index('struct WeatherMenuSnapshot')]
with tempfile.TemporaryDirectory() as temp:
    path=Path(temp)/'sound.cpp'
    path.write_text(sound_prefix+sound_helpers+sound_test,encoding='utf-8')
    binary=Path(temp)/'sound'
    subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',str(path),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
print('Reminder menu: tone selection without playback, independent preview, volume cancel/unmute, nested return passed')
