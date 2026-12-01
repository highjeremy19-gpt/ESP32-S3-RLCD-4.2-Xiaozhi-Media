#pragma once
#include <cstdint>

namespace weather_clock {
// Deadlines use monotonic milliseconds so NTP corrections cannot postpone work.
struct WallpaperRefresh {
    static constexpr uint32_t Period = 6u * 60 * 60 * 1000;
    static constexpr uint32_t Retry = 15u * 60 * 1000;
    uint32_t deadline{};
    int64_t stamp{};
    unsigned failures{};
    bool initialized{};
    uint32_t period=Period;
    void observe(uint32_t now, int64_t success_stamp, bool valid, uint32_t age_seconds) {
        if (initialized && success_stamp == stamp) return;
        initialized = true;
        stamp = success_stamp;
        failures = 0;
        uint32_t remaining = valid && age_seconds < period / 1000
                           ? period - age_seconds * 1000 : 0;
        deadline = now + remaining;
    }
    bool due(uint32_t now) const {
        return initialized && int32_t(now - deadline) >= 0;
    }
    void succeeded(uint32_t now, int64_t success_stamp) {
        initialized=false;
        observe(now,success_stamp,true,0);
    }
    void failed(uint32_t now) {
        deadline = now + (++failures <= 2 ? Retry : period);
        if (failures > 2) failures = 0;
    }
};
struct WallpaperFrame {
    int64_t minute{}, weather_at{};
    unsigned generation{}, session{}, power{}, connections{};
    int battery = -1;
    bool time_valid{};
    bool operator==(const WallpaperFrame &b) const {
        return minute==b.minute && weather_at==b.weather_at && generation==b.generation &&
               session==b.session && power==b.power && connections==b.connections &&
               battery==b.battery && time_valid==b.time_valid;
    }
};
struct WallpaperFrameGate {
    WallpaperFrame previous{};
    bool initialized{};
    bool draw(const WallpaperFrame &frame) {
        if (initialized && previous==frame) return false;
        previous=frame; initialized=true; return true;
    }
};
}
