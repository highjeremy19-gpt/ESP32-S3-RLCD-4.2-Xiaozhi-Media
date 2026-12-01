"""Exercise the real home menu and shared asynchronous Wi-Fi shortcut."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
home = (root/'components/apps/pages/home_desktop.cpp').read_text(encoding='utf-8')
settings = (root/'components/apps/pages/page_settings.c').read_text(encoding='utf-8')

def function(source, signature):
    start = source.index(signature)
    end = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]

program = r'''
#include <cassert>
#include <cstdint>
#include <string>
#include <vector>
struct ui_ctx_t {};
using Callback=void(*)(ui_ctx_t*,int,void*);
constexpr int OS_HW_WIFI=1;
constexpr uint32_t HW_OPT_STALE_MS=25000;
bool radio=false,leased=false,s_home_frame_ready=true,handled=false;
int s_wifi_opt=0,starts=0,sounds=0,battery=0,wallpaper=0,clears=0;
uint32_t now=1000,s_wifi_opt_t0=0;
std::string toast;std::vector<std::string> menu;Callback selected=nullptr;
int64_t esp_timer_get_time(){return int64_t(now)*1000;}
bool wifi_manager_is_enabled(){return radio;}
bool os_hw_is_active(int){return leased;}
bool wifi_is_on(){return radio || leased;}
void hw_opt_start(bool bt){assert(!bt);++starts;}
void os_dialog_toast(ui_ctx_t*,const char *s){toast=s;}
void os_dialog_mark_handled(ui_ctx_t*){handled=true;}
void os_dialog_clear_all(ui_ctx_t*){++clears;}
void sound_menu(ui_ctx_t*){++sounds;}
void settings_battery_info_open(ui_ctx_t*){++battery;}
void os_screensaver_force_enter(){++wallpaper;}
void os_dialog_list(ui_ctx_t*,const char*,const char *const *items,int n,int,Callback cb,void*){
 menu.clear();for(int i=0;i<n;++i)menu.emplace_back(items[i]);selected=cb;
}
'''
program += function(settings, 'void settings_wifi_toggle(')
program += function(home, 'void system_selected(')
program += function(home, 'void system_menu(')
program += r'''
int main(){
 ui_ctx_t ctx;system_menu(&ctx);
 assert((menu==std::vector<std::string>{"声音设置","WiFi开关：关","电池信息","立即进入壁纸"}));
 selected(&ctx,-1,nullptr);assert(clears==0 && !handled);
 selected(&ctx,0,nullptr);assert(sounds==1 && !s_home_frame_ready);
 selected(&ctx,2,nullptr);assert(battery==1);
 selected(&ctx,3,nullptr);assert(wallpaper==1);
 selected(&ctx,1,nullptr);assert(starts==1 && s_wifi_opt==1);
 selected(&ctx,1,nullptr);assert(starts==1); // No duplicate task during transition.
 s_wifi_opt=0;radio=true;system_menu(&ctx);assert(menu[1]=="WiFi开关：开");
 selected(&ctx,1,nullptr);assert(starts==2 && s_wifi_opt==2);
 radio=false;leased=true;s_wifi_opt=0;system_menu(&ctx);assert(menu[1]=="WiFi开关：开");
 selected(&ctx,1,nullptr);assert(s_wifi_opt==2 && starts==3);
 now+=HW_OPT_STALE_MS;leased=false;selected(&ctx,1,nullptr);
 assert(starts==4 && s_wifi_opt==1); // Timed-out transition can be retried.
}
'''
with tempfile.TemporaryDirectory() as directory:
    cpp = Path(directory)/'menu.cpp'
    binary = Path(directory)/'menu'
    cpp.write_text(program, encoding='utf-8')
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', str(cpp), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print('Home menu routing, Wi-Fi transitions and repeated-click guard: PASS')
