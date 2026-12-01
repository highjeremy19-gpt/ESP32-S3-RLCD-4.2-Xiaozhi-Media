#include "power_status.h"
#include <assert.h>
#include <stdio.h>

static unsigned terminal;
static void shutdown_frame(unsigned state) { terminal = state; }

int main(void)
{
    assert(power_status_get() == 0);
    power_status_update(POWER_STATUS_ECO, POWER_STATUS_ECO);
    power_status_update(POWER_STATUS_PM_MASK, POWER_STATUS_LOW_FREQ);
    assert(power_status_get() == (POWER_STATUS_ECO | POWER_STATUS_LOW_FREQ));
    assert(power_status_mode(power_status_get()) == POWER_STATUS_LOW_FREQ);
    power_status_update(POWER_STATUS_PM_MASK, POWER_STATUS_LIGHT_READY);
    assert(!(power_status_get() & POWER_STATUS_LOW_FREQ));
    assert(power_status_get() & POWER_STATUS_ECO);
    assert(power_status_mode(power_status_get()) == POWER_STATUS_LIGHT_READY);
    power_status_set_shutdown_hook(shutdown_frame);
    power_status_prepare_shutdown(1);
    assert(terminal == POWER_STATUS_OFF_PENDING);
    assert(power_status_mode(power_status_get()) == POWER_STATUS_OFF_PENDING);
    power_status_update(POWER_STATUS_PM_MASK, POWER_STATUS_LOW_FREQ);
    assert(power_status_mode(power_status_get()) == POWER_STATUS_OFF_PENDING);
    power_status_prepare_shutdown(0); /* Hardware cut failed: deep-sleep fallback. */
    assert(terminal == POWER_STATUS_DEEP_PENDING);
    assert(power_status_mode(power_status_get()) == POWER_STATUS_DEEP_PENDING);
    for (unsigned state = 0; state < 64; ++state) {
        for (int slot = 0; slot < 2; ++slot) {
            const uint16_t *rows = power_status_icon(state, slot);
            if (rows) for (int y = 0; y < 12; ++y) assert(rows[y] < 4096);
        }
    }
    assert(power_status_icon(0, 0) == NULL);
    assert(power_status_icon(POWER_STATUS_ECO, 0));
    assert(power_status_icon(POWER_STATUS_LIGHT_READY, 1));
    assert(power_status_icon(POWER_STATUS_LIGHT_READY, 1) !=
           power_status_icon(POWER_STATUS_DEEP_PENDING, 1));
    puts("power status tests passed");
}
