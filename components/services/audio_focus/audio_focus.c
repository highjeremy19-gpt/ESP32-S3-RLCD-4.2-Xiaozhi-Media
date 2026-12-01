#include "audio_focus.h"

#include <string.h>

static bool blocking_owner(audio_focus_owner_t owner)
{
    return owner >= AUDIO_FOCUS_OTHER && owner <= AUDIO_FOCUS_ALARM;
}

void audio_focus_init(audio_focus_t *focus)
{
    memset(focus, 0, sizeof(*focus));
}

void audio_focus_set_radio_requested(audio_focus_t *focus, bool requested)
{
    focus->radio_requested = requested;
}

uint64_t audio_focus_acquire(audio_focus_t *focus, audio_focus_owner_t owner)
{
    if (!blocking_owner(owner) || focus->last_token == UINT64_MAX) return 0;
    uint64_t token = ++focus->last_token;
    focus->sessions[owner - AUDIO_FOCUS_OTHER] = token;
    return token;
}

bool audio_focus_release(audio_focus_t *focus, audio_focus_owner_t owner,
                         uint64_t token)
{
    if (!blocking_owner(owner) || token == 0) return false;
    uint64_t *active = &focus->sessions[owner - AUDIO_FOCUS_OTHER];
    if (*active != token) return false;
    *active = 0;
    return true;
}

audio_focus_owner_t audio_focus_current_owner(const audio_focus_t *focus)
{
    for (int owner = AUDIO_FOCUS_ALARM; owner >= AUDIO_FOCUS_OTHER; --owner) {
        if (focus->sessions[owner - AUDIO_FOCUS_OTHER] != 0)
            return (audio_focus_owner_t)owner;
    }
    return focus->radio_requested ? AUDIO_FOCUS_RADIO : AUDIO_FOCUS_NONE;
}

bool audio_focus_radio_can_play(const audio_focus_t *focus)
{
    return audio_focus_current_owner(focus) == AUDIO_FOCUS_RADIO;
}
