#pragma once
#include "weather_core.h"

namespace weather_clock {
/* Same night window as the reference clock: 22:00 inclusive to 06:00 exclusive. */
inline uint32_t sensor_interval_ms(bool time_valid, int hour) {
    return time_valid && (hour >= 22 || hour < 6) ? 900000u : 300000u;
}
struct SensorSchedule {
    uint32_t last{};
    bool started{};
    bool due(uint32_t now, bool time_valid, int hour) const {
        return !started || uint32_t(now-last) >= sensor_interval_ms(time_valid,hour);
    }
    void sampled(uint32_t now) { last=now; started=true; }
};
inline bool page_shows_seconds(Page page) {
    return page==Page::Weather || page==Page::Indoor || page==Page::Aggregate;
}
}
