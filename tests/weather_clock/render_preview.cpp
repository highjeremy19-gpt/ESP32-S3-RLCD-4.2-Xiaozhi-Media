#include "weather_view.h"
#include "connection_status.h"
#include <cstdlib>
#include "font8x16_zh.h"
#include <array>
#include <cassert>
#include <cstring>
#include <cstdio>
#include <fstream>
#include <vector>
#include <cmath>
using namespace weather_clock;
struct Host {
    std::array<uint8_t,15000> frame{};
    std::vector<uint8_t> font;
    uint32_t count{};
    Host(const char *path) {
        std::ifstream f(path,std::ios::binary);font={std::istreambuf_iterator<char>(f),{}};
        assert(font.size()>12 && !std::memcmp(font.data(),"ZH1FNT01",8));
        std::memcpy(&count,font.data()+8,4);
        assert(font.size()>=12+count*35);
    }
    static void pixel(void *ctx,int x,int y,bool black) {
        assert(x>=0 && x<400 && y>=0 && y<300);
        auto &b=static_cast<Host*>(ctx)->frame[y*50+x/8];
        if(black)b|=0x80>>(x%8);else b&=~(0x80>>(x%8));
    }
    static const uint8_t *glyph(void *ctx,const char *s,int &w) {
        if((unsigned char)*s<128){w=8;return font8x16_zh[std::max(0,int(*s)-32)];}
        w=16;auto &h=*static_cast<Host*>(ctx);
        for(uint32_t i=0;i<h.count;++i)if(!std::memcmp(s,h.font.data()+12+3*i,3))return h.font.data()+12+h.count*3+32*i;
        return nullptr;
    }
    void save(const char *path) {std::ofstream f(path,std::ios::binary);f<<"P4\n400 300\n";f.write(reinterpret_cast<char*>(frame.data()),frame.size());}
};
static unsigned preview_connections;
static unsigned connections() { return preview_connections; }
int main(int argc,char **argv) {
    assert(argc==3 || argc==4);
    if(argc==4) {
        preview_connections=static_cast<unsigned>(std::strtoul(argv[3],nullptr,0));
        connection_status_set_reader(connections);
    }
    Host h(argv[1]);Model m{};
    m.local.tm_year=126;m.local.tm_mon=5;m.local.tm_mday=2;m.local.tm_wday=2;
    m.local.tm_hour=20;m.local.tm_min=34;m.local.tm_sec=56;m.time_valid=true;
    m.online=true;m.battery=78;m.sensor_valid=true;m.temperature=25.6;m.humidity=46;
    std::strcpy(m.city,"上海");m.weather.valid=true;m.weather.temperature=26;m.weather.humidity=58;m.weather.code=2;m.weather.wind=9;
    m.weather.days=7;
    for(int i=0;i<7;++i){auto &d=m.weather.daily[i];std::snprintf(d.date,sizeof(d.date),"2026-06-%02d",i+2);d.high=29-i%3;d.low=22-i%2;d.code=i%4;std::strcpy(d.sunrise,"05:05");std::strcpy(d.sunset,"19:00");}
    m.now=1800000000;
    for(int i=0;i<288;++i)if(i<90 || i>115)m.history.record(m.now-86400+i*300,24+2*std::sin(i/35.0),50+8*std::sin(i/50.0));
    m.history.temperature_trend=1;m.history.humidity_trend=-1;
    XiaozhiView xz{};
    xz.state=XiaozhiState::Speaking;
    std::strcpy(xz.status,"小智正在说话");
    std::strcpy(xz.detail,"上海今天多云，当前 26 度，室内湿度 46%，体感非常舒适。");
    std::strcpy(xz.emotion,"happy");
    xz.now_ms=5000;xz.detail_since_ms=0;
    for(int i=0;i<int(Page::Count);++i){m.page=static_cast<Page>(i);render({&h,Host::pixel,Host::glyph},m);char path[512];std::snprintf(path,sizeof(path),"%s/page-%d.pbm",argv[2],i);h.save(path);}
    {XiaozhiScreen xs{m.local,m.time_valid,m.online,m.battery,xz};render_xiaozhi({&h,Host::pixel,Host::glyph},xs);char path[512];std::snprintf(path,sizeof(path),"%s/xiaozhi.pbm",argv[2]);h.save(path);}
    Model offline{};offline.page=Page::Weather;render({&h,Host::pixel,Host::glyph},offline);
    char path[512];std::snprintf(path,sizeof(path),"%s/offline.pbm",argv[2]);h.save(path);
    offline.page=Page::History;render({&h,Host::pixel,Host::glyph},offline);std::snprintf(path,sizeof(path),"%s/empty-history.pbm",argv[2]);h.save(path);
    std::puts("7 pages and offline states rendered successfully (fixture data)");
}
