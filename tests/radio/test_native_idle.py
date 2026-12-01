"""Run the real OS idle policy against the radio module registration."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
radio = (ROOT / 'components/apps/pages/page_radio.c').read_text(encoding='utf-8')
manager = (ROOT / 'components/system/os/kernel/os_mgr.c').read_text(encoding='utf-8')
start = manager.index('static void life_tick(')
end = manager.index('\n/* ★★★', start)
registration = re.search(r'static const os_module_t module=\{.*?\};', radio).group()
source = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#define ESP_LOGI(...) ((void)0)
enum {OS_PAGE_MAIN, OS_PAGE_RADIO, OS_PAGE_OTHER};
typedef struct ui_ctx ui_ctx_t;
typedef struct {
    const char *name;
    int page_id;
    void (*on_enter)(ui_ctx_t *);
    void (*render)(ui_ctx_t *);
    void (*action)(ui_ctx_t *, int);
    void (*poll)(ui_ctx_t *);
    bool fullscreen, keep_on_idle;
} os_module_t;
struct ui_ctx {int current_page; const os_module_t *cur;};
static uint32_t s_idle_timeout_ms=300000;
static bool s_was_on_main;
static int homes;
static bool os_is_main(ui_ctx_t *ctx){return ctx->current_page==OS_PAGE_MAIN;}
static bool os_screensaver_active(void){return false;}
static void os_pop_to_main(ui_ctx_t *ctx){ctx->current_page=OS_PAGE_MAIN;++homes;}
static void engine_manager_unload_all(bool check){(void)check;}
static void orphan_task_tick(bool main){(void)main;}
static void enter(ui_ctx_t *ctx){(void)ctx;}
static void render(ui_ctx_t *ctx){(void)ctx;}
static void action(ui_ctx_t *ctx,int a){(void)ctx;(void)a;}
static void poll(ui_ctx_t *ctx){(void)ctx;}
'''
source += registration + '\n' + manager[start:end]
source += r'''
int main(void){
    ui_ctx_t ctx={.current_page=OS_PAGE_RADIO,.cur=&module};
    life_tick(&ctx,300001,1,false);
    assert(ctx.current_page==OS_PAGE_RADIO && homes==0);
    life_tick(&ctx,1800001,1,false);
    assert(ctx.current_page==OS_PAGE_RADIO && homes==0);
    /* The radio exemption must not disable idle exit for other pages. */
    const os_module_t ordinary={.name="ordinary",.page_id=OS_PAGE_OTHER};
    ctx=(ui_ctx_t){.current_page=OS_PAGE_OTHER,.cur=&ordinary};
    life_tick(&ctx,300001,1,false);
    assert(ctx.current_page==OS_PAGE_MAIN && homes==1);
    puts("radio idle: stays foreground past 5/30 minutes; ordinary idle exit preserved PASS");
}
'''
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    (path / 'test.c').write_text(source, encoding='utf-8')
    subprocess.run(['cc','-std=c11','-Wall','-Wextra','-Werror',str(path / 'test.c'),'-o',str(path / 'test')],check=True)
    subprocess.run([str(path / 'test')],check=True)
