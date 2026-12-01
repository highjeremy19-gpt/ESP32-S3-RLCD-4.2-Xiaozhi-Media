#pragma once
#include "weather_core.h"
#include <cmath>
#include <cstdio>

namespace weather_clock {
constexpr uint32_t WeatherRefreshPeriod=2u*60*60*1000;
struct WeatherCache {
    // Bump the version when Weather/Day layout changes; NVS verifies blob CRC.
    uint32_t version=1;
    int32_t latitude{},longitude{};
    int64_t at{};
    Weather weather{};
};
inline WeatherCache make_weather_cache(const Model &m,int32_t lat,int32_t lon) {
    WeatherCache cache;
    cache.latitude=lat;cache.longitude=lon;cache.at=m.weather_at;cache.weather=m.weather;
    return cache;
}
inline bool restore_weather_cache(const WeatherCache &cache,size_t size,int32_t lat,int32_t lon,Model &m) {
    const Weather &w=cache.weather;
    if(size!=sizeof(cache) || cache.version!=1 || cache.latitude!=lat || cache.longitude!=lon ||
       !w.valid || w.days<1 || w.days>7 || cache.at<0 ||
       !std::isfinite(w.temperature) || !std::isfinite(w.humidity) ||
       !std::isfinite(w.wind) || !std::isfinite(w.direction))return false;
    for(int i=0;i<w.days;++i) {
        if(w.daily[i].date[10] || w.daily[i].sunrise[5] || w.daily[i].sunset[5] ||
           !std::isfinite(w.daily[i].high) || !std::isfinite(w.daily[i].low))return false;
    }
    m.weather=w;m.weather_at=cache.at;
    return true;
}
inline uint32_t weather_refresh_remaining(int64_t now,int64_t at,bool time_valid,bool weather_valid) {
    if(!time_valid || !weather_valid || at<=0 || now<at)return 0;
    int64_t age=now-at;
    return age>=WeatherRefreshPeriod/1000 ? 0 : WeatherRefreshPeriod-uint32_t(age)*1000;
}
inline void format_weather_update(char *out,size_t capacity,bool valid,bool online,int64_t at) {
    if(!valid){std::snprintf(out,capacity,"天气尚未更新");return;}
    const char *prefix=online?"":"离线缓存·";
    if(at<=0){std::snprintf(out,capacity,"%s更新时间未知",prefix);return;}
    time_t stamp=static_cast<time_t>(at);tm local{};localtime_r(&stamp,&local);
    char text[24];std::strftime(text,sizeof(text),"%m-%d %H:%M",&local);
    std::snprintf(out,capacity,"%s更新 %s",prefix,text);
}
}
