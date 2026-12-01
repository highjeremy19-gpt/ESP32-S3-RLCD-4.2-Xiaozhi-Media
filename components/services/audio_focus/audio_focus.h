#ifndef LINTOS_AUDIO_FOCUS_H
#define LINTOS_AUDIO_FOCUS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AUDIO_FOCUS_NONE = 0,
    AUDIO_FOCUS_RADIO,
    AUDIO_FOCUS_OTHER,
    AUDIO_FOCUS_VOICE,
    AUDIO_FOCUS_ALARM,
} audio_focus_owner_t;

/* Small policy object: no tasks, locks, hardware access, or automatic playback.
 * All calls for an object must be serialized by its owning service.
 * Zero-initialization is equivalent to audio_focus_init(). */
typedef struct {
    bool radio_requested;
    uint64_t last_token;
    uint64_t sessions[3]; /* OTHER, VOICE, ALARM */
} audio_focus_t;

void audio_focus_init(audio_focus_t *focus);
void audio_focus_set_radio_requested(audio_focus_t *focus, bool requested);

/* One current session per blocking owner. Re-acquiring the same owner replaces
 * its session; this is not a nesting counter. An old release cannot end the new
 * session. Returns zero for an invalid owner or exhausted token space, without
 * changing active sessions. RADIO is controlled by the requested flag above. */
uint64_t audio_focus_acquire(audio_focus_t *focus, audio_focus_owner_t owner);
bool audio_focus_release(audio_focus_t *focus, audio_focus_owner_t owner,
                         uint64_t token);

/* ALARM > VOICE > OTHER > RADIO. Every unreleased blocking session suspends
 * radio, even if it is currently covered by a higher-priority session.
 * Clearing radio_requested (user pause/stop) prevents release from restoring it.
 * The caller still must cancel/drain audio before granting hardware access. */
audio_focus_owner_t audio_focus_current_owner(const audio_focus_t *focus);
bool audio_focus_radio_can_play(const audio_focus_t *focus);

#ifdef __cplusplus
}
#endif
#endif
