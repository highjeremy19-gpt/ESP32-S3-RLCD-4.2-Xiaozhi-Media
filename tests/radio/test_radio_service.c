/* Deterministic scheduler: each controller turn ends at its 20 ms delay.
 * Worker callbacks are driven explicitly so late events and blocked HTTP can
 * be tested independently of output cancellation. This does not emulate SMP. */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include "../../components/services/radio/radio_service.c"

static jmp_buf turn;
static jmp_buf decode_turn;
static bool decode_stepping;
static bool boundary_stepping;
static int16_t last_first_pcm;
static unsigned receives;
static bool stepping, drained = true, muted, cancel_after_feed, mute_after_feed;
static uint64_t clock_ms;
static unsigned tasks, flushes, feeds, allocations;
static size_t fed_frames;
static char nvs_id[64],nvs_pending[64];static unsigned nvs_writes;
esp_err_t svc_nvs_open(const char *name,int mode,nvs_handle_t *h){assert(!strcmp(name,"radio"));(void)mode;*h=1;return ESP_OK;}
esp_err_t svc_nvs_get_str(nvs_handle_t h,const char *key,char *out,size_t *size){(void)h;assert(!strcmp(key,"last_station_id"));assert(*size>strlen(nvs_id));strcpy(out,nvs_id);return ESP_OK;}
esp_err_t svc_nvs_set_str(nvs_handle_t h,const char *key,const char *v){(void)h;assert(!strcmp(key,"last_station_id"));strcpy(nvs_pending,v);return ESP_OK;}
esp_err_t svc_nvs_commit(nvs_handle_t h){(void)h;strcpy(nvs_id,nvs_pending);++nvs_writes;return ESP_OK;}
void svc_nvs_close(nvs_handle_t h){(void)h;}
static radio_session_t *feeding;
static const radio_station_t stations[] = {{"one", "One", "http://radio/one",false},
                                          {"two", "Two", "https://radio/two",false}};

SemaphoreHandle_t xSemaphoreCreateMutex(void) { return calloc(1, sizeof(struct {bool held;})); }
int xSemaphoreTake(SemaphoreHandle_t m, uint32_t timeout) {
    if (m->held) { clock_ms += timeout == portMAX_DELAY ? 0 : timeout; return 0; }
    m->held = true; return pdTRUE;
}
int xSemaphoreGive(SemaphoreHandle_t m) { assert(m->held); m->held = false; return pdTRUE; }
void vSemaphoreDelete(SemaphoreHandle_t m) { free(m); }
QueueHandle_t xQueueCreate(unsigned count, size_t size) {
    assert(count == 16); QueueHandle_t q = calloc(1, sizeof(*q)); q->item_size = size; return q;
}
int xQueueSend(QueueHandle_t q, const void *value, uint32_t timeout) {
    (void)timeout; if (q->count == 16) return 0;
    memcpy(q->bytes + ((q->head + q->count++) % 16) * q->item_size, value, q->item_size); return 1;
}
int xQueueReceive(QueueHandle_t q, void *value, uint32_t timeout) {
    (void)timeout; if (!q->count) return 0;
    memcpy(value, q->bytes + q->head * q->item_size, q->item_size);
    q->head = (q->head + 1) % 16; --q->count; return 1;
}
void vQueueDelete(QueueHandle_t q) { free(q); }
int xTaskCreatePinnedToCoreWithCaps(void (*fn)(void *), const char *name, unsigned stack,
    void *ctx, unsigned priority, void *out, int core, unsigned caps) {
    (void)fn; (void)ctx; (void)out; (void)caps;
    if (!strcmp(name, "radio_control")) assert(priority == 3 && core == 0 && stack >= 4096);
    else if (!strcmp(name, "radio_fetch")) assert(priority == 4 && core == 0);
    else assert(priority == 6 && core == 1);
    ++tasks; return pdPASS;
}
void vTaskDeleteWithCaps(void *unused) { (void)unused; }
void vTaskDelay(uint32_t ticks) {
    clock_ms += ticks;
    if (stepping && ticks == 20) longjmp(turn, 1);
}
int64_t esp_timer_get_time(void) { return (int64_t)clock_ms * 1000; }
void *heap_caps_malloc(size_t n, unsigned caps) { (void)caps; void *p=malloc(n); if(p) ++allocations; return p; }
void *heap_caps_calloc(size_t n, size_t s, unsigned caps) { (void)caps; void *p=calloc(n,s); if(p) ++allocations; return p; }
void heap_caps_free(void *p) { if(p) { assert(allocations); --allocations; free(p); } }
StreamBufferHandle_t xStreamBufferCreateStatic(size_t n, size_t trigger, uint8_t *p, StaticStreamBuffer_t *s) {
    assert(n == 128*1024+1 && trigger == 1 && p); s->bytes=0; return s;
}
size_t xStreamBufferSend(StreamBufferHandle_t s, const void *p, size_t n, uint32_t t) {
    (void)p; (void)t; s->bytes += n; return n;
}
size_t xStreamBufferReceive(StreamBufferHandle_t s, void *p, size_t n, uint32_t t) {
    if(boundary_stepping && !atomic_load(&s_session->reset_requested))longjmp(decode_turn,1);
    if(decode_stepping && receives++ == 1) longjmp(decode_turn,1);
    (void)p; (void)t; if(n>s->bytes)n=s->bytes; s->bytes-=n; return n;
}
size_t xStreamBufferBytesAvailable(StreamBufferHandle_t s) { return s ? s->bytes : 0; }
void vStreamBufferDelete(StreamBufferHandle_t s) { (void)s; }
void audio_player_flush_pcm(void) { ++flushes; }
bool audio_player_fade_out_pcm(uint32_t timeout){(void)timeout;return drained;}
bool audio_player_pcm_drained(void) { return drained; }
bool audio_player_is_muted(void) { return muted; }
size_t audio_player_feed_pcm(const int16_t *pcm, size_t frames, int rate) {
    last_first_pcm=pcm[0];
    assert(pcm && (rate == 44100 || rate == 48000)); ++feeds; size_t n = frames > 3 ? 3 : frames;
    fed_frames += n;
    if(cancel_after_feed) atomic_store(&feeding->cancelled, true);
    if(mute_after_feed) muted=true;
    return n;
}
bool wifi_manager_is_connected(void) { return true; }
bool radio_transport_url_valid(const char *url) { return url && (!strncmp(url,"http://",7) || !strncmp(url,"https://",8)); }
radio_stream_result_t radio_transport_run(const char *u,const radio_transport_callbacks_t *c,void *ctx) {
    (void)u;(void)c;(void)ctx; return RADIO_STREAM_OK;
}
radio_codec_t *radio_codec_open(radio_format_t format) { (void)format; return (radio_codec_t *)(uintptr_t)1; }
radio_stream_result_t radio_codec_feed(radio_codec_t *c,const uint8_t *p,size_t n,radio_pcm_callback_t cb,void *ctx) {
    (void)c;(void)p;(void)n;(void)cb;(void)ctx; return RADIO_STREAM_OK;
}
void radio_codec_close(radio_codec_t *c) { (void)c; }

static void tick(void) { stepping=true; if(!setjmp(turn))control_task(NULL); stepping=false; }
static void decode_empty(void) {
    atomic_store(&s_session->format,RADIO_FORMAT_MP3);
    receives=0; decode_stepping=true;
    if(!setjmp(decode_turn))decode_task(s_session);
    decode_stepping=false;
}
static void finish_workers(void) {
    assert(s_session); atomic_store(&s_session->fetch_done,true); atomic_store(&s_session->decode_done,true);
}
static void play(void) {
    assert(radio_service_submit(RADIO_CMD_PLAY,0)); tick(); tick(); assert(s_session);
}
static void reset(void) {
    if(s_session) { finish_workers(); radio_service_stop(); tick(); }
    assert(allocations == 0);
    free_stations(s_config.stations,s_config.station_count); memset(&s_config,0,sizeof(s_config));
    if(s_commands)vQueueDelete(s_commands);
    if(s_state_lock)vSemaphoreDelete(s_state_lock);
    if(s_output_lock)vSemaphoreDelete(s_output_lock);
    s_commands=NULL; s_state_lock=s_output_lock=NULL; s_session=NULL;
    memset(&s_snapshot,0,sizeof(s_snapshot));
    s_order=s_cancel_order=s_flush_revision=s_flushed_revision=0;
    s_shutdown=s_output_owned=s_retiring=false; drained=true; muted=false;
    nvs_id[0]=nvs_pending[0]=0;nvs_writes=0;
    cancel_after_feed=mute_after_feed=false; clock_ms=0; tasks=flushes=feeds=0; fed_frames=0;
    radio_service_config_t cfg={stations,2,NULL,NULL};
    assert(radio_service_init(&cfg)==ESP_OK); assert(tasks==1); tick(); assert(!s_session);
}

int main(void) {
    free_stations(NULL,2); /* Initialization allocation failure has no table. */
    reset(); /* Init has no autoplay; full queue cannot drop STOP. */
    for(unsigned i=0;i<16;++i)assert(radio_service_submit(RADIO_CMD_NEXT,0));
    assert(!radio_service_submit(RADIO_CMD_PLAY,0));
    radio_service_stop(); tick(); assert(!s_model.requested && !s_session && tasks==1);

    reset(); play(); radio_session_t *old=s_session; uint32_t old_generation=old->generation;
    assert(radio_service_submit(RADIO_CMD_NEXT,0)); tick();
    assert(atomic_load(&old->cancelled) && s_session==old && allocations==2);
    transport_title(old,"stale title"); transport_info(old,RADIO_FORMAT_MP3,123);
    assert(!s_snapshot.title[0] && s_snapshot.format==RADIO_FORMAT_UNKNOWN);
    atomic_store(&old->fetch_done,true); tick(); assert(s_session==old && allocations==2);
    finish_workers(); tick(); assert(!s_session && allocations==0); tick(); assert(s_session);
    assert(s_session->generation!=old_generation);

    reset(); play(); feeding=s_session;
    int16_t pcm[20]={0}; assert(decoded_pcm(feeding,pcm,10,44100,128));
    assert(feeds==4 && fed_frames==10 && s_snapshot.state==RADIO_STATE_PLAYING);
    cancel_after_feed=true; assert(!decoded_pcm(feeding,pcm,10,44100,128));
    assert(fed_frames==13); unsigned before=feeds;
    assert(!decoded_pcm(feeding,pcm,10,44100,128) && feeds==before);

    reset();play();feeding=s_session;
    int16_t loud[6]={20000,-20000,20000,-20000,20000,-20000};
    assert(decoded_pcm(feeding,loud,3,44100,128)&&last_first_pcm==0);
    feeding->fade_position=882;
    assert(decoded_pcm(feeding,loud,3,44100,128)&&last_first_pcm==20000);
    assert(decoded_pcm(feeding,loud,3,48000,128)&&last_first_pcm==0);
    /* A full old timeline is discarded before the producer can send new data. */
    atomic_store(&feeding->format,RADIO_FORMAT_TS);
    atomic_store(&feeding->reset_requested,true);feeding->stream->bytes=120*1024;
    boundary_stepping=true;
    if(!setjmp(decode_turn))decode_task(feeding);
    boundary_stepping=false;
    assert(!feeding->stream->bytes&&!atomic_load(&feeding->reset_requested));
    assert(!feeding->pcm_rate&&!feeding->fade_position&&s_snapshot.state==RADIO_STATE_BUFFERING);
    transport_info(feeding,RADIO_FORMAT_TS,0);
    assert(decoded_pcm(feeding,loud,3,48000,128));
    transport_info(feeding,RADIO_FORMAT_TS,0);
    assert(s_snapshot.state==RADIO_STATE_PLAYING&&s_snapshot.bitrate_kbps==128);

    reset(); play(); feeding=s_session; mute_after_feed=true;
    assert(decoded_pcm(feeding,pcm,3,44100,128) && s_output_owned);
    radio_service_stop(); assert(flushes && !s_output_owned);

    reset(); play(); decode_empty(); assert(s_snapshot.state==RADIO_STATE_CONNECTING);
    assert(decoded_pcm(s_session,pcm,3,44100,128));
    uint32_t version=s_snapshot.version;
    drained=false; decode_empty(); assert(s_snapshot.state==RADIO_STATE_PLAYING);
    drained=true; decode_empty(); assert(s_snapshot.state==RADIO_STATE_BUFFERING);
    assert(s_snapshot.version==version+1);
    decode_empty(); assert(s_snapshot.version==version+1);
    assert(decoded_pcm(s_session,pcm,3,44100,128));
    assert(s_snapshot.state==RADIO_STATE_PLAYING);
    assert(radio_service_submit(RADIO_CMD_NEXT,0)); tick();
    version=s_snapshot.version; decode_empty();
    assert(s_snapshot.state==RADIO_STATE_CONNECTING && s_snapshot.version==version);

    reset(); play(); transport_info(s_session,RADIO_FORMAT_MP3,0);
    assert(decoded_pcm(s_session,pcm,3,44100,128));
    version=s_snapshot.version;
    assert(decoded_pcm(s_session,pcm,3,44100,128) && s_snapshot.version==version);
    assert(decoded_pcm(s_session,pcm,3,44100,192));
    assert(s_snapshot.version==++version && s_snapshot.bitrate_kbps==192);
    assert(decoded_pcm(s_session,pcm,3,44100,0) && s_snapshot.version==version);
    assert(s_snapshot.bitrate_kbps==192);
    transport_info(s_session,s_snapshot.format,64);
    assert(s_snapshot.bitrate_kbps==192); /* advertised ICY rate is not an audio average */
    assert(decoded_pcm(s_session,pcm,3,48000,192));
    assert(s_snapshot.version==++version && s_snapshot.sample_rate==48000);
    assert(s_snapshot.state==RADIO_STATE_PLAYING);
    assert(decoded_pcm(s_session,pcm,3,48000,192) && s_snapshot.version==version);

    reset(); play(); s_output_owned=true; drained=false;
    assert(radio_service_focus_acquire(AUDIO_FOCUS_VOICE,5)==0);
    assert(audio_focus_current_owner(&s_focus)==AUDIO_FOCUS_RADIO);
    assert(s_flush_revision>s_flushed_revision && atomic_load(&s_session->cancelled));
    finish_workers(); tick(); unsigned workers=tasks;
    tick(); assert(!s_session && tasks==workers); /* unacknowledged PCM prohibits restart */
    drained=true; tick(); tick(); assert(s_session && tasks==workers+2);

    reset(); play(); uint64_t token=radio_service_focus_acquire(AUDIO_FOCUS_VOICE,5);
    assert(token); radio_service_stop(); assert(radio_service_focus_release(AUDIO_FOCUS_VOICE,token));
    finish_workers(); tick(); tick(); assert(!s_session && !s_model.requested);

    reset(); play(); assert(!radio_service_shutdown(0)); assert(s_shutdown && s_session);
    assert(!radio_service_submit(RADIO_CMD_PLAY,0)); finish_workers(); tick();
    assert(radio_service_shutdown(0) && allocations==0);
    reset(); play();
    radio_session_t *preserved=s_session;
    uint32_t preserved_generation=s_model.generation;
    const radio_station_t reordered[]={{"two","Renamed two","https://radio/two",false},{"one","Renamed one","http://radio/one",false}};
    transport_title(preserved,"Keep program");
    assert(radio_service_replace_stations(reordered,2)==ESP_OK);
    assert(s_model.requested && s_model.station==1 && s_model.generation==preserved_generation);
    assert(s_session==preserved && !atomic_load(&preserved->cancelled));
    assert(!strcmp(s_snapshot.station_name,"Renamed one") && !strcmp(s_snapshot.title,"Keep program"));
    const radio_station_t changed[]={{"one","Changed URL","http://radio/changed",false},{"two","Two","https://radio/two",false}};
    assert(radio_service_replace_stations(changed,2)==ESP_OK);
    assert(s_model.requested && atomic_load(&preserved->cancelled));
    finish_workers();tick();tick();
    assert(s_session && !strcmp(s_session->url,"http://radio/changed"));
    const radio_station_t disabled[]={{"one","Disabled","http://radio/changed",true},{"two","Two","https://radio/two",false}};
    assert(radio_service_replace_stations(disabled,1)==ESP_ERR_INVALID_ARG);
    assert(radio_service_replace_stations(disabled,2)==ESP_OK);
    assert(!s_model.requested && s_model.state==RADIO_STATE_PAUSED && s_model.station==1);
    assert(!radio_service_submit(RADIO_CMD_PLAY_INDEX,0));
    finish_workers();tick();
    assert(radio_service_submit(RADIO_CMD_NEXT,0));tick();tick();
    assert(s_model.station==1 && s_model.requested);

    reset();clock_ms=1500;tick();assert(!nvs_writes);
    assert(radio_service_submit(RADIO_CMD_PLAY_INDEX,1));tick();
    clock_ms+=1000;tick();assert(!nvs_writes);
    clock_ms+=1100;tick();assert(nvs_writes==1 && !strcmp(nvs_id,"two"));
    clock_ms+=5000;tick();assert(nvs_writes==1);
    /* Restore by stable ID even after list reordering; never auto-play. */
    radio_model_init(&s_model,2);restore_selection();
    assert(s_model.station==1 && !s_model.requested);
    assert(radio_service_replace_stations(reordered,2)==ESP_OK);
    radio_model_init(&s_model,2);restore_selection();assert(s_model.station==0 && !s_model.requested);
    reset(); play();
    radio_session_t *previous=s_session;
    char id[]="new", name[]="New station", url[]="http://radio/new";
    radio_station_t replacement={id,name,url,false};
    assert(radio_service_submit(RADIO_CMD_NEXT,0));
    assert(radio_service_replace_stations(&replacement,1)==ESP_OK);
    strcpy(name,"bad"); strcpy(url,"http://other");
    radio_snapshot_t snapshot; assert(radio_service_get_snapshot(&snapshot));
    assert(!snapshot.requested && snapshot.station_count==1 && !strcmp(snapshot.station_name,"New station"));
    assert(!strcmp(previous->url,"http://radio/one") && atomic_load(&previous->cancelled));
    tick(); assert(!s_model.requested); /* queued pre-replace NEXT cannot restart */
    finish_workers(); tick();
    assert(radio_service_submit(RADIO_CMD_PLAY,0)); tick(); tick();
    assert(s_session && !strcmp(s_session->url,"http://radio/new"));
    /* Sleep timer belongs to the controller, independent of the foreground UI. */
    reset(); play();
    assert(!radio_service_set_sleep_timer(14));
    assert(!radio_service_set_sleep_timer(121));
    assert(radio_service_set_sleep_timer(15));
    uint64_t deadline=clock_ms+15*60000;
    assert(radio_service_get_snapshot(&snapshot) && snapshot.sleep_remaining_seconds==900);
    assert(radio_service_submit(RADIO_CMD_PAUSE,0));
    clock_ms+=60000;tick();
    assert(radio_service_get_snapshot(&snapshot) && snapshot.sleep_remaining_seconds==840);
    assert(radio_service_submit(RADIO_CMD_NEXT,0));tick();
    assert(s_sleep_deadline==deadline);
    /* Commands waiting at the deadline must not restart the expired session. */
    assert(radio_service_submit(RADIO_CMD_PLAY,0));
    clock_ms=deadline;tick();
    assert(!s_model.requested && !s_sleep_deadline);
    assert(radio_service_get_snapshot(&snapshot) && snapshot.sleep_expirations==1);
    assert(!snapshot.sleep_remaining_seconds);
    tick();assert(s_snapshot.sleep_expirations==1);
    assert(radio_service_set_sleep_timer(120));
    assert(radio_service_get_snapshot(&snapshot) && snapshot.sleep_remaining_seconds==7200);
    assert(radio_service_set_sleep_timer(0));
    assert(!s_sleep_deadline && !s_snapshot.sleep_remaining_seconds);
    assert(radio_service_set_sleep_timer(30));radio_service_stop();
    assert(!s_sleep_deadline);
    assert(radio_service_set_sleep_timer(45));
    (void)radio_service_shutdown(0);assert(!s_sleep_deadline);
    assert(!radio_service_set_sleep_timer(15));
    reset(); free_stations(s_config.stations,s_config.station_count); vQueueDelete(s_commands); vSemaphoreDelete(s_state_lock); vSemaphoreDelete(s_output_lock);
    puts("radio_service: 10 lifecycle scenarios passed"); return 0;
}
