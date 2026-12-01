"""Exercise the actual settings volume callbacks and menu with dialog stubs."""
from pathlib import Path
import subprocess, tempfile
ROOT = Path(__file__).resolve().parents[2]
text = (ROOT / 'components/apps/pages/page_settings.c').read_text(encoding='utf-8')
def extract(signature):
    start = text.index(signature + ' {')
    body = text.index('{', start); end = body + 1; depth = 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}'); end += 1
    return text[start:end]
source = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
typedef struct { int unused; } ui_ctx_t;
enum { AUDIO_VOL_STEPS=10 };
static bool muted; static int volume=80, pops, wheel_current, selected, count;
static char rows[10][64];
static int audio_player_get_volume(void) { return volume; }
static void audio_player_set_volume(int p) { volume=p; }
static bool audio_player_is_muted(void) { return muted; }
static void audio_player_set_muted(bool m) { muted=m; }
static int audio_player_vol_to_step(int p) { return p/10; }
static int audio_player_vol_to_percent(int s) { return s*10; }
static void os_dialog_mark_handled(ui_ctx_t *c) { (void)c; }
static void os_dialog_pop(ui_ctx_t *c) { (void)c; ++pops; }
static void os_dialog_wheel(ui_ctx_t *c,const char **p,int n,int cur,void (*cb)(ui_ctx_t*,int,void*)) { (void)c;(void)p;(void)cb;assert(n==10);wheel_current=cur; }
static int font_size_get(void) { return 0; }
static void on_av_select(ui_ctx_t *c,int n,void *u) { (void)c;(void)n;(void)u; }
static void os_dialog_list(ui_ctx_t *c,const char *t,const char **p,int n,int sel,void (*cb)(ui_ctx_t*,int,void*),void *u) {
    (void)c;(void)t;(void)cb;(void)u; count=n;selected=sel;
    for(int i=0;i<n;i++) snprintf(rows[i],64,"%s",p[i]);
}
static void open_av_dlg(ui_ctx_t*,int);
'''
source += extract('static void on_vol_wheel(ui_ctx_t *ctx, int sel, void *ud)')
source += extract('static void open_vol_dlg(ui_ctx_t *ctx)')
source += extract('static void open_av_dlg(ui_ctx_t *ctx, int sel)')
source += r'''
int main(void) {
    ui_ctx_t ctx={0};
    open_av_dlg(&ctx,0);assert(count==7 && strstr(rows[1],"全局音量"));
    muted=true;open_vol_dlg(&ctx);assert(wheel_current==0);
    on_vol_wheel(&ctx,6,NULL);assert(volume==60 && !muted && selected==1 && pops==2);
    assert(strstr(rows[1],"6档"));
    on_vol_wheel(&ctx,0,NULL);assert(muted && volume==60);
    assert(strstr(rows[1],"静音"));
    on_vol_wheel(&ctx,-1,NULL);assert(muted && volume==60);
    on_vol_wheel(&ctx,9,NULL);assert(volume==90 && !muted);
    puts("settings global volume: menu, mute, unmute, cancel and shared volume PASS");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp)/'test.c'; exe=Path(tmp)/'test';src.write_text(source,encoding='utf-8')
    subprocess.run(['cc','-std=c11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',str(src),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
