#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
struct ui_ctx;
#ifdef __cplusplus
extern "C" {
#endif
bool radio_app_init(void);
void radio_app_background_tick(void);
bool radio_app_active(void);
/* Shared 12-column meter, fixed UI region x=12,y=152,w=213,h=56.
 * Main UI task only; callers schedule draws at most every 333ms. */
void radio_app_meter_reset(uint32_t now);
bool radio_app_meter_sample(uint32_t now, bool playing, int sample);
void radio_app_meter_draw(struct ui_ctx *ctx);
void radio_app_meter_draw_plain(struct ui_ctx *ctx);
/* Main-task producers: music=1, engine=2, Lua=4. */
bool radio_app_audio_acquire(unsigned producer);
void radio_app_audio_release(unsigned producer);
bool radio_control_mcp(const char *action, const char *query, char *reply, size_t cap);
#ifdef __cplusplus
}
#endif
