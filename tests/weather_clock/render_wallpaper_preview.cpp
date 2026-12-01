#include "weather_wallpaper_view.h"
#include "power_status.h"
#include "connection_status.h"
#include "font8x16_zh.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <cstdio>
#include <fstream>
#include <vector>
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
int main(int argc,char **argv) {
    assert(argc==3);
    Host h(argv[1]);Model m{};
    m.local.tm_year=126;m.local.tm_mon=10;m.local.tm_mday=30;m.local.tm_wday=1;
    m.local.tm_hour=12;m.local.tm_min=34;m.time_valid=true;m.battery=78;
    std::strcpy(m.city,"上海");m.weather.valid=true;m.weather.temperature=18;
    m.weather.code=2;m.weather.days=1;
    std::strcpy(m.weather.daily[0].date,"2026-11-30");
    m.weather.daily[0].high=20;m.weather.daily[0].low=12;
    m.weather_at=1796000000;
    char path[512];
    auto save=[&](const char *name,unsigned power,unsigned connections) {
        render_weather_wallpaper({&h,Host::pixel,Host::glyph},m,power,connections);
        std::snprintf(path,sizeof(path),"%s/%s.pbm",argv[2],name);h.save(path);
    };
    save("wallpaper",0,0);
    // Check the rendered date's ink, so a fallback to the old 16px line fails.
    int left=400,right=-1,top=300,bottom=-1;
    for(int y=38;y<63;++y)for(int x=0;x<400;++x)
        if(h.frame[y*50+x/8]&(0x80>>(x%8))) {
            left=std::min(left,x);right=std::max(right,x);
            top=std::min(top,y);bottom=std::max(bottom,y);
        }
    assert(bottom-top+1>=21);
    assert(std::abs(left+right-399)<=4);

    m.weather.temperature=-42;m.weather.code=95;m.battery=100;
    std::strcpy(m.city,"很长的测试城市名称");
    save("wallpaper-status",~0u,~0u);
    std::strcpy(m.city,"深圳");m.weather.temperature=24;m.weather.code=2;
    save("wallpaper-offline-cache",0,0);
    m={};save("wallpaper-offline",0,0);
    std::puts("wallpaper: normal, status/extreme and offline frames PASS");
}
