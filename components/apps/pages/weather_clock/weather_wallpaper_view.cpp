#include "weather_wallpaper_view.h"
#include "power_status.h"
#include "connection_status.h"
#include "vendor/qweather_icons.h"
#include "vendor/clock_digits.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace weather_clock {
namespace {
struct Ink {
    const Canvas &c;
    void dot(int x,int y,bool black=true) const {
        if(x>=0 && x<400 && y>=0 && y<300)c.pixel(c.user,x,y,black);
    }
    void box(int x,int y,int w,int h,bool black=true) const {
        for(int j=0;j<h;++j)for(int i=0;i<w;++i)dot(x+i,y+j,black);
    }
    int text_width(const char *s,int height=16) const {
        int width=0;
        while(*s) {
            int n=(unsigned char)*s<128?1:3;
            if(n==3 && (!s[1] || !s[2]))break;
            width+=(n==1?8:16)*height/16;s+=n;
        }
        return width;
    }
    void text(int x,int y,const char *s,int height=16,int right=388,bool bold=false) const {
        while(*s) {
            unsigned char ch=*s;
            int n=ch<128?1:3,w=ch<128?8:16;
            if(n==3 && (!s[1] || !s[2]))break;
            const int scaled_w=w*height/16;
            if(x+scaled_w+(bold?1:0)>right)break;
            const uint8_t *bits=c.glyph(c.user,s,w);
            if(bits)for(int yy=0;yy<height;++yy)for(int xx=0;xx<scaled_w;++xx) {
                int sx=xx*16/height,sy=yy*16/height;
                if(bits[sy*((w+7)/8)+sx/8]&(0x80>>(sx%8))) {
                    dot(x+xx,y+yy);
                    if(bold)dot(x+xx+1,y+yy);
                }
            }
            x+=scaled_w;s+=n;
        }
    }
    void digit(int x,int y,int value) const {
        if(value<0 || value>10) {box(x+8,y+38,52,7);return;}
        const auto &g=kClock84Glyphs[value];
        for(int yy=0;yy<g.height;++yy)for(int xx=0;xx<g.width;++xx) {
            const int bit=yy*g.width+xx;
            if(kClock84Bitmaps[g.bitmap_offset+bit/8]&(0x80>>(bit%8)))
                dot(x+g.x_offset+xx,y+84+g.y_offset+yy);
        }
    }
    void weather(int x,int y,int code) const {
        const auto &g=kQWeatherGlyphs[size_t(qweather_icon_for_wmo(code))];
        const uint8_t *bits=kQWeatherBitmap+g.offset;
        int size=52,side=std::max(g.width,g.height);
        int w=g.width*size/side,h=g.height*size/side;
        for(int yy=0;yy<h;++yy)for(int xx=0;xx<w;++xx) {
            int bit=(yy*g.height/h)*g.width+xx*g.width/w;
            if(bits[bit/8]&(0x80>>(bit%8)))dot(x+(size-w)/2+xx,y+(size-h)/2+yy);
        }
    }
};
}
void render_weather_wallpaper(const Canvas &canvas,const Model &m,unsigned power,unsigned connections) {
    Ink p{canvas};p.box(0,0,400,300,false);
    p.text(16,12,m.city,16,200);
    power_status_draw(power,212,14,canvas.pixel,canvas.user);
    connection_status_draw(connections,344,14,canvas.pixel,canvas.user);
    char value[80];
    if(m.battery>=0)std::snprintf(value,sizeof(value),"%d%%",m.battery);
    else std::strcpy(value,"--%");
    p.text(352,12,value,16,400);
    if(m.time_valid) {
        static const char *days[]={"周日","周一","周二","周三","周四","周五","周六"};
        std::snprintf(value,sizeof(value),"%04d-%02d-%02d  %s",m.local.tm_year+1900,m.local.tm_mon+1,m.local.tm_mday,days[std::clamp(m.local.tm_wday,0,6)]);
    } else std::strcpy(value,"时间待同步");
    p.text((400-p.text_width(value,24)-1)/2,38,value,24,400,true);
    int digits[]={m.local.tm_hour/10,m.local.tm_hour%10,m.local.tm_min/10,m.local.tm_min%10};
    const int xs[]={55,123,209,277};
    for(int i=0;i<4;++i)p.digit(xs[i],74,m.time_valid?digits[i]:-1);
    p.digit(191,74,10);
    p.box(16,176,368,1);
    if(m.weather.valid) {
        p.weather(26,192,m.weather.code);
        p.text(97,191,condition(m.weather.code),16,245);
        std::snprintf(value,sizeof(value),"%.0f C",double(m.weather.temperature));
        p.text(264,193,value,32,400);
        const Day *today=nullptr;
        char date[12];std::strftime(date,sizeof(date),"%Y-%m-%d",&m.local);
        for(int i=0;i<std::min(m.weather.days,7);++i)
            if(m.time_valid && !std::strcmp(m.weather.daily[i].date,date))today=&m.weather.daily[i];
        if(today)std::snprintf(value,sizeof(value),"最高 %.0f C   最低 %.0f C",double(today->high),double(today->low));
        else std::strcpy(value,"今日高低温暂无数据");
        p.text(97,224,value);
    } else {
        p.text(97,198,"暂无天气数据");
        p.text(97,224,"在天气时钟中设置城市");
    }
    p.box(16,258,368,1);
    if(m.weather.valid && m.weather_at>0 && m.time_valid) {
        time_t at=static_cast<time_t>(m.weather_at);tm local{};localtime_r(&at,&local);
        char stamp[24];std::strftime(stamp,sizeof(stamp),"%m-%d %H:%M",&local);
        std::snprintf(value,sizeof(value),"天气更新 %s",stamp);
    } else std::strcpy(value,"天气尚未更新");
    p.text(16,275,value);
}
}
