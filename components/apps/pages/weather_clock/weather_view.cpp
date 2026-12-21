#include "weather_view.h"
#include "weather_cache.h"
#include "connection_status.h"
#include "power_status.h"
#include "vendor/clock_digits.h"
#include "vendor/weather_numbers.h"
#include "vendor/clock_gallery_images.h"
#include "vendor/ui_gallery_layout.h"
#include "vendor/flip_sensor_icons.h"
#include "vendor/qweather_icons.h"
#include "vendor/calendar_lunar.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#ifdef ESP_PLATFORM
#include "alarm_memo_store.h"
#include "wifi_manager.h"
#endif

namespace weather_clock {
namespace {
struct Painter {
    const Canvas &c;
    void dot(int x,int y,bool black=true) const {
        if(x>=0 && x<400 && y>=0 && y<300) c.pixel(c.user,x,y,black);
    }
    void rect(int x,int y,int w,int h,bool black=true) const {
        for(int j=0;j<h;++j) for(int i=0;i<w;++i) dot(x+i,y+j,black);
    }
    void line(int x,int y,int xx,int yy,bool black=true) const {
        int dx=std::abs(xx-x),dy=-std::abs(yy-y),sx=x<xx?1:-1,sy=y<yy?1:-1,e=dx+dy;
        for(;;) {dot(x,y,black);if(x==xx && y==yy)break;int e2=2*e;if(e2>=dy){e+=dy;x+=sx;}if(e2<=dx){e+=dx;y+=sy;}}
    }
    void frame(int x,int y,int w,int h,bool fill=false) const {
        for(int j=0;j<h;++j) for(int i=0;i<w;++i) {
            int dx=std::max(0,7-std::min(i,w-1-i)),dy=std::max(0,7-std::min(j,h-1-j));
            if(dx*dx+dy*dy>49) continue;
            if(fill || i<2 || j<2 || i>=w-2 || j>=h-2 || dx*dx+dy*dy>25) dot(x+i,y+j);
        }
    }
    void bitmap(int x,int y,int w,int h,int stride,const uint8_t *bits,bool black=true) const {
        for(int j=0;j<h;++j) for(int i=0;i<w;++i)
            if(bits[j*stride+i/8]&(0x80>>(i%8))) dot(x+i,y+j,black);
    }
    static int step(const char *s) {
        unsigned ch=(unsigned char)*s;
        int n=ch<128?1:ch>=0xc2 && ch<224?2:ch>=224 && ch<240?3:ch>=240 && ch<=0xf4?4:1;
        for(int i=1;i<n;++i)if(!s[i] || (s[i]&0xc0)!=0x80)return 1;
        return n;
    }
    int text_width(const char *s,int h=16) const {
        int width=0;for(;*s;s+=step(s)) width+=((unsigned char)*s<128?8:16)*h/16;return width;
    }
    void text(int x,int y,const char *s,int h=16,bool black=true,int limit=400) const {
        for(;*s;s+=step(s)) {
            int w=(unsigned char)*s<128?8:16;
            const uint8_t *b=((unsigned char)*s<128 || step(s)==3)?c.glyph(c.user,s,w):nullptr;
            int sw=w*h/16;
            if(x+sw>limit) break;
            if(b) for(int yy=0;yy<h;++yy) for(int xx=0;xx<sw;++xx) {
                bool on=false;
                for(int py=yy*16/h;py<std::max(yy*16/h+1,(yy+1)*16/h);++py)
                    for(int px=xx*16/h;px<std::max(xx*16/h+1,(xx+1)*16/h);++px)
                        if(b[py*((w+7)/8)+px/8]&(0x80>>(px%8)))on=true;
                if(on) dot(x+xx,y+yy,black);
            }
            x+=sw;
        }
    }
    void center(int cx,int y,const char *s,int h=16,bool black=true) const {text(cx-text_width(s,h)/2,y,s,h,black);}
    void number(int x,int y,int w,int h,const char *s,const DsegFont &font=kWeatherNumberFont,bool black=true) const {
        int advance=0,top=0,bottom=0;
        for(const char *p=s;*p;++p) {
            const char *f=std::strchr(font.chars,*p);
            if(!f && *p=='-'){const auto &g=font.glyphs[0];advance+=g.x_advance;top=std::min(top,int(g.y_offset));continue;}
            if(!f)continue;
            const auto &g=font.glyphs[f-font.chars];advance+=g.x_advance;
            top=std::min(top,int(g.y_offset));bottom=std::max(bottom,int(g.y_offset+g.height));
        }
        if(!advance || bottom<=top)return;
        float scale=std::min(float(w)/advance,float(h)/(bottom-top));
        float pen=x+(w-advance*scale)/2;
        for(const char *p=s;*p;++p) {
            const char *f=std::strchr(font.chars,*p);
            if(!f && *p=='-') {
                const auto &g=font.glyphs[0];rect(int(pen+5*scale),y+int(-top*scale/2),int((g.x_advance-10)*scale),std::max(2,int(3*scale)),black);
                pen+=g.x_advance*scale;continue;
            }
            if(!f)continue;
            const auto &g=font.glyphs[f-font.chars];
            int gh=int(std::ceil(g.height*scale)),gw=int(std::ceil(g.width*scale));
            for(int yy=0;yy<gh;++yy)for(int xx=0;xx<gw;++xx) {
                int sx=std::min(int(xx/scale),int(g.width)-1),sy=std::min(int(yy/scale),int(g.height)-1),bit=sy*g.width+sx;
                if(font.bitmap[g.bitmap_offset+bit/8]&(0x80>>(bit%8)))
                    dot(int(pen+g.x_offset*scale)+xx,y+int((g.y_offset-top)*scale)+yy,black);
            }
            pen+=g.x_advance*scale;
        }
    }
    void arrow(int x,int y,int direction) const {
        if(!direction) {line(x,y+4,x+10,y+4);return;}
        for(int k=0;k<2;++k)for(int thick=0;thick<2;++thick) {
            int yy=y+k*5+thick;
            line(x,yy+(direction>0?5:0),x+5,yy+(direction>0?0:5));
            line(x+5,yy+(direction>0?0:5),x+10,yy+(direction>0?5:0));
        }
    }
    void circle(int x,int y,int r,bool black=true) const {
        for(int j=-r;j<=r;++j)for(int i=-r;i<=r;++i) {
            int d=i*i+j*j;if(d<=r*r && d>=(r-2)*(r-2))dot(x+i,y+j,black);
        }
    }
    void filled_circle(int x,int y,int r,bool black=true) const {
        for(int j=-r;j<=r;++j)for(int i=-r;i<=r;++i) {
            if(i*i+j*j<=r*r) dot(x+i,y+j,black);
        }
    }
    void rounded_rect(int x,int y,int w,int h,int r,bool black=true) const {
        for(int j=0;j<h;++j)for(int i=0;i<w;++i) {
            int dx=std::max(0,r-std::min(i,w-1-i)),dy=std::max(0,r-std::min(j,h-1-j));
            if(dx*dx+dy*dy<=r*r) dot(x+i,y+j,black);
        }
    }
    void weather_icon(int x,int y,int size,int code,bool black=true) const {
        if(code<0) {center(x+size/2,y+(size-24)/2,"?",24,black);return;}
        const auto &g=kQWeatherGlyphs[size_t(qweather_icon_for_wmo(code))];
        const uint8_t *bits=kQWeatherBitmap+g.offset;
        int gw=g.width,gh=g.height;
        int maxd=std::max(gw,gh);
        int dw=std::max(1,(gw*size+maxd/2)/maxd);
        int dh=std::max(1,(gh*size+maxd/2)/maxd);
        int ox=x+(size-dw)/2,oy=y+(size-dh)/2;
        for(int yy=0;yy<dh;++yy) {
            int sy=std::min(gh-1,yy*gh/dh);
            for(int xx=0;xx<dw;++xx) {
                int sx=std::min(gw-1,xx*gw/dw);
                int bit=sy*gw+sx;
                if(bits[bit>>3]&(0x80>>(bit&7))) dot(ox+xx,oy+yy,black);
            }
        }
    }
};
void value(char *s,size_t n,bool valid,float v,const char *suffix,int precision=0) {
    if(valid)std::snprintf(s,n,"%.*f%s",precision,double(v),suffix);
    else std::snprintf(s,n,"--%s",suffix);
}
void temperature(const Painter &p,int x,int y,int w,int h,bool valid,float t,bool black=true,int precision=0) {
    char s[24];value(s,sizeof(s),valid,t,"",precision);
    p.number(x,y,w-24,h,s,kWeatherNumberFont,black);
    p.circle(x+w-19,y+6,3,black);p.text(x+w-13,y+3,"C",24,black);
}
void lunar_text(const Model &m,char *out,size_t n) {
    CalendarDayInfo d{};
    if(!m.time_valid || !calendar_day_info(m.local,&d) || !calendar_format_lunar_date(d,out,n)) std::snprintf(out,n,"农历不可用");
}
void progress_bar(const Painter &p,int y,int filled,int total) {
    p.rect(18,y,364,3);
    for(int i=0;i<total;++i) {
        int x=18+i*364/total;
        bool on=i<filled;
        p.rect(x,y+5,5,3,on);
        if(!on){p.dot(x,y+5);p.dot(x+4,y+5);p.dot(x,y+7);p.dot(x+4,y+7);}
    }
}
void second_progress(const Painter &p,int y,const Model &m) {
    int filled=m.time_valid?(m.local.tm_sec+1):0;
    progress_bar(p,y,filled,60);
}
void draw_home_battery(const Painter &p,int bx,int by,int battery) {
    // Reuse exact home statusbar 24x12 battery geometry (21x12 1px outline + 3x6 nub + 17px fill)
    p.rect(bx,by,21,1,true);
    p.rect(bx,by+11,21,1,true);
    p.rect(bx,by,1,12,true);
    p.rect(bx+20,by,1,12,true);
    p.rect(bx+21,by+3,3,6,true);
    if(battery<0) {
        p.text(bx+7,by+1,"?",10,true);
    } else {
        int pct=std::max(0,std::min(100,battery));
        int bw=(pct*17+50)/100;
        if(pct>0 && bw<2) bw=2;
        if(bw>17) bw=17;
        if(bw>0) p.rect(bx+2,by+2,bw,8,true);
    }
}
unsigned header_connections(bool wifi_enabled, bool online) {
    unsigned state = connection_status_get() & ~(CONNECTION_WIFI_ON | CONNECTION_WIFI_CONNECTED);
    if (wifi_enabled) state |= CONNECTION_WIFI_ON;
    if (online) state |= CONNECTION_WIFI_CONNECTED;
    return state;
}
void header_common(const Painter &p,int battery,bool wifi_enabled,bool online,bool time_valid,const tm &local) {
    draw_home_battery(p,360,16,battery);
    connection_status_draw(header_connections(wifi_enabled,online),356,16,p.c.pixel,p.c.user);
    char s[64];
    const char *days[]={"日","一","二","三","四","五","六"};
    if(time_valid)std::snprintf(s,sizeof(s),"%04d/%02d/%02d / 星期%s",local.tm_year+1900,local.tm_mon+1,local.tm_mday,days[local.tm_wday]);
    else std::snprintf(s,sizeof(s),"等待系统校时");
    p.text(14,14,s,16,true,230);
    int filled=time_valid?((local.tm_hour*60+local.tm_min)*60/1440):0;
    progress_bar(p,51,filled,60);
}
void header(const Painter &p,const Model &m) {
    header_common(p,m.battery,m.wifi_enabled,m.online,m.time_valid,m.local);
}
void outdoor(const Painter &p,const Model &m,int x,int y) {
    p.text(x+4,y,m.city,16,true,x+90);
    p.text(x+100,y,m.weather.valid?(!m.online?"离线缓存":condition(m.weather.code)):"待联网",16,true,x+180);
    p.weather_icon(x+5,y+24,44,m.weather.valid?m.weather.code:-1);
    temperature(p,x+57,y+28,122,36,m.weather.valid,m.weather.temperature);
    char hi[12],lo[12];value(hi,sizeof(hi),m.weather.valid,m.weather.daily[0].high,"C");value(lo,sizeof(lo),m.weather.valid,m.weather.daily[0].low,"C");
    if(m.weather.valid && !m.online) {
        char updated[80];
        format_weather_update(updated,sizeof(updated),true,true,m.weather_at);
        p.text(x+4,y+76,updated,16,true,x+180);
    } else {
        p.arrow(x+8,y+79,1);p.text(x+27,y+76,hi,20);
        p.arrow(x+94,y+79,-1);p.text(x+113,y+76,lo,20);
    }
}
void indoor_compact(const Painter &p,const Model &m,int x,int y,bool black=true) {
    p.center(x+84,y,"室内温湿度",16,black);
    char s[24];value(s,sizeof(s),m.sensor_valid,m.temperature," C",1);p.center(x+77,y+29,s,24,black);
    value(s,sizeof(s),m.sensor_valid,m.humidity,"%",0);p.center(x+77,y+65,s,24,black);
    if(black && m.sensor_valid) {p.arrow(x+150,y+33,m.history.temperature_trend);p.arrow(x+150,y+69,m.history.humidity_trend);}
}
void time_line(const Painter &p,const Model &m,int y,int h,bool seconds=true,bool inverted=false) {
    char s[16];
    if(m.time_valid)std::snprintf(s,sizeof(s),seconds?"%02d:%02d:%02d":"%02d:%02d",m.local.tm_hour,m.local.tm_min,m.local.tm_sec);
    else std::snprintf(s,sizeof(s),seconds?"--:--:--":"--:--");
    p.number(18,y,seconds?364:292,h,s,h>60?kClock84Font:kClock70Font,!inverted);
}
void weather_page(const Painter &p,const Model &m) {
    time_line(p,m,76,84,false);
    char sec[4];if(m.time_valid)std::snprintf(sec,sizeof(sec),"%02d",m.local.tm_sec);else std::strcpy(sec,"--");
    p.number(320,122,62,36,sec,kClock36Font);
    second_progress(p,184,m);
    p.line(199,196,199,292);outdoor(p,m,14,199);indoor_compact(p,m,211,199);
}
void indoor_page(const Painter &p,const Model &m) {
    char s[48];
    if(m.hide_seconds) {
        if(m.time_valid)std::snprintf(s,sizeof(s),"%02d:%02d",m.local.tm_hour,m.local.tm_min);else std::strcpy(s,"--:--");
    } else {
        if(m.time_valid)std::snprintf(s,sizeof(s),"%02d:%02d:%02d",m.local.tm_hour,m.local.tm_min,m.local.tm_sec);else std::strcpy(s,"--:--:--");
    }
    p.number(16,66,272,62,s,kClock84Font);lunar_text(m,s,sizeof(s));p.center(340,86,s,20);
    for(int i=0;i<2;++i) {
        int x=12+i*194;p.frame(x,140,182,150);p.center(x+91,150,i?"室内湿度":"室内温度",16);
        p.line(x+12,174,x+170,174);
        if(!i)temperature(p,x+22,190,138,30,m.sensor_valid,m.temperature,true,1);
        else {value(s,sizeof(s),m.sensor_valid,m.humidity,"%",0);p.number(x+32,190,118,30,s);}
        float v=i?m.humidity:m.temperature;
        bool comfort=i?(v>=40 && v<=60):(v>=20 && v<=26);
        bool ok=i?(v>=30 && v<=70):(v>=18 && v<=30);
        const uint8_t *icon=i?(comfort?flip_humi_comfort_icon_bits:ok?flip_humi_ok_icon_bits:flip_humi_bad_icon_bits):
                                (comfort?flip_temp_comfort_icon_bits:ok?flip_temp_ok_icon_bits:flip_temp_bad_icon_bits);
        if(m.sensor_valid)p.bitmap(x+12,240,40,40,5,icon);
        else p.center(x+32,250,"?",24);
        p.text(x+78,253,m.sensor_valid?(i?"湿度":"温度"):"未连接");
        if(m.sensor_valid)p.arrow(x+154,255,i?m.history.humidity_trend:m.history.temperature_trend);
    }
}
void gallery_page(const Painter &p,const Model &m) {
    int weekday=m.time_valid?m.local.tm_wday:0;
    p.bitmap(20,66,220,208,28,clock_gallery_images[weekday]);
    p.rect(252,70,3,198);
    for(int row=0;row<2;++row) {
        int n=row?m.local.tm_min:m.local.tm_hour;
        if(!m.time_valid){p.center(324,95+100*row,"--",48);continue;}
        for(int digit=0;digit<2;++digit)for(int y=0;y<70;++y)for(int x=0;x<50;++x)
            if(x%10!=9 && y%10!=9 && ui_gallery_layout::kGalleryBlockDigits[digit?n%10:n/10][y/10][x/10]=='1')p.dot(270+digit*58+x,81+row*101+y);
    }
    char lunar[48];lunar_text(m,lunar,sizeof(lunar));p.center(200,280,lunar);
}
void dashboard_page(const Painter &p,const Model &m) {
    p.text(18,71,m.city,16,true,145);temperature(p,13,103,139,47,m.weather.valid,m.weather.temperature);
    p.weather_icon(52,157,48,m.weather.valid?m.weather.code:-1);p.center(76,211,m.weather.valid?condition(m.weather.code):"等待天气");
    p.line(154,70,154,232);
    for(int i=0;i<6;++i) {
        int x=163+i*37;char s[24];bool valid=m.weather.valid && i<m.weather.days;
        if(valid)std::snprintf(s,sizeof(s),"%.5s",m.weather.daily[i].date+5);else std::strcpy(s,"--");
        p.center(x+16,74,s,12);
        // QWeather 1bpp icon scaled to fit each forecast column.
        int code=valid?m.weather.daily[i].code:-1;
        p.weather_icon(x+2,97,28,code);
        value(s,sizeof(s),valid,valid?m.weather.daily[i].high:0,"");p.center(x+16,140,s,16);
        value(s,sizeof(s),valid,valid?m.weather.daily[i].low:0,"");p.center(x+16,165,s,16);
        if(valid)p.center(x+16,194,condition(code),12);
    }
    p.line(18,237,382,237);char s[64];
    if(m.weather.valid)std::snprintf(s,sizeof(s),"湿度 %.0f%%  风速 %.0f km/h",double(m.weather.humidity),double(m.weather.wind));else std::strcpy(s,"湿度 --  风速 --");
    p.text(18,246,s);
    if(m.weather.valid)std::snprintf(s,sizeof(s),"日出 %s  日落 %s",m.weather.daily[0].sunrise,m.weather.daily[0].sunset);else std::strcpy(s,"日出 --:--  日落 --:--");
    p.text(18,271,s);p.text(257,271,"Open-Meteo",12);
}
void calendar_page(const Painter &p,const Model &m) {
    if(!m.time_valid){p.center(200,150,"等待系统校时");return;}
    int month=m.local.tm_mon+m.month_offset,year=m.local.tm_year+1900;
    while(month<0){month+=12;--year;}while(month>11){month-=12;++year;}
    char s[48];std::snprintf(s,sizeof(s),"<    %04d 年 %02d 月    >",year,month+1);p.center(200,66,s,20);
    const char *week[]={"一","二","三","四","五","六","日"};
    for(int i=0;i<7;++i)p.center(32+i*56,94,week[i]);
    p.line(12,114,388,114);
    int first=(calendar_first_weekday(year,month+1)+6)%7,days=calendar_days_in_month(year,month+1);
    for(int day=1;day<=days;++day) {
        int cell=first+day-1,x=4+(cell%7)*56,y=120+(cell/7)*29;
        bool today=year==m.local.tm_year+1900 && month==m.local.tm_mon && day==m.local.tm_mday;
        if(today)p.frame(x+4,y-1,48,29,true);
        std::snprintf(s,sizeof(s),"%d",day);p.center(x+28,y,s,16,!today);
        tm date{};date.tm_year=year-1900;date.tm_mon=month;date.tm_mday=day;CalendarDayInfo d{};
        if(calendar_day_info(date,&d))p.center(x+28,y+15,d.subtext,12,!today);
    }
}
void chart(const Painter &p,const Model &m,int top,bool humidity) {
    int left=52,right=378,bottom=top+58;float lo=1000,hi=-1000;
    for(int i=0;i<m.history.count;++i) {
        const auto &s=m.history.chronological(i);if(s.at<m.now-86400 || s.at>m.now)continue;
        float v=humidity?s.humidity:s.temperature;lo=std::min(lo,v);hi=std::max(hi,v);
    }
    bool has=lo<=hi;
    if(!has){lo=humidity?0:0;hi=humidity?100:40;}
    if(hi-lo<2){lo-=1;hi+=1;}else{lo-=0.5f;hi+=0.5f;}
    if(humidity){lo=std::max(0.f,lo);hi=std::min(100.f,hi);}
    char s[20];std::snprintf(s,sizeof(s),"%.1f",double(hi));p.text(12,top-4,s,12);
    std::snprintf(s,sizeof(s),"%.1f",double(lo));p.text(12,bottom-10,s,12);
    p.line(left,top,left,bottom);p.line(left,bottom,right,bottom);
    for(int i=0;i<5;++i){int x=left+(right-left)*i/4;p.line(x,bottom,x,bottom+3);std::snprintf(s,sizeof(s),"-%dh",24-6*i);p.text(x-10,bottom+6,i==4?"现在":s,12);}
    int px=0,py=0;int64_t previous=0;
    for(int i=0;i<m.history.count;++i) {
        const auto &sample=m.history.chronological(i);
        if(sample.at<m.now-86400 || sample.at>m.now)continue;
        int x=left+(sample.at-(m.now-86400))*(right-left)/86400;
        float v=humidity?sample.humidity:sample.temperature;
        int y=bottom-int((v-lo)/(hi-lo)*(bottom-top));
        if(previous && sample.at-previous<=600)p.line(px,py,x,y);else p.rect(x,y,2,2);
        previous=sample.at;px=x;py=y;
    }
    if(!has)p.center(215,top+20,"暂无实际采样记录",16);
}
void history_page(const Painter &p,const Model &m) {
    p.text(18,69,"室内温度 / C");chart(p,m,93,false);
    p.text(18,188,"室内湿度 / %");chart(p,m,213,true);
}
void aggregate_page(const Painter &p,const Model &m) {
    p.frame(18,70,364,92,true);time_line(p,m,82,65,true,true);
    p.line(200,177,200,294);outdoor(p,m,14,191);
    char lunar[48];lunar_text(m,lunar,sizeof(lunar));p.center(295,178,lunar,20);
    p.frame(212,211,170,81,true);char s[24];
    value(s,sizeof(s),m.sensor_valid,m.temperature," C",1);p.center(297,220,s,24,false);
    value(s,sizeof(s),m.sensor_valid,m.humidity,"%",0);p.center(297,258,s,24,false);
}
/* 日程模式：左上日期 + 中间竖排城市 + 右上天气表 + 中部待办 + 底部周历 + 左下 IP 后两段。 */
void schedule_page(const Painter &p,const Model &m) {
    char s[48];
    // ---- 左上：月份 / 大日期 / 星期 ----
    const char *wd[]={"日","一","二","三","四","五","六"};
    if(m.time_valid) {
        std::snprintf(s,sizeof(s),"%d月",m.local.tm_mon+1);
        p.text(8,4,s,20,true);
        char day[4];std::snprintf(day,sizeof(day),"%d",m.local.tm_mday);
        p.number(8,22,80,56,day,kClock70Font);
        std::snprintf(s,sizeof(s),"周%s",wd[m.local.tm_wday]);
        p.text(96,36,s,20,true);
    } else {
        p.text(8,4,"--月",20,true);
        p.number(8,22,80,56,"--",kClock70Font);
        p.text(96,36,"周--",20,true);
    }
    // ---- 中间空白：城市竖排（取前两个字） ----
    const char *city=m.city;
    char c1[8]{},c2[8]{};
    int n=Painter::step(city);
    if(n>0 && n<8){for(int k=0;k<n;++k)c1[k]=city[k];c1[n]='\0';city+=n;}
    n=Painter::step(city);
    if(n>0 && n<8){for(int k=0;k<n;++k)c2[k]=city[k];c2[n]='\0';}
    if(c1[0])p.center(172,18,c1,16,true);
    if(c2[0])p.center(172,42,c2,16,true);

    // ---- 右上：今 / 明 / 室内 三行天气表 ----
    p.text(248,4,"温度",16,true);p.text(306,4,"天气",16,true);p.text(356,4,"湿度",16,true);
    auto row=[&](int y,const char *label,bool valid,const Day &d,float hum,bool have_hum,bool indoor) {
        p.text(208,y,label,16,true);
        char buf[24];
        if(indoor) {
            value(buf,sizeof(buf),m.sensor_valid,m.temperature,"",1);p.text(248,y,buf,16,true);
            p.text(306,y,"",16,true);
            if(m.sensor_valid){std::snprintf(buf,sizeof(buf),"%.0f%%",m.humidity);p.text(356,y,buf,16,true);}
            else p.text(356,y,"--%",16,true);
        } else if(valid) {
            std::snprintf(buf,sizeof(buf),"%.0f~%.0f",d.low,d.high);p.text(248,y,buf,16,true);
            p.text(306,y,condition(d.code),16,true);
            if(have_hum){std::snprintf(buf,sizeof(buf),"%.0f%%",hum);p.text(356,y,buf,16,true);}
            else p.text(356,y,"--%",16,true);
        } else {
            p.text(248,y,"--~--",16,true);p.text(306,y,"--",16,true);p.text(356,y,"--%",16,true);
        }
    };
    bool today=m.weather.valid && m.weather.days>0;
    bool tomorrow=m.weather.valid && m.weather.days>1;
    row(24,"今",today,m.weather.daily[0],m.weather.humidity,true,false);
    row(46,"明",tomorrow,m.weather.daily[1],m.weather.daily[1].humidity,tomorrow && m.weather.daily[1].humidity>=0,false);
    row(68,"室内",false,m.weather.daily[0],0,false,true);
    p.line(0,92,399,92,true);

    // ---- 中部：今天要做（APK 日程在前、本地备忘在后；完成项保留并画删除线，置顶项带 *；天气-待办应用每页 5 条可翻页） ----
    const int page_rows=5;
#ifdef ESP_PLATFORM
    todo_item_t todos[TODO_MAX_COUNT]{};
    int todo_raw=0;
    for(int i=0;i<TODO_MAX_COUNT;i++) {
        todo_item_t t{};
        if(todo_store_get(i,&t)) todos[todo_raw++]=t;
    }
    memo_item_t items[MEMO_MAX_COUNT]{};
    int raw=0;
    for(int i=0;i<MEMO_MAX_COUNT && raw<MEMO_MAX_COUNT;i++) {
        memo_item_t it{};
        if(memo_store_get(i,&it)) items[raw++]=it;
    }
    int total=todo_raw+raw,pending=0;
    for(int i=0;i<todo_raw;i++) if(!todos[i].done) pending++;
    for(int i=0;i<raw;i++) if(!items[i].done) pending++;
#else
    int total=0,pending=0;
#endif
    int pages=(total+page_rows-1)/page_rows;
    if(pages<1) pages=1;
    int page=m.todo_standalone ? m.todo_page : 0;
    if(page<0) page=0;
    if(page>=pages) page=pages-1;
    p.text(8,96,"今天要做",16,true);
    std::snprintf(s,sizeof(s),"%d/%d",pending,total);
    p.text(74,96,s,16,true);
    if(m.todo_standalone && pages>1) {
        std::snprintf(s,sizeof(s),"第%d/%d页",page+1,pages);
        p.text(392-p.text_width(s,16),96,s,16,true);
    }
#ifdef ESP_PLATFORM
    if(total==0) {
        p.center(200,150,"暂无待办",16,true);
    } else {
        int start=page*page_rows,y=116,drawn=0;
        for(int idx=start;idx<total && drawn<page_rows;++idx) {
            char line[MEMO_TEXT_MAX+8]{};
            bool done=false;
            if(idx<todo_raw) {
                const todo_item_t &it=todos[idx];
                std::snprintf(line,sizeof(line),"%s",it.text);
                done=it.done!=0;
            } else {
                const memo_item_t &it=items[idx-todo_raw];
                std::snprintf(line,sizeof(line),"%s%s",it.pinned?"* ":"",it.text);
                done=it.done!=0;
            }
            /* 复选框：未完成空心，完成涂黑 */
            p.rect(8,y+3,8,1,true);p.rect(8,y+10,8,1,true);
            p.rect(8,y+3,1,8,true);p.rect(15,y+3,1,8,true);
            if(done) p.rect(11,y+6,3,3,true);
            p.text(22,y,line,16,true,376);
            if(done) {
                int tw=p.text_width(line,16);
                if(tw>376) tw=376;
                if(tw>0) p.line(22,y+10,22+tw,y+10,true);
            }
            y+=21;drawn++;
        }
    }
#endif
    p.line(0,220,399,220,true);

    // ---- 底部：一周日历 ----
    const char *wk[]={"一","二","三","四","五","六","日"};
    int wday=m.time_valid?m.local.tm_wday:0;
    int monday=wday==0?-6:1-wday;
    float colw=400.f/7;
    for(int i=0;i<7;i++) {
        tm d=m.local;d.tm_mday+=monday+i;std::mktime(&d);
        bool today=m.time_valid && d.tm_year==m.local.tm_year && d.tm_mon==m.local.tm_mon && d.tm_mday==m.local.tm_mday;
        bool weekend=i>=5;
        float cx=colw*(i+0.5f);
        char dd[4];std::snprintf(dd,sizeof(dd),"%d",d.tm_mday);
        if(today) {
            p.rect(int(cx-13),224,26,44,true);
            p.center(int(cx),226,wk[i],16,false);
            p.center(int(cx),244,dd,22,false);
        } else {
            if(weekend){p.rect(int(cx-11),224,22,22,true);p.center(int(cx),226,wk[i],16,false);}
            else p.center(int(cx),226,wk[i],16,true);
            p.center(int(cx),244,dd,22,true);
        }
    }
    p.line(0,272,399,272,true);

    // ---- 底部：IP 后两段 / 退出提示 / 更新时间 ----
    char tail[16]="--";
#ifdef ESP_PLATFORM
    char ip[32]{};
    if(wifi_manager_get_ip(ip,sizeof(ip))||wifi_manager_ap_get_ip(ip,sizeof(ip))) {
        char *dot1=std::strrchr(ip,'.');
        if(dot1){*dot1='\0';char *dot2=std::strrchr(ip,'.');if(dot2&&dot2>ip)std::snprintf(tail,sizeof(tail),"%s.%s",dot2+1,dot1+1);}
    }
#endif
    p.text(8,280,tail,12,true);
    if(m.todo_standalone && pages>1) p.center(200,280,"左右翻页 长按BOOT退出",12,true);
    else p.center(200,280,"长按BOOT退出",12,true);
    char up[24]="更新 --";
    if(m.weather_at>0) {
        tm al{};localtime_r((const time_t*)&m.weather_at,&al);
        std::snprintf(up,sizeof(up),"更新 %02d:%02d",al.tm_hour,al.tm_min);
    }
    p.text(392-p.text_width(up,12),280,up,12,true);
}
void xiaozhi_header(const Painter &p,const XiaozhiScreen &m) {
    static const char *const kWeekdays[7]={"周日","周一","周二","周三","周四","周五","周六"};
    p.text(14,7,"小智AI",16,true);
    char date_buf[32]{};
    if(m.time_valid) {
        int wd=(m.local.tm_wday>=0 && m.local.tm_wday<7)?m.local.tm_wday:0;
        std::snprintf(date_buf,sizeof(date_buf),"%d/%d %s",m.local.tm_mon+1,m.local.tm_mday,kWeekdays[wd]);
    } else {
        std::snprintf(date_buf,sizeof(date_buf),"--月--日");
    }
    p.text(158,7,date_buf,16,true,270);
    char time_buf[8]{};
    if(m.time_valid) std::snprintf(time_buf,sizeof(time_buf),"%02d:%02d",m.local.tm_hour,m.local.tm_min);
    else std::snprintf(time_buf,sizeof(time_buf),"--:--");
    p.text(112,7,time_buf,16,true);
    connection_status_draw(header_connections((connection_status_get() & CONNECTION_WIFI_ON)!=0,m.online),356,9,p.c.pixel,p.c.user);
    draw_home_battery(p,360,9,m.battery);
    p.rect(14,29,372,1,true);
}
void xiaozhi_thick_line(const Painter &p,int x0,int y0,int x1,int y1,int thick=3,bool black=true) {
    int half=thick/2;
    for(int dy=-half;dy<=half;++dy) p.line(x0,y0+dy,x1,y1+dy,black);
}
void xiaozhi_arc(const Painter &p,int cx,int cy,int r,bool lower,int thick=3,bool black=true) {
    for(int t=0;t<thick;++t) {
        int rr=r-t;
        if(rr<=1) break;
        for(int dx=-rr;dx<=rr;++dx) {
            if(std::abs(dx)*10>rr*9) continue;
            int dy=int(std::sqrt(float(rr*rr-dx*dx)));
            p.dot(cx+dx,lower?(cy+dy):(cy-dy),black);
        }
    }
}
void xiaozhi_face(const Painter &p,int cx,int cy,const XiaozhiView &xz) {
    bool animated=xz.state==XiaozhiState::Activating || xz.state==XiaozhiState::Binding ||
                  xz.state==XiaozhiState::Connecting || xz.state==XiaozhiState::Listening ||
                  xz.state==XiaozhiState::Speaking;
    int frame=animated?int((xz.now_ms/250u)%8u):0;
    XiaozhiEmotion emo=xiaozhi_face_emotion(xz.state,xz.emotion);
    const int ex=38,ey=cy-12;

    // Eyes
    if(emo==XiaozhiEmotion::Sleepy) {
        xiaozhi_thick_line(p,cx-ex-13,ey,cx-ex+13,ey,3,true);
        xiaozhi_thick_line(p,cx+ex-13,ey,cx+ex+13,ey,3,true);
    } else if(emo==XiaozhiEmotion::Happy) {
        xiaozhi_arc(p,cx-ex,ey+5,13,false,4,true);
        xiaozhi_arc(p,cx+ex,ey+5,13,false,4,true);
    } else if(emo==XiaozhiEmotion::Surprised) {
        p.filled_circle(cx-ex,ey,14,true);p.filled_circle(cx-ex,ey,10,false);p.filled_circle(cx-ex,ey,4,true);
        p.filled_circle(cx+ex,ey,14,true);p.filled_circle(cx+ex,ey,10,false);p.filled_circle(cx+ex,ey,4,true);
    } else if(emo==XiaozhiEmotion::Cool) {
        p.rounded_rect(cx-ex-20,ey-10,38,21,5,true);
        p.rounded_rect(cx+ex-18,ey-10,38,21,5,true);
        xiaozhi_thick_line(p,cx-ex+18,ey-2,cx+ex-18,ey-2,4,true);
        xiaozhi_thick_line(p,cx-ex-12,ey-4,cx-ex-4,ey+4,2,false);
        xiaozhi_thick_line(p,cx+ex-10,ey-4,cx+ex-2,ey+4,2,false);
    } else if(emo==XiaozhiEmotion::Thinking) {
        p.rounded_rect(cx-ex-10,ey-14,20,28,10,true);
        p.filled_circle(cx-ex+3,ey-5,4,false);
        xiaozhi_thick_line(p,cx+ex-13,ey+3,cx+ex+13,ey-5,4,true);
    } else if(emo==XiaozhiEmotion::Angry) {
        xiaozhi_thick_line(p,cx-ex-13,ey-10,cx-ex+12,ey-3,4,true);
        xiaozhi_thick_line(p,cx+ex+13,ey-10,cx+ex-12,ey-3,4,true);
        p.rounded_rect(cx-ex-8,ey-1,16,16,8,true);
        p.rounded_rect(cx+ex-8,ey-1,16,16,8,true);
    } else if(emo==XiaozhiEmotion::Sad) {
        xiaozhi_thick_line(p,cx-ex-12,ey-2,cx-ex+11,ey-9,3,true);
        xiaozhi_thick_line(p,cx+ex+12,ey-2,cx+ex-11,ey-9,3,true);
        p.rounded_rect(cx-ex-8,ey-1,16,16,8,true);
        p.rounded_rect(cx+ex-8,ey-1,16,16,8,true);
    } else {
        int dx=(xz.state==XiaozhiState::Listening)?(((frame%4)-1)*2):0;
        p.rounded_rect(cx-ex-11,ey-15,22,30,11,true);
        p.rounded_rect(cx+ex-11,ey-15,22,30,11,true);
        p.filled_circle(cx-ex-3+dx,ey-5,4,false);
        p.filled_circle(cx+ex-3+dx,ey-5,4,false);
    }

    // Soft dot-matrix cheeks
    for(int i=0;i<3;++i) {
        p.rect(cx-ex-25+i*5,ey+19,2,2,true);
        p.rect(cx+ex+13+i*5,ey+19,2,2,true);
    }

    // Mouth
    const int my=cy+25;
    if(xz.state==XiaozhiState::Speaking) {
        int mh=(frame%2==0)?16:8;
        int mw=(frame%2==0)?24:18;
        p.rounded_rect(cx-mw/2,my-mh/2,mw,mh,mh/2,true);
        if(mh>10) p.rounded_rect(cx-mw/2+4,my-mh/2+4,mw-8,mh-8,4,false);
    } else if(emo==XiaozhiEmotion::Sad || emo==XiaozhiEmotion::Angry) {
        xiaozhi_arc(p,cx,my+9,12,false,3,true);
    } else if(emo==XiaozhiEmotion::Surprised) {
        p.filled_circle(cx,my,8,true);p.filled_circle(cx,my,5,false);
    } else if(emo==XiaozhiEmotion::Thinking) {
        xiaozhi_thick_line(p,cx-10,my+3,cx+11,my-3,3,true);
    } else {
        xiaozhi_arc(p,cx,my-6,13,true,3,true);
    }
}
void wrapped_subtitle_centered(const Painter &p,int cx,int y,int max_w,int max_lines,const char *s) {
    if(!s || !*s || max_lines<=0)return;
    const char *starts[16]{};
    const char *ends[16]{};
    int count=0;
    const char *cur=s;
    while(*cur && count<16) {
        const char *line_start=cur;
        int w=0;
        while(*cur) {
            if(*cur=='\n'){++cur;break;}
            int step=Painter::step(cur);
            int cw=(unsigned char)*cur<128?8:16;
            if(w>0 && w+cw>max_w)break;
            w+=cw;
            cur+=step;
        }
        starts[count]=line_start;
        ends[count]=cur;
        ++count;
    }
    int first=std::max(0,count-max_lines);
    for(int i=first;i<count;++i) {
        char line[96]{};
        size_t len=std::min<size_t>(sizeof(line)-1,size_t(ends[i]-starts[i]));
        std::memcpy(line,starts[i],len);
        line[len]='\0';
        p.center(cx,y+(i-first)*22,line,16,true);
    }
}
void xiaozhi_page(const Painter &p,const XiaozhiScreen &m) {
    const XiaozhiView &xz=m.xiaozhi;
    xiaozhi_face(p,200,102,xz);

    // Equalizer bars (Listening/Speaking) or minimalist rounded status pill
    if(xz.state==XiaozhiState::Listening || xz.state==XiaozhiState::Speaking) {
        static const uint8_t kWave[12]={5,10,16,20,14,8,6,13,19,15,9,4};
        int f=int((xz.now_ms/250u)%12u);
        const int bars=11;
        int bx0=200-(bars*12-6)/2;
        for(int i=0;i<bars;++i) {
            int bh=kWave[(f+i*2)%12];
            if(xz.state==XiaozhiState::Speaking) bh=std::max(4,bh*3/4);
            p.rounded_rect(bx0+i*12,174-bh/2,6,bh,3,true);
        }
    } else {
        const char *status_text=xz.status[0]?xz.status:"小智准备中";
        char status_buf[48]{};
        if(xz.state==XiaozhiState::Inactive || xz.state==XiaozhiState::Connecting || xz.state==XiaozhiState::Activating) {
            int dots=1+int((xz.now_ms/400u)%3u);
            std::snprintf(status_buf,sizeof(status_buf),"%s%.*s",status_text,dots,"...");
            status_text=status_buf;
        }
        bool inv=(xz.state==XiaozhiState::Binding || xz.state==XiaozhiState::Error ||
                  xz.state==XiaozhiState::NoMic || std::strstr(status_text,"音乐")!=nullptr);
        int pw=std::min(340,std::max(104,p.text_width(status_text,16)+28));
        int px=200-pw/2;
        if(inv) {
            p.rounded_rect(px,162,pw,24,12,true);
            p.center(200,166,status_text,16,false);
        } else {
            p.rounded_rect(px,162,pw,24,12,true);
            p.rounded_rect(px+2,164,pw-4,20,10,false);
            p.center(200,166,status_text,16,true);
        }
    }

    // Frameless centered subtitle or large 6-digit binding code
    if(xz.binding_code[0]) {
        char spaced[48]{};
        size_t pos=0;
        for(size_t i=0;xz.binding_code[i] && pos+2<sizeof(spaced);++i) {
            if(i>0) spaced[pos++]=' ';
            spaced[pos++]=xz.binding_code[i];
        }
        spaced[pos]='\0';
        p.center(200,198,spaced,24,true);
        p.center(200,234,"请在小智控制台输入绑定码",16,true);
    } else {
        char detail_buf[224]{};
        if(xz.state==XiaozhiState::Speaking) {
            uint32_t elapsed=xz.now_ms>=xz.detail_since_ms?(xz.now_ms-xz.detail_since_ms):0u;
            xiaozhi_progressive_subtitle(xz.detail,elapsed,80u,detail_buf,sizeof(detail_buf));
        } else {
            std::snprintf(detail_buf,sizeof(detail_buf),"%s",xz.detail);
        }
        wrapped_subtitle_centered(p,200,196,360,3,detail_buf);
    }

    // Dotted divider + dynamic 2-key footer hint
    for(int x=18;x<382;x+=6) p.rect(x,272,2,1,true);
    const char *hint="KEY对话  BOOT菜单  长按BOOT退出";
    if(xz.state==XiaozhiState::Listening) hint="KEY结束说话  长按BOOT退出";
    else if(xz.state==XiaozhiState::Speaking) hint="KEY打断  BOOT菜单  长按BOOT退出";
    else if(xz.state==XiaozhiState::Binding) hint="KEY刷新  BOOT菜单  长按BOOT退出";
    p.center(200,278,hint,16,true);
}
}
void render_xiaozhi_face(const Canvas &canvas,const XiaozhiView &view,int x,int y,int width,int height) {
    if(width<=0 || height<=0 || !canvas.pixel)return;
    // Rasterize the original expressions before shrinking, preserving their white details.
    std::array<uint8_t,144*96/8> bits{};
    Canvas face_canvas{&bits,[](void *user,int px,int py,bool black) {
        px-=128;py-=54;
        if(px<0 || px>=144 || py<0 || py>=96)return;
        auto &buffer=*static_cast<std::array<uint8_t,144*96/8> *>(user);
        auto &byte=buffer[py*18+px/8];const uint8_t mask=0x80>>(px%8);
        if(black)byte|=mask;else byte&=uint8_t(~mask);
    },nullptr};
    xiaozhi_face(Painter{face_canvas},200,102,view);
    const int w=std::min(width,height*144/96),h=w*96/144;
    if(w<=0 || h<=0)return;
    x+=(width-w)/2;y+=(height-h)/2;
    for(int yy=0;yy<h;++yy)for(int xx=0;xx<w;++xx) {
        bool black=false;
        for(int sy=yy*96/h;sy<(yy+1)*96/h;++sy)
            for(int sx=xx*144/w;sx<(xx+1)*144/w;++sx)
                if(bits[sy*18+sx/8]&(0x80>>(sx%8)))black=true;
        if(black && x+xx>=0 && x+xx<400 && y+yy>=0 && y+yy<300)
            canvas.pixel(canvas.user,x+xx,y+yy,true);
    }
}
void render_weather_icon(const Canvas &canvas,int x,int y,int size,int code) {
    Painter{canvas}.weather_icon(x,y,size,code);
}

void render(const Canvas &canvas,const Model &model) {
    Painter p{canvas};p.rect(0,0,400,300,false);
    if(model.page!=Page::Schedule)header(p,model);
    switch(model.page) {
        case Page::Weather:weather_page(p,model);break;
        case Page::Gallery:gallery_page(p,model);break;
        case Page::Dashboard:dashboard_page(p,model);break;
        case Page::Indoor:indoor_page(p,model);break;
        case Page::Calendar:calendar_page(p,model);break;
        case Page::History:history_page(p,model);break;
        case Page::Aggregate:aggregate_page(p,model);break;
        case Page::Schedule:schedule_page(p,model);break;
        default:break;
    }
}
void render_xiaozhi(const Canvas &canvas,const XiaozhiScreen &screen) {
    Painter p{canvas};p.rect(0,0,400,300,false);
    xiaozhi_header(p,screen);
    xiaozhi_page(p,screen);
}
}
