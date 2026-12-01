#pragma once
#include "audio_focus.h"
#include "radio_model.h"
#include "radio_transport.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *id;
    const char *name;
    const char *url;
    bool disabled; /* Omitted/false keeps older station definitions enabled. */
} radio_station_t;

typedef struct {
    /* Station strings are copied; callback context remains valid until reboot. */
    const radio_station_t *stations;
    size_t station_count;
    bool (*wifi_connected)(void *user); /* NULL uses wifi_manager. */
    void *user;
} radio_service_config_t;

typedef struct {
    radio_state_t state;
    bool requested;
    size_t station_index, station_count;
    uint32_t generation, version;
    uint32_t sleep_remaining_seconds, sleep_expirations;
    char station_id[64], station_name[96], url[1024], title[192];
    radio_format_t format;
    int bitrate_kbps, sample_rate;
    radio_stream_result_t error;
} radio_snapshot_t;

/* Main/internal-RAM task only, once per boot, after the shared audio player is
 * initialized. No automatic playback. This library does not register application
 * hooks or acquire OS Wi-Fi/power leases: its caller must supply those. */
esp_err_t radio_service_init(const radio_service_config_t *config);
esp_err_t radio_service_replace_stations(const radio_station_t *stations, size_t count);
bool radio_service_submit(radio_command_t command, size_t index);
bool radio_service_get_snapshot(radio_snapshot_t *out);
/* STOP/PAUSE bypass a full command queue and invalidate old PCM immediately.
 * Commands queued before them cannot subsequently restart playback. */
void radio_service_stop(void);
/* Volatile wall-clock countdown: 0 cancels, otherwise 15..120 minutes.
 * Survives pause, focus handoff and background playback; STOP clears it. */
bool radio_service_set_sleep_timer(unsigned minutes);

/* Synchronously cancel radio and acknowledge its software PCM flush before
 * returning a nonzero focus token. This does not guarantee zero I2S DMA tail.
 * The timeout bounds service waits; audio-player calls have their own lock waits.
 * On timeout, rolls back only this token and returns zero;
 * the caller MUST NOT start its own audio on failure. HTTP teardown is separate.
 * All other audio producers must participate before exposing radio in the UI. */
uint64_t radio_service_focus_acquire(audio_focus_owner_t owner, uint32_t timeout_ms);
bool radio_service_focus_release(audio_focus_owner_t owner, uint64_t token);

/* Permanently reject new play requests, stop and wait for session resources.
 * A timeout leaves cancellation active and cleanup continues in the controller.
 * The small controller remains resident; live worker stacks are never killed. */
bool radio_service_shutdown(uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
