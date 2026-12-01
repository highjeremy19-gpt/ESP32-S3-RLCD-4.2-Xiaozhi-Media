#include "weather_power_policy.h"
#include <cassert>
#include <cstdio>
using namespace weather_clock;
int main() {
    assert(sensor_interval_ms(true, 5) == 900000);
    assert(sensor_interval_ms(true, 6) == 300000);
    assert(sensor_interval_ms(true, 21) == 300000);
    assert(sensor_interval_ms(true, 22) == 900000);
    assert(sensor_interval_ms(false, 0) == 300000);
    SensorSchedule s;
    assert(s.due(100, true, 12)); s.sampled(100);
    assert(!s.due(300099, true, 12));
    assert(s.due(300100, true, 12)); s.sampled(300100);
    assert(!s.due(600100, true, 22));
    assert(s.due(1200100, true, 22));
    /* Night -> day shortens the next wait; uint32 millisecond wrap is valid. */
    assert(s.due(600100, true, 6));
    s.sampled(0xfffffff0u);
    assert(!s.due(20, true, 12));
    assert(s.due(299984, true, 12));
    for(int i=0;i<int(Page::Count);++i) {
        Page p=Page(i);
        assert(page_shows_seconds(p) ==
               (p==Page::Weather || p==Page::Indoor || p==Page::Aggregate));
    }
    puts("weather power policy tests passed");
}
