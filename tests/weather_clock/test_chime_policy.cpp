#include "weather_chime.h"
#include <cassert>
#include <cstdint>

int main() {
    // 2026-11-28 00:00 UTC = 08:00 Beijing.
    constexpr int64_t day = 1795824000;
    for (int hour=0;hour<24;++hour) {
        weather_clock::ChimeClock clock;
        int64_t at=day+(hour-8)*3600;
        assert(clock.due(at,true,true)==(hour>=7 && hour<=22));
        assert(!clock.due(at+1,true,true));
        assert(!clock.due(at+2,true,true));
    }
    weather_clock::ChimeClock delayed;
    assert(delayed.due(day+2,true,true)); // Validity/startup arrives within original window.
    assert(!delayed.due(day+2,true,true));
    weather_clock::ChimeClock late;
    assert(!late.due(day+3,true,true));
    assert(late.due(day+3600,true,true));
    assert(late.due(day-86400,true,true)); // Correcting a wrong future date must not block chimes.
    weather_clock::ChimeClock toggled;
    assert(!toggled.due(day,false,true));
    assert(!toggled.due(day,true,false));
    assert(toggled.due(day+1,true,true));
    assert(!toggled.due(day+1,true,true));
    assert(toggled.due(day+86400,true,true));
}
