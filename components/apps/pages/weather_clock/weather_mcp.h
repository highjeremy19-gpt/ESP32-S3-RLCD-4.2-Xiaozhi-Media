#pragma once
#include "weather_core.h"
#include <cstdio>

namespace weather_clock {
// A read-only copy of the same cache shown by Weather Clock. No network or NVS access.
inline bool format_weather_snapshot(const char *city, const Weather &weather, int64_t fetched_at,
                                    int64_t now, bool time_valid, char *reply, size_t capacity) {
    if (!reply || !capacity) return false;
    int n;
    if (!weather.valid) {
        n=std::snprintf(reply,capacity,"城市：%s；暂无天气数据，请先在天气时钟中同步天气。",city);
        (void)n;
        return false;
    }
    bool age_known=time_valid && fetched_at>0 && now>=fetched_at;
    const char *freshness=!age_known ? "无法判断（时间未校准或已调整）" :
                           now-fetched_at>15*60 ? "已过期" : "有效";
    char fetched[32]="未知";
    if (time_valid && fetched_at>0) {
        time_t at=static_cast<time_t>(fetched_at);
        tm local{};
        if (localtime_r(&at,&local)) std::strftime(fetched,sizeof(fetched),"%Y-%m-%d %H:%M:%S",&local);
    }
    n=std::snprintf(reply,capacity,
        "天气时钟缓存；城市：%s；天气：%s；气温：%.1f℃；湿度：%.0f%%；风速：%.1fkm/h；获取时间：%s；数据状态：%s。",
        city,condition(weather.code),double(weather.temperature),double(weather.humidity),
        double(weather.wind),fetched,freshness);
    return n>0 && static_cast<size_t>(n)<capacity;
}
}
