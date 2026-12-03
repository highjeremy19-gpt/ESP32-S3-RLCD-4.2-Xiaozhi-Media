"""Render production music UI with real fonts/icons and exercise scrolled touch selection.

Run under Linux/WSL. MUSIC_PREVIEW_DIR selects the PBM output directory.
Device/audio operations are fakes; drawing, geometry, touch dispatch and scrolling are production code.
"""
from pathlib import Path
import os
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / 'components/apps/pages/page_mp3.c').read_text(encoding='utf-8')
out = Path(os.environ.get('MUSIC_PREVIEW_DIR', '/tmp/lintos-music-preview')).resolve()
out.mkdir(parents=True, exist_ok=True)


def function(signature):
    start = source.index(signature)
    pos = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[pos] == '{') - (source[pos] == '}')
        pos += 1
    return source[start:pos]


prefix = r'''
#include "text_marquee.h"
#include "ui_scroll.h"
#include "font8x16_zh.h"
#include "mp3_icons.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>
#define UI_SCREEN_W 400
#define UI_SCREEN_H 300
#define ST7305_COLOR_BLACK 0
#define ST7305_COLOR_WHITE 1
using st7305_color_t = int;
struct st7305_handle_t {};
struct ui_ctx_t {st7305_handle_t *lcd; bool needs_redraw=false;};
enum audio_state_t {AUDIO_STATE_PLAYING,AUDIO_STATE_PAUSED,AUDIO_STATE_STOPPED};
audio_state_t state=AUDIO_STATE_PLAYING;
struct Track {char name[164];};
Track tracks[128]; Track *s_tracks=tracks;
int s_count=12,s_current=0,s_sel=3,s_last_cd_angle=0,s_loop_mode=1;
bool owned=true,s_sc_ready=false,s_vol_slider=false,s_vol_drag=false,s_in_player=true;
int s_vol_drag_y=0; uint32_t s_vol_slider_close_ms=0,s_music_playback_id=1,now_ms=100;
ui_scroll_t s_sc{};
const char *s_loop_toast[]={"single","list","random"};
std::array<unsigned char,15000> frame{};
std::vector<unsigned char> font;
uint32_t font_count;
struct Text {int x,y; std::string value; bool inv;};
std::vector<Text> texts;
void st7305_draw_pixel(st7305_handle_t*,int x,int y,int c){
 assert(x>=0&&x<400&&y>=0&&y<300);
 auto &b=frame[y*50+x/8];int mask=0x80>>(x%8);
 if(c==ST7305_COLOR_BLACK)b|=mask;else b&=~mask;
}
void st7305_clear(st7305_handle_t*,int){frame.fill(0);texts.clear();}
void fill_rect(st7305_handle_t *l,int x,int y,int r,int b,int c){
 for(int yy=y;yy<=b;++yy)for(int xx=x;xx<=r;++xx)st7305_draw_pixel(l,xx,yy,c);
}
void draw_hline(st7305_handle_t *l,int x,int r,int y,int c){fill_rect(l,x,y,r,y,c);}
int ui_text16w(const char *s){int w=0;while(*s){if(((unsigned char)*s&0xe0)==0xe0){w+=16;s+=3;}else{w+=8;++s;}}return w;}
size_t utf8_drop_last(const char *s,size_t n){if(!n)return 0;--n;while(n&&((unsigned char)s[n]&0xc0)==0x80)--n;return n;}
void ui_text16_song(st7305_handle_t *l,int x,int y,const char *s,bool inv){
 texts.push_back({x,y,s,inv});
 assert(x>=0&&x+ui_text16w(s)<=400&&y>=0&&y+16<=300);
 for(;*s;){
  bool zh=((unsigned char)*s&0xe0)==0xe0;int w=zh?16:8;const unsigned char *bits=nullptr;
  if(zh){for(uint32_t i=0;i<font_count;++i)if(!memcmp(s,font.data()+12+i*3,3)){bits=font.data()+12+font_count*3+i*32;break;}}
  else if(*s>=32&&*s<=126)bits=font8x16_zh[*s-32];
  if(bits)for(int yy=0;yy<16;++yy)for(int xx=0;xx<w;++xx)
   if(bits[yy*(w/8)+xx/8]&(0x80>>(xx%8)))st7305_draw_pixel(l,x+xx,y+yy+(zh?0:1),inv?1:0);
  s+=zh?3:1;x+=w;
 }
}
void ui_text16_song_c(st7305_handle_t *l,int x,int y,const char *s,bool inv){ui_text16_song(l,x-ui_text16w(s)/2,y,s,inv);}
bool mp3_owns_playback(){return owned;}
void music_track_label(const Track *t,char *s,size_t n){snprintf(s,n,"%s",t->name);}
audio_state_t audio_player_get_state(){return state;}
int playback_progress=375;
int audio_player_get_progress(){return playback_progress;}
bool audio_player_get_time_sec(int *e,int *t){
 if(state!=AUDIO_STATE_PLAYING&&state!=AUDIO_STATE_PAUSED)return false;
 if(t)*t=240;
 if(e)*e=(240*playback_progress)/1000;
 return true;
}
void draw_ascii_small(st7305_handle_t *l,int x,int y,char c,bool inv){
 assert(x>=0&&x+8<=400&&y>=0&&y+12<=300);
 if(c>=32&&c<=126){
  const unsigned char *bits=font8x16_zh[c-32];
  for(int yy=0;yy<12;++yy)for(int xx=0;xx<8;++xx)
   if(bits[(yy*16/12)]&(0x80>>xx))st7305_draw_pixel(l,x+xx,y+yy,inv?1:0);
 }
}
int audio_player_get_volume(){return 60;}
int audio_player_vol_to_step(int v){return v/10;}
bool audio_player_is_muted(){return false;}
int64_t esp_timer_get_time(){return int64_t(now_ms)*1000;}
void mp3_scan_files(){} void mp3_vib_load(){}
void audio_player_stop(){state=AUDIO_STATE_STOPPED;}
int mp3_play_at(int idx){s_current=idx;state=AUDIO_STATE_PLAYING;return 0;}
int mp3_resume_at(int idx){return mp3_play_at(idx);}
void audio_player_pause(){state=AUDIO_STATE_PAUSED;}
void audio_player_resume(){state=AUDIO_STATE_PLAYING;}
bool radio_app_audio_acquire(int){return true;}
int sought=-1;
void audio_player_seek_to(int p){sought=p;}
void mp3_loop_mode_next(){s_loop_mode=(s_loop_mode+1)%3;}
void os_dialog_toast(ui_ctx_t*,const char*){}
static void mp3_fill_circle(st7305_handle_t*,int,int,int,st7305_color_t);
static void mp3_blit_1bpp_color(st7305_handle_t*,int,int,int,int,const uint8_t*,bool,uint8_t);
'''
geometry = '\n'.join(re.findall(r'^#define MP3_\w+\s+.*$', source, re.M))
a = source.index('static text_marquee_t s_title_scroll;')
b = source.index('static bool mp3_update_list_title(') + len(function('static bool mp3_update_list_title('))
marquees = source[a:b]
names = [
    'static int mp3_list_height(', 'static int mp3_x_to_progress(',
    'static bool mp3_in_bar_zone(', 'static void mp3_draw_cd(',
    'static void mp3_pill_fill(', 'static void mp3_fill_circle(',
    'static void mp3_draw_icon(', 'static const uint8_t *mp3_loop_icon_bitmap(',
    'static const uint8_t *mp3_playpause_bitmap(', 'static const uint8_t *mp3_volume_icon_bitmap(',
    'static void mp3_draw_control_icons(', 'static int mp3_vol_slider_dot_y(',
    'static bool mp3_in_vol_slider(', 'static void mp3_capsule_fill(',
    'static void mp3_capsule_stroke(', 'static void mp3_draw_vol_slider(',
    'static void mp3_blit_1bpp_color(', 'static void p_mp3_render(',
    'static bool mp3_in_icon(', 'static void mp3_vol_slider_toggle(', 'static bool p_mp3_touch(',
]
# The two drawing helpers have forward declarations; select their definitions.
def definition(signature):
    match = re.search(re.escape(signature) + r'[^;]*?\)\s*\{', source)
    pos, depth = match.end(), 1
    while depth:
        depth += (source[pos] == '{') - (source[pos] == '}')
        pos += 1
    return source[match.start():pos]

body = '\n'.join(definition(name) for name in names)
poll_start = source.index('    static uint32_t last_animation_ms;')
poll_end = source.index('\n}', poll_start)
body += '\nvoid poll_animation(ui_ctx_t *ctx){audio_state_t st=state;\n' + source[poll_start:poll_end] + '\n}\n'
main = r'''
int main(int argc,char **argv){
 assert(argc==3);std::ifstream in(argv[1],std::ios::binary);
 font.assign(std::istreambuf_iterator<char>(in),{});assert(font.size()>12);
 memcpy(&font_count,font.data()+8,4);assert(font.size()==12+font_count*35);
 for(int i=0;i<128;++i)snprintf(tracks[i].name,164,"歌曲示例 %03d",i+1);
 snprintf(tracks[0].name,164,"晴天 - 周杰伦");
 snprintf(tracks[6].name,164,"这是一首未选中的超长歌曲名称现场版本");
 snprintf(tracks[3].name,164,"夜空中最亮的星 - 逃跑计划现场版本");
 st7305_handle_t lcd;ui_ctx_t ctx{&lcd};
 auto render=[&](const char *name){
  p_mp3_render(&ctx);
  // The shared status bar is outside this page; the preview supplies a static fixture.
  ui_text16_song(&lcd,4,4,"音乐",false);ui_text16_song(&lcd,330,4,"23:48",false);
  draw_hline(&lcd,0,399,23,0);
  std::ofstream f(std::string(argv[2])+"/"+name+".pbm",std::ios::binary);
  f<<"P4\n400 300\n";f.write((char*)frame.data(),frame.size());
 };
 render("playing");
 int title_gap=MP3_CD_CY-MP3_CD_R-(30+16);
 int progress_gap=MP3_BAR_Y+MP3_BAR_H/2-7-(MP3_CD_CY+MP3_CD_R);
 assert(title_gap>=4&&progress_gap>=4&&std::abs(title_gap-progress_gap)<=2);
 assert(std::none_of(texts.begin(),texts.end(),[](const Text&t){return t.value=="正在播放";}));
 for(int y=28;y<278;++y)assert(!(frame[y*50+200/8]&(0x80>>(200%8))));
 assert(s_last_cd_angle==0);
 assert(std::any_of(texts.begin(),texts.end(),[](const Text&t){return t.x>=MP3_ROW_TEXT_X&&t.value.find("…")!=std::string::npos;}));
 for(size_t i=1;i<texts.size();++i){
  const auto &t=texts[i];const auto &number=texts[i-1];
  if(t.y>=59&&t.y<MP3_LIST_BOTTOM&&t.y==number.y){
   int number_w=ui_text16w(number.value.c_str()),width=ui_text16w(t.value.c_str());
   assert(t.x==number.x+number_w+8);
   assert(number.x==MP3_ROW_TEXT_X+(MP3_ROW_TEXT_W-number_w-8-width)/2);
   assert(t.x+width<=MP3_ROW_MARKER_X-8);
  }
 }
 assert(std::any_of(texts.begin(),texts.end(),[](const Text&t){return t.value=="04"&&t.inv;}));
 auto black=[&](int x,int y){return !!(frame[y*50+x/8]&(0x80>>(x%8)));};
 playback_progress=0;render("progress-start");
 assert(!black(100,MP3_BAR_Y+MP3_BAR_H/2));
 playback_progress=750;render("progress-75");
 assert(black(100,MP3_BAR_Y+MP3_BAR_H/2));
 assert(!black(170,MP3_BAR_Y+MP3_BAR_H/2));
 playback_progress=375;
 state=AUDIO_STATE_PAUSED;now_ms=2000;render("paused");assert(s_last_cd_angle==0);
 state=AUDIO_STATE_PLAYING;render("long-title");assert(s_list_title_scroll.offset>0);
 for(int count:{1,8,9,40,128}){
  s_count=count;ui_scroll_update(&s_sc,26,mp3_list_height(),s_count*26);
  for(int row=0;row<count;++row){
   ui_scroll_set_offset(&s_sc,std::max(0,(row-3)*26));
   int y=MP3_LIST_TOP+2+row*26-ui_scroll_offset(&s_sc)+13;
   assert(p_mp3_touch(&ctx,MP3_ROW_TEXT_X,y)&&s_current==row&&s_sel==row);
  }
 }
 s_sel=s_current=127;render("last-page");
 s_sc.dragging=true;int before=s_current;
 assert(p_mp3_touch(&ctx,MP3_ROW_TEXT_X,70)&&s_current==before);s_sc.dragging=false;
 assert(p_mp3_touch(&ctx,MP3_BTN_X1,MP3_BTN_CY)&&s_current==126);
 assert(p_mp3_touch(&ctx,MP3_BTN_X3,MP3_BTN_CY)&&s_current==127);
 assert(p_mp3_touch(&ctx,MP3_BTN_X2,MP3_BTN_CY)&&state==AUDIO_STATE_PAUSED);
 assert(p_mp3_touch(&ctx,MP3_BTN_X2,MP3_BTN_CY)&&state==AUDIO_STATE_PLAYING);
 assert(p_mp3_touch(&ctx,MP3_BTN_X4,MP3_AUX_CY)&&s_loop_mode==2);
 assert(p_mp3_touch(&ctx,MP3_CD_CX,MP3_CD_CY+MP3_CD_R)&&state==AUDIO_STATE_PAUSED&&sought==-1);
 assert(p_mp3_touch(&ctx,MP3_CD_CX,MP3_CD_CY+MP3_CD_R)&&state==AUDIO_STATE_PLAYING&&sought==-1);
 assert(p_mp3_touch(&ctx,MP3_BAR_X0,MP3_BAR_Y)&&sought==0);
 assert(p_mp3_touch(&ctx,MP3_BAR_X1,MP3_BAR_Y)&&sought==1000);
 assert(p_mp3_touch(&ctx,MP3_BTN_X0,MP3_AUX_CY)&&s_vol_slider);render("volume");
 s_vol_slider=false;s_sel=0;now_ms=0;poll_animation(&ctx);ctx.needs_redraw=false;
 now_ms=199;poll_animation(&ctx);assert(!ctx.needs_redraw);
 now_ms=200;poll_animation(&ctx);assert(ctx.needs_redraw);ctx.needs_redraw=false;
 now_ms=240;poll_animation(&ctx);assert(!ctx.needs_redraw);
 state=AUDIO_STATE_PAUSED;now_ms=400;poll_animation(&ctx);assert(!ctx.needs_redraw);
 s_count=12;ui_scroll_update(&s_sc,26,mp3_list_height(),s_count*26);
 ui_scroll_set_offset(&s_sc,0);before=s_current;
 assert(!p_mp3_touch(&ctx,MP3_ROW_TEXT_X,MP3_LIST_BOTTOM-1)&&s_current==before);
 s_sc.sub=-52;render("bounce");before=s_current;
 assert(!p_mp3_touch(&ctx,MP3_ROW_TEXT_X,60)&&s_current==before);s_sc.sub=0;
 s_vol_slider=false;s_count=0;state=AUDIO_STATE_STOPPED;render("empty");
 assert(std::none_of(texts.begin(),texts.end(),[](const Text&t){return t.x<MP3_LIST_X&&t.value.find('%')!=std::string::npos;}));
 puts("Music layout: real assets, bounds, 1/8/9/40/128 tracks, scrolled touch, drag suppression and controls PASS");
}
'''
with tempfile.TemporaryDirectory(prefix='music-layout-') as temp:
    path = Path(temp) / 'render.cpp'
    path.write_text(prefix + geometry + '\n' + marquees + body + main, encoding='utf-8')
    obj, binary = Path(temp) / 'scroll.o', Path(temp) / 'render'
    inc = ['-I'+str(ROOT/p) for p in (
        'components/system/os/include', 'components/apps/pages',
        'components/ui/ui_common', 'components/ui/fonts', 'tests/ui_scroll_hit/stub')]
    subprocess.run(['gcc', '-std=c11', '-fsanitize=address,undefined', *inc, '-c',
                    str(ROOT/'components/ui/ui_common/ui_scroll.c'), '-o', str(obj)], check=True)
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', *inc, str(path), str(obj), '-o', str(binary)], check=True)
    subprocess.run([str(binary), str(ROOT/'components/ui/fonts/font_zh16.bin'), str(out)], check=True)
print('Music preview:', out)
