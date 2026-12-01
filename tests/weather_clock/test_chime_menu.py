"""Exercise the actual hourly-toggle and settings functions with a host NVS adapter."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'components/apps/pages/page_weather_clock.cpp').read_text(encoding='utf-8')
def function(name):
    start = source.index('void ' + name + '(')
    pos = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[pos] == '{') - (source[pos] == '}')
        pos += 1
    return source[start:pos]

with tempfile.TemporaryDirectory() as temp:
    test = Path(temp) / 'test.cpp'
    test.write_text('''#include <algorithm>
#include <atomic>
#include <cassert>
bool sound_loaded=false,hourly_enabled=false;
int chime_index=0;
std::atomic<int> sound_to_save{-1};
constexpr const char *ConfigNamespace="weather";
unsigned persisted=3; // Existing selected chime, reminders disabled.
unsigned svc_cfg_get_u8(const char *,const char *,unsigned){return persisted;}
void svc_cfg_set_u8(const char *,const char *,unsigned value){persisted=value;}
''' + function('load_sound_settings') + '\n' + function('save_sound_settings') + '\n' +
                    function('toggle_hourly_chime') + '''
int main(){
 toggle_hourly_chime();assert(hourly_enabled&&chime_index==3);
 assert(sound_to_save==0x83);save_sound_settings();assert(persisted==0x83);
 hourly_enabled=false;chime_index=0;sound_loaded=false;
 load_sound_settings();assert(hourly_enabled&&chime_index==3);
 toggle_hourly_chime();assert(!hourly_enabled&&chime_index==3);
 save_sound_settings();assert(persisted==3);
 toggle_hourly_chime();toggle_hourly_chime();save_sound_settings();assert(persisted==3);
 return 0;
}
''', encoding='utf-8')
    binary = Path(temp) / 'test'
    subprocess.run(['c++', '-std=c++17', str(test), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print('hourly reminder toggle and persistence tests passed')
