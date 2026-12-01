"""Exercise production save/load paths across a simulated reboot and NVS failure."""
from pathlib import Path
import subprocess
import tempfile
root=Path(__file__).resolve().parents[2]
source=(root/'components/apps/pages/page_weather_clock.cpp').read_text(encoding='utf-8')
def function(signature):
    start=source.index(signature)
    pos=source.index('{',start)+1
    depth=1
    while depth:
        depth+=(source[pos]=='{')-(source[pos]=='}')
        pos+=1
    return source[start:pos]
program=r'''
#include "weather_cache.h"
#include <atomic>
#include <cassert>
#include <cstring>
#include <vector>
using namespace weather_clock;
using nvs_handle_t=int; using esp_err_t=int;
constexpr int ESP_OK=0,NVS_READONLY=0,NVS_READWRITE=1;
constexpr const char *ConfigNamespace="weather_clock";
#define ESP_LOGW(...) ((void)0)
struct Guard {};
Model storage,*model=&storage;
std::atomic<bool> weather_cache_pending{false};
bool location_valid=false,changed=false,config_loaded=false,fail_write=false,time_valid=true;
unsigned location_generation=0; int writes=0;
float latitude=0,longitude=0;
int32_t lat=22540000,lon=114060000;
std::vector<unsigned char> disk,pending;
int32_t svc_cfg_get_i32(const char *,const char *key,int32_t){return !std::strcmp(key,"lat")?lat:lon;}
int svc_nvs_open(const char *,int,nvs_handle_t *h){*h=1;return ESP_OK;}
void svc_nvs_close(int){}
int svc_nvs_get_str(int,const char *,char *out,size_t *){std::strcpy(out,"深圳");return ESP_OK;}
int svc_nvs_get_blob(int,const char *,void *out,size_t *size){
 if(disk.empty() || disk.size()>*size)return -1;
 std::memcpy(out,disk.data(),disk.size());*size=disk.size();return ESP_OK;
}
int svc_nvs_set_blob(int,const char *,const void *data,size_t size){
 if(fail_write)return -1;
 const auto *bytes=static_cast<const unsigned char *>(data);pending.assign(bytes,bytes+size);return ESP_OK;
}
int svc_nvs_commit(int){disk=pending;++writes;return ESP_OK;}
bool svc_time_is_valid(){return time_valid;}
'''
program+='\n'.join(function(s) for s in ('void save_weather_cache(', 'bool accept_weather(', 'void load_config('))
program+=r'''
int main(){
 load_config(); assert(location_valid && !storage.weather.valid && writes==0);
 Weather result;result.valid=true;result.temperature=24;result.days=1;
 std::strcpy(result.daily[0].date,"2026-12-01");
 assert(accept_weather(result,location_generation));save_weather_cache();assert(writes==1);
 auto success_at=storage.weather_at;assert(success_at>0);
 storage={};config_loaded=location_valid=false;load_config(); // reboot
 assert(storage.weather.valid && storage.weather.temperature==24 && storage.weather_at==success_at);
 save_weather_cache();assert(writes==1); // boot/render never rewrites cache
 result.temperature=29;
 assert(!accept_weather(result,location_generation-1)); // stale city response
 assert(storage.weather.temperature==24);
 assert(accept_weather(result,location_generation));fail_write=true;save_weather_cache();
 storage={};config_loaded=location_valid=false;load_config();
 assert(storage.weather.temperature==24); // failed save retains last complete blob
 lon+=1000000;storage={};config_loaded=location_valid=false;load_config();
 assert(!storage.weather.valid); // never show another city's weather
}
'''
with tempfile.TemporaryDirectory() as directory:
    cpp=Path(directory)/'cache.cpp'; binary=Path(directory)/'cache'
    cpp.write_text(program,encoding='utf-8')
    subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror','-Wno-unused-variable',
                    '-I'+str(root/'components/apps/pages/weather_clock'),str(cpp),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
print('Weather NVS reboot, failed-save retention and city mismatch: PASS')
