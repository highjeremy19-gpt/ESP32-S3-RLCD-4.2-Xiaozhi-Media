"""Run production emulator exit and wake predicates with host hardware fakes."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def function(path, signature):
    source = (ROOT / path).read_text(encoding="utf-8")
    start = source.index(signature)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


engine_prefix = r'''
#include <cassert>
#include <cstdint>
enum os_action_t { OS_ACTION_NONE, OS_ACTION_VOICE_LISTEN, OS_ACTION_HOME, OS_ACTION_BACK, OS_ACTION_POWER_LOCK };
struct ui_ctx_t { void *lcd=nullptr; bool needs_redraw=false; };
struct eng_loop_ops_t { void (*set_joypad)(uint8_t); void (*pause)(); void (*resume)(); };
int voice=0, home=0, resets=0, confirms=0, releases=0, pauses=0;
bool screen=false, s_gray=false, s_aaf=false;
int s_evk=0;
int s_bt_lease=0;
constexpr int OS_HW_BT=1, ST7305_COLOR_WHITE=1;
os_action_t action=OS_ACTION_VOICE_LISTEN;
bool bt_manager_has_saved_pad() { return false; }
bool bt_manager_is_connected() { return false; }
void os_hw_lease_acquire(int*,int) {}
void os_hw_lease_release(int*,int) { ++releases; }
void input_mark_activity() {}
void input_set_gamepad_nav_enabled(bool) {}
void input_set_gamepad_gamemode(bool) {}
void virtual_keys_set_enabled(bool) {}
void virtual_keys_set_hide_selsta(bool) {}
void board_shim_set_gb_gray(int) {}
uint8_t input_get_held_gb_joypad() { return 255; }
void evk_auto_follow() {}
os_action_t input_get_action() { return action; }
bool input_get_touch_pos(int*,int*) { return false; }
bool os_screensaver_active() { return screen; }
void os_screensaver_force_enter() { screen=true; }
void os_screensaver_reset() { screen=false; ++resets; }
void os_request_voice_listen(ui_ctx_t*) { ++voice; }
void os_request_home(ui_ctx_t*) { ++home; }
bool eng_exit_confirm(ui_ctx_t*,eng_loop_ops_t*) { ++confirms; return true; }
void st7305_clear(void*,int) {}
#define pdMS_TO_TICKS(x) (x)
void vTaskDelay(int) { assert(false); }
void joy(uint8_t) {}
void pause_engine() { ++pauses; }
'''
engine_test = r'''
int main() {
    ui_ctx_t ctx; eng_loop_ops_t ops{joy,pause_engine,nullptr};
    eng_task_run_loop(&ctx,&ops);
    assert(voice==1 && home==0 && confirms==0 && releases==1);
    screen=true;
    eng_task_run_loop(&ctx,&ops);
    assert(voice==2 && home==0 && resets==1 && !screen && pauses==1);
    action=OS_ACTION_HOME;
    eng_task_run_loop(&ctx,&ops);
    assert(home==1 && confirms==0);
    action=OS_ACTION_BACK;
    eng_task_run_loop(&ctx,&ops);
    assert(home==1 && confirms==1 && releases==4);
}
'''
wake_prefix = r'''
#include <cassert>
#include <cstdint>
struct btn_ctx_t { int gpio; bool rel_short; };
btn_ctx_t s_btns[3]={{0,false},{1,true},{2,true}};
bool levels[3]={true,true,true}, pad=false;
uint32_t s_kbd_last_press_ms=0, clock_ms=1000;
int gpio_get_level(int gpio) { return levels[gpio]; }
bool bt_manager_any_key_pressed() { return pad; }
uint32_t now_ms() { return clock_ms; }
'''
wake_test = r'''
int main() {
    assert(!input_any_hw_pressed() && !input_any_non_rel_hw_pressed());
    for (int key=1;key<=2;++key) {
        levels[key]=false;
        assert(input_any_hw_pressed() && !input_any_non_rel_hw_pressed());
        levels[key]=true;
    }
    levels[0]=false;
    assert(input_any_hw_pressed() && input_any_non_rel_hw_pressed());
    levels[0]=true; pad=true;
    assert(input_any_hw_pressed() && input_any_non_rel_hw_pressed());
    pad=false; s_kbd_last_press_ms=999;
    assert(input_any_hw_pressed() && input_any_non_rel_hw_pressed());
    clock_ms=1300;
    assert(!input_any_hw_pressed() && !input_any_non_rel_hw_pressed());
    s_btns[0].gpio=-1;
    assert(!input_any_non_rel_hw_pressed());
}
'''

with tempfile.TemporaryDirectory() as tmp:
    cases = [
        ("engine", engine_prefix + function("components/apps/pages/page_engine.c", "static void eng_task_run_loop(") + engine_test),
        ("wake", wake_prefix + function("components/system/input/input.c", "static bool input_hw_pressed(") + function("components/system/input/input.c", "bool input_any_hw_pressed(") + function("components/system/input/input.c", "bool input_any_non_rel_hw_pressed(") + wake_test),
    ]
    for name, code in cases:
        source = Path(tmp) / (name + ".cpp")
        source.write_text(code, encoding="utf-8")
        binary = Path(tmp) / name
        subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", str(source), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)

main = (ROOT / "main/main.c").read_text(encoding="utf-8")
assert "bool any_hw = input_any_hw_pressed();" in main
assert "else if (input_any_non_rel_hw_pressed() && ss_keys_released)" in main
print("Emulator voice/HOME separation, screensaver reset and hardware wake predicates passed")
