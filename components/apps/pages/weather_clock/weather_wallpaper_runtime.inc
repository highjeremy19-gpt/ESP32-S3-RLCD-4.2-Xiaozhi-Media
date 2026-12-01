// Included inside page_weather_clock.cpp's namespace. UI/internal-RAM task only;
// the PSRAM supervisor only reads snapshots and draws pixels.
struct WallpaperNetwork {
    WallpaperRefresh weather, time;
    bool window{}, weather_wait{}, time_wait{}, time_started{};
    uint32_t started{};
} wallpaper_network;
struct HomeWeatherNetwork {
    static constexpr uint32_t Period=2u*60*60*1000;
    uint32_t next{};
    int64_t stamp{};
    unsigned generation{};
    bool initialized{},pending{};
} home_weather_network;

static uint32_t wallpaper_age(time_t now,int64_t at,bool valid) {
    if(!valid || at<=0 || now<at)return WallpaperRefresh::Period/1000;
    return uint32_t(std::min<int64_t>(now-at,WallpaperRefresh::Period/1000));
}
// Shared HTTP adapter; callers own cadence and Wi-Fi policy.
bool start_weather_request(uint32_t tick_ms,unsigned generation) {
    float lat=0,lon=0;{Guard lock;lat=latitude;lon=longitude;}
    if(!body)body=static_cast<char*>(heap_caps_malloc(16384,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if(!body)return false;
    char url[384];int n=std::snprintf(url,sizeof(url),
        "https://api.open-meteo.com/v1/forecast?latitude=%.5f&longitude=%.5f"
        "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m,wind_direction_10m"
        "&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset"
        "&forecast_days=7&timezone=Asia%%2FShanghai",double(lat),double(lon));
    netc_req_t req{};req.url=url;req.timeout_ms=12000;req.body=body;req.body_cap=16384;
    if(n>0 && size_t(n)<sizeof(url) && netc_start(&req)) {
        std::strcpy(owned_url,url);http_owned=true;discard_response=false;
        requested_generation=generation;next_fetch=tick_ms+15*60*1000;
        {Guard lock;model->loading=true;}return true;
    }
    if(netc_state()==NETC_ERR && !std::strcmp(netc_url(),url))netc_reset();
    return false;
}
void weather_wallpaper_background_tick(uint32_t tick_ms) {
    auto &w=wallpaper_network;
    bool in_wallpaper=os_screensaver_active() && wp_get_program()==WP_PROG_WEATHER;
    bool in_home=!os_screensaver_active() && os_current_page()==OS_PAGE_MAIN;
    if((in_wallpaper || in_home) && !model)ensure_model();
    if(!model)return;
    time_t now=std::time(nullptr);
    bool valid=svc_time_is_valid();
    int64_t weather_at;bool weather_valid;
    {Guard lock;weather_at=model->weather_at;weather_valid=model->weather.valid;}
    long sync_at=0;svc_time_ntp_status(nullptr,&sync_at);
    w.weather.observe(tick_ms,weather_at,weather_valid,wallpaper_age(now,weather_at,valid));
    w.time.observe(tick_ms,sync_at,sync_at>0,wallpaper_age(now,sync_at,valid));
    if(w.window) {
        if(!w.weather.due(tick_ms))w.weather_wait=false;
        if(!w.time.due(tick_ms) || svc_time_gps_fresh())w.time_wait=false;
    }
    unsigned generation=location_generation.load();
    auto &home=home_weather_network;
    if(in_home) {
        bool forced=refresh.exchange(false);
        bool city_changed=home.initialized && generation!=home.generation;
        if(!home.initialized || home.stamp!=weather_at || city_changed || forced) {
            uint32_t age=wallpaper_age(now,weather_at,valid);
            uint32_t remaining=weather_valid && age<HomeWeatherNetwork::Period/1000
                ?HomeWeatherNetwork::Period-age*1000:0;
            home.next=tick_ms+((city_changed || forced)?0:remaining);
            home.stamp=weather_at;home.generation=generation;home.initialized=true;
        }
    }
    if(http_owned && (std::strcmp(netc_url(),owned_url) || netc_state()==NETC_IDLE)) {
        http_owned=false;discard_response=true;next_fetch=tick_ms+60000;
        if(home.pending){home.next=tick_ms+60000;home.pending=false;}
        status("网络请求已结束，稍后重试");
        {Guard lock;model->loading=false;}
        if(w.window && w.weather_wait){w.weather.failed(tick_ms);w.weather_wait=false;}
    }
    if(http_owned) {
        auto state=netc_state();
        if(((!active && !in_wallpaper && !in_home) || generation!=requested_generation) && state==NETC_RUN) {
            discard_response=true;netc_cancel();
        }
        if(state==NETC_DONE || state==NETC_ERR) {
            bool ok=false;
            if((active || in_wallpaper || in_home) && generation==requested_generation && !discard_response &&
               state==NETC_DONE && netc_http()==200) {
                body_length=netc_len();
                if(active && !in_wallpaper && !in_home)parse_pending=true;
                else {
                    Weather result{};
                    ok=parse_weather(body,body_length,result);
                    if(ok) {
                        Guard lock;model->weather=result;model->weather_at=std::time(nullptr);
                        w.weather.succeeded(tick_ms,model->weather_at);
                        std::strcpy(model->status,"天气已更新 · Open-Meteo");
                        changed=true;
                    }
                }
            } else if(active && !discard_response)status("天气更新失败，稍后重试");
            netc_reset();http_owned=false;
            {Guard lock;model->loading=false;}
            if(home.pending) {
                home.next=tick_ms+(ok?HomeWeatherNetwork::Period:60000u);
                if(generation!=requested_generation)home.next=tick_ms;
                if(ok){Guard lock;home.stamp=model->weather_at;}
                home.pending=false;
            }
            if(w.window && w.weather_wait && !parse_pending) {
                if(!ok)w.weather.failed(tick_ms);
                w.weather_wait=false;
            }
        }
    }
    if(w.window && (!in_wallpaper || uint32_t(tick_ms-w.started)>=45000u)) {
        if(in_wallpaper) {
            if(w.weather_wait)w.weather.failed(tick_ms);
            if(w.time_wait)w.time.failed(tick_ms);
            if(http_owned && !std::strcmp(netc_url(),owned_url)) {
                discard_response=true;netc_cancel();
            }
        }
        w.window=false;wp_ss_set_wifi_hold(false);
    }
    if(in_home) {
        // Home never wakes manually disabled Wi-Fi or takes a persistent lease.
        if(location_valid && !http_owned && !parse_pending && wifi_manager_is_connected() &&
           int32_t(tick_ms-home.next)>=0 && netc_state()==NETC_IDLE) {
            bool started=start_weather_request(tick_ms,generation);
            home.pending=started;
            home.next=tick_ms+(started?HomeWeatherNetwork::Period:60000u);
        }
        return;
    }
    if(!in_wallpaper)return;
    if(!w.window) {
        bool weather_due=location_valid && w.weather.due(tick_ms);
        bool time_due=w.time.due(tick_ms) && !svc_time_gps_fresh();
        if(!weather_due && !time_due)return;
        // Manual Wi-Fi off remains off. Back off rather than retrying every tick.
        if(!wp_ss_request_wifi()) {
            wp_ss_set_wifi_hold(false);
            if(weather_due)w.weather.failed(tick_ms);
            if(time_due)w.time.failed(tick_ms);
            return;
        }
        w.window=true;w.started=tick_ms;w.weather_wait=weather_due;
        w.time_wait=time_due;w.time_started=false;
    }
    if(!w.weather_wait && !w.time_wait) {
        w.window=false;wp_ss_set_wifi_hold(false);return;
    }
    // An asynchronous wallpaper shutdown might still be completing at window start.
    wp_ss_request_wifi();
    if(!wifi_manager_is_connected())return;
    if(w.time_wait) {
        if(!w.time_started){svc_time_ntp_sync();w.time_started=true;}
        else if(svc_time_state()!=TIME_SYNCING) {
            // Success is observed at the next tick; no repeated start on failure.
            long at=0;svc_time_ntp_status(nullptr,&at);
            if(at!=w.time.stamp)w.time.observe(tick_ms,at,true,0);
            else w.time.failed(tick_ms);
            w.time_wait=false;
        }
    }
    if(w.weather_wait && !http_owned && !parse_pending && netc_state()==NETC_IDLE) {
        bool started=start_weather_request(tick_ms,generation);
        if(!started){w.weather.failed(tick_ms);w.weather_wait=false;}
    }
}
