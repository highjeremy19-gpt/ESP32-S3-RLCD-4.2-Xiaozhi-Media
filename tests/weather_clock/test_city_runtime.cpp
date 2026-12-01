#include "weather_core.h"
#include "weather_city.h"
#include <atomic>
#include <cassert>
#include <cstdlib>
#include <cstring>
using namespace weather_clock;
namespace {
constexpr int NETC_IDLE=0,NETC_RUN=1,NETC_DONE=2,NETC_ERR=3,MALLOC_CAP_SPIRAM=1,MALLOC_CAP_8BIT=2;
Model storage,*model=&storage;bool model_mutex=true,changed=false,http_owned=false,parse_pending=false;
struct Guard {Guard(){} ~Guard(){}};
std::atomic<int> location_request{-1};std::atomic<unsigned> location_generation{1};
bool connected=true,start_ok=true;int state=NETC_IDLE,http=200,sets=0,resets=0,cancels=0;
char buffer[16384],*body=buffer,url[384];size_t length;
struct netc_req_t {const char *url;int timeout_ms;char *body;size_t body_cap;};
bool wifi_manager_is_connected(){return connected;}
int netc_state(){return state;}int netc_http(){return http;}
size_t netc_len(){return length;}const char *netc_url(){return url;}
void netc_cancel(){++cancels;state=NETC_ERR;}
void netc_reset(){++resets;state=NETC_IDLE;}
bool netc_start(const netc_req_t *req){if(!start_ok)return false;std::strcpy(url,req->url);state=NETC_RUN;return true;}
void *heap_caps_malloc(size_t n,int){return std::malloc(n);}
void status(const char *s){std::snprintf(storage.status,sizeof(storage.status),"%s",s);}
void set_location(float,float,const char *name){++sets;++location_generation;std::strcpy(storage.city,name);storage.weather={};}
#include "weather_city_runtime.inc"
void complete(const char *json){std::strcpy(buffer,json);length=std::strlen(json);state=NETC_DONE;}
}
int main(){
    std::strcpy(storage.city,"深圳");storage.weather.valid=true;
    assert(queue_city_lookup("佛山"));assert(sets==0 && storage.weather.valid);
    assert(city_lookup_tick());assert(std::strstr(url,"geocoding-api"));
    complete(R"({"results":[{"name":"佛山市","latitude":23,"longitude":113}]})");
    assert(!city_lookup_tick());assert(sets==1 && !std::strcmp(storage.city,"佛山市"));
    storage.weather.valid=true;
    assert(queue_city_lookup("东莞"));assert(city_lookup_tick());http=500;state=NETC_DONE;
    assert(!city_lookup_tick() && sets==1 && storage.weather.valid);http=200;
    assert(queue_city_lookup("朝阳市"));assert(city_lookup_tick());
    complete(R"({"results":[{"name":"朝阳市","latitude":41,"longitude":120},{"name":"朝阳市","latitude":30,"longitude":110}]})");
    assert(!city_lookup_tick() && sets==1 && storage.weather.valid);
    assert(queue_city_lookup("不存在市"));assert(city_lookup_tick());complete("{}");
    assert(!city_lookup_tick() && sets==1 && storage.weather.valid);
    assert(queue_city_lookup("东莞"));assert(city_lookup_tick());
    assert(queue_city_lookup("朝阳市,辽宁"));assert(city_lookup_tick() && cancels==1);
    assert(city_lookup_tick()); // discard old response, start latest request
    complete(R"({"results":[{"name":"朝阳市","latitude":41,"longitude":120,"admin1":"辽宁"}]})");
    assert(!city_lookup_tick() && sets==2 && !std::strcmp(storage.city,"朝阳市"));
    assert(queue_city_lookup("东莞"));assert(city_lookup_tick());cancel_city_lookup();
    assert(city_lookup_tick());assert(!city_lookup_tick() && sets==2);
    connected=false;assert(queue_city_lookup("佛山"));assert(!city_lookup_tick() && sets==2);
    connected=true;http_owned=true;assert(queue_city_lookup("东莞"));
    assert(!city_lookup_tick() && state==NETC_IDLE);http_owned=false;parse_pending=true;
    assert(!city_lookup_tick());parse_pending=false;assert(city_lookup_tick());
    ++location_generation;complete(R"({"results":[{"name":"东莞市","latitude":23,"longitude":113}]})");
    assert(!city_lookup_tick() && sets==2); // newer manual selection wins
    assert(queue_city_lookup("东莞"));assert(city_lookup_tick());
    std::strcpy(url,"another-service");state=NETC_RUN;int old_resets=resets;
    assert(!city_lookup_tick() && state==NETC_RUN && resets==old_resets);
    state=NETC_IDLE;
    start_ok=false;assert(queue_city_lookup("东莞"));assert(!city_lookup_tick() && !city_lookup.owned);
}
