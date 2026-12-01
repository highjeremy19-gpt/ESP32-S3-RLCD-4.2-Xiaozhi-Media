/* vibrator.c — 微雪 ESP32-S3-RLCD-4.2 无震动马达，保留空桩 */
#include "vibrator.h"
#include <stddef.h>

const vib_pattern_t VIB_PAT_TICK      = { NULL, 0, 1 };
const vib_pattern_t VIB_PAT_DOUBLE    = { NULL, 0, 1 };
const vib_pattern_t VIB_PAT_HEARTBEAT = { NULL, 0, 1 };
const vib_pattern_t VIB_PAT_SUCCESS   = { NULL, 0, 1 };
const vib_pattern_t VIB_PAT_ERROR     = { NULL, 0, 1 };
const vib_pattern_t VIB_PAT_SOS       = { NULL, 0, 1 };
const vib_pattern_t VIB_PAT_RAMP_UP   = { NULL, 0, 1 };
const vib_pattern_t VIB_PAT_RAMP_DOWN = { NULL, 0, 1 };
const vib_pattern_t VIB_PAT_ALARM     = { NULL, 0, 0 };
const vib_pattern_t VIB_PAT_CLICK     = { NULL, 0, 1 };

void vibrator_init(void) {}
void vibrator_set_enabled(bool en) { (void)en; }
void vibrator_set_ui_enabled(bool en) { (void)en; }
void vibrator_set_game_enabled(bool en) { (void)en; }
void vibrator_tap_ui(uint16_t ms, uint8_t strength) { (void)ms; (void)strength; }
void vibrator_tap_game(uint16_t ms, uint8_t strength) { (void)ms; (void)strength; }
void vibrator_set(uint8_t strength) { (void)strength; }
void vibrator_stop(void) {}
void vibrator_buzz(uint16_t ms) { (void)ms; }
void vibrator_tap(uint16_t ms, uint8_t strength) { (void)ms; (void)strength; }
void vibrator_play_pattern(const vib_pattern_t *pat) { (void)pat; }
void vibrator_stop_pattern(void) {}
bool vibrator_pattern_active(void) { return false; }
void vibrator_music_mode(bool en) { (void)en; }
bool vibrator_music_active(void) { return false; }
void vibrator_click(void) {}
void vibrator_set_reader_mute(bool mute) { (void)mute; }
bool vibrator_reader_muted(void) { return true; }
bool vibrator_ready(void) { return false; }
void vibrator_set_rich_hook(vib_rich_hook_t fn) { (void)fn; }
void vibrator_sem(vib_sem_t sem) { (void)sem; }
void vibrator_set_owner_haptic(bool on) { (void)on; }
