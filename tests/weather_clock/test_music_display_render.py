"""Execute production row and current-title drawing with a recording renderer."""
from pathlib import Path
import re
import subprocess
import tempfile
root=Path(__file__).resolve().parents[2]
source=(root/'components/apps/pages/page_mp3.c').read_text(encoding='utf-8')
start=source.index('        bool row_inv =')
end=source.index('\n    }\n\n    if (s_count',start)
row=source[start:end]
start=source.index('    if (mp3_owns_playback() && s_tracks',source.index('/* 实际播放曲目'))
end=source.index('\n    if (!mp3_owns_playback() ||',start)
title=source[start:end]
geometry='\n'.join(re.findall(r'^#define MP3_(?:CD_CX|CD_CY|CD_R|BTN_CY|TITLE_W|LIST_X|LIST_W|ROW_TEXT_X|ROW_MARKER_X|ROW_TITLE_W|ROW_TEXT_W)\s+.*$',source,re.M))
prefix=r'''#include "text_marquee.h"
#define UI_SCREEN_W 400
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <algorithm>
#include <vector>
enum {ST7305_COLOR_WHITE,ST7305_COLOR_BLACK,AUDIO_STATE_PLAYING,AUDIO_STATE_PAUSED,AUDIO_STATE_STOPPED};
using st7305_color_t=int;
using audio_state_t=int;
uint32_t s_music_playback_id=1,now_ms=100;
struct st7305_handle_t{};
struct Track {const char *name;};
Track tracks[]={{"当前播放曲目"},{"待选曲目"}};
Track *s_tracks=tracks;
int s_current=0,s_count=2;
bool owned=true,fill=false,inverted=false;
int drawn_y=-1,drawn_x=-1;
std::string drawn;
int ui_text16w(const char *s){int w=0;while(*s){unsigned char c=*s;if(c<128){++s;w+=8;}else{s+=3;w+=16;}}return w;}
size_t utf8_drop_last(const char *s,size_t n){if(!n)return 0;--n;while(n&&((unsigned char)s[n]&0xc0)==0x80)--n;return n;}
bool mp3_owns_playback(){return owned;}
void fill_rect(st7305_handle_t*,int,int,int,int,int){fill=true;}
std::vector<std::pair<int,int>> pixels;
void st7305_draw_pixel(st7305_handle_t*,int x,int y,int){pixels.emplace_back(x,y);}
void ui_text16_song(st7305_handle_t*,int x,int y,const char *s,bool inv){drawn=s;drawn_x=x;drawn_y=y;inverted=inv;}
void ui_text16_song_c(st7305_handle_t *l,int x,int y,const char *s,bool inv){ui_text16_song(l,x-ui_text16w(s)/2,y,s,inv);}
void music_track_label(const Track *t,char *out,size_t cap){snprintf(out,cap,"%s",t->name);}
'''
a=source.index('static text_marquee_t s_title_scroll;')
b=source.index('\n}',source.index('static bool mp3_update_title(',a))+2
title_helper=source[a:b]
wrapper='static text_marquee_t s_list_title_scroll; static char s_list_title[164]="曲名";\n'+title_helper+'\n'+'''void draw_row(int idx,int highlight_idx,int astate){
 st7305_handle_t *lcd=nullptr;int list_w=MP3_LIST_W,list_x=MP3_LIST_X,yy=54;
 char disp[64]="曲名";
'''+row+'''
}
void draw_title(int astate){st7305_handle_t *lcd=nullptr;
'''+title+'''
}
'''
main=r'''int main(){
 draw_row(0,1,AUDIO_STATE_PLAYING);assert(!fill&&!inverted);
 assert(!pixels.empty());for(auto p:pixels)assert(p.first>=MP3_ROW_MARKER_X&&p.first<=MP3_ROW_MARKER_X+6);
 assert(drawn_x+ui_text16w(drawn.c_str())<=MP3_ROW_MARKER_X-8);
 int group_w=24+ui_text16w(drawn.c_str());
 assert(drawn_x==MP3_ROW_TEXT_X+(MP3_ROW_TEXT_W-group_w)/2+24);
 fill=false;draw_row(1,1,AUDIO_STATE_PLAYING);assert(fill&&inverted);
 draw_row(0,0,AUDIO_STATE_PAUSED);assert(fill&&inverted);
 fill=false;owned=false;draw_row(0,0,AUDIO_STATE_PLAYING);assert(fill&&inverted);
 owned=true;draw_title(AUDIO_STATE_PLAYING);assert(drawn=="当前播放曲目");
 assert(drawn_y==30&&drawn_x>=8&&drawn_x+ui_text16w(drawn.c_str())<=MP3_TITLE_W+8);
 tracks[0].name="非常非常非常非常长的歌曲标题ABCDEFGHIJK";
 now_ms=200;draw_title(AUDIO_STATE_PLAYING);assert(ui_text16w(drawn.c_str())<=MP3_TITLE_W);
 std::string first=drawn;assert(s_title_scroll.offset==0);
 now_ms=1399;draw_title(AUDIO_STATE_PAUSED);assert(s_title_scroll.offset==0);
 now_ms=1400;draw_title(AUDIO_STATE_PAUSED);assert(s_title_scroll.offset>0);
 now_ms=1900;draw_title(AUDIO_STATE_PLAYING);assert(s_title_scroll.offset>3);
 s_music_playback_id++;now_ms=2000;draw_title(AUDIO_STATE_PLAYING);assert(s_title_scroll.offset==0&&drawn==first);
 assert(drawn.find("...")==std::string::npos);
 assert(drawn!="..." && "ordinary long titles must retain their prefix");
 drawn="";owned=false;draw_title(AUDIO_STATE_PLAYING);assert(drawn.empty());
 owned=true;draw_title(AUDIO_STATE_STOPPED);assert(drawn.empty());
}'''
with tempfile.TemporaryDirectory() as temp:
 path=Path(temp)/'render.cpp';path.write_text(prefix+geometry+'\n'+wrapper+main,encoding='utf-8')
 binary=Path(temp)/'render'
 subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-I'+str(root/'components/system/os/include'),str(path),'-o',str(binary)],check=True)
 subprocess.run([str(binary)],check=True)
print('Current row inverse, pending row, owned title and disc/control spacing: PASS')

status=(root/'components/system/os/services/svc_statusbar.c').read_text(encoding='utf-8')
start=status.index('static bool svc_music_title(')
end=status.index('\n/*',start)
getter=status[start:end]
start=status.index('    {\n        char title[128];',status.index('/* 后台音乐播停'))
pos=status.index('{',start)+1;depth=1
while depth:
 depth+=(status[pos]=='{')-(status[pos]=='}');pos+=1
tick=status[start:pos]
status_prefix=r'''#include "text_marquee.h"
#include <cassert>
#include <cstdio>
#include <cstring>
struct ui_ctx_t {bool needs_redraw=false;};
constexpr int OS_PAGE_MP3_PLAYER=1,OS_PAGE_RADIO=2;
int svc_badge(){return 0;}
extern bool radio_get_background_title(char*,size_t) __attribute__((weak));
bool radio_get_background_title(char*,size_t){return false;}
int page=0,s_music_width=0;
bool visible=true,playing=true,s_sb_music_on=false;
char song[128]="ABCDEFGH",s_sb_music_fn[128];
text_marquee_t s_music_scroll;
int sb_effective_page(){return page;}
bool os_statusbar_visible(){return visible;}
int svc_music_width(){return 32;}
int ui_text16w(const char *s){return strlen(s)*8;}
extern bool music_get_current_title(char *,size_t) __attribute__((weak));
bool music_get_current_title(char *out,size_t cap){if(!playing)return false;snprintf(out,cap,"%s",song);return true;}
'''
status_main=r'''int main(){
 ui_ctx_t ctx;update(&ctx,100);assert(s_sb_music_on&&ctx.needs_redraw);
 ctx.needs_redraw=false;update(&ctx,1299);assert(!ctx.needs_redraw);
 update(&ctx,1300);assert(ctx.needs_redraw&&s_music_scroll.offset==1);
 visible=false;ctx.needs_redraw=false;update(&ctx,3000);assert(!ctx.needs_redraw&&s_music_scroll.offset==1);
 snprintf(song,sizeof(song),"New song");update(&ctx,3100);assert(s_music_scroll.offset==0&&ctx.needs_redraw);
 playing=false;update(&ctx,3200);assert(!s_sb_music_on&&!s_sb_music_fn[0]);
 playing=true;page=OS_PAGE_MP3_PLAYER;update(&ctx,3300);assert(!s_sb_music_on);
 page=0;snprintf(song,sizeof(song),"AB");visible=true;update(&ctx,3400);assert(s_sb_music_on);
 ctx.needs_redraw=false;update(&ctx,10000);assert(!ctx.needs_redraw&&s_music_scroll.offset==0);
}'''
with tempfile.TemporaryDirectory() as temp:
 path=Path(temp)/'status.cpp';path.write_text(status_prefix+getter+'\nvoid update(ui_ctx_t *ctx,uint32_t now)'+tick+status_main,encoding='utf-8')
 binary=Path(temp)/'status'
 subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-I'+str(root/'components/system/os/include'),str(path),'-o',str(binary)],check=True)
 subprocess.run([str(binary)],check=True)
print('Background title, song change reset, pause/page/hidden gates and short-title refresh: PASS')

# Real ensure-visible + idle row snapping + complete production row loop.
start=source.index('    int list_x = MP3_LIST_X, list_w = MP3_LIST_W, list_y = MP3_LIST_TOP;')
end=source.index('\n    if (s_count', start)
loop=source[start:end]
macros='\n'.join(re.findall(r'^#define MP3_(?:LIST_TOP|LIST_BOTTOM|LIST_X|LIST_W|ROW_TEXT_X|ROW_MARKER_X|ROW_TITLE_W|ROW_TEXT_W|BAR_Y|BAR_H|BAR_PAD_BOTTOM)\s+.*$',source,re.M))
helper=''
if 'static int mp3_list_height(void)' in source:
    a=source.index('static int mp3_list_height(void)');b=source.index('\n}',a)+2;helper=source[a:b]
scroll_prefix=prefix.replace('struct Track {const char *name;};','struct Track {const char *name; const char *filename;};').replace('Track tracks[]={{"当前播放曲目"},{"待选曲目"}};', 'Track tracks[128];').replace('s_count=2','s_count=128').replace('drawn=s;drawn_x=x;', 'if (idx_drawing==s_sel) selected_drawn=true; if(inv) playing_drawn=true; drawn=s;drawn_x=x;')
# Recording brackets is unnecessary: the production selected-row text call proves it was reached.
scroll_prefix=scroll_prefix.replace('int drawn_y=-1,drawn_x=-1;', 'int drawn_y=-1,drawn_x=-1; int s_sel=0,idx_drawing=-1; bool selected_drawn=false,playing_drawn=false;')
scroll_prefix += 'static text_marquee_t s_list_title_scroll; static char s_list_title[164]="曲名";\n'
scroll_prefix += r"""
#define UI_SCREEN_H 300
#include "ui_scroll.h"
ui_scroll_t s_sc{};
bool s_sc_ready=false;
bool touch=false;
bool input_has_touch(){return touch;}
size_t utf8_align(const char *,size_t n){return n;}
"""
loop=loop.replace('        char disp[164];', '        idx_drawing=idx; char disp[164];')
scroll_main=r"""
int main(){
 for(auto &t:tracks){t.name="song";t.filename="song.mp3";}
 for(int count:{1,8,9,10,40,128}) for(bool has_touch:{false,true}) {s_count=count;touch=has_touch;s_sc={};s_sc_ready=false;
  for(int pass=0;pass<2;++pass) for(int step=0;step<=s_count;++step){
   s_sel=pass?(s_count-1-step+s_count)%s_count:step%s_count;s_current=s_sel;
   draw_list();ui_scroll_ensure_visible(&s_sc,s_sel*26,26);
   for(int frame=0;frame<30;++frame){ui_scroll_poll(&s_sc);selected_drawn=false;playing_drawn=false;draw_list();
    assert(selected_drawn && "selected row disappeared after scrolling");
    assert(playing_drawn && "playing row lost its inverse display");
   }
  }
 }
}
"""
with tempfile.TemporaryDirectory() as temp:
 path=Path(temp)/'scroll.cpp';path.write_text(scroll_prefix+macros+'\n'+helper+'\nvoid draw_list(){st7305_handle_t *lcd=nullptr;int highlight_idx=s_sel,astate=AUDIO_STATE_PLAYING;\n'+loop+'\n}\n'+scroll_main,encoding='utf-8')
 obj=Path(temp)/'scroll.o';binary=Path(temp)/'scroll'
 inc=['-I'+str(root/'components/system/os/include'),'-I'+str(root/'tests/ui_scroll_hit/stub'),'-I'+str(root/'components/ui/ui_common')]
 subprocess.run(['gcc','-std=c11',*inc,'-c',str(root/'components/ui/ui_common/ui_scroll.c'),'-o',str(obj)],check=True)
 subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror',*inc,str(path),str(obj),'-o',str(binary)],check=True)
 subprocess.run([str(binary)],check=True)
print('Full music list: forward/backward paging, real idle snapping, selection and playing inverse: PASS')

# Execute the actual right-side layout and width calculation.
def function(text, signature):
    start=text.index(signature);pos=text.index('{',start)+1;depth=1
    while depth:
        depth+=(text[pos]=='{')-(text[pos]=='}');pos+=1
    return text[start:pos]
layout_prefix=r"""
#include "text_marquee.h"
#include <cassert>
#include <cstring>
#define BAT_DW 24
#define STATUS_ICON_W 32
#define ST7305_COLOR_BLACK 0
#define ST7305_COLOR_WHITE 1
struct st7305_handle_t{};
bool s_sb_music_on=true,s_inv=false;
int s_chg=0,screen=400,transport_width=0,title_x=-1,battery_x=-1,note_x=-1;
char s_sb_music_fn[128]="ABCDEFGHIJKLMNOPQRSTUVWXYZ";
text_marquee_t s_music_scroll{};
bool ble=false,data=false,net=false;
struct Ops {bool(*usb_data_active)();};
bool data_active(){return data;}
Ops ops{data_active};Ops *s_ops=&ops;
int svc_badge(){return 0;}
bool usb_bt_is_running(){return ble;}
bool os_ap_active(){return net;}
bool usb_net_is_running(){return false;}
bool usb_composite_is_connected(){return false;}
int ui_screen_w(){return screen;}
unsigned svc_connections(){return 0;}
int connection_status_width(unsigned){return transport_width;}
int ui_text16w(const char *s){return strlen(s)*8;}
void st7305_draw_pixel(st7305_handle_t*,int,int,int){}
void svc_connection_pixel(void*,int,int,bool){}
int connection_status_draw(unsigned,int right,int,void(*)(void*,int,int,bool),void*){return right-transport_width;}
void svc_draw_battery(st7305_handle_t*,int x,int,unsigned char,int){battery_x=x;}
void svc_draw_note_icon(st7305_handle_t*,int x,int,int){note_x=x;}
void ui_text16_song(st7305_handle_t*,int x,int,const char *s,bool){title_x=x;assert(x+ui_text16w(s)<=battery_x-4);}
"""
layout_main=r"""
int main(){
 for(bool usb:{false,true}) for(bool ap:{false,true}) for(int w:{0,20,28,48,76}) {transport_width=w;data=usb;net=ap;
  int right=0;svc_draw_common_right(nullptr,3,400,80,0,&right);
  assert(title_x+svc_music_width()==battery_x-4);
  assert(note_x==title_x-10&&right>=226);
 }
 s_sb_music_on=false;title_x=-1;
 svc_draw_common_right(nullptr,3,400,80,0,nullptr);assert(title_x==-1);
}
"""
with tempfile.TemporaryDirectory() as temp:
 path=Path(temp)/'layout.cpp';path.write_text(layout_prefix+'\n#include <initializer_list>\n'+function(status,'static int svc_music_width(void)')+'\n'+function(status,'static void svc_draw_common_right(')+layout_main,encoding='utf-8')
 binary=Path(temp)/'layout'
 subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror','-I'+str(root/'components/system/os/include'),str(path),'-o',str(binary)],check=True)
 subprocess.run([str(binary)],check=True)
print('Background title immediately before battery, transport spacing and stopped layout: PASS')
