#pragma once
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Policy, not measured CPU residency. LIGHT_READY never means asleep now. */
enum {
    POWER_STATUS_ECO = 1u << 0,
    POWER_STATUS_LOW_FREQ = 1u << 1,
    POWER_STATUS_LIGHT_READY = 1u << 2,
    POWER_STATUS_DEEP_PENDING = 1u << 3,
    POWER_STATUS_OFF_PENDING = 1u << 4,
    POWER_STATUS_PM_MASK = POWER_STATUS_LOW_FREQ | POWER_STATUS_LIGHT_READY
};
unsigned power_status_get(void);
void power_status_update(unsigned mask, unsigned value);
/* Install before shutdown on the UI path; hook paints before panel teardown. */
void power_status_set_shutdown_hook(void (*hook)(unsigned));
void power_status_prepare_shutdown(int hardware_cut);
/* Canvas callback keeps status graphics independent of the display driver. */
void power_status_draw(unsigned state, int x, int y,
                       void (*pixel)(void *, int, int, bool), void *user);

static inline unsigned power_status_mode(unsigned state)
{
    if (state & POWER_STATUS_OFF_PENDING) return POWER_STATUS_OFF_PENDING;
    if (state & POWER_STATUS_DEEP_PENDING) return POWER_STATUS_DEEP_PENDING;
    if (state & POWER_STATUS_LIGHT_READY) return POWER_STATUS_LIGHT_READY;
    return state & POWER_STATUS_LOW_FREQ;
}

/* 12x12, MSB at bit 11: leaf / chip with L / crescent / Z / power key. */
static inline const uint16_t *power_status_icon(unsigned state, int slot)
{
    static const uint16_t leaf[12] = {
        0x000,0x03e,0x0c2,0x102,0x224,0x248,0x290,0x120,0x0c0,0x100,0x200,0x000};
    static const uint16_t low[12] = {
        0x000,0x2a8,0x7fc,0x402,0xc83,0x482,0xc83,0x4f2,0xc03,0x7fc,0x2a8,0x000};
    static const uint16_t zzz[12] = {
        0x780,0x100,0x200,0x79f,0x002,0x004,0xfc8,0x09f,0x100,0x200,0x400,0xfc0};
    static const uint16_t deep[12] = {
        0x000,0x7fe,0x006,0x00c,0x018,0x030,0x060,0x0c0,0x180,0x300,0x7fe,0x000};
    static const uint16_t off[12] = {
        0x060,0x060,0x264,0x462,0x861,0x861,0x801,0x801,0x402,0x204,0x1f8,0x000};
    if (slot == 0) return (state & POWER_STATUS_ECO) ? leaf : 0;
    switch (power_status_mode(state)) {
        case POWER_STATUS_LOW_FREQ: return low;
        case POWER_STATUS_LIGHT_READY: return zzz;
        case POWER_STATUS_DEEP_PENDING: return deep;
        case POWER_STATUS_OFF_PENDING: return off;
        default: return 0;
    }
}
#ifdef __cplusplus
}
#endif
