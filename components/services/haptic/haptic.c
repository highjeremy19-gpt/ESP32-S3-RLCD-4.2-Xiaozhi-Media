/* haptic.c — 微雪 ESP32-S3-RLCD-4.2 无震动马达，保留空桩 */
#include "haptic.h"
#include <stddef.h>

void haptic_init(void) {}
bool haptic_set_backend(const haptic_backend_t *b) { (void)b; return false; }
const haptic_backend_t *haptic_backend(void) { return NULL; }
bool haptic_ready(void) { return false; }
bool haptic_play(const char *name, haptic_reject_t *why) {
    (void)name; if (why) *why = HAPTIC_REJECT_NO_BACKEND; return false;
}
bool haptic_sequence(const haptic_seg_t *segs, int n, haptic_reject_t *why) {
    (void)segs; (void)n; if (why) *why = HAPTIC_REJECT_NO_BACKEND; return false;
}
void haptic_stop(void) {}
bool haptic_active(void) { return false; }
uint8_t haptic_active_priority(void) { return 0; }
void haptic_set_rich(bool on) { (void)on; }
bool haptic_rich_enabled(void) { return false; }
int  haptic_effect_count(void) { return 0; }
const haptic_fx_t *haptic_effect_at(int i) { (void)i; return NULL; }
const haptic_fx_t *haptic_effect_find(const char *name) { (void)name; return NULL; }
const char *haptic_reject_name(haptic_reject_t why) { (void)why; return "disabled"; }
void haptic_reset_app(void) {}
