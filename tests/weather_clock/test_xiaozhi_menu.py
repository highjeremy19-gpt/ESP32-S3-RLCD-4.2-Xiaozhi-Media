"""Host regression for real menu callbacks and local credential management."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
PAGE = (ROOT / 'components/apps/pages/home_desktop.cpp').read_text(encoding='utf-8')
SERVICE = (ROOT / 'components/apps/pages/weather_clock/xiaozhi_service.cpp').read_text(encoding='utf-8')

def function(source, signature):
    start = source.index(signature)
    pos = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[pos] == '{') - (source[pos] == '}')
        pos += 1
    return source[start:pos]

prefix = r'''
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include "xiaozhi_service.h"
using namespace weather_clock;
void set_snapshot(XiaozhiState, const char *, const char *) {}
struct Lock { Lock(){} ~Lock(){} };
struct Config { bool has_ws=true,dirty_save=true,dirty_clear=false; char ws_url[256]="saved",ws_token[256]="secret"; int ws_version=3; } s_cfg;
std::atomic<bool> s_page_active{true},s_task_running{false},s_notification_active{false};
std::atomic<bool> s_activation_refresh_requested{false};
std::atomic<bool> s_wake_standby_pending{false};
std::atomic<bool> s_wake_triggered{true};
bool wifi=true,voice_stopped=true; int starts=0,opens=0,erases=0,commits=0,closes=0;
int open_error=0,erase_error=0,commit_error=0;
using nvs_handle_t=int; using esp_err_t=int;
constexpr int ESP_OK=0, ESP_ERR_NVS_NOT_FOUND=1,NVS_READWRITE=1;
constexpr const char *kNvsNs="xiaozhi";
bool wifi_manager_is_connected(){return wifi;}
void reap_finished_task(){}
bool xiaozhi_voice_stop(){return voice_stopped;}
void start_task_if_idle(bool conversation){assert(!conversation);++starts;s_task_running=true;}
int svc_nvs_open(const char*,int,nvs_handle_t*){++opens;return open_error;}
int nvs_erase_key(nvs_handle_t,const char*){++erases;return erase_error;}
int svc_nvs_commit(nvs_handle_t){++commits;return commit_error;}
void svc_nvs_close(nvs_handle_t){++closes;}
'''
test = r'''
int main(){
 using R=XiaozhiManagementResult;
 s_task_running=true;assert(xiaozhi_service_clear_binding()==R::Busy);assert(opens==0&&s_cfg.has_ws);
 assert(xiaozhi_service_refresh_activation()==R::Busy);assert(starts==0);
 s_task_running=false;wifi=false;assert(xiaozhi_service_refresh_activation()==R::Offline);assert(starts==0);
 wifi=true;voice_stopped=false;assert(xiaozhi_service_clear_binding()==R::Busy);assert(opens==0);
 voice_stopped=true;open_error=-1;assert(xiaozhi_service_clear_binding()==R::StorageError);assert(s_cfg.has_ws);
 open_error=0;erase_error=-1;assert(xiaozhi_service_clear_binding()==R::StorageError);assert(s_cfg.has_ws&&closes==1);
 erase_error=ESP_ERR_NVS_NOT_FOUND;commit_error=-1;assert(xiaozhi_service_clear_binding()==R::StorageError);assert(s_cfg.has_ws&&closes==2);
 commit_error=0;assert(xiaozhi_service_clear_binding()==R::Success);
 assert(!s_wake_triggered&&!s_wake_standby_pending);
 assert(!s_cfg.has_ws&&!s_cfg.ws_url[0]&&!s_cfg.ws_token[0]&&!s_cfg.dirty_save&&!s_cfg.dirty_clear);
 s_cfg.has_ws=true;std::strcpy(s_cfg.ws_url,"preserve-on-refresh");
 assert(xiaozhi_service_refresh_activation()==R::Success);assert(starts==1&&s_activation_refresh_requested);
 assert(s_cfg.has_ws&&!std::strcmp(s_cfg.ws_url,"preserve-on-refresh"));
 s_task_running=false;s_page_active=false;assert(xiaozhi_service_refresh_activation()==R::Unavailable);
 assert(xiaozhi_service_clear_binding()==R::Unavailable);
}
'''

with tempfile.TemporaryDirectory(prefix='xz-menu-') as folder:
    source = Path(folder) / 'test.cpp'
    source.write_text(prefix + '\nnamespace weather_clock {\n' + function(SERVICE, 'XiaozhiManagementResult xiaozhi_service_refresh_activation(')
                      + function(SERVICE, 'XiaozhiManagementResult xiaozhi_service_clear_binding(') + '\n}\n' + test,
                      encoding='utf-8')
    binary = Path(folder) / 'test'
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                    '-I'+str(ROOT/'components/apps/pages/weather_clock'), str(source), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

assert '"开始 / 打断 / 停止对话"' not in PAGE
assert '"重置小智绑定"' not in PAGE
assert 's_activation_refresh_requested.exchange(false' in SERVICE
assert '长按打开菜单' not in SERVICE
print('Xiaozhi management: busy/offline/NVS failure/clear/refresh preservation passed')

menu_prefix = r'''
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "xiaozhi_service.h"
using namespace weather_clock;
struct ui_ctx_t { bool needs_redraw=false; };
using Callback=void(*)(ui_ctx_t*,int,void*);
struct os_dlg_stack_t {
 char title[48]{},items[60][30]{};
 int count=0,sel=0; bool small=false,no_footer=false; Callback cb=nullptr;
 void (*on_poll)(ui_ctx_t*,os_dlg_stack_t*,void*)=nullptr;
};
std::vector<os_dlg_stack_t> dialogs;
bool s_menu_paused=false;
namespace weather_clock { void xiaozhi_service_pause_menu(bool) {} }
bool handled=false,muted=true;int volume=60,clears=0,refreshes=0;
std::string toast;
std::atomic<int> s_pending_menu{-1};
const char *binding_code="123456";
constexpr int AUDIO_VOL_STEPS=10;
int audio_player_get_volume(){return volume;}
bool audio_player_is_muted(){return muted;}
void audio_player_set_muted(bool value){muted=value;}
void audio_player_set_volume(int value){volume=value;}
int audio_player_vol_to_percent(int step){return step*10+(step==9?10:0);}
int audio_player_vol_to_step(int percent){return percent==100?9:percent/10;}
void os_dialog_mark_handled(ui_ctx_t*){handled=true;}
void os_dialog_pop(ui_ctx_t*){assert(!dialogs.empty());dialogs.pop_back();handled=true;}
void os_dialog_push(ui_ctx_t*,const os_dlg_stack_t *d){assert(dialogs.size()<4);dialogs.push_back(*d);handled=true;}
os_dlg_stack_t *os_dialog_top_mut(ui_ctx_t*){return dialogs.empty()?nullptr:&dialogs.back();}
void os_dialog_list(ui_ctx_t *ctx,const char *title,const char *const *items,int n,int sel,Callback cb,void*){
 os_dlg_stack_t d{};std::snprintf(d.title,sizeof(d.title),"%s",title);d.count=n;d.sel=sel;d.cb=cb;
 for(int i=0;i<n;++i) std::snprintf(d.items[i],sizeof(d.items[i]),"%s",items[i]);
 os_dialog_push(ctx,&d);
}
void os_dialog_wheel(ui_ctx_t *ctx,const char *const *items,int n,int sel,Callback cb){
 os_dialog_list(ctx,"",items,n,sel,cb,nullptr);
}
void os_dialog_toast_ms(ui_ctx_t*,const char *message,int){toast=message;}
namespace weather_clock {
void xiaozhi_service_get_device_info(XiaozhiDeviceInfo &out){
 out.online=true;out.has_credentials=true;std::strcpy(out.device_id,"94:a9:90:cd:52:74");
 std::strcpy(out.status,"设备已绑定");std::strcpy(out.binding_code,binding_code);
}
XiaozhiManagementResult outcome=XiaozhiManagementResult::Success;
XiaozhiManagementResult xiaozhi_service_clear_binding(){++clears;return outcome;}
XiaozhiManagementResult xiaozhi_service_refresh_activation(){++refreshes;return outcome;}
}
void choose(ui_ctx_t *ctx,int result){auto cb=dialogs.back().cb;handled=false;cb(ctx,result,nullptr);if(!handled)os_dialog_pop(ctx);}
'''
menu_test = r'''
int main(){
 ui_ctx_t ctx;open_menu(&ctx);assert(dialogs.size()==1&&dialogs.back().count==3);
 assert(std::strstr(dialogs.back().items[1],"60%"));
 choose(&ctx,1);assert(dialogs.size()==2&&dialogs.back().count==10&&dialogs.back().sel==6);
 choose(&ctx,-1);assert(dialogs.size()==1&&volume==60&&muted);
 choose(&ctx,1);choose(&ctx,9);assert(dialogs.size()==1&&volume==100&&!muted);
 assert(std::strstr(dialogs.back().items[1],"100%"));
 choose(&ctx,1);choose(&ctx,0);assert(volume==0);
 choose(&ctx,2);assert(dialogs.size()==2&&dialogs.back().count==7);
 binding_code="654321";dialogs.back().on_poll(&ctx,&dialogs.back(),nullptr);
 assert(dialogs.size()==2&&std::strstr(dialogs.back().items[3],"654321"));
 assert(std::string(dialogs.back().items[2])=="94:a9:90:cd:52:74");
 choose(&ctx,2);assert(dialogs.size()==2&&clears==0);
 choose(&ctx,6);assert(dialogs.size()==3&&dialogs.back().sel==1&&clears==0);
 choose(&ctx,1);assert(dialogs.size()==2&&clears==0);
 outcome=XiaozhiManagementResult::StorageError;choose(&ctx,6);choose(&ctx,0);
 assert(dialogs.size()==2&&clears==1&&toast=="保存失败，未完成清除");
 outcome=XiaozhiManagementResult::Success;choose(&ctx,6);choose(&ctx,0);
 assert(dialogs.size()==2&&clears==2&&toast=="本地凭据已清除，云端绑定未解除");
 outcome=XiaozhiManagementResult::Offline;choose(&ctx,5);
 assert(dialogs.size()==2&&refreshes==1&&toast=="请先在系统设置中联网");
 choose(&ctx,-1);assert(dialogs.size()==1);
 choose(&ctx,0);assert(dialogs.empty()&&s_pending_menu==2);
}
'''
helpers = PAGE[PAGE.index('void open_menu(ui_ctx_t *ctx, int selected = 0);'):PAGE.index('void tick(ui_ctx_t *ctx)')]
with tempfile.TemporaryDirectory(prefix='xz-dialog-') as folder:
    source = Path(folder) / 'test.cpp'
    source.write_text(menu_prefix + helpers + menu_test, encoding='utf-8')
    binary = Path(folder) / 'test'
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                    '-I'+str(ROOT/'components/apps/pages/weather_clock'), str(source), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print('Xiaozhi dialogs: navigation/volume cancel/unmute/default cancel/error feedback/deferred exit passed')
