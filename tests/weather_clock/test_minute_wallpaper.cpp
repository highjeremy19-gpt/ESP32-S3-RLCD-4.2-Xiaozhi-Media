#include "weather_wallpaper_policy.h"
#include <cassert>
#include <cstdio>
using namespace weather_clock;
int main() {
    WallpaperRefresh s;
    s.observe(1000, 500, true, 60);
    assert(!s.due(1000));
    assert(!s.due(1000 + WallpaperRefresh::Period - 60001));
    assert(s.due(1000 + WallpaperRefresh::Period - 60000));
    // Re-entering must not postpone the existing deadline.
    s.observe(2000, 500, true, 61);
    assert(s.due(1000 + WallpaperRefresh::Period - 60000));
    s.failed(3000);
    assert(!s.due(3000 + WallpaperRefresh::Retry - 1));
    assert(s.due(3000 + WallpaperRefresh::Retry));
    s.failed(4000); s.failed(5000);
    assert(!s.due(5000 + WallpaperRefresh::Retry));
    assert(s.due(5000 + WallpaperRefresh::Period));
    s.observe(6000, 600, true, 0);
    assert(!s.due(6000 + WallpaperRefresh::Retry));
    assert(s.due(6000 + WallpaperRefresh::Period));
    WallpaperRefresh missing;
    missing.observe(100, 0, false, 0);
    assert(missing.due(100));
    missing.failed(100);
    missing.observe(101, 0, false, 0);
    assert(!missing.due(101));
    WallpaperRefresh wrap;
    wrap.observe(0xfffffff0u, 1, true, 0);
    assert(!wrap.due(20));
    assert(wrap.due(uint32_t(0xfffffff0u + WallpaperRefresh::Period)));
    WallpaperFrameGate gate;
    WallpaperFrame f{}; f.minute=100; f.session=1;
    assert(gate.draw(f)); assert(!gate.draw(f));
    f.minute++; assert(gate.draw(f)); assert(!gate.draw(f));
    f.minute--; assert(gate.draw(f)); // clock corrected backwards
    f.session++; assert(gate.draw(f)); // re-enter within same minute
    f.weather_at++; assert(gate.draw(f));
    f.time_valid=true; assert(gate.draw(f));
    f.battery=50; assert(gate.draw(f));
    std::puts("minute wallpaper policy: PASS");
}
