#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "power_status.h"

typedef struct {
    uint32_t session;
    bool sleep_allowed;
    bool low_seen;
} wp_pm_indicator_t;

/* L records an observed low frequency in this sleep-permission phase,
 * not the instantaneous frequency or proof of actual sleep residency. */
static inline unsigned wp_pm_indicator(wp_pm_indicator_t *state, uint32_t session,
                                       bool sleep_allowed, unsigned cpu_mhz)
{
    if (state->session != session || state->sleep_allowed != sleep_allowed) {
        state->session = session;
        state->sleep_allowed = sleep_allowed;
        state->low_seen = false;
        if (sleep_allowed) return POWER_STATUS_LIGHT_READY;
    }
    if (!sleep_allowed)
        return cpu_mhz <= 80 ? POWER_STATUS_LOW_FREQ : 0;
    if (cpu_mhz <= 80) state->low_seen = true;
    return state->low_seen ? POWER_STATUS_LOW_FREQ : POWER_STATUS_LIGHT_READY;
}
