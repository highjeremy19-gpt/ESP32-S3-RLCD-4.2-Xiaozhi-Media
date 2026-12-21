// Native LinTOS application. UI/service owns the HTTP slot; worker does I2C,
// parsing and NVS. Exit cancels asynchronously and retains buffers until done.
extern "C" {
#include "os_app_api.h"
#include "wallpapers.h"
#include "power_status.h"
#include "connection_status.h"
#include "svc_rtc.h"
#include "alarm_memo_store.h"
}
#include "weather_clock/weather_core.h"
#include "weather_clock/weather_city.h"
#include "weather_clock/weather_cache.h"
#include "weather_clock/weather_power_policy.h"
#include "weather_clock/weather_view.h"
#include "weather_clock/weather_wallpaper_view.h"
#include "weather_clock/weather_wallpaper_policy.h"
#include "weather_clock/weather_chime.h"
#include "weather_clock/weather_mcp.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

namespace {
using namespace weather_clock;
constexpr const char *ConfigNamespace="weather_clock";
struct Location {const char *name;float latitude,longitude;};
constexpr Location Cities[]={
    {"北京",39.90,116.41},{"上海",31.23,121.47},{"广州",23.13,113.26},
    {"深圳",22.54,114.06},{"杭州",30.27,120.15},{"成都",30.57,104.07},
    {"武汉",30.59,114.31},{"西安",34.34,108.94},{"南京",32.06,118.80},
    {"苏州",31.30,120.59},{"重庆",29.56,106.55},{"厦门",24.48,118.09}
};
Model *model;
Model *render_model;
SemaphoreHandle_t model_mutex;
std::atomic<bool> active{false},worker_running{false},wifi_ready{false};
std::atomic<bool> http_owned{false},parse_pending{false},refresh{false},changed{false};
std::atomic<unsigned> location_generation{0};
std::atomic<int> location_request{-1},page_to_save{-1};
std::atomic<int> todo_page_index{0};   /* 天气-待办：当前待办页 */
char *body;
char owned_url[384];
size_t body_length;
bool discard_response;
std::atomic<uint32_t> next_fetch{0};
unsigned requested_generation;
unsigned observed_generation;
float latitude,longitude;bool location_valid;
bool time_sync_pending=false;
bool config_loaded=false;
std::atomic<bool> weather_cache_pending{false};
std::atomic<int> sound_to_save{-1};
std::atomic<int> cached_battery{-1};
std::atomic<bool> cached_time_valid{false};
std::atomic<bool> cached_sensor_valid{false};
std::atomic<int> cached_temp_x100{0};
std::atomic<int> cached_humi_x100{0};
bool sound_loaded=false;
bool hourly_enabled=false;
int chime_index=0,pending_sound=-1;
ChimeClock chime_clock;
const void *playing_memory=nullptr;
bool chime_notif_held=false;
extern "C" bool xiaozhi_prepare_notification(bool active);
extern "C" {
#define SOUND_SYMBOL(name) \
    extern const uint8_t name##_start[] asm("_binary_" #name "_wav_start"); \
    extern const uint8_t name##_end[] asm("_binary_" #name "_wav_end");
SOUND_SYMBOL(hourly_chime)
SOUND_SYMBOL(chime_1)
SOUND_SYMBOL(chime_2)
SOUND_SYMBOL(chime_3)
#undef SOUND_SYMBOL
}
struct Sound {const uint8_t *begin,*end;};
const Sound sounds[]={{hourly_chime_start,hourly_chime_end},{chime_1_start,chime_1_end},
    {chime_2_start,chime_2_end},{chime_3_start,chime_3_end}};
void load_sound_settings() {
    if(sound_loaded)return;
    unsigned sound=svc_cfg_get_u8(ConfigNamespace,"sound",0);
    hourly_enabled=(sound&0x80)!=0;
    chime_index=std::min(3,int(sound&0x7f));
    sound_loaded=true;
}
void save_sound_settings() {
    int sound=sound_to_save.exchange(-1);
    if(sound>=0)svc_cfg_set_u8(ConfigNamespace,"sound",sound);
}
void toggle_hourly_chime() {
    load_sound_settings();
    hourly_enabled=!hourly_enabled;
    sound_to_save=(hourly_enabled?0x80:0)|chime_index;
}

struct Guard {
    Guard(){xSemaphoreTake(model_mutex,portMAX_DELAY);}
    ~Guard(){xSemaphoreGive(model_mutex);}
};
void status(const char *s) {Guard lock;std::snprintf(model->status,sizeof(model->status),"%s",s);changed=true;}
void process_chime_and_sound() {
    load_sound_settings();
    save_sound_settings();
    time_t now=std::time(nullptr);
    if(chime_clock.due(now,svc_time_is_valid(),hourly_enabled))pending_sound=chime_index;
    if(pending_sound>=0) {
        int index=pending_sound;pending_sound=-1;
        if(playing_memory && audio_player_any_playing()) {
            audio_player_stop_wav_memory(playing_memory);
            for(int i=0;i<10 && audio_player_any_playing();++i) vTaskDelay(pdMS_TO_TICKS(10));
        }
        if(!chime_notif_held) chime_notif_held=xiaozhi_prepare_notification(true);
        const Sound &s=sounds[index];
        int result=chime_notif_held ? audio_player_play_wav_memory(s.begin,size_t(s.end-s.begin)) : -1;
        if(result==0) {
            playing_memory=s.begin;
            ESP_LOGI("WEATHER_CLOCK","chime/preview started sound=%d",index);
        } else {
            if(chime_notif_held) { xiaozhi_prepare_notification(false); chime_notif_held=false; }
            playing_memory=nullptr;
            ESP_LOGW("WEATHER_CLOCK","chime/preview skipped result=%d sound=%d valid=%d muted=%d volume=%d",
                     result,index,int(svc_time_is_valid()),int(audio_player_is_muted()),audio_player_get_volume());
            if(model && active)status(result==-4?"系统已静音":"声音未播放：音频忙或内存不足");
        }
    } else if(chime_notif_held && !audio_player_any_playing() && audio_player_pcm_drained()) {
        xiaozhi_prepare_notification(false);
        chime_notif_held=false;
        playing_memory=nullptr;
    }
}
void save_location() {
    svc_cfg_set_i32(ConfigNamespace,"lat",int32_t(std::lround(latitude*1000000)));
    svc_cfg_set_i32(ConfigNamespace,"lon",int32_t(std::lround(longitude*1000000)));
    nvs_handle_t h;
    if(svc_nvs_open(ConfigNamespace,NVS_READWRITE,&h)==ESP_OK) {
        svc_nvs_set_str(h,"city",model->city);svc_nvs_commit(h);svc_nvs_close(h);
    }
}
void set_location(float lat,float lon,const char *name) {
    {Guard lock;
        latitude=lat;longitude=lon;location_valid=true;
        std::snprintf(model->city,sizeof(model->city),"%s",name);
        model->weather={};model->weather_at=0;
        std::snprintf(model->status,sizeof(model->status),"城市已设置，等待天气");
    }
    save_location();++location_generation;refresh=true;changed=true;
}
// Called only on an internal-RAM stack after a successful response, never by
// wallpaper rendering. NVS replaces one compact blob and retains it on failure.
void save_weather_cache() {
    if(!weather_cache_pending.exchange(false))return;
    WeatherCache cache;
    {Guard lock;
        if(!location_valid || !model->weather.valid)return;
        cache=make_weather_cache(*model,int32_t(std::lround(latitude*1000000)),
                                int32_t(std::lround(longitude*1000000)));
    }
    nvs_handle_t h;
    esp_err_t error=svc_nvs_open(ConfigNamespace,NVS_READWRITE,&h);
    if(error==ESP_OK) {
        error=svc_nvs_set_blob(h,"weather_cache",&cache,sizeof(cache));
        if(error==ESP_OK)error=svc_nvs_commit(h);
        svc_nvs_close(h);
    }
    if(error!=ESP_OK)ESP_LOGW("WEATHER_CLOCK","weather cache save failed: %s",esp_err_to_name(error));
}
bool accept_weather(const Weather &weather,unsigned generation) {
    Guard lock;
    if(location_generation!=generation)return false;
    model->weather=weather;
    model->weather_at=svc_time_is_valid()?std::time(nullptr):0;
    std::strcpy(model->status,"天气已更新 · Open-Meteo");
    weather_cache_pending=true;changed=true;
    return true;
}
void load_config() {
    if(config_loaded)return;
    config_loaded=true;
    int32_t lat=svc_cfg_get_i32(ConfigNamespace,"lat",INT32_MAX),lon=svc_cfg_get_i32(ConfigNamespace,"lon",INT32_MAX);
    char city[32]{};nvs_handle_t h;size_t len=sizeof(city);
    if(svc_nvs_open(ConfigNamespace,NVS_READONLY,&h)==ESP_OK){svc_nvs_get_str(h,"city",city,&len);svc_nvs_close(h);}
    if(lat>=-90000000 && lat<=90000000 && lon>=-180000000 && lon<=180000000 && city[0]) {
        Guard lock;latitude=lat/1000000.f;longitude=lon/1000000.f;location_valid=true;
        std::snprintf(model->city,sizeof(model->city),"%s",city);
        WeatherCache cache;size_t bytes=sizeof(cache);
        if(svc_nvs_open(ConfigNamespace,NVS_READONLY,&h)==ESP_OK) {
            if(svc_nvs_get_blob(h,"weather_cache",&cache,&bytes)==ESP_OK &&
               restore_weather_cache(cache,bytes,lat,lon,*model))
                std::strcpy(model->status,"已恢复上次天气缓存");
            svc_nvs_close(h);
        }
        ++location_generation;
    }
}
void read_card_location() {
    FILE *f=std::fopen("/sdcard/weather-clock/location.txt","r");
    if(!f){status("未找到 weather-clock/location.txt");return;}
    char line[128]{},name[32]{};float lat=0,lon=0;
    bool read=std::fgets(line,sizeof(line),f);std::fclose(f);
    if(!read || !parse_location(line,lat,lon,name)) {
        status("城市文件格式错误：纬度 经度 城市名");return;
    }
    set_location(lat,lon,name);
}
void worker(void *) {
    static bool loaded=false;
    if(!loaded){load_config();loaded=true;}
    os_hw_lease_t lease{};
    os_hw_lease_acquire(&lease,OS_HW_WIFI);wifi_ready=true;
    bool sync_requested=false;
    while((active && !os_screensaver_active()) || http_owned || parse_pending) {
        int request=location_request.exchange(-1);
        if(request>=0 && request<int(sizeof(Cities)/sizeof(Cities[0]))) {
            const auto &c=Cities[request];set_location(c.latitude,c.longitude,c.name);
        } else if(request==100) read_card_location();
        int page=page_to_save.exchange(-1);
        if(page>=0)svc_cfg_set_u8(ConfigNamespace,"page",page);
        save_sound_settings();
        if(parse_pending) {
            static Weather result;
            result={};
            bool ok=parse_weather(body,body_length,result);
            if(location_generation==requested_generation) {
                if(ok)ok=accept_weather(result,requested_generation);
                else status("天气数据无效，保留上次结果");
            }
            next_fetch=os_millis()+(ok?WeatherRefreshPeriod:60000u);
            save_weather_cache();
            changed=true;parse_pending=false;
        }
        if(active && !os_screensaver_active() && wifi_manager_is_connected() && !sync_requested){svc_time_ntp_sync();sync_requested=true;}
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    // Any queued final page setting is persisted before the task stops.
    int page=page_to_save.exchange(-1);if(page>=0)svc_cfg_set_u8(ConfigNamespace,"page",page);
    save_sound_settings();
    wifi_ready=false;os_hw_lease_release(&lease,OS_HW_WIFI);
    worker_running=false;vTaskDelete(nullptr);
}
void ensure_worker() {
    static uint32_t retry_at=0;
    static bool retry_pending=false;
    if(retry_pending && int32_t(os_millis()-retry_at)<0)return;
    retry_pending=false;
    if(worker_running.exchange(true))return;
    if(xTaskCreatePinnedToCore(worker,"weather",6144,nullptr,3,nullptr,0)!=pdPASS) {
        worker_running=false;retry_at=os_millis()+30000;retry_pending=true;status("内部内存不足，无法启动天气服务");
    }
}
bool ensure_model() {
    if(!model_mutex)model_mutex=xSemaphoreCreateMutex();
    if(!model_mutex)return false;
    if(!model) {
        void *p=heap_caps_malloc(sizeof(Model),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(!p)return false;
        model=new(p)Model{};
        model->page=Page(svc_cfg_get_u8(ConfigNamespace,"page",int(Page::Schedule))%int(Page::Count));
        load_sound_settings();
    }
    if(!location_valid)load_config();
    return true;
}
#include "weather_clock/weather_city_runtime.inc"
#include "weather_clock/weather_wallpaper_runtime.inc"

void background_tick() {
    /* 屏保渲染运行在 PSRAM 栈，严禁调用会触碰 NVS 的 svc_time_is_valid / board_battery_read_cached。
     * 在主循环 (内部 RAM 栈) 周期性刷新只读原子缓存供屏保读取，同时驱动整点报时与屏保天气拉取。 */
    static uint32_t next_ss_cache=0;
    uint32_t tick_ms=os_millis();
    if(next_ss_cache==0 || int32_t(tick_ms-next_ss_cache)>=0) {
        next_ss_cache=tick_ms+5000;
        cached_time_valid.store(svc_time_is_valid(),std::memory_order_relaxed);
        board_battery_status_t battery{};
        if(board_battery_read_cached(&battery)==ESP_OK)
            cached_battery.store(battery.percent,std::memory_order_relaxed);
        /* One internal-RAM owner samples for both foreground and screensavers. */
        static SensorSchedule sensor_schedule;
        time_t sample_time=std::time(nullptr);
        tm local{};localtime_r(&sample_time,&local);
        bool time_valid=cached_time_valid.load(std::memory_order_relaxed);
        if(sensor_schedule.due(tick_ms,time_valid,local.tm_hour)) {
            float t=0,h=0;
            bool ok=os_environment_sample(&t,&h);
            sensor_schedule.sampled(tick_ms); // Bound retries even when sensor is absent.
            cached_sensor_valid.store(false,std::memory_order_relaxed);
            if(ok) {
                cached_temp_x100.store(int(std::lround(t*100.f)),std::memory_order_relaxed);
                cached_humi_x100.store(int(std::lround(h*100.f)),std::memory_order_relaxed);
                cached_sensor_valid.store(true,std::memory_order_relaxed);
            }
            if(model && model_mutex) {
                Guard lock;
                model->sensor_valid=ok;
                if(ok) {
                    model->temperature=t;model->humidity=h;
                    if(time_valid)model->history.record(sample_time,t,h);
                }
            }
            changed=true;
        }
    }
    process_chime_and_sound();
    if(!city_lookup_tick())weather_wallpaper_background_tick(tick_ms);
    save_weather_cache();
}

void time_sync_start(ui_ctx_t *ctx) {
    if(time_sync_pending)return;
    if(!wifi_manager_is_connected()) {os_dialog_toast(ctx,"请先连接 Wi-Fi");return;}
    wifi_manager_note_net_activity();
    time_sync_pending=svc_time_ntp_refresh();
    os_dialog_toast(ctx,time_sync_pending?"正在联网校时…":"校时启动失败，请重试");
}
void time_sync_poll(ui_ctx_t *ctx) {
    if(!time_sync_pending)return;
    time_state_t state=svc_time_state();
    if(state==TIME_SYNCING)return;
    time_sync_pending=false;
    bool ok=state==TIME_NETWORK_VALID || state==TIME_GPS_VALID;
    if(ok){svc_rtc_save_now();changed=true;}
    os_dialog_toast(ctx,ok?"时间已同步（北京时间）":"校时失败，请检查网络后重试");
}

const char *const chime_names[]={"整点报时音","清脆提示音","柔和铃声","轻快和弦"};
void open_sound_menu(ui_ctx_t *ctx,int selected=0);
void sound_volume_selected(ui_ctx_t *ctx,int result,void *) {
    if(result>=0 && result<AUDIO_VOL_STEPS) {
        int volume=audio_player_vol_to_percent(result);
        if(volume>0)audio_player_set_muted(false);
        audio_player_set_volume(volume);
    }
    os_dialog_mark_handled(ctx);os_dialog_pop(ctx);os_dialog_pop(ctx);
    open_sound_menu(ctx,2);
}
void sound_selected(ui_ctx_t *ctx,int result,void *) {
    if(result<0)return;
    os_dialog_mark_handled(ctx);
    if(result==0) {
        toggle_hourly_chime();os_dialog_pop(ctx);open_sound_menu(ctx,0);
    } else if(result==1) {
        os_dialog_list(ctx,"报时铃声",chime_names,4,chime_index,[](ui_ctx_t *c,int i,void *) {
            if(i<0)return;
            if(i<4){chime_index=i;sound_to_save=(hourly_enabled?0x80:0)|i;}
            os_dialog_mark_handled(c);os_dialog_pop(c);os_dialog_pop(c);open_sound_menu(c,1);
        },nullptr);
    } else if(result==2) {
        char labels[AUDIO_VOL_STEPS][12];const char *items[AUDIO_VOL_STEPS];
        for(int i=0;i<AUDIO_VOL_STEPS;++i){std::snprintf(labels[i],sizeof(labels[i]),"%d%%",audio_player_vol_to_percent(i));items[i]=labels[i];}
        os_dialog_wheel(ctx,items,AUDIO_VOL_STEPS,audio_player_vol_to_step(audio_player_get_volume()),sound_volume_selected);
    } else if(result==3) {
        if(audio_player_is_muted() || audio_player_get_volume()==0){os_dialog_toast(ctx,"系统静音，请先调整音量");return;}
        pending_sound=chime_index;
        os_dialog_toast(ctx,"正在试听");
    }
}
void open_sound_menu(ui_ctx_t *ctx,int selected) {
    load_sound_settings();
    char toggle[40],tone[48],volume[40];
    std::snprintf(toggle,sizeof(toggle),"整点提醒：%s",hourly_enabled?"开":"关");
    std::snprintf(tone,sizeof(tone),"铃声：%s",chime_names[chime_index]);
    std::snprintf(volume,sizeof(volume),"音量设置 %d%%",audio_player_get_volume());
    const char *items[]={toggle,tone,volume,"试听当前铃声"};
    os_dialog_list(ctx,"提醒与声音",items,4,selected,sound_selected,nullptr);
}

struct WeatherMenuSnapshot {char city[32]{},status[64]{};int64_t at{};bool loading{};};
WeatherMenuSnapshot weather_menu_snapshot;
WeatherMenuSnapshot get_weather_menu_snapshot() {
    Guard lock;WeatherMenuSnapshot out{};
    std::snprintf(out.city,sizeof(out.city),"%s",model->city);
    std::snprintf(out.status,sizeof(out.status),"%s",model->status);
    out.at=model->weather_at;out.loading=model->loading;
    return out;
}
void open_weather_sync(ui_ctx_t *ctx,int selected=3);
void weather_sync_poll(ui_ctx_t *ctx,os_dlg_stack_t *dialog,void *) {
    auto now=get_weather_menu_snapshot();
    if(now.at==weather_menu_snapshot.at && now.loading==weather_menu_snapshot.loading &&
       !std::strcmp(now.city,weather_menu_snapshot.city) && !std::strcmp(now.status,weather_menu_snapshot.status))return;
    int selected=dialog->sel;os_dialog_pop(ctx);open_weather_sync(ctx,selected);
}
void weather_sync_selected(ui_ctx_t *ctx,int result,void *) {
    if(result<0)return;
    os_dialog_mark_handled(ctx);
    if(result==0 || result==2) {
        auto info=get_weather_menu_snapshot();
        os_dialog_toast_ms(ctx,result==0?info.city:info.status,3000);
        return;
    }
    if(result!=3)return;
    if(!wifi_manager_is_connected()){os_dialog_toast(ctx,"请先连接 Wi-Fi");return;}
    bool valid,busy;
    {Guard lock;valid=location_valid;busy=model->loading || parse_pending || refresh;}
    if(!valid){os_dialog_toast(ctx,"请先设置天气城市");return;}
    if(busy){os_dialog_toast(ctx,"天气正在同步，请稍候");return;}
    refresh=true;status("等待同步天气");
    os_dialog_toast(ctx,"正在同步天气…");
}
void open_weather_sync(ui_ctx_t *ctx,int selected) {
    weather_menu_snapshot=get_weather_menu_snapshot();
    char city[48],updated[48];char at[24]="尚未更新";
    if(weather_menu_snapshot.at>0 && svc_time_is_valid()) {
        time_t epoch=static_cast<time_t>(weather_menu_snapshot.at);tm local{};
        localtime_r(&epoch,&local);std::strftime(at,sizeof(at),"%m-%d %H:%M",&local);
    }
    std::snprintf(city,sizeof(city),"城市：%s",weather_menu_snapshot.city);
    std::snprintf(updated,sizeof(updated),"更新：%s",at);
    const char *items[]={city,updated,weather_menu_snapshot.loading?"正在同步天气…":weather_menu_snapshot.status,"立即同步"};
    os_dialog_list(ctx,"同步天气",items,4,selected,weather_sync_selected,nullptr);
    if(auto *dialog=os_dialog_top_mut(ctx))dialog->on_poll=weather_sync_poll;
}
void clock_menu_selected(ui_ctx_t *ctx,int result,void *) {
    if(result==0){os_dialog_mark_handled(ctx);time_sync_start(ctx);}
    else if(result==1)open_weather_sync(ctx);
    else if(result==2) {
        static const char *items[]={"天气时钟","星期图像","天气看板","温湿时钟","日历","温湿历史","聚合时钟","日程"};
        int selected;{Guard lock;selected=int(model->page);}
        os_dialog_list(ctx,"选择页面",items,int(Page::Count),selected,[](ui_ctx_t *,int i,void *) {
            if(i>=0 && i<int(Page::Count)){Guard lock;model->page=Page(i);model->month_offset=0;page_to_save=i;changed=true;}
        },nullptr);
    } else if(result==3) {
        static const char *items[]={"北京","上海","广州","深圳","杭州","成都","武汉","西安","南京","苏州","重庆","厦门","从存储卡读取城市"};
        os_dialog_list(ctx,"天气城市",items,13,0,[](ui_ctx_t *,int i,void *){if(i>=0)location_request=i==12?100:i;},nullptr);
    } else if(result==4)open_sound_menu(ctx);
}
void open_clock_menu(ui_ctx_t *ctx) {
    const char *items[]={"同步时间","同步天气","选择页面","天气城市","提醒与声音"};
    os_dialog_list(ctx,"天气时钟",items,5,0,clock_menu_selected,nullptr);
}
void tick(ui_ctx_t *ctx) {
    background_tick();
    if(!model)return;
    unsigned generation=location_generation.load();
    if(!active) {
        if(!worker_running && !http_owned && !city_lookup.owned && body){heap_caps_free(body);body=nullptr;}
        return;
    }
    if(os_screensaver_active())return;
    if(!worker_running)ensure_worker();
    time_sync_poll(ctx);
    static uint32_t last_todo_gen = todo_store_generation();
    uint32_t todo_gen = todo_store_generation();
    if (todo_gen != last_todo_gen) {
        last_todo_gen = todo_gen;
        alarm_memo_store_flush_nvs();
        if (ctx) ctx->needs_redraw = true;
    }
    if(refresh.exchange(false) || generation!=observed_generation){next_fetch=os_millis();observed_generation=generation;}
    if(wifi_ready && !http_owned && !parse_pending && wifi_manager_is_connected() &&
        int32_t(os_millis()-next_fetch)>=0 && netc_state()==NETC_IDLE) {
        float lat=0,lon=0;bool valid;
        {Guard lock;valid=location_valid;lat=latitude;lon=longitude;}
        if(valid) {
            if(!body)body=static_cast<char*>(heap_caps_malloc(16384,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
            if(body) {
                char url[384];int n=std::snprintf(url,sizeof(url),
                    "https://api.open-meteo.com/v1/forecast?latitude=%.5f&longitude=%.5f"
                    "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m,wind_direction_10m"
                    "&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset"
                    "&hourly=relative_humidity_2m"
                    "&forecast_days=7&timezone=Asia%%2FShanghai",double(lat),double(lon));
                netc_req_t req{};req.url=url;req.timeout_ms=12000;req.body=body;req.body_cap=16384;
                if(n>0 && size_t(n)<sizeof(url) && netc_start(&req)) {
                    std::strcpy(owned_url,url);
                    http_owned=true;discard_response=false;requested_generation=generation;
                    next_fetch=os_millis()+WeatherRefreshPeriod;Guard lock;model->loading=true;
                } else {
                    // netc_start may reserve the slot then fail to create its task.
                    if(netc_state()==NETC_ERR && !std::strcmp(netc_url(),url))netc_reset();
                    next_fetch=os_millis()+60000;status("网络繁忙或内存不足，稍后重试");
                }
            } else {next_fetch=os_millis()+60000;status("PSRAM 不足，无法更新天气");}
        }
    }
    static time_t last_slot=-1;
    static unsigned last_power=~0u;
    static unsigned last_connections=~0u;
    time_t now=std::time(nullptr);
    Page page;bool old_online,old_wifi_on,old_time_valid;
    {Guard lock;page=model->page;old_online=model->online;old_wifi_on=model->wifi_enabled;old_time_valid=model->time_valid;}
    bool wifi_on=wifi_manager_is_enabled();
    bool online=wifi_manager_is_connected();
    bool time_valid=cached_time_valid.load(std::memory_order_relaxed);
    time_t slot=now/(page_shows_seconds(page)?1:60);
    unsigned power=power_status_get();
    unsigned connections=connection_status_get();
    bool data_changed=changed.exchange(false);
    if(slot!=last_slot || data_changed || power!=last_power || connections!=last_connections || online!=old_online || wifi_on!=old_wifi_on || time_valid!=old_time_valid) {
        last_slot=slot;last_power=power;last_connections=connections;
        {Guard lock;
            model->now=now;localtime_r(&now,&model->local);model->time_valid=time_valid;
            model->wifi_enabled=wifi_on;
            model->online=online;
            model->sensor_valid=cached_sensor_valid.load(std::memory_order_relaxed);
            if(model->sensor_valid) {
                model->temperature=cached_temp_x100.load(std::memory_order_relaxed)/100.f;
                model->humidity=cached_humi_x100.load(std::memory_order_relaxed)/100.f;
            }
            board_battery_status_t battery{};
            if(board_battery_read_cached(&battery)==ESP_OK)model->battery=battery.percent;
        }
        if(ctx && (ctx->current_page==OS_PAGE_WEATHER_CLOCK||ctx->current_page==OS_PAGE_WEATHER_TODO))ctx->needs_redraw=true;
    }
}
void enter(ui_ctx_t *ctx) {
    if(!model_mutex)model_mutex=xSemaphoreCreateMutex();
    if(!model_mutex){os_dialog_toast(ctx,"内存不足");return;}
    if(!model) {
        void *p=heap_caps_malloc(sizeof(Model),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(!p){os_dialog_toast(ctx,"PSRAM 不足");return;}
        model=new(p)Model{};
        model->page=Page(svc_cfg_get_u8(ConfigNamespace,"page",int(Page::Schedule))%int(Page::Count));
    }
    load_sound_settings();
    if(!location_valid)load_config();
    {Guard lock;
        next_fetch=os_millis()+weather_refresh_remaining(std::time(nullptr),model->weather_at,
                                                         svc_time_is_valid(),model->weather.valid);
        observed_generation=location_generation.load();
    }
    pending_sound=-1;time_sync_pending=false;
    active=true;changed=true;ensure_worker();ctx->needs_redraw=true;
}
void leave(ui_ctx_t *) {
    active=false;time_sync_pending=false;pending_sound=-1;
    if(playing_memory)audio_player_stop_wav_memory(playing_memory);
    playing_memory=nullptr;
}
void pixel(void *ctx,int x,int y,bool black) {st7305_draw_pixel(static_cast<st7305_handle_t*>(ctx),x,y,static_cast<st7305_color_t>(black?0:1));}
const uint8_t *glyph(void *,const char *s,int &width) {
    if((unsigned char)*s<128){width=8;return FONT8X12?FONT8X12[(*s>=32 && *s<=126)?*s-32:0]:nullptr;}
    width=16;
    return font_zh16_ready()?font_zh16_get_bitmap_by_index(font_zh16_find_utf8(s)):nullptr;
}
void draw(ui_ctx_t *ctx) {
    if(!model)return;
    if(!render_model) {
        void *p=heap_caps_malloc(sizeof(Model),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(p)render_model=new(p)Model{};
    }
    if(render_model) {
        {Guard lock;std::memcpy(render_model,model,sizeof(Model));}
        render({ctx->lcd,pixel,glyph},*render_model);
    } else {
        Guard lock;render({ctx->lcd,pixel,glyph},*model);
    }
    power_status_draw(power_status_get(),240,16,pixel,ctx->lcd);
}
void action(ui_ctx_t *ctx,os_action_t a) {
    if(!model)return;
    if(a==OS_ACTION_LEFT || a==OS_ACTION_RIGHT) {
        Guard lock;model->page=next_page(model->page,a==OS_ACTION_RIGHT?1:-1);model->month_offset=0;
        page_to_save=int(model->page);ctx->needs_redraw=true;
    } else if(a==OS_ACTION_UP || a==OS_ACTION_DOWN) {
        Guard lock;
        if(model->page==Page::Calendar)model->month_offset=std::max(-24,std::min(24,model->month_offset+(a==OS_ACTION_DOWN?1:-1)));
        else {model->page=next_page(model->page,a==OS_ACTION_DOWN?1:-1);page_to_save=int(model->page);}
        ctx->needs_redraw=true;
    } else if(a==OS_ACTION_CONFIRM || a==OS_ACTION_LONG_PRESS) {
        open_clock_menu(ctx);
    }
}
const os_module_t module={
    .name="weather_clock",.page_id=OS_PAGE_WEATHER_CLOCK,
    .on_enter=enter,.on_exit=leave,.render=draw,.action=action,.touch=nullptr,
    .poll=nullptr,.modal=false,.fullscreen=true,.swipe_back_disabled=false,
    .no_bottom_shield=false,.exit_confirm=true,.keep_on_idle=true,.defer_exit=false
};

/* ==================== 独立应用「天气-待办」 ====================
 * 复用天气时钟的数据模型/天气拉取线程，只渲染日程页（天气 + 今天要做 + 周历），
 * 多了待办分页：每页 5 条，左/上=上一页，右/下=下一页（循环），确认键开菜单。 */
int todo_page_count() {
    if(!model) return 1;
    int total=todo_store_count()+memo_store_count();
    int pages=(total+4)/5;
    return pages<1?1:pages;
}
void enter_todo(ui_ctx_t *ctx) {
    todo_page_index.store(0);
    enter(ctx);
}
void draw_todo(ui_ctx_t *ctx) {
    if(!model)return;
    if(!render_model) {
        void *p=heap_caps_malloc(sizeof(Model),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(p)render_model=new(p)Model{};
    }
    if(render_model) {
        {Guard lock;std::memcpy(render_model,model,sizeof(Model));}
        render_model->page=Page::Schedule;
        render_model->todo_standalone=true;
        render_model->todo_page=todo_page_index.load();
        render({ctx->lcd,pixel,glyph},*render_model);
        power_status_draw(power_status_get(),240,16,pixel,ctx->lcd);
    }
}
void open_todo_menu(ui_ctx_t *ctx);
void todo_menu_selected(ui_ctx_t *ctx,int result,void *) {
    if(result==0){os_dialog_mark_handled(ctx);time_sync_start(ctx);}
    else if(result==1)open_weather_sync(ctx);
    else if(result==2) {
        static const char *items[]={"北京","上海","广州","深圳","杭州","成都","武汉","西安","南京","苏州","重庆","厦门","从存储卡读取城市"};
        os_dialog_list(ctx,"天气城市",items,13,0,[](ui_ctx_t *,int i,void *){if(i>=0)location_request=i==12?100:i;},nullptr);
    }
}
void open_todo_menu(ui_ctx_t *ctx) {
    const char *items[]={"同步时间","同步天气","天气城市"};
    os_dialog_list(ctx,"天气-待办",items,3,0,todo_menu_selected,nullptr);
}
void action_todo(ui_ctx_t *ctx,os_action_t a) {
    if(!model)return;
    if(a==OS_ACTION_LEFT || a==OS_ACTION_UP || a==OS_ACTION_RIGHT || a==OS_ACTION_DOWN) {
        int pages=todo_page_count();
        int cur=todo_page_index.load();
        if(pages<=1) cur=0;
        else {
            int dir=(a==OS_ACTION_RIGHT || a==OS_ACTION_DOWN)?1:-1;
            cur+=dir;
            if(cur<0)cur=pages-1;
            if(cur>=pages)cur=0;
        }
        todo_page_index.store(cur);
        ctx->needs_redraw=true;
    } else if(a==OS_ACTION_CONFIRM || a==OS_ACTION_LONG_PRESS) {
        open_todo_menu(ctx);
    }
}
const os_module_t todo_module={
    .name="weather_todo",.page_id=OS_PAGE_WEATHER_TODO,
    .on_enter=enter_todo,.on_exit=leave,.render=draw_todo,.action=action_todo,.touch=nullptr,
    .poll=nullptr,.modal=false,.fullscreen=true,.swipe_back_disabled=false,
    .no_bottom_shield=false,.exit_confirm=true,.keep_on_idle=true,.defer_exit=false
};
const os_service_t service={.name="weather_clock",.tick=tick,.render=nullptr,.touch=nullptr,.overlay_top=false};

/* 屏保模块：渲染天气时钟的「天气时钟」(Page::Weather) 与「温湿时钟」(Page::Indoor)。
 * 运行在屏保监督任务 (PSRAM 栈)，严禁访问 NVS/SPIFFS。 */
Model *ss_model=nullptr;
int ss_render_page(st7305_handle_t *lcd,uint32_t now_ms,Page page) {
    if(!lcd || !ss_model)return 0;
    static time_t last_min=-1;
    static uint32_t last_session=0;
    static unsigned last_power=~0u;
    static unsigned last_connections=~0u;
    static time_t last_weather_at=0;
    static Page last_page=Page::Count;
    static uint32_t next_sample=0;
    static bool had_prev=false;
    static float prev_t=0,prev_h=0;
    bool sensor_changed=false;
    if(next_sample==0 || int32_t(now_ms-next_sample)>=0) {
        float t=0,h=0;
        bool ok=false;
        if(active && model && model_mutex && xSemaphoreTake(model_mutex,0)==pdTRUE) {
            ok=model->sensor_valid;
            t=model->temperature;h=model->humidity;
            xSemaphoreGive(model_mutex);
        } else if(cached_sensor_valid.load(std::memory_order_relaxed)) {
            ok=true;
            t=cached_temp_x100.load(std::memory_order_relaxed)/100.f;
            h=cached_humi_x100.load(std::memory_order_relaxed)/100.f;
        }
        if(ok != ss_model->sensor_valid) sensor_changed=true;
        ss_model->sensor_valid=ok;
        if(ok) {
            if(!had_prev || std::fabs(t-prev_t)>=0.05f || std::fabs(h-prev_h)>=0.5f) {
                sensor_changed=true;
            }
            if(had_prev) {
                ss_model->history.temperature_trend=(t-prev_t>0.15f)?1:((t-prev_t<-0.15f)?-1:0);
                ss_model->history.humidity_trend=(h-prev_h>0.5f)?1:((h-prev_h<-0.5f)?-1:0);
            }
            prev_t=t;prev_h=h;had_prev=true;
            ss_model->temperature=t;ss_model->humidity=h;ss_model->sensor_valid=true;
        }
        next_sample=now_ms+60000;
    }
    bool weather_updated=false;
    if(page==Page::Weather && model && model_mutex && xSemaphoreTake(model_mutex,0)==pdTRUE) {
        if(model->weather_at!=last_weather_at) {
            last_weather_at=model->weather_at;
            weather_updated=true;
        }
        std::memcpy(ss_model->city,model->city,sizeof(ss_model->city));
        ss_model->weather=model->weather;
        xSemaphoreGive(model_mutex);
    }
    time_t now=std::time(nullptr);
    time_t cur_min=now/60;
    uint32_t session=wp_screensaver_session();
    unsigned power=power_status_get();
    unsigned connections=connection_status_get();
    bool wifi_on=wifi_manager_is_enabled();
    bool online=wifi_manager_is_connected();
    static bool last_wifi_on=true, last_online=false;
    if(!sensor_changed && !weather_updated && session==last_session && cur_min==last_min &&
       page==last_page && power==last_power && connections==last_connections &&
       wifi_on==last_wifi_on && online==last_online)return 0;
    last_session=session;
    last_power=power;
    last_connections=connections;
    last_wifi_on=wifi_on;
    last_online=online;
    last_min=cur_min;last_page=page;
    ss_model->page=page;
    ss_model->hide_seconds=true;
    ss_model->now=now;
    localtime_r(&now,&ss_model->local);
    ss_model->time_valid=cached_time_valid.load(std::memory_order_relaxed);
    ss_model->wifi_enabled=wifi_on;
    ss_model->online=online;
    int bat=cached_battery.load(std::memory_order_relaxed);
    if(bat>=0)ss_model->battery=bat;
    render({lcd,pixel,glyph},*ss_model);
    power_status_draw(power,240,16,pixel,lcd);
    return 1;
}
int climate_screensaver_render(st7305_handle_t *lcd,uint32_t now_ms) {
    return ss_render_page(lcd,now_ms,Page::Indoor);
}
int weather_screensaver_render(st7305_handle_t *lcd,uint32_t now_ms) {
    (void)now_ms;
    if(!lcd || !ss_model || !model || !model_mutex)return 0;
    // Never block the supervisor on the UI/network owner.
    if(xSemaphoreTake(model_mutex,0)!=pdTRUE)return 0;
    ss_model->weather=model->weather;
    ss_model->weather_at=model->weather_at;
    std::memcpy(ss_model->city,model->city,sizeof(ss_model->city));
    xSemaphoreGive(model_mutex);
    time_t now=std::time(nullptr);
    ss_model->now=now;localtime_r(&now,&ss_model->local);
    ss_model->time_valid=cached_time_valid.load(std::memory_order_relaxed);
    ss_model->battery=cached_battery.load(std::memory_order_relaxed);
    unsigned power=power_status_get(),connections=connection_status_get();
    static WallpaperFrameGate gate;
    WallpaperFrame frame{};
    frame.minute=now/60;frame.weather_at=ss_model->weather_at;
    frame.generation=location_generation.load();frame.session=wp_screensaver_session();
    frame.power=power;frame.connections=connections;frame.battery=ss_model->battery;
    frame.time_valid=ss_model->time_valid;
    if(!gate.draw(frame))return 0;
    render_weather_wallpaper({lcd,pixel,glyph},*ss_model,power,connections);
    return 1;
}
const wp_module_t climate_wp={
    .id=WP_PROG_CLIMATE,.name="温湿时钟",.render=climate_screensaver_render,.idle_ms=1000,.owns_statusbar=true
};
const wp_module_t weather_wp={
    .id=WP_PROG_WEATHER,.name="天气时钟",.render=weather_screensaver_render,.idle_ms=1000,.owns_statusbar=true
};
}
extern "C" void weather_clock_prepare_mcp(void) {
    // Main task only: load the shared cache/city before the PSRAM voice task reads it.
    ensure_model();
}
extern "C" bool weather_clock_get_weather_mcp(char *reply, size_t capacity) {
    if (!model || !model_mutex) {
        if (reply && capacity) std::snprintf(reply,capacity,"天气时钟数据不可用，请先打开天气时钟并同步天气");
        return false;
    }
    Weather weather{}; char city[32]; int64_t fetched_at;
    {
        Guard lock;
        weather=model->weather;
        std::snprintf(city,sizeof(city),"%s",model->city);
        fetched_at=model->weather_at;
    }
    return format_weather_snapshot(city,weather,fetched_at,std::time(nullptr),
                                   cached_time_valid.load(),reply,capacity);
}
extern "C" bool weather_clock_set_city_mcp(const char *city, char *reply, size_t reply_cap) {
    if(!city || !city[0] || !model || !model_mutex)return false;
    for(int i=0;i<int(sizeof(Cities)/sizeof(Cities[0]));++i) {
        if(xiaozhi_city_matches(city,Cities[i].name)) {
            cancel_city_lookup();
            location_request.store(i,std::memory_order_release);
            if(reply && reply_cap)std::snprintf(reply,reply_cap,"城市切换已排队；请读取天气缓存确认实际城市。");
            return true;
        }
    }
    bool queued=queue_city_lookup(city);
    if(reply && reply_cap)std::snprintf(reply,reply_cap,queued?
        "城市查询已排队，尚未完成设置；请稍后读取天气缓存确认城市，未找到或重名时需补充市县全名及省份。":
        "城市名称无效或天气服务尚未准备好");
    return queued;
}
extern "C" void weather_clock_flush_mcp_city(void);
extern "C" bool weather_clock_web_set_city(const char *city) {
    /* 2026-12-17: 网页 /wifi/ 设置天气城市。天气时钟没打开过也要能用：先确保模型在。 */
    if(!city || !city[0]) return false;
    if(!model && !ensure_model()) return false;
    bool ok = weather_clock_set_city_mcp(city, nullptr, 0);
    if(ok) {
        /* 内置城市：立即落地，不等天气线程被唤醒；否则天气页没打开时请求一直挂着、NVS 存不上 */
        weather_clock_flush_mcp_city();
    }
    return ok;
}
extern "C" void weather_clock_flush_mcp_city(void) {
    int req=location_request.exchange(-1,std::memory_order_acq_rel);
    if(req>=0 && req<int(sizeof(Cities)/sizeof(Cities[0]))) {
        if(ensure_model()) {
            const auto &c=Cities[req];
            set_location(c.latitude,c.longitude,c.name);
        }
    }
}
extern "C" bool weather_clock_get_environment_cached(float *temperature, float *humidity) {
    if (!temperature || !humidity || !cached_sensor_valid.load(std::memory_order_relaxed)) return false;
    *temperature = cached_temp_x100.load(std::memory_order_relaxed) / 100.f;
    *humidity = cached_humi_x100.load(std::memory_order_relaxed) / 100.f;
    return true;
}
extern "C" bool weather_clock_get_home_weather(char *city, size_t capacity, Weather *weather) {
    if (!city || !capacity || !weather || !model || !model_mutex) return false;
    Guard lock;
    std::snprintf(city, capacity, "%s", model->city);
    *weather = model->weather;
    return weather->valid;
}
extern "C" void weather_clock_get_home_weather_update(char *label,size_t capacity) {
    if(!label || !capacity)return;
    if(!model || !model_mutex){std::snprintf(label,capacity,"天气尚未更新");return;}
    Guard lock;
    format_weather_update(label,capacity,model->weather.valid,wifi_manager_is_connected(),model->weather_at);
}
extern "C" void weather_clock_background_tick(void) {
    background_tick();
}
extern "C" void os_page_weather_clock_register(void) {
    load_sound_settings();
    os_register(&module);os_register(&todo_module);os_register_service(&service);
    void *p=heap_caps_malloc(sizeof(Model),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(p)ss_model=new(p)Model{};
    wp_register_module(&weather_wp);
    wp_register_module(&climate_wp);
    /* 默认屏保设为天气时钟（除非用户在壁纸设置中显式保存过其他壁纸） */
    int saved=int(svc_cfg_get_i32("os_wp","prog",WP_PROG_WEATHER));
    if(saved==WP_PROG_WEATHER || saved==WP_PROG_CLIMATE)wp_set_program(saved);
}
