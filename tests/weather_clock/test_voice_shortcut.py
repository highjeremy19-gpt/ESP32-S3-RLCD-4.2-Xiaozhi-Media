"""Compile the production key state machine and voice shortcut with host fakes."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def function(path, signature):
    text = (ROOT / path).read_text(encoding="utf-8")
    start = text.index(signature)
    brace = text.index("{", start)
    end, depth = brace + 1, 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


input_source = (ROOT / "components/system/input/input.c").read_text(encoding="utf-8")
input_header = (ROOT / "components/system/input/input.h").read_text(encoding="utf-8")
os_header = (ROOT / "components/system/os/include/os.h").read_text(encoding="utf-8")
assert "MENU_ACTION_VOICE_LISTEN" in input_header
assert "OS_ACTION_VOICE_LISTEN" in os_header
key_rows = re.findall(r's_btns\[1\] = .*?;', input_source)
assert len(key_rows) == 2
assert all('MENU_ACTION_VOICE_LISTEN, true, "KEY"' in row for row in key_rows)
boot_rows = re.findall(r's_btns\[0\] = .*?;', input_source)
assert len(boot_rows) == 2
assert any('MENU_ACTION_RIGHT, MENU_ACTION_BACK, true, "BOOT"' in row for row in boot_rows)
os_source = (ROOT / "components/system/os/kernel/os_core.c").read_text(encoding="utf-8")
assert os_source.index("if (a == OS_ACTION_VOICE_LISTEN)") < os_source.index("if (os_dialog_toast_active())")
assert "os_request_voice_listen(ctx);" in os_source
assert os_source.index("if (a == OS_ACTION_VOICE_LISTEN)") < os_source.index("if (s_ss_touch_wake_pending)")
prefix = r'''
#include <cassert>
#include <cstdint>
#include <atomic>
enum menu_action_t { MENU_ACTION_NONE, MENU_ACTION_RIGHT, MENU_ACTION_BACK, MENU_ACTION_CONFIRM, MENU_ACTION_VOICE_LISTEN, MENU_ACTION_POWER_LOCK };
enum btn_state_t { ST_IDLE, ST_DEBOUNCE, ST_PRESSED, ST_LONG_FIRED };
struct btn_ctx_t { int gpio; btn_state_t state; uint32_t press_start, long_ms; menu_action_t short_action, long_action; bool rel_short; const char *name; };
uint32_t clock_ms=0, s_last_any_ms=0;
bool pressed=false;
int gpio_get_level(int) { return !pressed; }
uint32_t now_ms() { return clock_ms; }
long long esp_timer_get_time() { return clock_ms*1000LL; }
long long s_pwr_tick_last_us=0, s_pwr_edge_down_us=0, s_pwr_edge_up_us=0;
uint32_t s_pwr_slow_log_ms=0, s_pwr_edge_cnt=0;
bool s_pwr_int_ok=false;
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGD(...) ((void)0)
#define DEBOUNCE_MS 30
#define LONG_PRESS_MS 500
#define PWR_SHORT_MS 500
'''
# Keep diagnostic locals alive even when host logging is disabled.
prefix = prefix.replace('#define ESP_LOGI(...) ((void)0)', '#define ESP_LOGI(...) fake_log(__VA_ARGS__)\ntemplate<typename... T> void fake_log(T...) {}\n#define TAG "test"')
key_test = r'''
int main() {
    btn_ctx_t key{1,ST_IDLE,0,2000,MENU_ACTION_CONFIRM,MENU_ACTION_VOICE_LISTEN,true,"KEY"};
    pressed=true; assert(tick(&key)==MENU_ACTION_NONE);
    clock_ms=40; assert(tick(&key)==MENU_ACTION_NONE);
    clock_ms=100; pressed=false; assert(tick(&key)==MENU_ACTION_CONFIRM);
    clock_ms=200; pressed=true; tick(&key);
    clock_ms=240; assert(tick(&key)==MENU_ACTION_NONE);
    clock_ms=1500; assert(tick(&key)==MENU_ACTION_NONE);
    clock_ms=2201; assert(tick(&key)==MENU_ACTION_VOICE_LISTEN);
    clock_ms=2300; assert(tick(&key)==MENU_ACTION_NONE);
    pressed=false; assert(tick(&key)==MENU_ACTION_NONE);
    pressed=true; clock_ms=3000; tick(&key); clock_ms=3040; tick(&key);
    clock_ms=4500; pressed=false; assert(tick(&key)==MENU_ACTION_CONFIRM);
    // Exact threshold must fire while held, and the release must be silent.
    clock_ms=5000; pressed=true; tick(&key);
    clock_ms=5040; tick(&key);
    clock_ms=6999; assert(tick(&key)==MENU_ACTION_NONE);
    clock_ms=7000; assert(tick(&key)==MENU_ACTION_VOICE_LISTEN);
    pressed=false; assert(tick(&key)==MENU_ACTION_NONE);
    clock_ms=8000; pressed=true; tick(&key);
    clock_ms=8040; tick(&key);
    clock_ms=9995; assert(tick(&key)==MENU_ACTION_NONE);
    clock_ms=10000; pressed=false; assert(tick(&key)==MENU_ACTION_VOICE_LISTEN);
    const uint32_t durations[] = {40u, 350u, 1900u, 1999u};
    for (uint32_t duration : durations) {
        uint32_t start=clock_ms+1000;
        clock_ms=start; pressed=true; tick(&key);
        clock_ms=start+35; assert(tick(&key)==MENU_ACTION_NONE);
        clock_ms=start+duration; pressed=false;
        assert(tick(&key)==MENU_ACTION_CONFIRM);
        assert(tick(&key)==MENU_ACTION_NONE);
    }
    btn_ctx_t power{2,ST_IDLE,0,2000,MENU_ACTION_POWER_LOCK,MENU_ACTION_NONE,true,"PWR"};
    pressed=true; tick(&power); clock_ms+=40; tick(&power);
    clock_ms+=600; pressed=false; assert(tick(&power)==MENU_ACTION_NONE);

    // Non-touch BOOT: short press on release, long press >=2s fires BACK without leaking RIGHT.
    btn_ctx_t boot{0,ST_IDLE,0,2000,MENU_ACTION_RIGHT,MENU_ACTION_BACK,true,"BOOT"};
    uint32_t b0=clock_ms+1000;
    clock_ms=b0; pressed=true; assert(tick(&boot)==MENU_ACTION_NONE);
    clock_ms=b0+40; assert(tick(&boot)==MENU_ACTION_NONE);
    clock_ms=b0+180; pressed=false; assert(tick(&boot)==MENU_ACTION_RIGHT);
    b0=clock_ms+1000;
    clock_ms=b0; pressed=true; tick(&boot);
    clock_ms=b0+40; assert(tick(&boot)==MENU_ACTION_NONE);
    clock_ms=b0+1999; assert(tick(&boot)==MENU_ACTION_NONE);
    clock_ms=b0+2000; assert(tick(&boot)==MENU_ACTION_BACK);
    pressed=false; assert(tick(&boot)==MENU_ACTION_NONE);
    b0=clock_ms+1000;
    clock_ms=b0; pressed=true; tick(&boot);
    clock_ms=b0+40; tick(&boot);
    clock_ms=b0+2000; pressed=false; assert(tick(&boot)==MENU_ACTION_BACK);
}
'''
voice_prefix = r'''
#include <cassert>
#include <atomic>
enum class XiaozhiState { Ready, Error, Binding, Activating, Connecting, Listening, Speaking, WaitingForWifi, NoMic };
struct Lock {};
struct { XiaozhiState state=XiaozhiState::Ready; } s_view;
std::atomic<bool> s_page_active{true}, s_notification_active{false}, s_task_running{false}, s_interrupt_requested{false}, s_stop_requested{false};
bool s_listen_shortcut_pending=false, mic=true, wifi=true;
int starts=0, cancellations=0;
std::atomic<int> s_pomodoro_navigation_command{0}, s_music_handoff_command{0};
std::atomic<bool> s_pomodoro_navigation_ready{false}, s_music_playback_cancelled{false};
void music_cancel_pending_playback() { ++cancellations; }
bool audio_player_mic_available() { return mic; }
bool wifi_manager_is_connected() { return wifi; }
void set_snapshot(XiaozhiState state,const char*,const char*) { s_view.state=state; }
void start_task_if_idle(bool conversation) { assert(conversation); ++starts; }
'''
voice_test = r'''
int main() {
    xiaozhi_service_request_listen(); assert(starts==1);
    s_task_running=true; s_view.state=XiaozhiState::Listening;
    xiaozhi_service_request_listen(); assert(starts==1 && !s_stop_requested);
    s_view.state=XiaozhiState::Speaking;
    xiaozhi_service_request_listen(); assert(s_interrupt_requested && !s_stop_requested);
    assert(s_music_playback_cancelled && s_music_handoff_command==-1 && cancellations==2);
    s_view.state=XiaozhiState::Activating;
    xiaozhi_service_request_listen(); assert(starts==2);
    s_view.state=XiaozhiState::Ready;
    xiaozhi_service_request_listen(); assert(s_listen_shortcut_pending && starts==2);
    s_task_running=false;
    xiaozhi_service_request_listen(); assert(!s_listen_shortcut_pending && starts==3);
    wifi=false; xiaozhi_service_request_listen(); assert(s_listen_shortcut_pending);
    wifi=true; s_stop_requested=true;
    s_task_running=true;
    xiaozhi_service_request_listen(); assert(s_listen_shortcut_pending && starts==3);
    s_page_active=false; xiaozhi_service_request_listen(); assert(starts==3);
    s_page_active=true; s_view.state=XiaozhiState::Listening; s_stop_requested=false;
    xiaozhi_service_on_confirm(); assert(s_stop_requested); // Short press remains a toggle.
}
'''
page_prefix = r'''
#include <cassert>
#include <atomic>
enum { OS_PAGE_MAIN=0 };
struct ui_ctx_t { int current_page=0; bool needs_redraw=false; };
bool allow_activate=true;
std::atomic<bool> s_active{false};
bool s_closing=false;
void activate(ui_ctx_t*) { s_active=allow_activate; }
int pushes=0, listens=0, closes=0;
bool allow_push=true;
void os_pop_to_main(ui_ctx_t *ctx) { ++closes; ctx->current_page=OS_PAGE_MAIN; }
void os_quickbar_close() {}
void os_dialog_clear_all(ui_ctx_t*) {}
bool os_push(ui_ctx_t *ctx,int page) { ++pushes; if (allow_push) ctx->current_page=page; return allow_push; }
namespace weather_clock { void xiaozhi_service_request_listen() { ++listens; } }
'''
page_test = r'''
int main() {
 ui_ctx_t ctx; ctx.current_page=7;
 home_desktop_open_listen(&ctx); assert(ctx.current_page==OS_PAGE_MAIN && listens==1 && closes==1);
 home_desktop_open_listen(&ctx); assert(listens==1); // Long hold while active is inert.
 s_active=false; s_closing=true;
 home_desktop_open_listen(&ctx); assert(listens==1);
 s_closing=false; allow_activate=false;
 home_desktop_open_listen(&ctx); assert(listens==1);
 home_desktop_open_listen(nullptr); assert(listens==1);
}
'''

deferred_prefix = r'''
#include <cassert>
enum { OS_PAGE_MAIN=0 };
struct ui_ctx_t { int current_page=7; bool needs_redraw=false; };
bool s_voice_listen_pending=false, s_home_pending=true;
int closes=0, listens=0;
void os_force_home(ui_ctx_t *ctx) { ++closes; s_home_pending=false; ctx->current_page=OS_PAGE_MAIN; }
void home_desktop_open_listen(ui_ctx_t *ctx) { ++listens; ctx->current_page=OS_PAGE_MAIN; }
'''
deferred_test = r'''
int main() {
    ui_ctx_t ctx;
    os_request_voice_listen(&ctx); assert(ctx.needs_redraw && closes==0 && listens==0);
    dispatch(&ctx); assert(closes==1 && listens==1 && !s_home_pending && !s_voice_listen_pending);
    os_request_voice_listen(&ctx); dispatch(&ctx); assert(closes==1 && listens==2);
    dispatch(&ctx); assert(listens==2);
    // A competing HOME must also be discarded when Xiaozhi is already open.
    s_home_pending=true;
    os_request_voice_listen(&ctx); dispatch(&ctx);
    assert(!s_home_pending && ctx.current_page==OS_PAGE_MAIN && listens==3);
}
'''
voice_dispatch = function("components/system/os/kernel/os_core.c", "if (s_voice_listen_pending) {")
assert os_source.index("if (s_voice_listen_pending)") < os_source.index("if (s_home_pending)")
engine_source = (ROOT / "components/apps/pages/page_engine.c").read_text(encoding="utf-8")
assert "if (ss && a != OS_ACTION_VOICE_LISTEN)" in engine_source
assert "os_request_voice_listen(ctx);" in engine_source
assert "os_request_voice_listen(NULL);" in engine_source  # self-driven LavaX
with tempfile.TemporaryDirectory() as tmp:
    cases = [
        ("key", prefix + function("components/system/input/input.c", "static menu_action_t tick(") + key_test),
        ("voice", voice_prefix + function("components/apps/pages/weather_clock/xiaozhi_service.cpp", "void xiaozhi_service_request_listen()") + function("components/apps/pages/weather_clock/xiaozhi_service.cpp", "void xiaozhi_service_on_confirm()") + voice_test),
        ("page", page_prefix + function("components/apps/pages/home_desktop.cpp", 'extern "C" void home_desktop_open_listen(') + page_test),
        ("deferred", deferred_prefix + function("components/system/os/kernel/os_core.c", "void os_request_voice_listen(") + "\nvoid dispatch(ui_ctx_t *ctx) {" + voice_dispatch + "}\n" + deferred_test),
    ]
    for name, source in cases:
        path = Path(tmp) / (name + ".cpp")
        path.write_text(source, encoding="utf-8")
        binary = Path(tmp) / name
        subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-variable", "-fsanitize=address,undefined", str(path), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
print("KEY short/long isolation, power-key preservation, idempotent voice listening passed")
