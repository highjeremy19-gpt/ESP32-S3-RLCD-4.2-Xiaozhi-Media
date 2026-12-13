"""Render the production desktop with real glyph/icon assets and fake device data."""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / 'components/apps/pages/home_desktop.cpp').read_text(encoding='utf-8')
radio_source = (ROOT / 'components/apps/pages/page_radio.c').read_text(encoding='utf-8')
out = Path(os.environ.get('HOME_PREVIEW_DIR', '/tmp/lintos-home-preview')).resolve()
out.mkdir(parents=True, exist_ok=True)

def function(signature, source_text=source):
    start = source_text.index(signature)
    pos = source_text.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source_text[pos] == '{') - (source_text[pos] == '}')
        pos += 1
    return source_text[start:pos]

prefix = r'''
#include "weather_view.h"
#include "weather_cache.h"
#include "home_policy.h"
#include "vendor/calendar_lunar.h"
#include "vendor/clock_digits.h"
#include "vendor/home_fonts.h"
#include "font8x16_zh.h"
#include "icons_main.inc"
#include "home_dial_icons.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>
using namespace weather_clock;
constexpr int RADIO_FORMAT_MP3=1,RADIO_FORMAT_AAC=2,RADIO_FORMAT_HLS=3,RADIO_FORMAT_TS=4;
constexpr int OS_STATUS_H=24, RADIO_STATE_PLAYING=1, RADIO_STATE_ERROR=2;
std::array<unsigned char,15000> frame{};
struct ui_ctx_t { void *lcd; bool modal_active=false,needs_redraw=false; };
struct Guard { ~Guard(){} };
struct radio_snapshot_t { uint32_t version=1; int state=1,format=RADIO_FORMAT_MP3,bitrate_kbps=128; bool requested=false; char station_name[96]="上海动感101",title[96]="音乐陪伴每一天"; } radio;
XiaozhiScreen s_screen{};
HomeDial s_dial{};
bool locked=false,s_closing=false,s_menu_paused=false,valid_weather=true,weather_online=true;
char s_transcript[192]{};
uint32_t s_interrupted_until=0;
uint32_t now_ms=5000,s_next_home_ms=0,s_next_radio_meter_ms=0;
bool s_home_radio_meter_visible=false;
bool s_home_frame_ready=false;
int meter_flushes=0;
void st7305_flush(void*){++meter_flushes;}
uint32_t os_millis(){return now_ms;}
int os_statusbar_height(){return 24;}
bool svc_time_is_valid(){return true;}
bool home_desktop_locked(){return locked;}
float outdoor=21,indoor=24.5,humidity=48;
bool sensor_available=true;
bool weather_clock_get_home_weather(char *city,size_t cap,Weather *w){std::snprintf(city,cap,"上海");w->code=2;w->temperature=outdoor;return valid_weather;}
void weather_clock_get_home_weather_update(char *out,size_t capacity){format_weather_update(out,capacity,valid_weather,weather_online,1795996800);}
bool weather_clock_get_environment_cached(float *t,float *h){*t=indoor;*h=humidity;return sensor_available;}
bool audio_player_mic_active(){return locked;}
int audio_player_get_meter(){return 650;}
int audio_player_get_volume(){return 66;}
bool audio_player_is_muted(){return false;}
int audio_player_vol_to_step(int){return 6;}
bool radio_service_get_snapshot(radio_snapshot_t *r){*r=radio;return true;}
struct Host {
 const char *(*id)(int)=[](int i)->const char*{return i==3?"radio":"other";};
 int count()const{return 13;}
 int icon_idx(int i)const{static const int icons[]={ICON_WEATHER_CLOCK,ICON_BOOK,ICON_WEATHER_CLOCK,ICON_GAMES,ICON_SETTINGS};return icons[i%5];}
 const char *label(int i)const{static const char *labels[]={"天气时钟","阅读","天气时钟","网络电台","系统设置"};return labels[i%5];}
} host;
const Host *os_theme_host(){return &host;}
int selected(){return home_wrap(s_dial.target,host.count());}
void reconcile_selection(){}
void pixel(void*,int x,int y,bool black){
 assert(x>=0 && x<400 && y>=24 && y<300);
 auto &b=frame[y*50+x/8];auto mask=0x80>>(x%8);
 if(black)b|=mask;else b&=~mask;
}
constexpr int ST7305_COLOR_BLACK=0,ST7305_COLOR_WHITE=1;
void fill_rect(void *lcd,int x,int y,int right,int bottom,int color){
 for(int yy=y;yy<=bottom;++yy)for(int xx=x;xx<=right;++xx)pixel(lcd,xx,yy,color==ST7305_COLOR_BLACK);
}
std::vector<uint8_t> font;
uint32_t font_count=0;
const uint8_t *glyph(void*,const char *s,int &width){
 if((unsigned char)*s<128){width=8;return font8x16_zh[std::clamp(int(*s)-32,0,94)];}
 width=16;
 for(uint32_t i=0;i<font_count;++i)
  if(!std::memcmp(s,font.data()+12+3*i,3))return font.data()+12+font_count*3+32*i;
 return nullptr;
}
const uint8_t *ui_main_icon_bitmap(int icon,int *w,int *h){
 *w=64;*h=64;return main_icons[icon];
}
'''

# Use the radio application's actual meter state and rasterizer in the preview.
radio_meter = radio_source[radio_source.index('enum { METER_COLUMNS='):radio_source.index('static unsigned other_producers;')]
radio_meter += '\n'.join(function(name, radio_source) for name in (
    'static void meter_reset(', 'static void meter_caps_step(',
    'static void meter_sample(', 'static int meter_height(', 'static void meter_draw_style(', 'static void meter_draw(',
    'void radio_app_meter_draw_plain(',
    'void radio_app_meter_reset(', 'bool radio_app_meter_sample(', 'void radio_app_meter_draw('))

ink = source[source.index('struct HomeInk {'):source.index('\nint selected()')]
render = '\n'.join(function(name) for name in (
    'void sleep_badge(', 'void ambient(', 'void voice_card(',
    'void radio_card(', 'void dial_draw(', 'void fusion_render(', 'void fusion_poll('))
# Freeze only the host fixture; production continues to use the device clock.
render = render.replace('std::time(nullptr)', 'time_t(1796053680)')
test = r'''
int main(int argc,char **argv){
 assert(argc==3);
 const char *greetings[]={"夜深了","早安","上午好","午安","下午好","晚上好","夜深了"};
 const int starts[]={0,5,9,11,14,18,23},ends[]={4,8,10,13,17,22,23};
 for(int i=0;i<7;++i) {
  assert(!std::strcmp(home_greeting(starts[i],true),greetings[i]));
  assert(!std::strcmp(home_greeting(ends[i],true),greetings[i]));
 }
 assert(!std::strcmp(home_greeting(10,false),"你好"));
 std::ifstream f(argv[1],std::ios::binary);font={std::istreambuf_iterator<char>(f),{}};
 assert(font.size()>12 && !std::memcmp(font.data(),"ZH1FNT01",8));
 std::memcpy(&font_count,font.data()+8,4);assert(font.size()>=12+font_count*35);
 ui_ctx_t ctx{nullptr};
 // Native text must fit its declared cell without simulated bold spilling
 // across the right boundary. Small-label weight must stay readable.
 HomeInk ink{&ctx};
 // Match the wallpaper's system bitmap and nearest-neighbour sampling,
 // including ASCII, CJK, enlarged text and white text on black keycaps.
 for(const char *sample:{"A","1","温","天"})for(int size:{16,20,24})for(bool inverse:{false,true}) {
  frame.fill(inverse?0xff:0);ink.text(10,30,sample,size,100,inverse);
  int gw=0;const uint8_t *bits=glyph(nullptr,sample,gw);assert(bits);
  const int cw=gw*size/16;
  for(int y=0;y<size;++y)for(int x=0;x<cw;++x) {
   const int sx=x*16/size,sy=y*16/size;
   const bool source=(bits[sy*((gw+7)/8)+sx/8]&(0x80>>(sx%8)))!=0;
   const bool actual=(frame[(30+y)*50+(10+x)/8]&(0x80>>((10+x)%8)))!=0;
   assert(actual==(source!=inverse));
  }
 }
 assert(!home_fonts::glyph(0x6E29,16,false)); // Chinese uses the system font.
 assert(!home_fonts::glyph(0x1F600,12,false));
 assert(!home_fonts::glyph(0x9605,20,true));
 assert(home_fonts::glyph(0x00B0,24,false)); // Standard degree sign.
 assert(home_fonts::glyph(0x00B7,16,false)); // Greeting separator.
 frame.fill(0);ink.text(10,30,"KEY: 温度",16,100);
 auto regular=frame;
 frame.fill(0);ink.text(10,30,"KEY: 温度",16,100,false,true);
 assert(frame==regular);
 frame.fill(0);
 assert(!*ink.text(10,30,"阅读",20,50,false,true));
 for(int y=24;y<300;++y)for(int x=50;x<400;++x)
  assert(!(frame[y*50+x/8]&(0x80>>(x%8))));
 // Meter-only changes must not rebuild the whole desktop, and dialog pixels
 // must remain untouched. Rendering cadence is capped at the player's 333ms.
 now_ms=0;fusion_poll(&ctx); // Prime the first visible data snapshot.
 radio.requested=true;s_home_radio_meter_visible=true;radio_app_meter_reset(0);
 s_next_home_ms=10000;s_next_radio_meter_ms=333;ctx.needs_redraw=false;
 now_ms=0;fusion_poll(&ctx);
 now_ms=100;fusion_poll(&ctx);now_ms=200;fusion_poll(&ctx);
 now_ms=332;fusion_poll(&ctx);assert(meter_flushes==0 && !ctx.needs_redraw);
 now_ms=333;fusion_poll(&ctx);assert(meter_flushes==1 && !ctx.needs_redraw);
 now_ms=500;fusion_poll(&ctx);assert(meter_flushes==1);
 ctx.modal_active=true;now_ms=666;fusion_poll(&ctx);assert(meter_flushes==1);
 ctx.modal_active=false;now_ms=667;fusion_poll(&ctx);assert(meter_flushes==2);
 locked=true;now_ms=1000;fusion_poll(&ctx);assert(meter_flushes==2);
 locked=false;now_ms=5000;radio.requested=false;
 const char *names[]={"ambient","listening","interrupted","speaking","binding","radio","connecting","offline","scrolling","ready","thinking","offline-cache"};
 for(int state=0;state<12;++state){
  frame.fill(0);s_home_frame_ready=false;locked=state>=1 && state<=4;s_transcript[0]='\0';
  radio.requested=state==5;valid_weather=state!=7;s_interrupted_until=state==2?6000:0;
  weather_online=state!=11;
  auto &x=s_screen.xiaozhi;
  x.state=XiaozhiState::Listening;
  std::strcpy(x.status,"正在聆听");std::strcpy(x.detail,"请直接说话");
  if(state==3){x.state=XiaozhiState::Speaking;std::strcpy(x.detail,"上海今天多云，当前温度21度，室内湿度48%，体感舒适。");std::strcpy(s_transcript,"今天上海天气怎么样？");}
  if(state==4){x.state=XiaozhiState::Binding;std::strcpy(x.binding_code,"123456");}
  if(state==6){locked=true;x.state=XiaozhiState::Connecting;std::strcpy(x.status,"正在连接");}
  s_dial.snap(state==5?3:0);
  if(state==8){s_dial.position=3.5f;}
  if(state==9){locked=true;x.state=XiaozhiState::Ready;std::strcpy(x.detail,"等待唤醒词或按 KEY 开始");}
  if(state==10){locked=true;std::strcpy(x.status,"正在对话");std::strcpy(s_transcript,"明天要带雨伞吗？");}
  x.now_ms=now_ms;
  radio_app_meter_reset(now_ms-1300);
  if(state==5)for(int sample=0;sample<=13;++sample)
   radio_app_meter_sample(now_ms-1300+sample*100,true,200+sample*47);
  fusion_render(&ctx);
  if(state==1){
   const auto visible=frame;
   now_ms+=500;fusion_render(&ctx);
   // Only live capture shows the flashing microphone in the card title bar.
   assert(visible[40*50+18/8]!=frame[40*50+18/8]);
   now_ms-=500;fusion_render(&ctx);
  }
  // The desktop must never draw over the OS-owned status bar.
  for(int i=0;i<24*50;++i)assert(frame[i]==0);
  // Card and footer must remain separated, including while the dial moves.
  for(int y=268;y<274;++y)for(int xx=0;xx<240;++xx)assert(!(frame[y*50+xx/8]&(0x80>>(xx%8))));
  auto black=[](int x,int y){return (frame[y*50+x/8]&(0x80>>(x%8)))!=0;};
  for(int x=0;x<400;++x)assert(black(x,24)); // Header separator.
  if(!locked && state!=8) {
   for(int y=123;y<173;++y)for(int x=249;x<252;++x)assert(!black(x,y));
   assert(black(257,127)); // Rounded focus backing with a clean white moat.
   assert(!black(252,126)); // The selected tile no longer has a square corner.
   for(int y=174;y<191;++y)for(int x=318;x<395;++x)assert(!black(x,y));
  }
  if(state==0){
   for(int x=16;x<230;++x)assert(black(x,210));
   for(int y=225;y<247;++y)assert(black(115,y));
  }
  // Illustrative OS-owned header; assertions above check desktop ownership first.
  auto header=[&](int x,const char *s){
   for(;*s;++s,x+=8){const uint8_t *b=font8x16_zh[std::clamp(int(*s)-32,0,94)];
    for(int yy=0;yy<16;++yy)for(int xx=0;xx<8;++xx)
     if(b[yy]&(0x80>>xx))frame[(3+yy)*50+(x+xx)/8]|=0x80>>((x+xx)%8);
   }
  };
  header(6,"11-30");header(180,"23:48");
  for(int y=6;y<16;++y)for(int x=372;x<394;++x)
   if(x==372 || x==393 || y==6 || y==15 || (x>=375 && x<=390 && y>=9 && y<=12))frame[y*50+x/8]|=0x80>>(x%8);
  std::ofstream out(std::string(argv[2])+"/"+names[state]+".pbm",std::ios::binary);
  out<<"P4\n400 300\n";out.write((char*)frame.data(),frame.size());
  if(state==0) {
   const auto settled=frame;
   const uint32_t start=now_ms;
   s_dial.step(1,start);
   for(int step=0;step<=8;++step) {
    now_ms=start+unsigned(step)*33;
    fusion_poll(&ctx);fusion_render(&ctx);
    if(s_dial.moving)for(int y=25;y<274;++y)for(int x=0;x<240;++x)
     assert(frame[y*50+x/8]==settled[y*50+x/8]);
    for(int x=0;x<400;++x)assert(frame[24*50+x/8]&(0x80>>(x%8)));
    for(int y=274;y<300;++y)for(int x=0;x<400;++x)
     assert(frame[y*50+x/8]==settled[y*50+x/8]);
    std::ofstream anim(std::string(argv[2])+"/dial-"+std::to_string(step)+".pbm",std::ios::binary);
    anim<<"P4\n400 300\n";anim.write((char*)frame.data(),frame.size());
   }
   assert(!s_dial.moving && s_dial.position==1);
   now_ms=start;s_dial.snap(0);frame=settled;
  }
 }
 // A cache change redraws within one polling second, even in the same minute.
 locked=false;radio.requested=false;now_ms=10000;s_next_home_ms=0;fusion_poll(&ctx);
 ctx.needs_redraw=false;now_ms+=1000;fusion_poll(&ctx);assert(!ctx.needs_redraw);
 indoor+=1;now_ms+=1000;fusion_poll(&ctx);assert(ctx.needs_redraw);
 ctx.needs_redraw=false;humidity+=1;now_ms+=1000;fusion_poll(&ctx);assert(ctx.needs_redraw);
 ctx.needs_redraw=false;outdoor+=1;now_ms+=1000;fusion_poll(&ctx);assert(ctx.needs_redraw);
 ctx.needs_redraw=false;sensor_available=false;now_ms+=1000;fusion_poll(&ctx);assert(ctx.needs_redraw);
 ctx.needs_redraw=false;valid_weather=false;now_ms+=1000;fusion_poll(&ctx);assert(ctx.needs_redraw);
}
'''
with tempfile.TemporaryDirectory(prefix='home-render-') as folder:
    path = Path(folder) / 'test.cpp'
    path.write_text(prefix + radio_meter + ink + render + test, encoding='utf-8')
    binary = Path(folder) / 'render'
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined',
                    '-I'+str(ROOT/'components/apps/pages'),
                    '-I'+str(ROOT/'components/apps/pages/weather_clock'),
                    str(ROOT/'components/apps/pages/weather_clock/home_fonts.cpp'),
                    '-I'+str(ROOT/'components/ui/fonts'),
                    '-I'+str(ROOT/'components/ui/ui_common'), str(path),
                    '-I'+str(ROOT/'components/libs/power_status/include'),
                    str(ROOT/'components/apps/pages/weather_clock/weather_view.cpp'),
                    str(ROOT/'components/apps/pages/weather_clock/weather_core.cpp'),
                    str(ROOT/'components/libs/power_status/connection_status.c'),
                    str(ROOT/'components/apps/pages/weather_clock/vendor/calendar_lunar.cpp'),
                    str(ROOT/'components/apps/pages/weather_clock/xiaozhi_core.cpp'),
                    '-o', str(binary)], check=True)
    subprocess.run([str(binary), str(ROOT/'components/ui/fonts/font_zh16.bin'), str(out)], check=True,
                   env={**os.environ, "TZ": "Asia/Shanghai"})
print('Home rendering: 12 states, real glyphs/icons, clipping and sanitizer checks passed:', out)
