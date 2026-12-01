#pragma once
#include "os.h"
#ifdef __cplusplus
extern "C" {
#endif
void home_desktop_register(void);
void home_desktop_enter(ui_ctx_t *ctx);
void home_desktop_leave(ui_ctx_t *ctx);
void home_desktop_open_listen(ui_ctx_t *ctx);
bool home_desktop_active(void);
bool home_desktop_locked(void);
void xiaozhi_screensaver_tick(ui_ctx_t *ctx);
#ifdef __cplusplus
}
#endif
