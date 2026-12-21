#include "weather_core.h"
#include "weather_city.h"
#define JSMN_STATIC
#include "vendor/jsmn.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <memory>
#include <new>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

namespace weather_clock {
Page next_page(Page p, int delta) {
    int n = static_cast<int>(Page::Count);
    return static_cast<Page>(((static_cast<int>(p) + delta) % n + n) % n);
}
const char *page_name(Page p) {
    static const char *names[] = {"天气时钟","星期图像","天气看板","温湿时钟","日历","温湿历史","聚合时钟","日程"};
    return names[static_cast<int>(p) % static_cast<int>(Page::Count)];
}
const char *condition(int c) {
    if (c == 0) return "晴";
    if (c <= 2) return "多云";
    if (c == 3) return "阴";
    if (c == 45 || c == 48) return "雾";
    if (c >= 51 && c <= 57) return "毛毛雨";
    if (c >= 61 && c <= 67) return "雨";
    if ((c >= 71 && c <= 77) || c == 85 || c == 86) return "雪";
    if (c >= 80 && c <= 82) return "阵雨";
    if (c >= 95) return "雷雨";
    return "未知";
}
namespace {
struct Json {
    const char *s;
    jsmntok_t tokens[512]{};
    int count{};
    explicit Json(const char *data, size_t len) : s(data) {
        jsmn_parser p; jsmn_init(&p);
        count = jsmn_parse(&p, data, len, tokens, 512);
        if (count <= 0 || tokens[0].type != JSMN_OBJECT) { count=0; return; }
        for (size_t i=tokens[0].end; i<len; ++i)
            if (data[i]!=' ' && data[i]!='\n' && data[i]!='\r' && data[i]!='\t') count=0;
    }
    int skip(int i) const {
        int end=tokens[i].end;
        for (++i; i<count && tokens[i].start<end; ++i) {}
        return i;
    }
    int field(int obj, const char *name) const {
        if (obj<0 || obj>=count || tokens[obj].type!=JSMN_OBJECT) return -1;
        for (int i=obj+1; i<count && tokens[i].start<tokens[obj].end;) {
            if (tokens[i].type!=JSMN_STRING || i+1>=count) return -1;
            int n=tokens[i].end-tokens[i].start;
            if (n==int(std::strlen(name)) && !std::memcmp(s+tokens[i].start,name,n)) return i+1;
            i=skip(i+1);
        }
        return -1;
    }
    int item(int arr,int n) const {
        if (arr<0 || arr>=count || tokens[arr].type!=JSMN_ARRAY || n<0 || n>=tokens[arr].size) return -1;
        int i=arr+1; while(n--) i=skip(i); return i<count?i:-1;
    }
    bool num(int i,float &v,float lo,float hi) const {
        if (i<0 || i>=count || tokens[i].type!=JSMN_PRIMITIVE) return false;
        int n=tokens[i].end-tokens[i].start;
        if (n<1 || n>30) return false;
        char b[32]; std::memcpy(b,s+tokens[i].start,n); b[n]=0;
        char *end=nullptr; float f=std::strtof(b,&end);
        if (end!=b+n || !std::isfinite(f) || f<lo || f>hi) return false;
        v=f; return true;
    }
    bool str(int i,char *out,size_t cap) const {
        if (i<0 || i>=count || tokens[i].type!=JSMN_STRING) return false;
        size_t n=tokens[i].end-tokens[i].start;
        if (n>=cap) return false;
        std::memcpy(out,s+tokens[i].start,n); out[n]=0; return true;
    }
};
}
CitySearchResult parse_city_search(const char *json,size_t length,const CityQuery &query,CityLocation &out) {
    if(!json || length<2 || length>16383)return CitySearchResult::Invalid;
#ifdef ESP_PLATFORM
    void *memory=heap_caps_malloc(sizeof(Json),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
#else
    void *memory=std::malloc(sizeof(Json));
#endif
    if(!memory)return CitySearchResult::Invalid;
    std::unique_ptr<Json,void(*)(Json*)> owner(new(memory)Json(json,length),[](Json *p){p->~Json();std::free(p);});
    const Json &j=*owner;if(!j.count)return CitySearchResult::Invalid;
    int array=j.field(0,"results"),matches=0;CityLocation selected{};
    for(int i=0;i<5;++i) {
        int item=j.item(array,i);if(item<0)break;
        CityLocation c{};char region[96]{};
        if(!j.str(j.field(item,"name"),c.name,sizeof(c.name)) || std::strcmp(c.name,query.name) ||
           !j.num(j.field(item,"latitude"),c.latitude,-90,90) ||
           !j.num(j.field(item,"longitude"),c.longitude,-180,180))continue;
        if(query.region[0] && (!j.str(j.field(item,"admin1"),region,sizeof(region)) ||
            !city_region_matches(region,query.region)))continue;
        selected=c;++matches;
    }
    if(matches && array>=0 && j.tokens[array].size>=5 && !query.region[0])return CitySearchResult::Ambiguous;
    if(matches==1){out=selected;return CitySearchResult::Found;}
    return matches?CitySearchResult::Ambiguous:CitySearchResult::NotFound;
}
bool parse_weather(const char *json,size_t length,Weather &out) {
    if (!json || length<2 || length>16383) return false;
    // Keep the token arena off the worker's internal stack and, on ESP, in PSRAM.
#ifdef ESP_PLATFORM
    void *memory=heap_caps_malloc(sizeof(Json),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
#else
    void *memory=std::malloc(sizeof(Json));
#endif
    if(!memory)return false;
    std::unique_ptr<Json,void(*)(Json*)> owner(new(memory)Json(json,length),[](Json *p){p->~Json();std::free(p);});
    const Json &j=*owner; if (!j.count) return false;
    Weather w{}; int c=j.field(0,"current"),d=j.field(0,"daily"); float code;
    if (!j.num(j.field(c,"temperature_2m"),w.temperature,-100,70) ||
        !j.num(j.field(c,"relative_humidity_2m"),w.humidity,0,100) ||
        !j.num(j.field(c,"weather_code"),code,0,99) || std::floor(code)!=code ||
        !j.num(j.field(c,"wind_speed_10m"),w.wind,0,500) ||
        !j.num(j.field(c,"wind_direction_10m"),w.direction,0,360)) return false;
    w.code=int(code);
    int dates=j.field(d,"time"),codes=j.field(d,"weather_code"),highs=j.field(d,"temperature_2m_max"),lows=j.field(d,"temperature_2m_min");
    for(int i=0; i<7 && j.item(dates,i)>=0; ++i) {
        Day &day=w.daily[i]; char sunrise[24],sunset[24];
        if (!j.str(j.item(dates,i),day.date,sizeof(day.date)) || std::strlen(day.date)!=10 ||
            !j.num(j.item(codes,i),code,0,99) || std::floor(code)!=code ||
            !j.num(j.item(highs,i),day.high,-100,70) || !j.num(j.item(lows,i),day.low,-100,70) || day.low>day.high ||
            !j.str(j.item(j.field(d,"sunrise"),i),sunrise,sizeof(sunrise)) || std::strlen(sunrise)!=16 ||
            !j.str(j.item(j.field(d,"sunset"),i),sunset,sizeof(sunset)) || std::strlen(sunset)!=16) return false;
        std::memcpy(day.sunrise,sunrise+11,6); std::memcpy(day.sunset,sunset+11,6);
        day.code=int(code); ++w.days;
    }
    /* 日预报不含湿度: 从小时预报里取当天正午(12:00)湿度兜底, 填到对应 Day。 */
    int hourly=j.field(0,"hourly");
    int htime=j.field(hourly,"time"), hhum=j.field(hourly,"relative_humidity_2m");
    if (htime>=0 && hhum>=0) {
        for (int i=0; i<w.days; ++i) {
            for (int k=0; k<24*7; ++k) {
                int tk=j.item(htime,k); if (tk<0) break;
                char ht[24]; if (!j.str(tk,ht,sizeof(ht))) break;
                if (std::strncmp(ht,w.daily[i].date,10)==0 && ht[11]=='1' && ht[12]=='2') {
                    float h=0;
                    if (j.num(j.item(hhum,k),h,0,100)) w.daily[i].humidity=h;
                    break;
                }
            }
        }
    }
    if (!w.days) return false;
    w.valid=true; out=w; return true;
}
bool parse_location(const char *line,float &latitude,float &longitude,char (&city)[32]) {
    if(!line)return false;
    float lat,lon;int start=0;
    if(std::sscanf(line,"%f %f %n",&lat,&lon,&start)!=2 || !start ||
        !std::isfinite(lat) || !std::isfinite(lon) || lat< -90 || lat>90 || lon< -180 || lon>180)return false;
    const char *name=line+start;size_t length=std::strcspn(name,"\r\n");
    while(length && name[length-1]==' ')--length;
    if(!length || length>=sizeof(city))return false;
    for(size_t i=0;i<length;) {
        unsigned char ch=name[i];int n=ch<128?1:ch>=0xc2 && ch<=0xdf?2:ch>=0xe0 && ch<=0xef?3:ch>=0xf0 && ch<=0xf4?4:0;
        if(!n || i+n>length || ch<32)return false;
        for(int j=1;j<n;++j)if((name[i+j]&0xc0)!=0x80)return false;
        unsigned char second=n>1?name[i+1]:0;
        if((ch==0xe0 && second<0xa0) || (ch==0xed && second>=0xa0) ||
           (ch==0xf0 && second<0x90) || (ch==0xf4 && second>=0x90))return false;
        i+=n;
    }
    latitude=lat;longitude=lon;std::memcpy(city,name,length);city[length]=0;return true;
}
const Sample &History::chronological(int i) const {
    return samples[(head-count+i+Capacity)%Capacity];
}
void History::record(int64_t at,float t,float h) {
    if (!std::isfinite(t) || !std::isfinite(h) || t< -45 || t>130 || h<0 || h>100 || at<1609459200) return;
    if (previous.at && at<previous.at) { count=head=0; previous={}; }
    auto trend=[](float d,float threshold){ return d>threshold?1:d< -threshold?-1:0; };
    temperature_trend=previous.at?trend(t-previous.temperature,0.15f):0;
    humidity_trend=previous.at?trend(h-previous.humidity,0.5f):0;
    previous={at,t,h};
    if (count && chronological(count-1).at/300 == at/300) {
        samples[(head+Capacity-1)%Capacity]={at,t,h}; return;
    }
    samples[head]={at,t,h}; head=(head+1)%Capacity; if(count<Capacity) ++count;
}
}
