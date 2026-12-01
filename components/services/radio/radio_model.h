#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    RADIO_STATE_STOPPED, RADIO_STATE_CONNECTING, RADIO_STATE_BUFFERING,
    RADIO_STATE_PLAYING, RADIO_STATE_PAUSED, RADIO_STATE_SUSPENDED,
    RADIO_STATE_WAIT_WIFI, RADIO_STATE_ERROR,
} radio_state_t;

typedef enum {
    RADIO_CMD_PLAY, RADIO_CMD_PLAY_INDEX, RADIO_CMD_NEXT, RADIO_CMD_PREV,
    RADIO_CMD_PAUSE, RADIO_CMD_STOP,
} radio_command_t;

/* Pure, single-writer policy. A generation identifies a playback session,
 * never a list position or task handle. Time is monotonic milliseconds. */
typedef struct {
    radio_state_t state;
    bool requested;
    size_t station, count;
    uint32_t generation;
    unsigned attempts;
    uint64_t retry_at, playing_since;
    bool has_played, active;
} radio_model_t;

void radio_model_init(radio_model_t *m, size_t stations);
bool radio_model_command(radio_model_t *m, radio_command_t command, size_t index);
bool radio_model_ready(radio_model_t *m, bool wifi, bool focus, uint64_t now);
uint32_t radio_model_begin(radio_model_t *m, uint64_t now);
void radio_model_playing(radio_model_t *m, uint32_t generation, uint64_t now);
void radio_model_failed(radio_model_t *m, uint32_t generation, bool permanent,
                        uint64_t now);
