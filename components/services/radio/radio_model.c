#include "radio_model.h"
#include <string.h>

void radio_model_init(radio_model_t *m, size_t stations) {
    memset(m, 0, sizeof(*m));
    m->count = stations;
    m->generation = 1;
}

bool radio_model_command(radio_model_t *m, radio_command_t command, size_t index) {
    if (command < RADIO_CMD_PLAY || command > RADIO_CMD_STOP) return false;
    if ((command <= RADIO_CMD_PREV && !m->count) ||
        (command == RADIO_CMD_PLAY_INDEX && index >= m->count)) return false;
    if (command == RADIO_CMD_PLAY_INDEX) m->station = index;
    if (command == RADIO_CMD_NEXT) m->station = (m->station + 1) % m->count;
    if (command == RADIO_CMD_PREV) m->station = (m->station + m->count - 1) % m->count;
    ++m->generation;
    m->attempts = 0;
    m->retry_at = 0;
    m->has_played = false;
    m->active = false;
    m->requested = command != RADIO_CMD_PAUSE && command != RADIO_CMD_STOP;
    m->state = m->requested ? RADIO_STATE_CONNECTING :
        command == RADIO_CMD_PAUSE ? RADIO_STATE_PAUSED : RADIO_STATE_STOPPED;
    return true;
}

bool radio_model_ready(radio_model_t *m, bool wifi, bool focus, uint64_t now) {
    if (!m->requested) return false;
    if (m->state == RADIO_STATE_ERROR) return false;
    radio_state_t blocked = !focus ? RADIO_STATE_SUSPENDED : RADIO_STATE_WAIT_WIFI;
    if (!focus || !wifi) {
        if (m->state != blocked) {
            ++m->generation;
            m->active = false;
            m->state = blocked;
        }
        return false;
    }
    if (m->state == RADIO_STATE_SUSPENDED || m->state == RADIO_STATE_WAIT_WIFI) {
        m->state = RADIO_STATE_CONNECTING;
        m->attempts = 0;
        m->retry_at = 0;
    }
    return m->state != RADIO_STATE_ERROR && now >= m->retry_at;
}

uint32_t radio_model_begin(radio_model_t *m, uint64_t now) {
    if (!m->requested || m->active ||
        (m->state != RADIO_STATE_CONNECTING && m->state != RADIO_STATE_BUFFERING) ||
        now < m->retry_at) return 0;
    ++m->attempts;
    ++m->generation;
    m->has_played = false;
    m->active = true;
    m->state = RADIO_STATE_CONNECTING;
    return m->generation;
}

void radio_model_playing(radio_model_t *m, uint32_t generation, uint64_t now) {
    if (m->generation != generation || !m->requested || !m->active) return;
    if (!m->has_played) { m->playing_since = now; m->has_played = true; }
    m->state = RADIO_STATE_PLAYING;
}

void radio_model_failed(radio_model_t *m, uint32_t generation, bool permanent,
                        uint64_t now) {
    if (m->generation != generation || !m->requested || !m->active) return;
    m->active = false;
    if (m->has_played && now - m->playing_since >= 30000) m->attempts = 0;
    m->has_played = false;
    if (permanent || m->attempts >= 3) { m->state = RADIO_STATE_ERROR; return; }
    m->state = RADIO_STATE_BUFFERING;
    m->retry_at = now + (m->attempts >= 2 ? 2000 : 1000);
}
