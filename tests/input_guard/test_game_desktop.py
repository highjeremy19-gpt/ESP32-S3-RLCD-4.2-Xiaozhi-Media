"""Execute the actual launcher/page code with a small host OS/display adapter."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def body(path):
    return re.sub(r'^#include.*$', '', (ROOT / path).read_text(encoding='utf-8'), flags=re.M)


def function(source, name):
    m = re.search(r'(?:static\s+)?(?:void|int)\s+' + name + r'\([^)]*\)\s*\{', source)
    assert m, name
    start = source.index('{', m.start())
    depth = 1
    end = start + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[m.start():end]


header = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "icons_main_enum.h"
enum { OS_PAGE_MAIN, OS_PAGE_GAMES, OS_PAGE_GB_GAME, OS_PAGE_GBC_GAME, OS_PAGE_NES_GAME,
       OS_PAGE_SELECT_GAME, OS_PAGE_ARDUBOY_GAME, OS_PAGE_VPET };
typedef enum {OS_ACTION_NONE,OS_ACTION_LEFT,OS_ACTION_RIGHT,OS_ACTION_UP,OS_ACTION_DOWN,
              OS_ACTION_CONFIRM,OS_ACTION_BACK,OS_ACTION_HOME} os_action_t;
typedef struct { int unused; } st7305_handle_t;
typedef int st7305_color_t;
typedef struct { st7305_handle_t *lcd; bool needs_redraw; } ui_ctx_t;
typedef struct { const char *id,*label; int icon_idx,page; bool hidden; const char *requires; } os_app_t;
typedef struct { const char *name; int page_id; void (*on_enter)(ui_ctx_t*);
 void (*render)(ui_ctx_t*); void (*action)(ui_ctx_t*,os_action_t);
 bool (*touch)(ui_ctx_t*,int,int); bool fullscreen; } os_module_t;
typedef struct {int (*count)(void);const char *(*label)(int);int (*icon_idx)(int);void (*launch)(ui_ctx_t*,int);} theme_host_t;
typedef struct {const char *id;void (*enter)(ui_ctx_t*);void (*exit)(ui_ctx_t*);void (*render)(ui_ctx_t*);void (*poll)(ui_ctx_t*);bool (*action)(ui_ctx_t*,os_action_t);bool (*touch)(ui_ctx_t*,int,int);} theme_renderer_t;
typedef struct {void (*draw_bg)(ui_ctx_t*,st7305_handle_t*);int bg_color;} os_theme_t;
#define ST7305_COLOR_BLACK 0
#define ST7305_COLOR_WHITE 1
#define UI_SCREEN_W 400
#define VIB_SEM_TICK 0
#define ESP_LOGD(...) ((void)0)
static uint32_t clock_ms;
static int launched=-1,pushed=-1,pops;
static bool dual=true;
static const os_module_t *registered;
static os_app_t app_list[20]; static int app_n;
static const os_app_t *s_apps_cache[96]; static int s_apps_n;
static int64_t esp_timer_get_time(void){return (int64_t)clock_ms*1000;}
static int os_app_count(void){return app_n;}
static const os_app_t *os_app_get(int i){return &app_list[i];}
static bool os_app_visible(const os_app_t *a){return !a->hidden;}
static bool os_page_registered(int p){return p>=OS_PAGE_GB_GAME&&p<=OS_PAGE_VPET;}
static bool os_push(ui_ctx_t *c,int p){(void)c;pushed=p;return true;}
static void os_pop(ui_ctx_t *c){(void)c;pops++;}
static bool os_is_two_key_nav(void){return dual;}
static void os_register(const os_module_t *m){registered=m;}
static void st7305_clear(st7305_handle_t *l,int c){(void)l;(void)c;}
static void st7305_draw_pixel(st7305_handle_t *l,int x,int y,int c){(void)l;(void)c;assert(x>=0&&x<400&&y>=0&&y<300);}
static void draw_hline(st7305_handle_t *l,int a,int b,int y,int c){for(int x=a;x<=b;x++)st7305_draw_pixel(l,x,y,c);}
static void draw_main_icon_stretched(st7305_handle_t *l,int x,int y,int w,int h,int i){(void)l;(void)x;(void)y;(void)w;(void)h;(void)i;}
static void ui_text16(st7305_handle_t *l,int x,int y,const char *s,bool i){(void)l;(void)x;(void)y;(void)s;(void)i;}
static void ui_text16c(st7305_handle_t *l,int x,int y,const char *s,bool i){ui_text16(l,x,y,s,i);}
static int ui_text16w(const char *s){return (int)strlen(s)*8;}
static void fill_rect(st7305_handle_t *l,int a,int b,int c,int d,int e){(void)l;(void)a;(void)b;(void)c;(void)d;(void)e;}
static const uint8_t font[95][16]={{0}};
static const uint8_t (*FONT8X12)[16]=font;
static bool font_zh16_ready(void){return false;}
static int font_zh16_find_utf8(const char *s){(void)s;return -1;}
static const uint8_t *font_zh16_get_bitmap_by_index(int i){(void)i;return NULL;}
static void vibrator_sem(int s){(void)s;}
static int host_n=16;
static int h_count(void){return host_n;}
static const char *h_label(int i){(void)i;return "TEST";}
static int h_icon(int i){return i;}
static void h_launch(ui_ctx_t *c,int i){(void)c;launched=i;}
static const theme_host_t host={h_count,h_label,h_icon,h_launch};
static const theme_host_t *os_theme_host(void){return &host;}
static const os_theme_t theme={0,1};
static const os_theme_t *os_theme_get(void){return &theme;}
'''

test = r'''
int main(void){
 st7305_handle_t lcd; ui_ctx_t ctx={&lcd,false};
 const char *ids[]={"third_party","storage","bbk","mp3","settings","gamepad","book","xiaozhi","weather_clock","games"};
 for(int i=0;i<10;i++)app_list[app_n++]=(os_app_t){.id=ids[i],.label=ids[i],.hidden=i==2};
 main_rebuild_apps();
 const char *expected[]={"weather_clock","xiaozhi","book","mp3","gamepad","games","settings","storage","third_party"};
 assert(s_apps_n==9);
 for(int i=0;i<9;i++)assert(strcmp(s_apps_cache[i]->id,expected[i])==0);
 app_n=0;
 const char *platforms[]={"gb","gbc","nes","bbk","arduboy","vpet"};
 for(int i=0;i<6;i++)app_list[app_n++]=(os_app_t){.id=platforms[i],.label=platforms[i],.page=OS_PAGE_GB_GAME+i,.hidden=true};
 os_page_games_register(); assert(registered&&registered->page_id==OS_PAGE_GAMES);
 registered->on_enter(&ctx); assert(s_platform_n==5); registered->render(&ctx);
 registered->action(&ctx,OS_ACTION_CONFIRM);assert(pushed==OS_PAGE_GB_GAME);
 registered->action(&ctx,OS_ACTION_DOWN);registered->action(&ctx,OS_ACTION_CONFIRM);assert(pushed==OS_PAGE_GBC_GAME);
 registered->on_enter(&ctx);registered->action(&ctx,OS_ACTION_CONFIRM);assert(pushed==OS_PAGE_GBC_GAME);
 dual=false;registered->action(&ctx,OS_ACTION_DOWN);registered->action(&ctx,OS_ACTION_CONFIRM);assert(pushed==OS_PAGE_VPET);
 registered->action(&ctx,OS_ACTION_BACK);assert(pops==1);
 assert(!registered->touch(&ctx,0,0));
 app_n=2;registered->on_enter(&ctx);registered->action(&ctx,OS_ACTION_UP);
 registered->action(&ctx,OS_ACTION_CONFIRM);assert(pushed==OS_PAGE_GBC_GAME);
 app_n=0;registered->on_enter(&ctx);registered->action(&ctx,OS_ACTION_CONFIRM);registered->render(&ctx);
 grid_enter(&ctx);grid_action(&ctx,OS_ACTION_RIGHT);grid_render(&ctx);
 clock_ms=90;grid_poll(&ctx);assert(ctx.needs_redraw);grid_render(&ctx);
 assert(s_focus_x>10&&s_focus_x<107);
 clock_ms=180;grid_poll(&ctx);grid_render(&ctx);assert(s_focus_x==107);
 for(int i=0;i<11;i++){clock_ms+=10;grid_action(&ctx,OS_ACTION_RIGHT);}
 clock_ms+=220;grid_poll(&ctx);grid_render(&ctx);assert(s_camera==400);
 grid_action(&ctx,OS_ACTION_CONFIRM);assert(launched==12);
 host_n=8;grid_render(&ctx);assert(s_selected==7&&s_camera==0);
 assert(grid_touch(&ctx,25,40));assert(launched==0);
 host_n=1;grid_enter(&ctx);grid_action(&ctx,OS_ACTION_RIGHT);grid_render(&ctx);assert(s_selected==0);
 host_n=0;grid_enter(&ctx);grid_action(&ctx,OS_ACTION_CONFIRM);grid_render(&ctx);
 puts("PASS: desktop order/visibility, game dispatch/focus/empty state, animation/retarget/page/empty host");
}
'''

main = body('components/apps/pages/page_main.c')
source = header + function(main, 'home_app_rank') + function(main, 'main_rebuild_apps')
source += body('components/apps/pages/page_games.c') + body('components/apps/theme/r_grid.c') + test
with tempfile.TemporaryDirectory(prefix='game-desktop-') as folder:
    c = Path(folder) / 'test.c'
    c.write_text(source, encoding='utf-8')
    exe = Path(folder) / 'test'
    subprocess.run(['gcc','-std=c11','-Wall','-Wextra','-Werror','-Wno-unused-function',
                    '-fsanitize=address,undefined','-I'+str(ROOT/'components/ui/ui_common'),str(c),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
