#include "weather_cache.h"
#include <cassert>
#include <cstring>
#include <limits>
using namespace weather_clock;
int main() {
    Model original;
    original.weather.valid=true;
    original.weather.temperature=24.5f;
    original.weather.days=1;
    original.weather.daily[0].high=28;
    original.weather.daily[0].low=20;
    std::strcpy(original.weather.daily[0].date,"2026-12-01");
    original.weather_at=1796083200;
    auto saved=make_weather_cache(original,22540000,114060000);
    Model restored;
    assert(restore_weather_cache(saved,sizeof(saved),22540000,114060000,restored));
    assert(restored.weather.valid && restored.weather.temperature==24.5f);
    assert(restored.weather_at==original.weather_at);
    assert(!restore_weather_cache(saved,sizeof(saved)-1,22540000,114060000,restored));
    assert(!restore_weather_cache(saved,sizeof(saved),39900000,116410000,restored));
    saved.version=99;
    assert(!restore_weather_cache(saved,sizeof(saved),22540000,114060000,restored));
    saved=make_weather_cache(original,22540000,114060000);
    saved.weather.temperature=std::numeric_limits<float>::quiet_NaN();
    assert(!restore_weather_cache(saved,sizeof(saved),22540000,114060000,restored));
    // Fresh caches survive reboot without restarting the two-hour countdown.
    assert(weather_refresh_remaining(original.weather_at+3600,original.weather_at,true,true)==3600000);
    assert(weather_refresh_remaining(original.weather_at+7200,original.weather_at,true,true)==0);
    assert(weather_refresh_remaining(original.weather_at-1,original.weather_at,true,true)==0);
    assert(weather_refresh_remaining(0,original.weather_at,false,true)==0);
    char label[80];
    format_weather_update(label,sizeof(label),true,false,original.weather_at);
    assert(std::strstr(label,"离线缓存") && std::strstr(label,"更新"));
    format_weather_update(label,sizeof(label),true,false,0);
    assert(std::strstr(label,"时间未知"));
}
