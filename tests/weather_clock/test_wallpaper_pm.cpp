#include "wp_pm_policy.h"
#include "wp_pm_indicator.h"
#include <cassert>
#include <cstdio>

int main()
{
    wp_pm_indicator_t icon = {0, false, false};
    // Each wallpaper session first announces permission, even if already at 80 MHz.
    assert(wp_pm_indicator(&icon, 1, true, 80) == POWER_STATUS_LIGHT_READY);
    assert(wp_pm_indicator(&icon, 1, true, 240) == POWER_STATUS_LIGHT_READY);
    assert(wp_pm_indicator(&icon, 1, true, 80) == POWER_STATUS_LOW_FREQ);
    // A render/network burst must not erase the observed low-frequency state.
    assert(wp_pm_indicator(&icon, 1, true, 240) == POWER_STATUS_LOW_FREQ);
    assert(wp_pm_indicator(&icon, 2, true, 80) == POWER_STATUS_LIGHT_READY);
    assert(wp_pm_indicator(&icon, 2, true, 160) == POWER_STATUS_LIGHT_READY);
    // Revoking sleep permission clears the observation; re-enabling starts anew.
    assert(wp_pm_indicator(&icon, 2, false, 240) == 0);
    assert(wp_pm_indicator(&icon, 2, false, 80) == POWER_STATUS_LOW_FREQ);
    assert(wp_pm_indicator(&icon, 2, true, 80) == POWER_STATUS_LIGHT_READY);
    assert(wp_pm_indicator(&icon, 2, true, 40) == POWER_STATUS_LOW_FREQ);
    // A wallpaper may sleep on battery, with headroom for TLS CPU locks.
    auto pm = wp_pm_policy(true, -1, false, true, false, 61000);
    assert(pm.max_mhz == 240 && pm.min_mhz == 80 && pm.light_sleep);
    assert(!wp_pm_policy(true, -1, true, false, false, 61000).light_sleep);
    assert(!wp_pm_policy(true, -1, false, false, false, 61000).light_sleep);
    assert(!wp_pm_policy(true, -1, false, true, false, 59999).light_sleep);
    assert(!wp_pm_policy(true, 0, false, true, false, 61000).light_sleep);
    assert(!wp_pm_policy(true, -1, false, true, true, 61000).light_sleep);
    // Restore the desktop to the serial-safe policy on leaving wallpaper.
    assert(!wp_pm_policy(false, -1, false, true, false, 61000).light_sleep);
    assert(wp_pm_policy(false, 1, false, true, false, 61000).light_sleep);
    std::puts("wallpaper PM policy: PASS");
}
