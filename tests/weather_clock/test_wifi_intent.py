"""Compile the production intent boundary with fake driver/NVS operations."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'components/services/wifi_manager/wifi_manager.c').read_text(encoding='utf-8')
def function(name,returns='bool'):
    start = source.index(returns+' ' + name + '(')
    end = source.index('\n}', start) + 2
    return source[start:end]

program = r'''
#include <cassert>
#include <cstddef>
int intent=0, writes=0, locks=0; bool connect_ok=true, radio=false;
void wm_lock(){++locks;} void wm_unlock(){--locks;}
void wifi_reconn_reset_budget(){}
void wifi_manager_set_want_on(bool on){intent=on; ++writes;}
int wifi_manager_get_want_on(){return intent;}
bool wifi_manager_connect_impl(const char *,const char *){radio=connect_ok;return connect_ok;}
bool wifi_manager_disable_impl(){radio=false;return true;}
char s_ssid[16]="saved";bool s_inited=false;int starts=0;
void load_cfg(){} void wifi_manager_init(){s_inited=true;}
bool wifi_manager_enable(){++starts;radio=true;return true;}
bool s_ss_wifi_off=true,s_wifi_restoring=true,wallpaper=false,hold=false;
void vTaskDelete(void *){}
bool os_screensaver_active(){return wallpaper;}
bool wp_ss_wifi_held(){return hold;}
#define WP_TAG "wallpaper"
#define TAG "test"
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
'''
program += function('wifi_manager_connect') + '\n' + function('wifi_manager_disable')
program += '\n'+function('wifi_manager_autostart','void')
wallpaper_source=(root/'components/ui/wallpapers/wallpapers.c').read_text(encoding='utf-8')
start=wallpaper_source.index('static void wifi_restore_task(')
program+='\n'+wallpaper_source[start:wallpaper_source.index('\n}',start)+2]
program += r'''
int main(){
 assert(wifi_manager_connect("saved","password"));
 assert(intent==1 && writes==1 && locks==0);
 assert(wifi_manager_connect("saved","password"));
 assert(writes==1); // Repeated connect does not wear flash.
 assert(wifi_manager_disable()); // wallpaper/eco uses this temporary operation
 assert(intent==1 && writes==1 && !radio);
 wifi_manager_autostart();assert(radio && starts==1); // crash/reboot restores intent
 intent=0; connect_ok=false;
 assert(!wifi_manager_connect("bad","password"));
 assert(intent==0 && writes==1 && locks==0);
 radio=false;wifi_manager_autostart();assert(!radio && starts==1); // manual off stays off
 wifi_restore_task(nullptr);assert(!radio && starts==1 && !s_ss_wifi_off && !s_wifi_restoring);
 intent=1;s_ss_wifi_off=s_wifi_restoring=true;
 wifi_restore_task(nullptr);assert(radio && !s_ss_wifi_off && !s_wifi_restoring);
 wallpaper=true;s_ss_wifi_off=s_wifi_restoring=true;
 wifi_restore_task(nullptr);assert(!radio && s_ss_wifi_off && !s_wifi_restoring);
}
'''
with tempfile.TemporaryDirectory() as directory:
    cpp=Path(directory)/'intent.cpp'; binary=Path(directory)/'intent'
    cpp.write_text(program,encoding='utf-8')
    subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror',str(cpp),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
