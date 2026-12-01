#pragma once
#include <cstdint>
namespace weather_clock {
struct ChimeClock {
    int64_t last_hour=-1;
    bool due(int64_t now,bool valid,bool enabled) {
        if(!valid || !enabled || now<1609459200)return false;
        int64_t hour=now/3600;
        int local_hour=int((hour+8)%24); // System display uses Beijing time (UTC+8).
        // Match the original clock's 00:00–00:02 window, including startup/validity recovery.
        if(local_hour<7 || local_hour>22 || now%3600>2 || hour==last_hour)return false;
        last_hour=hour;
        return true;
    }
};
}
