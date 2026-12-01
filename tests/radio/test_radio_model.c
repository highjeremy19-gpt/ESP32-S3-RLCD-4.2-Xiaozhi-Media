#include "radio_model.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void begin_requires_ready_state_and_deadline(void) {
    radio_model_t m, before;
    radio_model_init(&m, 1);
    assert(radio_model_command(&m, RADIO_CMD_PLAY, 0));
    assert(!radio_model_ready(&m, false, true, 0));
    before = m;
    assert(radio_model_begin(&m, 500) == 0);
    assert(memcmp(&m, &before, sizeof(m)) == 0);
    assert(!radio_model_ready(&m, true, false, 501));
    before = m;
    assert(radio_model_begin(&m, 502) == 0);
    assert(memcmp(&m, &before, sizeof(m)) == 0);
    assert(radio_model_ready(&m, true, true, 503));
    uint32_t generation = radio_model_begin(&m, 503);
    assert(generation != 0);
    radio_model_failed(&m, generation, false, 600);
    assert(m.state == RADIO_STATE_BUFFERING && m.retry_at == 1600);
    before = m;
    assert(radio_model_begin(&m, 1599) == 0);
    assert(memcmp(&m, &before, sizeof(m)) == 0);
    assert(radio_model_begin(&m, 1600) > generation);
    assert(m.active && m.attempts == 2);
}

static void invalid_commands_preserve_state(void) {
    radio_model_t m;
    radio_model_init(&m, 2);
    assert(radio_model_command(&m, RADIO_CMD_PLAY_INDEX, 1));
    uint32_t generation = radio_model_begin(&m, 100);
    radio_model_playing(&m, generation, 101);
    assert(!radio_model_command(&m, (radio_command_t)-1, 0));
    assert(!radio_model_command(&m, (radio_command_t)99, 0));
    assert(!radio_model_command(&m, RADIO_CMD_PLAY_INDEX, 2));
    assert(m.station == 1 && m.generation == generation);
    assert(m.state == RADIO_STATE_PLAYING && m.requested && m.attempts == 1);
    radio_model_init(&m, 0);
    for (int command = RADIO_CMD_PLAY; command <= RADIO_CMD_PREV; ++command)
        assert(!radio_model_command(&m, (radio_command_t)command, 0));
    assert(m.generation == 1 && m.state == RADIO_STATE_STOPPED && !m.requested);
    assert(radio_model_command(&m, RADIO_CMD_PAUSE, 0));
    assert(radio_model_command(&m, RADIO_CMD_STOP, 0));
}

static void wifi_and_focus_cancel_sessions(void) {
    radio_model_t m;
    radio_model_init(&m, 1);
    assert(radio_model_command(&m, RADIO_CMD_PLAY, 0));
    uint32_t first = radio_model_begin(&m, 0);
    assert(radio_model_begin(&m, 0) == 0); /* One worker per active session. */
    assert(m.attempts == 1 && m.generation == first);
    radio_model_playing(&m, first, 1);
    assert(!radio_model_ready(&m, false, true, 2));
    uint32_t blocked = m.generation;
    assert(blocked > first && m.state == RADIO_STATE_WAIT_WIFI);
    for (unsigned i = 0; i < 5; ++i) {
        assert(!radio_model_ready(&m, false, true, 3 + i));
        assert(m.generation == blocked); /* Polling must not consume session IDs. */
    }
    radio_model_playing(&m, first, 8);
    radio_model_failed(&m, first, true, 9);
    assert(m.state == RADIO_STATE_WAIT_WIFI && m.generation == blocked);
    assert(radio_model_ready(&m, true, true, 10));
    assert(m.attempts == 0);
    uint32_t second = radio_model_begin(&m, 10);
    assert(second > blocked);
    assert(!radio_model_ready(&m, true, false, 11));
    assert(m.state == RADIO_STATE_SUSPENDED && m.generation > second);
    radio_model_playing(&m, second, 12);
    assert(m.state == RADIO_STATE_SUSPENDED);
    assert(radio_model_ready(&m, true, true, 13));
    uint32_t third = radio_model_begin(&m, 13);
    assert(third > second);
    assert(radio_model_command(&m, RADIO_CMD_STOP, 0));
    assert(m.generation > third);
    radio_model_playing(&m, third, 14);
    radio_model_failed(&m, third, false, 15);
    assert(!radio_model_ready(&m, true, true, 16));
    assert(m.state == RADIO_STATE_STOPPED && !m.requested);
    assert(radio_model_begin(&m, 17) == 0);
}

static void ended_session_cannot_publish_again(void) {
    radio_model_t m;
    radio_model_init(&m, 1);
    assert(radio_model_command(&m, RADIO_CMD_PLAY, 0));
    uint32_t generation = radio_model_begin(&m, 0);
    radio_model_failed(&m, generation, false, 100);
    assert(m.state == RADIO_STATE_BUFFERING && m.retry_at == 1100);
    radio_model_playing(&m, generation, 200);
    assert(m.state == RADIO_STATE_BUFFERING && !m.has_played);
    radio_model_failed(&m, generation, false, 500);
    assert(m.retry_at == 1100); /* Duplicate completion cannot postpone retries. */
    assert(!radio_model_ready(&m, true, true, 1099));
    assert(radio_model_ready(&m, true, true, 1100));
    generation = radio_model_begin(&m, 1100);
    radio_model_failed(&m, generation, true, 1101);
    radio_model_playing(&m, generation, 1102);
    assert(m.state == RADIO_STATE_ERROR && !m.has_played);
}

static void error_requires_explicit_play(void) {
    radio_model_t m;
    radio_model_init(&m, 1);
    assert(radio_model_command(&m, RADIO_CMD_PLAY, 0));
    uint32_t generation = radio_model_begin(&m, 0);
    radio_model_failed(&m, generation, true, 1);
    assert(m.state == RADIO_STATE_ERROR);
    assert(!radio_model_ready(&m, false, true, 2));
    assert(m.state == RADIO_STATE_ERROR);
    assert(!radio_model_ready(&m, true, false, 3));
    assert(m.state == RADIO_STATE_ERROR);
    assert(!radio_model_ready(&m, true, true, 4));
    assert(m.state == RADIO_STATE_ERROR);
    assert(radio_model_begin(&m, 4) == 0);
    assert(radio_model_command(&m, RADIO_CMD_PLAY, 0));
    assert(m.generation > generation && m.attempts == 0);
    assert(radio_model_ready(&m, true, true, 5));
}

static void stable_playback_resets_only_at_threshold(void) {
    radio_model_t m;
    radio_model_init(&m, 1);
    assert(radio_model_command(&m, RADIO_CMD_PLAY, 0));
    uint32_t generation = radio_model_begin(&m, 0);
    radio_model_playing(&m, generation, 100);
    radio_model_failed(&m, generation, false, 30099);
    assert(m.attempts == 1); /* 29,999 ms is still a short-lived stream. */
    assert(radio_model_ready(&m, true, true, 31099));
    generation = radio_model_begin(&m, 31099);
    assert(m.attempts == 2);
    radio_model_playing(&m, generation, 31100);
    radio_model_playing(&m, generation, 40000); /* Repeated PCM updates keep start. */
    assert(m.playing_since == 31100);
    radio_model_failed(&m, generation, false, 61100);
    assert(m.attempts == 0);
    assert(!radio_model_ready(&m, true, true, 62099));
    assert(radio_model_ready(&m, true, true, 62100));
    generation = radio_model_begin(&m, 62100);
    assert(m.attempts == 1);
    radio_model_failed(&m, generation, false, 62101);
    assert(m.attempts == 1); /* Old stable timestamp cannot reset a new failure. */
}

int main(void) {
    radio_model_t m;
    radio_model_init(&m, 3);
    assert(m.state == RADIO_STATE_STOPPED && !m.requested);
    assert(!radio_model_command(&m, RADIO_CMD_PLAY_INDEX, 3));
    assert(radio_model_command(&m, RADIO_CMD_PLAY_INDEX, 1));
    assert(!radio_model_ready(&m, false, true, 0));
    assert(m.state == RADIO_STATE_WAIT_WIFI);
    assert(radio_model_ready(&m, true, true, 0));
    uint32_t first = radio_model_begin(&m, 0);
    radio_model_playing(&m, first, 100);
    assert(m.state == RADIO_STATE_PLAYING);
    assert(radio_model_command(&m, RADIO_CMD_NEXT, 0) && m.station == 2);
    radio_model_failed(&m, first, false, 200);
    assert(m.state == RADIO_STATE_CONNECTING); /* Old worker cannot fail new station. */
    assert(radio_model_command(&m, RADIO_CMD_NEXT, 0) && m.station == 0);
    assert(radio_model_command(&m, RADIO_CMD_PREV, 0) && m.station == 2);
    assert(radio_model_ready(&m, true, true, 200));
    for (unsigned i = 1; i <= 3; ++i) {
        uint64_t now = i == 1 ? 200 : i == 2 ? 1300 : 3400;
        uint32_t generation = radio_model_begin(&m, now);
        assert(m.attempts == i);
        radio_model_playing(&m, generation, now + 1);
        radio_model_failed(&m, generation, false, now + 100);
        assert(!radio_model_ready(&m, true, true, now + 101));
    }
    assert(m.state == RADIO_STATE_ERROR);
    assert(radio_model_command(&m, RADIO_CMD_PLAY, 0));
    uint32_t current = radio_model_begin(&m, 4000);
    assert(!radio_model_ready(&m, true, false, 4100));
    assert(m.state == RADIO_STATE_SUSPENDED && m.generation != current);
    assert(radio_model_command(&m, RADIO_CMD_STOP, 0));
    assert(!radio_model_ready(&m, true, true, 4200));
    assert(m.state == RADIO_STATE_STOPPED); /* Releasing voice cannot undo stop. */
    assert(radio_model_command(&m, RADIO_CMD_PLAY, 0));
    current = radio_model_begin(&m, 5000);
    radio_model_playing(&m, current, 5100);
    radio_model_failed(&m, current, false, 35200);
    assert(m.attempts == 0); /* Only stable playback resets retry budget. */
    assert(radio_model_ready(&m, true, true, 36200));
    current = radio_model_begin(&m, 36200);
    radio_model_failed(&m, current, true, 36201);
    assert(m.state == RADIO_STATE_ERROR);
    assert(!radio_model_ready(&m, true, true, 40000));
    assert(radio_model_command(&m, RADIO_CMD_PAUSE, 0));
    assert(m.state == RADIO_STATE_PAUSED && !m.requested);
    radio_model_init(&m, 0);
    assert(!radio_model_command(&m, RADIO_CMD_PLAY, 0));
    invalid_commands_preserve_state();
    begin_requires_ready_state_and_deadline();
    wifi_and_focus_cancel_sessions();
    ended_session_cannot_publish_again();
    error_requires_explicit_play();
    stable_playback_resets_only_at_threshold();
    puts("radio model: selection, retry, stale events, Wi-Fi and focus PASS");
}
