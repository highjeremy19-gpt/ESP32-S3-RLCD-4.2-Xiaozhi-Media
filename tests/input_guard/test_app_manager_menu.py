"""Exercise the production two-key app menu, including delayed callback lookup."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "components/apps/pages/page_app_manager.c").read_text(encoding="utf-8")


def function(signature):
    start = source.index(signature)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


prefix = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
struct ui_ctx_t {};
struct os_app_t { const char *label; };
enum { AM_KIND_BUILTIN, AM_KIND_LUA, AM_KIND_LPK };
enum am_st_t { AM_ST_NONE, AM_ST_INSTALLED, AM_ST_UPDATE, AM_ST_ORPHAN, AM_ST_DOWNLOADING };
struct am_app_t { char key[72]; int kind; os_app_t view; };
am_app_t entry{"lua:demo",AM_KIND_LUA,{"Demo"}};
am_st_t install_state=AM_ST_INSTALLED;
bool visible=false, exists=true;
char s_item_menu_key[72];
int launches=0, toggles=0, removals=0, desktop_changes=0, pops=0, count=0;
const am_app_t *am_core_from_view(const os_app_t*) { return &entry; }
const am_app_t *am_core_find(const char *key) { return exists && !strcmp(key,entry.key) ? &entry : nullptr; }
am_st_t am_store_state_of(const os_app_t*) { return install_state; }
bool os_app_visible(const os_app_t*) { return visible; }
void am_launch(ui_ctx_t*,const os_app_t*) { ++toggles; }
void am_open_app(ui_ctx_t*,const os_app_t*) { assert(pops>0); ++launches; }
void am_store_toggle(ui_ctx_t*,const os_app_t*) { ++toggles; }
void am_store_uninstall_ask(ui_ctx_t*,const os_app_t*) { ++removals; }
void am_lp_confirm_cb(ui_ctx_t*,int result,void*) { assert(result==0); ++desktop_changes; }
void os_dialog_pop(ui_ctx_t*) { ++pops; }
using cb_t=void (*)(ui_ctx_t*,int,void*);
void os_dialog_list(ui_ctx_t*,const char*,const char *const *items,int n,int,cb_t,void*) {
    count=n; assert(items[0] && items[1]);
}
'''
test = r'''
int main() {
    ui_ctx_t ctx;
    am_open_item_menu(&ctx,&entry.view); assert(count==3);
    am_item_menu_cb(&ctx,0,nullptr); assert(launches==1 && removals==0);
    am_item_menu_cb(&ctx,1,nullptr); assert(desktop_changes==1);
    am_item_menu_cb(&ctx,2,nullptr); assert(removals==1);
    am_item_menu_cb(&ctx,-1,nullptr); assert(pops==3);
    entry.kind=AM_KIND_BUILTIN;
    am_open_item_menu(&ctx,&entry.view); assert(count==2);
    am_item_menu_cb(&ctx,2,nullptr); assert(removals==1);
    entry.kind=AM_KIND_LPK; install_state=AM_ST_UPDATE;
    am_open_item_menu(&ctx,&entry.view); assert(count==4);
    am_item_menu_cb(&ctx,3,nullptr); assert(toggles==1);
    install_state=AM_ST_DOWNLOADING;
    am_item_menu_cb(&ctx,2,nullptr); assert(removals==1);
    am_open_item_menu(&ctx,&entry.view); assert(toggles==2);
    exists=false;
    am_item_menu_cb(&ctx,0,nullptr); assert(launches==1);
    assert(!strstr(s_item_menu_key,"missing"));
}
'''
code = prefix + function("static bool am_item_can_uninstall(") + function("static void am_item_menu_cb(") + function("static void am_open_item_menu(") + test
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "menu.cpp"
    path.write_text(code, encoding="utf-8")
    binary = Path(tmp) / "menu"
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

action = function("static void p_am_action(")
assert "if (os_is_two_key_nav()) am_open_item_menu(ctx, a);" in action
assert "OS_ACTION_BT_SEARCH" not in source
print("Two-key app menu open/desktop/uninstall/update, builtin protection and stale item passed")
