#include "radio_service.h"
#include "radio_codec.h"
#include "audio_player.h"
#include "wifi_manager.h"
#include "svc_nvs.h"

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RADIO_BUFFER_BYTES (128 * 1024)
#define RADIO_PREBUFFER_BYTES (32 * 1024)
#define RADIO_PREBUFFER_MAX_MS 4000
#define RADIO_COMMANDS 16

typedef struct {
    radio_command_t command;
    size_t index;
    uint64_t order;
} queued_command_t;

typedef struct {
    uint32_t generation;
    char *url;
    StreamBufferHandle_t stream;
    StaticStreamBuffer_t stream_control;
    uint8_t *storage;
    atomic_bool cancelled, fetch_done, decode_done;
    atomic_bool reset_requested;
    atomic_int format, fetch_result, decode_result;
    int pcm_rate; /* Decode task only. */
    size_t fade_position;
    bool was_muted;
    int16_t fade_pcm[512];
} radio_session_t;

static SemaphoreHandle_t s_state_lock, s_output_lock;
static QueueHandle_t s_commands;
static radio_service_config_t s_config;

static char *copy_string(const char *text)
{
    size_t n=strlen(text)+1; char *out=malloc(n);
    if(out) memcpy(out,text,n);
    return out;
}

static void free_stations(const radio_station_t *stations, size_t count)
{
    if (!stations) return;
    for (size_t i=0; i<count; ++i) {
        free((void *)stations[i].id); free((void *)stations[i].name); free((void *)stations[i].url);
    }
    free((void *)stations);
}

static radio_station_t *copy_stations(const radio_station_t *stations, size_t count)
{
    if (!stations || !count || count > 128) return NULL;
    radio_station_t *copy = calloc(count, sizeof(*copy));
    if (!copy) return NULL;
    bool any_enabled=false;
    for (size_t i=0; i<count; ++i) {
        if (!stations[i].id || !stations[i].id[0] || strlen(stations[i].id)>=64 ||
            !stations[i].name || !stations[i].name[0] || strlen(stations[i].name)>=96 ||
            !radio_transport_url_valid(stations[i].url) || strlen(stations[i].url)>=1024) goto fail;
        for (size_t j=0; j<i; ++j) if (!strcmp(stations[j].id, stations[i].id)) goto fail;
        copy[i].id=copy_string(stations[i].id); copy[i].name=copy_string(stations[i].name);
        copy[i].url=copy_string(stations[i].url);
        copy[i].disabled=stations[i].disabled;
        any_enabled=any_enabled||!copy[i].disabled;
        if (!copy[i].id || !copy[i].name || !copy[i].url) goto fail;
    }
    if(!any_enabled)goto fail;
    return copy;
fail:
    free_stations(copy, count); return NULL;
}
static radio_model_t s_model;
static audio_focus_t s_focus;
static radio_snapshot_t s_snapshot;
static radio_session_t *s_session;
static uint64_t s_order, s_cancel_order;
static uint64_t s_flush_revision, s_flushed_revision;
static bool s_shutdown, s_output_owned, s_retiring;
static char s_remembered_id[64],s_pending_id[64];
static uint64_t s_remember_after;
static uint64_t s_sleep_deadline;

static uint64_t now_ms(void) { return (uint64_t)esp_timer_get_time() / 1000; }
static void lock(void) { xSemaphoreTake(s_state_lock, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_state_lock); }

static void restore_selection(void)
{
    nvs_handle_t handle;char id[64]="";size_t length=sizeof(id);
    if(svc_nvs_open("radio",NVS_READONLY,&handle)==ESP_OK){
        if(svc_nvs_get_str(handle,"last_station_id",id,&length)!=ESP_OK)id[0]=0;
        svc_nvs_close(handle);
    }
    for(size_t i=0;i<s_config.station_count;++i)
        if(!s_config.stations[i].disabled){s_model.station=i;break;}
    for(size_t i=0;i<s_config.station_count;++i)
        if(!s_config.stations[i].disabled && !strcmp(id,s_config.stations[i].id)){s_model.station=i;break;}
    snprintf(s_remembered_id,sizeof(s_remembered_id),"%s",id);
    s_pending_id[0]=0;s_remember_after=0;
}

/* Controller only, outside service/output locks. Coalesce rapid selections;
 * an unsuccessful NVS write retries after another two seconds. */
static void remember_selection(const char *id)
{
    if(strcmp(id,s_pending_id)){
        snprintf(s_pending_id,sizeof(s_pending_id),"%s",id);s_remember_after=now_ms()+2000;
    }
    if(!strcmp(s_pending_id,s_remembered_id)||now_ms()<s_remember_after)return;
    nvs_handle_t handle;esp_err_t err=svc_nvs_open("radio",NVS_READWRITE,&handle);
    if(err==ESP_OK){
        err=svc_nvs_set_str(handle,"last_station_id",s_pending_id);
        if(err==ESP_OK)err=svc_nvs_commit(handle);
        svc_nvs_close(handle);
    }
    if(err==ESP_OK)snprintf(s_remembered_id,sizeof(s_remembered_id),"%s",s_pending_id);
    s_remember_after=now_ms()+2000;
}

static bool wifi_connected(void)
{
    return s_config.wifi_connected ? s_config.wifi_connected(s_config.user) :
                                    wifi_manager_is_connected();
}

/* State mutex held. Model, focus, snapshot, and active session are one domain. */
static bool current_locked(const radio_session_t *session)
{
    return session == s_session && s_model.generation == session->generation &&
           !atomic_load(&session->cancelled);
}

static void publish_locked(void)
{
    if (s_snapshot.state != s_model.state || s_snapshot.requested != s_model.requested ||
        s_snapshot.generation != s_model.generation ||
        s_snapshot.station_index != s_model.station) {
        ++s_snapshot.version;
    }
    s_snapshot.state = s_model.state;
    s_snapshot.requested = s_model.requested;
    s_snapshot.generation = s_model.generation;
    s_snapshot.station_index = s_model.station;
    s_snapshot.station_count = s_model.count;
    const radio_station_t *station = &s_config.stations[s_model.station];
    snprintf(s_snapshot.station_id, sizeof(s_snapshot.station_id), "%s", station->id);
    snprintf(s_snapshot.station_name, sizeof(s_snapshot.station_name), "%s", station->name);
    snprintf(s_snapshot.url, sizeof(s_snapshot.url), "%s", station->url);
}

static void cancel_locked(void)
{
    if (s_session) atomic_store(&s_session->cancelled, true);
}

static uint64_t request_flush_locked(void) { return ++s_flush_revision; }

/* Never acquire the state mutex while this mutex is held. It serializes the
 * cancellation/flush barrier with check+feed, including partially written PCM. */
static bool stop_output(uint32_t timeout_ms)
{
    uint64_t deadline = now_ms() + timeout_ms;
    if (xSemaphoreTake(s_output_lock, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) return false;
    if (s_output_owned) {
        (void)audio_player_fade_out_pcm(timeout_ms>40?40:timeout_ms);
        audio_player_flush_pcm();
        while (!audio_player_pcm_drained()) {
            if (now_ms() >= deadline) {
                xSemaphoreGive(s_output_lock);
                return false;
            }
            vTaskDelay(1);
        }
        s_output_owned = false;
    }
    xSemaphoreGive(s_output_lock);
    return true;
}

/* A failed barrier persists across controller iterations. A newer request must
 * not be acknowledged by an older flush, and no new session starts in between. */
static bool flush_revision(uint64_t revision, uint32_t timeout_ms)
{
    if (!stop_output(timeout_ms)) return false;
    lock();
    if (revision > s_flushed_revision) s_flushed_revision = revision;
    unlock();
    return true;
}

static bool transport_cancelled(void *ctx)
{
    return atomic_load(&((radio_session_t *)ctx)->cancelled);
}

static void transport_info(void *ctx, radio_format_t format, int bitrate)
{
    /* ICY's advertised rate is not a measured average. Only decoded audio
     * updates the displayed bitrate; HLS refreshes must not overwrite it. */
    (void)bitrate;
    radio_session_t *session = ctx;
    atomic_store(&session->format, format);
    lock();
    if (current_locked(session)) {
        bool first=s_snapshot.format==RADIO_FORMAT_UNKNOWN;
        bool changed=s_snapshot.format!=format;
        s_snapshot.format = format;
        if(first)s_model.state = RADIO_STATE_BUFFERING;
        if(changed)++s_snapshot.version;
        publish_locked();
    }
    unlock();
}

static void transport_title(void *ctx, const char *title)
{
    radio_session_t *session = ctx;
    lock();
    if (current_locked(session)) {
        snprintf(s_snapshot.title, sizeof(s_snapshot.title), "%s", title);
        ++s_snapshot.version;
    }
    unlock();
}

static bool transport_audio(void *ctx, const uint8_t *bytes, size_t length)
{
    radio_session_t *session = ctx;
    size_t offset = 0;
    while (offset < length) {
        if (atomic_load(&session->cancelled)) return false;
        offset += xStreamBufferSend(session->stream, bytes + offset, length - offset,
                                    pdMS_TO_TICKS(20));
    }
    return true;
}

static bool transport_discontinuity(void *ctx)
{
    radio_session_t *session=ctx;
    atomic_store(&session->reset_requested,true);
    uint64_t deadline=now_ms()+2000;
    /* No bytes from the next segment enter the single-producer stream until
     * the decoder has discarded old pending bytes and acknowledged its reset. */
    while(atomic_load(&session->reset_requested)) {
        if(atomic_load(&session->cancelled)||now_ms()>=deadline)return false;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    return !atomic_load(&session->cancelled);
}

static void fetch_task(void *ctx)
{
    radio_session_t *session = ctx;
    const radio_transport_callbacks_t callbacks = {
        .cancelled = transport_cancelled, .info = transport_info,
        .audio = transport_audio, .title = transport_title,
        .discontinuity = transport_discontinuity,
    };
    radio_stream_result_t result = radio_transport_run(session->url, &callbacks, session);
    atomic_store(&session->fetch_result, result);
    /* No further session accesses after publishing done. Stack/TCB are dynamic
     * WithCaps allocations and must use their matching cooperative deletion. */
    atomic_store(&session->fetch_done, true);
    vTaskDeleteWithCaps(NULL);
}

static bool decoded_pcm(void *ctx, const int16_t *pcm, size_t frames, int rate, int bitrate)
{
    radio_session_t *session = ctx;
    size_t offset = 0;
    uint64_t progress_at = now_ms();
    if (session->pcm_rate && session->pcm_rate != rate) {
        if(!stop_output(250))return false;
        session->fade_position=0;
    }
    session->pcm_rate = rate;
    while (offset < frames) {
        if (atomic_load(&session->cancelled)) return false;
        if (xSemaphoreTake(s_output_lock, pdMS_TO_TICKS(20)) != pdTRUE) continue;
        if (atomic_load(&session->cancelled)) {
            xSemaphoreGive(s_output_lock);
            return false;
        }
        /* A system mute drops data rather than stalling the compressed pipeline.
         * The audio player remains the authority for output volume and mute. */
        bool muted = audio_player_is_muted();
        if(session->was_muted&&!muted)session->fade_position=0;
        session->was_muted=muted;
        size_t block=frames-offset;
        if(block>256)block=256;
        size_t ramp_frames=(size_t)rate/50; /* 20 ms stereo ramp, volume unchanged. */
        const int16_t *source=pcm+offset*2;
        if(!muted&&session->fade_position<ramp_frames) {
            for(size_t i=0;i<block;++i){
                size_t pos=session->fade_position+i;
                if(pos>=ramp_frames)pos=ramp_frames;
                session->fade_pcm[2*i]=(int16_t)((int32_t)source[2*i]*(int32_t)pos/(int32_t)ramp_frames);
                session->fade_pcm[2*i+1]=(int16_t)((int32_t)source[2*i+1]*(int32_t)pos/(int32_t)ramp_frames);
            }
            source=session->fade_pcm;
        }
        size_t wrote = muted ? frames - offset :
            audio_player_feed_pcm(source, block, rate);
        if(!muted)session->fade_position+=wrote;
        if (wrote && !muted) s_output_owned = true;
        xSemaphoreGive(s_output_lock);
        if (wrote) {
            offset += wrote;
            progress_at = now_ms();
        } else {
            if (now_ms() - progress_at >= 2000) return false;
            vTaskDelay(1);
        }
    }
    lock();
    if (current_locked(session)) {
        radio_model_playing(&s_model, session->generation, now_ms());
        if (s_snapshot.sample_rate != rate ||
            (bitrate > 0 && s_snapshot.bitrate_kbps != bitrate)) ++s_snapshot.version;
        s_snapshot.sample_rate = rate;
        if (bitrate > 0) s_snapshot.bitrate_kbps = bitrate;
        publish_locked();
    }
    unlock();
    return !atomic_load(&session->cancelled);
}

static void decode_task(void *ctx)
{
    radio_session_t *session = ctx;
    radio_codec_t *codec = NULL;
    radio_stream_result_t result = RADIO_STREAM_OK;
    radio_format_t codec_format = RADIO_FORMAT_UNKNOWN;
    bool priming = false;
    uint64_t prime_since = 0;
    uint8_t bytes[2048];
    while (!atomic_load(&session->cancelled)) {
        if(atomic_load(&session->reset_requested)) {
            /* A discontinuity starts a new timeline. Discard the old buffered
             * timeline instead of waiting up to 16+ seconds for live playback
             * to catch up. The producer is paused at the boundary. */
            while(xStreamBufferReceive(session->stream,bytes,sizeof(bytes),0)) {
                if(atomic_load(&session->cancelled))break;
            }
            radio_codec_close(codec);codec=NULL;
            codec_format=RADIO_FORMAT_UNKNOWN;priming=false;
            if(!stop_output(250)){result=RADIO_STREAM_NETWORK;break;}
            session->pcm_rate=0;session->fade_position=0;
            lock();
            if(current_locked(session)){
                s_model.state=RADIO_STATE_BUFFERING;
                publish_locked();
            }
            unlock();
            atomic_store(&session->reset_requested,false);
        }
        if (!codec) {
            radio_format_t format = atomic_load(&session->format);
            if (format == RADIO_FORMAT_UNKNOWN) {
                if (atomic_load(&session->fetch_done)) break;
                vTaskDelay(1);
                continue;
            }
            codec = radio_codec_open(format);
            if (!codec) { result = RADIO_STREAM_DECODE; break; }
            codec_format = format;
            if (format == RADIO_FORMAT_MP3 || format == RADIO_FORMAT_AAC) {
                /* Real-time elementary streams arrive at 1x speed. Build a ~2s
                 * cushion before decoding so normal network/TLS jitter does not
                 * drain the PCM ring and flap PLAYING <-> BUFFERING. */
                priming = true;
                prime_since = now_ms();
            }
        }
        if (priming) {
            size_t avail = xStreamBufferBytesAvailable(session->stream);
            if (avail >= RADIO_PREBUFFER_BYTES || atomic_load(&session->fetch_done) ||
                now_ms() - prime_since >= RADIO_PREBUFFER_MAX_MS) {
                priming = false;
            } else {
                vTaskDelay(pdMS_TO_TICKS(10));
                continue;
            }
        }
        size_t length = xStreamBufferReceive(session->stream, bytes, sizeof(bytes),
                                             pdMS_TO_TICKS(20));
        if (length) {
            result = radio_codec_feed(codec, bytes, length, decoded_pcm, session);
            if (result != RADIO_STREAM_OK) {
                if (result == RADIO_STREAM_CANCELLED && !atomic_load(&session->cancelled))
                    result = RADIO_STREAM_DECODE;
                break;
            }
        } else if (atomic_load(&session->fetch_done)) break;
        else if (audio_player_pcm_drained()) {
            /* A short network gap is only audible once queued PCM is gone.
             * Only transition once; repeated empty reads must not churn UI. */
            bool entered_buffering = false;
            lock();
            if (current_locked(session) && s_model.has_played &&
                s_model.state == RADIO_STATE_PLAYING) {
                s_model.state = RADIO_STATE_BUFFERING;
                publish_locked();
                entered_buffering = true;
            }
            unlock();
            if (entered_buffering &&
                (codec_format == RADIO_FORMAT_MP3 || codec_format == RADIO_FORMAT_AAC)) {
                priming = true;
                prime_since = now_ms();
            }
        }
    }
    radio_codec_close(codec);
    atomic_store(&session->decode_result, result);
    if (result != RADIO_STREAM_OK) atomic_store(&session->cancelled, true);
    atomic_store(&session->decode_done, true);
    vTaskDeleteWithCaps(NULL);
}

static void free_session(radio_session_t *session)
{
    if (session->stream) vStreamBufferDelete(session->stream);
    heap_caps_free(session->storage);
    free(session->url);
    heap_caps_free(session);
}

static radio_session_t *new_session(uint32_t generation, const char *url)
{
    radio_session_t *session = heap_caps_calloc(1, sizeof(*session),
        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!session) return NULL;
    session->generation = generation;
    session->url = copy_string(url);
    if (!session->url) { free_session(session); return NULL; }
    atomic_init(&session->cancelled, false);
    atomic_init(&session->fetch_done, false);
    atomic_init(&session->decode_done, false);
    atomic_init(&session->reset_requested, false);
    atomic_init(&session->format, RADIO_FORMAT_UNKNOWN);
    atomic_init(&session->fetch_result, RADIO_STREAM_OK);
    atomic_init(&session->decode_result, RADIO_STREAM_OK);
    session->storage = heap_caps_malloc(RADIO_BUFFER_BYTES + 1,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!session->storage) { free_session(session); return NULL; }
    session->stream = xStreamBufferCreateStatic(RADIO_BUFFER_BYTES + 1, 1,
        session->storage, &session->stream_control);
    if (!session->stream) { free_session(session); return NULL; }
    return session;
}

static void start_workers(radio_session_t *session)
{
    if (xTaskCreatePinnedToCoreWithCaps(decode_task, "radio_decode", 8192, session,
            6, NULL, 1, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS) {
        atomic_store(&session->fetch_result, RADIO_STREAM_NO_MEMORY);
        atomic_store(&session->cancelled, true);
        atomic_store(&session->fetch_done, true);
        atomic_store(&session->decode_done, true);
        return;
    }
    if (xTaskCreatePinnedToCoreWithCaps(fetch_task, "radio_fetch", 8192, session,
            4, NULL, 0, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS) {
        atomic_store(&session->fetch_result, RADIO_STREAM_NO_MEMORY);
        atomic_store(&session->cancelled, true);
        atomic_store(&session->fetch_done, true);
    }
}

static void reset_info_locked(void)
{
    s_snapshot.title[0] = '\0';
    s_snapshot.format = RADIO_FORMAT_UNKNOWN;
    s_snapshot.bitrate_kbps = 0;
    s_snapshot.sample_rate = 0;
    s_snapshot.error = RADIO_STREAM_OK;
}

static void apply_command_locked(radio_command_t command, size_t index)
{
    if (command==RADIO_CMD_STOP && s_sleep_deadline) {
        s_sleep_deadline=0;
        ++s_snapshot.version;
    }
    if (command==RADIO_CMD_NEXT || command==RADIO_CMD_PREV) {
        size_t next=s_model.station;
        for(size_t i=0;i<s_model.count;++i){
            next=command==RADIO_CMD_NEXT?(next+1)%s_model.count:
                (next+s_model.count-1)%s_model.count;
            if(!s_config.stations[next].disabled){index=next;command=RADIO_CMD_PLAY_INDEX;break;}
        }
        if(command!=RADIO_CMD_PLAY_INDEX)return;
    }
    if ((command==RADIO_CMD_PLAY && s_config.stations[s_model.station].disabled) ||
        (command==RADIO_CMD_PLAY_INDEX && (index>=s_model.count || s_config.stations[index].disabled))) return;
    if (radio_model_command(&s_model, command, index)) {
        audio_focus_set_radio_requested(&s_focus, s_model.requested);
        cancel_locked();
        request_flush_locked();
        reset_info_locked();
        publish_locked();
    }
}

static void control_task(void *unused)
{
    (void)unused;
    for (;;) {
        radio_session_t *finished = NULL;
        bool wifi = wifi_connected(); /* Caller callback runs without our lock. */
        lock();
        if (s_sleep_deadline && now_ms()>=s_sleep_deadline) {
            /* Discard pre-expiry queued PLAY/NEXT commands as with urgent STOP. */
            s_cancel_order=++s_order;
            apply_command_locked(RADIO_CMD_STOP,0);
            ++s_snapshot.sleep_expirations;
        }
        queued_command_t command;
        while (xQueueReceive(s_commands, &command, 0) == pdTRUE) {
            if (command.order <= s_cancel_order || s_shutdown) continue;
            apply_command_locked(command.command, command.index);
        }
        bool ready = radio_model_ready(&s_model, wifi,
            audio_focus_radio_can_play(&s_focus), now_ms());
        if (s_session && s_session->generation != s_model.generation) {
            if (!atomic_load(&s_session->cancelled)) {
                cancel_locked();
                request_flush_locked();
            }
        }
        publish_locked();
        if (s_session && atomic_load(&s_session->fetch_done) &&
                         atomic_load(&s_session->decode_done)) {
            finished = s_session;
            radio_stream_result_t result = atomic_load(&finished->decode_result);
            if (result == RADIO_STREAM_OK || result == RADIO_STREAM_CANCELLED)
                result = atomic_load(&finished->fetch_result);
            if (s_model.generation == finished->generation && s_model.requested) {
                if (result == RADIO_STREAM_OK || result == RADIO_STREAM_CANCELLED)
                    result = RADIO_STREAM_NETWORK; /* Unexpected live EOF. */
                s_snapshot.error = result;
                radio_model_failed(&s_model, finished->generation,
                    result == RADIO_STREAM_INVALID || result == RADIO_STREAM_UNSUPPORTED ||
                    result == RADIO_STREAM_NO_MEMORY, now_ms());
                publish_locked();
            }
            s_session = NULL;
            s_retiring = true;
            request_flush_locked();
            ready = false; /* Flush and free before considering a new session. */
        }
        if (ready && !s_session && !s_shutdown && s_flush_revision == s_flushed_revision) {
            uint32_t generation = radio_model_begin(&s_model, now_ms());
            if (generation) {
                reset_info_locked();
                s_session = new_session(generation, s_config.stations[s_model.station].url);
                if (s_session) start_workers(s_session);
                else {
                    s_snapshot.error = RADIO_STREAM_NO_MEMORY;
                    radio_model_failed(&s_model, generation, true, now_ms());
                }
            }
            publish_locked();
        }
        uint64_t pending = s_flush_revision;
        bool flush = pending != s_flushed_revision;
        char selected_id[64];snprintf(selected_id,sizeof(selected_id),"%s",s_snapshot.station_id);
        unlock();
        remember_selection(selected_id);
        if (flush) (void)flush_revision(pending, 100);
        if (finished) {
            free_session(finished);
            lock();
            s_retiring = false;
            unlock();
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

esp_err_t radio_service_init(const radio_service_config_t *config)
{
    if (s_state_lock) return ESP_ERR_INVALID_STATE;
    if (!config || !config->stations || !config->station_count || config->station_count > 128)
        return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < config->station_count; ++i) {
        const radio_station_t *station = &config->stations[i];
        if (!station->id || !station->id[0] || !station->name || !station->name[0] ||
            !radio_transport_url_valid(station->url) ||
            strlen(station->id) >= sizeof(s_snapshot.station_id) ||
            strlen(station->name) >= sizeof(s_snapshot.station_name) ||
            strlen(station->url) >= sizeof(s_snapshot.url)) return ESP_ERR_INVALID_ARG;
        for (size_t j = 0; j < i; ++j)
            if (!strcmp(station->id, config->stations[j].id)) return ESP_ERR_INVALID_ARG;
    }
    s_state_lock = xSemaphoreCreateMutex();
    s_output_lock = xSemaphoreCreateMutex();
    s_commands = xQueueCreate(RADIO_COMMANDS, sizeof(queued_command_t));
    if (!s_state_lock || !s_output_lock || !s_commands) goto no_memory;
    s_config = *config;
    s_config.stations = copy_stations(config->stations, config->station_count);
    if (!s_config.stations) goto no_memory;
    radio_model_init(&s_model, config->station_count);
    restore_selection();
    audio_focus_init(&s_focus);
    s_snapshot.version = 1;
    s_sleep_deadline=0;
    publish_locked();
    if (xTaskCreatePinnedToCoreWithCaps(control_task, "radio_control", 4096, NULL,
            3, NULL, 0, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) == pdPASS) return ESP_OK;
no_memory:
    free_stations(s_config.stations, s_config.station_count);
    memset(&s_config, 0, sizeof(s_config));
    if (s_commands) { vQueueDelete(s_commands); s_commands = NULL; }
    if (s_output_lock) { vSemaphoreDelete(s_output_lock); s_output_lock = NULL; }
    if (s_state_lock) { vSemaphoreDelete(s_state_lock); s_state_lock = NULL; }
    return ESP_ERR_NO_MEM;
}

bool radio_service_submit(radio_command_t command, size_t index)
{
    if (!s_state_lock || command < RADIO_CMD_PLAY || command > RADIO_CMD_STOP) return false;
    bool urgent = command == RADIO_CMD_PAUSE || command == RADIO_CMD_STOP;
    lock();
    if ((s_shutdown && command != RADIO_CMD_STOP) ||
        (command == RADIO_CMD_PLAY_INDEX && (index >= s_model.count || s_config.stations[index].disabled)) ||
        (command == RADIO_CMD_PLAY && s_config.stations[s_model.station].disabled)) {
        unlock();
        return false;
    }
    queued_command_t entry = { command, index, ++s_order };
    bool accepted;
    uint64_t revision = 0;
    if (urgent) {
        s_cancel_order = entry.order;
        apply_command_locked(command, index);
        revision = s_flush_revision;
        accepted = true;
    } else accepted = xQueueSend(s_commands, &entry, 0) == pdTRUE;
    unlock();
    if (urgent) (void)flush_revision(revision, 100);
    return accepted;
}

bool radio_service_get_snapshot(radio_snapshot_t *out)
{
    if (!s_state_lock || !out) return false;
    lock();
    *out = s_snapshot;
    uint64_t now=now_ms();
    out->sleep_remaining_seconds=s_sleep_deadline>now?
        (uint32_t)((s_sleep_deadline-now+999)/1000):0;
    unlock();
    return true;
}

void radio_service_stop(void) { (void)radio_service_submit(RADIO_CMD_STOP, 0); }

bool radio_service_set_sleep_timer(unsigned minutes)
{
    if (!s_state_lock || (minutes && (minutes<15 || minutes>120))) return false;
    lock();
    if (s_shutdown) { unlock();return false; }
    s_sleep_deadline=minutes?now_ms()+(uint64_t)minutes*60000:0;
    ++s_snapshot.version;
    unlock();
    return true;
}

uint64_t radio_service_focus_acquire(audio_focus_owner_t owner, uint32_t timeout_ms)
{
    if (!s_state_lock) return 0;
    lock();
    uint64_t token = audio_focus_acquire(&s_focus, owner);
    uint64_t revision = 0;
    if (token) {
        cancel_locked();
        revision = request_flush_locked();
        (void)radio_model_ready(&s_model, true, false, now_ms());
        publish_locked();
    }
    unlock();
    if (token && !flush_revision(revision, timeout_ms)) {
        (void)radio_service_focus_release(owner, token);
        return 0;
    }
    return token;
}

bool radio_service_focus_release(audio_focus_owner_t owner, uint64_t token)
{
    if (!s_state_lock) return false;
    lock();
    bool released = audio_focus_release(&s_focus, owner, token);
    unlock();
    return released;
}

bool radio_service_shutdown(uint32_t timeout_ms)
{
    if (!s_state_lock) return true;
    uint64_t deadline = now_ms() + timeout_ms;
    lock();
    s_shutdown = true;
    s_cancel_order = ++s_order;
    apply_command_locked(RADIO_CMD_STOP, 0);
    uint64_t revision = s_flush_revision;
    unlock();
    (void)flush_revision(revision, timeout_ms);
    for (;;) {
        lock();
        bool done = s_session == NULL && !s_retiring;
        unlock();
        if (done) return stop_output((uint32_t)(now_ms() >= deadline ? 0 : deadline - now_ms()));
        if (now_ms() >= deadline) return false;
        vTaskDelay(1);
    }
}

esp_err_t radio_service_replace_stations(const radio_station_t *stations, size_t count)
{
    if (!s_state_lock) return ESP_ERR_INVALID_STATE;
    radio_station_t *copy = copy_stations(stations, count);
    if (!copy) return ESP_ERR_INVALID_ARG;
    lock();
    if (s_shutdown) { unlock(); free_stations(copy, count); return ESP_ERR_INVALID_STATE; }
    s_cancel_order = ++s_order;
    const radio_station_t *old = s_config.stations;
    size_t old_count = s_config.station_count;
    size_t selected=count;
    for(size_t i=0;i<count;++i)
        if(!copy[i].disabled && !strcmp(copy[i].id,old[s_model.station].id)){selected=i;break;}
    bool preserved=selected<count;
    bool same_url=preserved && !strcmp(copy[selected].url,old[s_model.station].url);
    if(!preserved){
        selected=0;
        for(size_t i=0;i<count;++i)if(!copy[i].disabled){selected=i;break;}
    }
    uint64_t revision=0;
    if(!same_url){
        /* Preserve listening intent only when the same enabled ID survives. */
        bool requested=preserved && s_model.requested;
        apply_command_locked(RADIO_CMD_PAUSE,0);
        if(requested)apply_command_locked(RADIO_CMD_PLAY,0);
        cancel_locked();revision=request_flush_locked();reset_info_locked();
    }
    s_config.stations = copy; s_config.station_count = count;
    /* Preserve the cancellation generation: stale workers can never become current. */
    s_model.count = count; s_model.station = selected;
    ++s_snapshot.version;
    publish_locked();
    unlock();
    free_stations(old, old_count);
    if(revision)(void)flush_revision(revision, 100);
    return ESP_OK;
}
