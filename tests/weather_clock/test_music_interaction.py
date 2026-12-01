"""Exercise production music actions/menu and modal background selection on host."""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
music = (root/'components/apps/pages/page_mp3.c').read_text(encoding='utf-8')
core = (root/'components/system/os/kernel/os_core.c').read_text(encoding='utf-8')

def block(source, start):
    pos = source.index('{', start) + 1
    end, depth = pos, 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]

def function(name):
    match = re.search(r'^static void '+name+r'\([^;]*?\)\s*\{', music, re.M)
    return block(music, match.start())

prefix = r'''#include <cassert>
#include <cstdio>
#include <cstring>
struct ui_ctx_t {bool needs_redraw;};
enum os_action_t {OS_ACTION_UP,OS_ACTION_DOWN,OS_ACTION_LEFT,OS_ACTION_RIGHT,
 OS_ACTION_LONG_LEFT,OS_ACTION_CONFIRM,OS_ACTION_LONG_PRESS,OS_ACTION_BACK};
enum audio_state_t {AUDIO_STATE_PLAYING,AUDIO_STATE_PAUSED,AUDIO_STATE_STOPPED};
int s_count=3,s_current=0,s_sel=0,s_sc=0,s_loop_mode=0;
bool s_in_player=true;
audio_state_t state=AUDIO_STATE_PLAYING;
int played=-1,stops=0,pops=0,depth=1,wheels=0;
const char *s_loop_toast[]={"single","list","random"};
char labels[6][64];
static void mp3_menu_cb(ui_ctx_t*,int,void*);
struct os_dlg_stack_t {int count=6; char items[6][64]{};void(*cb)(ui_ctx_t*,int,void*)=mp3_menu_cb;};
os_dlg_stack_t parent;
os_dlg_stack_t *os_dialog_top_mut(ui_ctx_t*) {return depth>0?&parent:nullptr;}
int volume=50; bool muted=false;
void audio_player_set_muted(bool value) {muted=value;}
void audio_player_set_volume(int value) {volume=value;}
int audio_player_vol_to_percent(int step) {return step*10;}
void ui_scroll_ensure_visible(int*,int,int) {}
void mp3_loop_mode_next() {s_loop_mode=(s_loop_mode+1)%3;}
void os_dialog_pop(ui_ctx_t*) {--depth;}
void os_dialog_clear_all(ui_ctx_t*) {depth=0;}
void os_pop(ui_ctx_t*) {++pops;}
void os_dialog_toast(ui_ctx_t*,const char*) {}
void audio_player_stop() {++stops;state=AUDIO_STATE_STOPPED;}
void music_cancel_pending_playback() {}
int mp3_play_at(int i) {played=s_current=i;state=AUDIO_STATE_PLAYING;s_in_player=true;return 0;}
int mp3_resume_at(int i) {return mp3_play_at(i);}
audio_state_t audio_player_get_state() {return state;}
void audio_player_pause() {state=AUDIO_STATE_PAUSED;}
void audio_player_resume() {state=AUDIO_STATE_PLAYING;}
bool audio_player_is_muted() {return muted;}
int audio_player_get_volume() {return volume;}
int audio_player_vol_to_step(int) {return 5;}
void mp3_open_vol_wheel(ui_ctx_t*) {++wheels;++depth;}
void mp3_exit_confirm(ui_ctx_t*) {}
void os_dialog_list(ui_ctx_t*,const char*,const char **items,int n,int,
 void(*)(ui_ctx_t*,int,void*),void*) {
 assert(n==6);for(int i=0;i<n;++i)snprintf(labels[i],64,"%s",items[i]);
}
static void mp3_open_menu(ui_ctx_t*);
'''
body=''
if 'static void mp3_select_delta(' in music:
    body+=function('mp3_select_delta')+'\n'
body += '\n'.join(function(name) for name in ['mp3_vol_wheel_cb','mp3_menu_cb','mp3_open_menu','p_mp3_action'])
highlight = re.search(r'int highlight_idx = .*?;',music).group(0)
main = r'''
int main() {
 ui_ctx_t ctx{};
 p_mp3_action(&ctx,OS_ACTION_DOWN);
 assert(s_sel==1 && s_current==0 && played==-1 && stops==0);
 HIGHLIGHT
 assert(highlight_idx==1); // Browsing while playing must show the pending selection.
 p_mp3_action(&ctx,OS_ACTION_CONFIRM);
 assert(played==1 && state==AUDIO_STATE_PLAYING);
 p_mp3_action(&ctx,OS_ACTION_CONFIRM);assert(state==AUDIO_STATE_PAUSED);
 p_mp3_action(&ctx,OS_ACTION_CONFIRM);assert(state==AUDIO_STATE_PLAYING);
 p_mp3_action(&ctx,OS_ACTION_DOWN);p_mp3_action(&ctx,OS_ACTION_DOWN);
 assert(s_sel==0 && s_current==1 && played==1);
 mp3_open_menu(&ctx);
 assert(!strcmp(labels[0],"后台续播") && !strcmp(labels[1],"停止退出"));
 mp3_menu_cb(&ctx,3,nullptr);assert(depth==2 && wheels==1 && pops==0);
 mp3_vol_wheel_cb(&ctx,7,nullptr);assert(depth==1 && volume==70 && !muted);
 assert(!strcmp(parent.items[3],"音量: 7档"));
 depth=2;mp3_vol_wheel_cb(&ctx,0,nullptr);assert(depth==1 && muted);
 depth=1;mp3_menu_cb(&ctx,0,nullptr);assert(depth==0 && pops==1 && stops==0);
 depth=1;mp3_menu_cb(&ctx,1,nullptr);assert(depth==0 && pops==2 && stops==1);
 s_count=0;played=-1;p_mp3_action(&ctx,OS_ACTION_DOWN);
 p_mp3_action(&ctx,OS_ACTION_CONFIRM);assert(played==-1);
 puts("music selection/menu: PASS");
}
'''.replace('HIGHLIGHT',highlight)
volume = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include "mp3_icons.h"
int step=0;bool muted=false;
int audio_player_get_volume() {return step;}
int audio_player_vol_to_step(int value) {return value;}
bool audio_player_is_muted() {return muted;}
''' + block(music,music.index('static const uint8_t *mp3_volume_icon_bitmap(')) + '\nstruct ui_ctx_t {bool needs_redraw;};\nvoid poll_volume(ui_ctx_t *ctx) {\n' + music[music.index('    static const uint8_t *last_volume_icon = NULL;'):music.index('    if (st == AUDIO_STATE_PLAYING || s_vol_slider) {',music.index('static void p_mp3_poll('))] + '}\n' + r'''
int main() {
 assert(mp3_volume_icon_bitmap()==mp3_icon_vol_mute_32);
 step=1;auto low=mp3_volume_icon_bitmap();assert(low==mp3_icon_vol_low_32);
 step=3;assert(mp3_volume_icon_bitmap()==low);
 step=4;assert(mp3_volume_icon_bitmap()==mp3_icon_vol_32);
 step=6;assert(mp3_volume_icon_bitmap()==mp3_icon_vol_32);
 step=7;assert(mp3_volume_icon_bitmap()==mp3_icon_vol_high_32);
 step=9;assert(mp3_volume_icon_bitmap()==mp3_icon_vol_high_32);
 muted=true;assert(mp3_volume_icon_bitmap()==mp3_icon_vol_mute_32);
 ui_ctx_t ctx{};poll_volume(&ctx);assert(ctx.needs_redraw);
 ctx.needs_redraw=false;poll_volume(&ctx);assert(!ctx.needs_redraw);
 muted=false;poll_volume(&ctx);assert(ctx.needs_redraw);
 ctx.needs_redraw=false;step=6;poll_volume(&ctx);assert(ctx.needs_redraw);
 ctx.needs_redraw=false;step=5;poll_volume(&ctx);assert(!ctx.needs_redraw);
 puts("volume icon bands and paused redraw: PASS");
}
'''

background = block(core,core.index('if (s_bg_dirty) {',core.index('void os_render(')))
background_test = r'''
#include <cassert>
#include <cstdio>
struct ui_ctx_t {void *lcd;};
struct os_module_t {bool modal;void(*render)(ui_ctx_t*);};
using os_page_t=int;
constexpr int OS_PAGE_COUNT=4,ST7305_COLOR_WHITE=0;
int drawn=-1;
void home(ui_ctx_t*) {drawn=0;}
void list(ui_ctx_t*) {drawn=1;}
void music(ui_ctx_t*) {drawn=2;}
os_module_t a{false,home}, b{false,list}, c{false,music}, d{true,nullptr};
os_module_t *s_modules[]={&a,&b,&c,&d};
int s_back_stack[]={0,1,2,3},s_stack_top=3;
bool s_bg_dirty=true;
void st7305_clear(void*,int) {}
void render_background(ui_ctx_t *ctx) { BACKGROUND }
int main() {
 ui_ctx_t ctx{};render_background(&ctx);assert(drawn==2);
 s_bg_dirty=true;s_stack_top=0;render_background(&ctx);assert(drawn==0);
 puts("nearest modal background: PASS");
}
'''.replace('BACKGROUND',background)
with tempfile.TemporaryDirectory() as directory:
    temp=Path(directory)
    for name, code in [('music',prefix+body+main),('background',background_test),('volume',volume)]:
        path=temp/(name+'.cpp');path.write_text(code,encoding='utf-8')
        subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror',
                        '-fsanitize=address,undefined','-I'+str(root/'components/apps/pages'),str(path),'-o',str(temp/name)],check=True)
        subprocess.run([str(temp/name)],check=True)
