#include "power_status.h"

static unsigned s_state;
static void (*s_shutdown_hook)(unsigned);

unsigned power_status_get(void)
{
    return __atomic_load_n(&s_state, __ATOMIC_RELAXED);
}

void power_status_update(unsigned mask, unsigned value)
{
    unsigned old = power_status_get();
    unsigned next;
    do {
        next = (old & ~mask) | (value & mask);
    } while (!__atomic_compare_exchange_n(&s_state, &old, next, 0,
                                         __ATOMIC_RELAXED, __ATOMIC_RELAXED));
}

void power_status_set_shutdown_hook(void (*hook)(unsigned))
{
    s_shutdown_hook = hook;
}

void power_status_prepare_shutdown(int hardware_cut)
{
    unsigned state = hardware_cut ? POWER_STATUS_OFF_PENDING : POWER_STATUS_DEEP_PENDING;
    power_status_update(POWER_STATUS_OFF_PENDING | POWER_STATUS_DEEP_PENDING, state);
    if (s_shutdown_hook) s_shutdown_hook(state);
}

void power_status_draw(unsigned state, int x, int y,
                       void (*pixel)(void *, int, int, bool), void *user)
{
    if (!pixel) return;
    for (int slot = 0; slot < 2; ++slot) {
        const uint16_t *rows = power_status_icon(state, slot);
        if (rows) for (int dy = 0; dy < 12; ++dy) for (int dx = 0; dx < 12; ++dx)
            if (rows[dy] & (1u << (11 - dx))) pixel(user, x + slot * 16 + dx, y + dy, true);
    }
}
