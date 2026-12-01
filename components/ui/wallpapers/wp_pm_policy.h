#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int max_mhz;
    int min_mhz;
    bool light_sleep;
} wp_pm_policy_t;

/* Keep CPU headroom: CPU_FREQ_MAX locks must work during wallpaper requests. */
static inline wp_pm_policy_t wp_pm_policy(bool wallpaper, int mode, bool usb,
                                         bool usb_gone_confirmed, bool latency_busy,
                                         int64_t uptime_ms)
{
    bool allow = mode > 0 ||
                 (wallpaper && mode < 0 && !usb && usb_gone_confirmed);
    wp_pm_policy_t policy = {240, 80, allow && mode != 0 &&
                            !latency_busy && uptime_ms >= 60000};
    return policy;
}
