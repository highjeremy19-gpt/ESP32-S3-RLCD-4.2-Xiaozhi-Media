// Exercise the production UI adapter with deterministic radio/HTTP/time services.
#include "weather_core.h"
#include "weather_cache.h"
#include "weather_wallpaper_policy.h"
#include <atomic>
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
using namespace weather_clock;
namespace {
constexpr int OS_PAGE_MAIN=0,WP_PROG_WEATHER=3,NETC_IDLE=0,NETC_RUN=1,NETC_DONE=2,NETC_ERR=3,TIME_SYNCING=1;
constexpr int MALLOC_CAP_SPIRAM=1,MALLOC_CAP_8BIT=2;
Model storage,*model=&storage;
struct Guard {};
bool active,http_owned,parse_pending,discard_response,location_valid=true,changed;
std::atomic<bool> refresh{false};
int page=1;
int os_current_page(){return page;}
unsigned requested_generation;
std::atomic<unsigned> location_generation{1};
uint32_t next_fetch;
float latitude=31,longitude=121;
char buffer[16384],*body=buffer,owned_url[384];size_t body_length;
bool wallpaper=true,enabled=true,connected=true,radio_owned=true,hold,parse_ok=true;
int http_state,clock_state,requests,syncs,resets,cancels;
char request_url[384];long sync_at;
struct netc_req_t {const char *url;int timeout_ms;char *body;size_t body_cap;};
bool os_screensaver_active(){return wallpaper;}
int wp_get_program(){return WP_PROG_WEATHER;}
bool ensure_model(){return true;}
bool svc_time_is_valid(){return true;}
bool accept_weather(const Weather &weather,unsigned){model->weather=weather;model->weather_at=std::time(nullptr);changed=true;return true;}
bool svc_time_gps_fresh(){return false;}
void svc_time_ntp_status(uint32_t *,long *at){*at=sync_at;}
void svc_time_ntp_sync(){++syncs;clock_state=TIME_SYNCING;}
int svc_time_state(){return clock_state;}
void wp_ss_set_wifi_hold(bool value){hold=value;}
bool wp_ss_request_wifi(){if(!enabled && !radio_owned)return false;hold=true;enabled=true;return true;}
bool wifi_manager_is_connected(){return enabled && connected;}
const char *netc_url(){return request_url;}
int netc_state(){return http_state;}
int netc_http(){return 200;}
size_t netc_len(){return 2;}
void netc_reset(){++resets;http_state=NETC_IDLE;}
void netc_cancel(){++cancels;http_state=NETC_ERR;}
bool netc_start(const netc_req_t *req){++requests;std::strcpy(request_url,req->url);http_state=NETC_RUN;return true;}
void *heap_caps_malloc(size_t n,int){return std::malloc(n);}
void status(const char *){}
#include "weather_wallpaper_runtime.inc"
void reset(bool fresh=true) {
    storage={};storage.weather.valid=fresh;storage.weather_at=fresh?std::time(nullptr):0;
    active=http_owned=parse_pending=discard_response=hold=false;
    location_valid=wallpaper=enabled=connected=radio_owned=parse_ok=true;
    location_generation=1;requested_generation=1;
    sync_at=fresh?std::time(nullptr):0;
    http_state=clock_state=requests=syncs=resets=cancels=0;
    owned_url[0]=request_url[0]=0;wallpaper_network={};
    page=1;next_fetch=0;changed=false;refresh=false;home_weather_network={};
}
}
namespace weather_clock {
bool parse_weather(const char *,size_t,Weather &out){out.valid=parse_ok;return parse_ok;}
}
int main() {
    reset(false);wallpaper=false;page=OS_PAGE_MAIN;
    weather_wallpaper_background_tick(1000);assert(requests==1 && http_owned && !hold && syncs==0);
    http_state=NETC_DONE;weather_wallpaper_background_tick(2000);
    assert(storage.weather.valid && !http_owned && !parse_pending);
    weather_wallpaper_background_tick(7201999);assert(requests==1);
    weather_wallpaper_background_tick(7202000);assert(requests==2);
    parse_ok=false;http_state=NETC_DONE;weather_wallpaper_background_tick(7203000);
    assert(storage.weather.valid); // Failed refresh retains the last result.
    weather_wallpaper_background_tick(7262999);assert(requests==2);
    weather_wallpaper_background_tick(7263000);assert(requests==3);

    reset(false);wallpaper=false;page=OS_PAGE_MAIN;connected=false;
    weather_wallpaper_background_tick(1000);assert(requests==0);
    connected=true;weather_wallpaper_background_tick(2000);assert(requests==1);
    page=1;weather_wallpaper_background_tick(3000);assert(cancels==1);
    weather_wallpaper_background_tick(4000);assert(!http_owned);
    page=OS_PAGE_MAIN;weather_wallpaper_background_tick(5000);assert(requests==1);
    weather_wallpaper_background_tick(64000);assert(requests==2);

    reset(false);wallpaper=false;page=OS_PAGE_MAIN;enabled=false;
    weather_wallpaper_background_tick(1000);assert(!enabled && requests==0 && !hold);
    enabled=true;http_state=NETC_RUN;std::strcpy(request_url,"another-service");
    weather_wallpaper_background_tick(2000);assert(requests==0 && resets==0 && cancels==0);
    http_state=NETC_IDLE;weather_wallpaper_background_tick(3000);assert(requests==1);

    reset();wallpaper=false;page=OS_PAGE_MAIN;
    weather_wallpaper_background_tick(1000);assert(requests==0);
    page=1;weather_wallpaper_background_tick(2000);
    page=OS_PAGE_MAIN;weather_wallpaper_background_tick(3000);assert(requests==0);
    weather_wallpaper_background_tick(7201000);assert(requests==1);

    reset();wallpaper=false;page=OS_PAGE_MAIN;
    weather_wallpaper_background_tick(1000);assert(requests==0);
    ++location_generation;weather_wallpaper_background_tick(2000);assert(requests==1);

    reset(); // Restored weather one hour old keeps the original two-hour deadline.
    wallpaper=false;page=OS_PAGE_MAIN;storage.weather_at-=3600;
    weather_wallpaper_background_tick(1000);assert(requests==0);
    weather_wallpaper_background_tick(3600999);assert(requests==0);
    connected=false;weather_wallpaper_background_tick(3601000);assert(requests==0);
    connected=true;weather_wallpaper_background_tick(3602000);assert(requests==1);

    reset(); // Wallpaper weather and time stay on six-hour deadlines.
    weather_wallpaper_background_tick(1000);assert(requests==0);
    weather_wallpaper_background_tick(1000+WeatherRefreshPeriod);assert(requests==0 && syncs==0);
    weather_wallpaper_background_tick(999+WallpaperRefresh::Period);assert(requests==0 && syncs==0);
    weather_wallpaper_background_tick(1000+WallpaperRefresh::Period);assert(requests==1 && syncs==1);

    reset();weather_wallpaper_background_tick(1000);
    active=true; // Wallpaper over the weather app must not depend on its stopped worker.
    assert(!hold && requests==0 && syncs==0);
    weather_wallpaper_background_tick(1000+WallpaperRefresh::Period);
    assert(hold && requests==1 && syncs==1 && http_owned);
    http_state=NETC_DONE;sync_at+=WallpaperRefresh::Period/1000;clock_state=0;
    weather_wallpaper_background_tick(2000+WallpaperRefresh::Period);
    weather_wallpaper_background_tick(3000+WallpaperRefresh::Period);
    assert(!hold && !http_owned && !parse_pending && !wallpaper_network.window);
    wallpaper=false;weather_wallpaper_background_tick(4000+WallpaperRefresh::Period);
    wallpaper=true;weather_wallpaper_background_tick(5000+WallpaperRefresh::Period);
    assert(requests==1 && syncs==1); // Re-entry never postpones or duplicates work.

    reset(false);enabled=false;radio_owned=false;
    weather_wallpaper_background_tick(1000);
    assert(!enabled && !hold && requests==0);
    assert(!wallpaper_network.weather.due(2000));

    reset(false);connected=false;
    weather_wallpaper_background_tick(1000);assert(hold);
    weather_wallpaper_background_tick(46000);
    assert(!hold && !wallpaper_network.window && requests==0);
    assert(!wallpaper_network.weather.due(46001));

    reset(false);parse_ok=false;weather_wallpaper_background_tick(1000);
    http_state=NETC_DONE;clock_state=0;
    weather_wallpaper_background_tick(2000);
    weather_wallpaper_background_tick(3000);
    assert(!storage.weather.valid && !hold && !wallpaper_network.window);
    assert(!wallpaper_network.weather.due(3000) && !wallpaper_network.time.due(3000));

    reset(false);weather_wallpaper_background_tick(1000);
    wallpaper=false;weather_wallpaper_background_tick(2000);
    assert(!hold && cancels==1); // Input exits immediately; shared HTTP drains later.

    reset(false);weather_wallpaper_background_tick(1000);
    std::strcpy(request_url,"another-service");http_state=NETC_DONE;
    weather_wallpaper_background_tick(2000);
    assert(!http_owned && resets==0 && cancels==0); // Never reset someone else's slot.

    reset();wallpaper=false;active=true;http_owned=true;
    std::strcpy(owned_url,"foreground");std::strcpy(request_url,owned_url);http_state=NETC_DONE;
    weather_wallpaper_background_tick(1000);
    assert(parse_pending && resets==1 && !http_owned);
    std::puts("weather runtime: two-hour home, six-hour wallpaper, offline/retry/city/ownership PASS");
}
