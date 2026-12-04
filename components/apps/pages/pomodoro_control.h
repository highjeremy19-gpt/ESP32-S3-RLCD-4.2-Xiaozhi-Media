#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
// Called by the network worker. Success means the main task applied the command.
bool pomodoro_control(const char *action, uint32_t duration_seconds, char *reply, size_t cap);
// Main task only, including while the screensaver bypasses normal OS services.
void pomodoro_background_tick(void);
bool pomodoro_is_active(void);
#ifdef __cplusplus
}
#endif
