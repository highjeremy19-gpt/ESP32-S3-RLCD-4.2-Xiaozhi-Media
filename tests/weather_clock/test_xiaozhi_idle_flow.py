"""Exercise the actual screensaver hook and wake callback with host OS stubs."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]

def function(path, signature):
    source = (root / path).read_text(encoding="utf-8")
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]

hook = function("components/apps/pages/home_desktop.cpp",
                'extern "C" void xiaozhi_screensaver_tick(ui_ctx_t *ctx)')
wake = function("components/apps/pages/weather_clock/xiaozhi_service.cpp",
                "void on_wake_word_detected()")
probe = function("components/apps/pages/weather_clock/xiaozhi_service.cpp",
                 "bool xiaozhi_service_blocks_idle()")
source = r'''
#include "xiaozhi_idle_policy.h"
#include <atomic>
#include <cassert>
#include <cstdio>
using namespace weather_clock;
struct ui_ctx_t {};
struct Lock {};
std::atomic<bool> s_active{true}, s_page_active{true}, s_wake_triggered{false};
std::atomic<bool> s_task_running{false}, s_listen_shortcut_pending{false};
bool s_closing = false;
bool s_svc_inited = true, screensaver = true, mic_running = true;
XiaozhiView s_view{};
int exits = 0, reclaims = 0;
void xiaozhi_service_reclaim_idle() { ++reclaims; }
void os_screensaver_reset() { screensaver = false; }
void os_dialog_clear_all(ui_ctx_t *) {}
// The host OS stub models navigation invoking the existing page exit contract.
void deactivate(ui_ctx_t *) {
    ++exits;
    s_active = false;
    s_page_active = false;
    mic_running = false;
}
''' + probe + "\n" + wake + "\n" + hook + r'''
void reset() {
    s_active = s_page_active = true;
    s_wake_triggered = s_task_running = s_listen_shortcut_pending = false;
    screensaver = mic_running = true;
    exits = reclaims = 0;
    s_view.state = XiaozhiState::Ready;
}
int main() {
    ui_ctx_t ctx;
    reset();
    xiaozhi_screensaver_tick(&ctx);
    assert(exits == 1 && screensaver && !mic_running && !s_active);
    on_wake_word_detected();
    assert(!s_wake_triggered); // Voice cannot reopen an app that exited to wallpaper.
    xiaozhi_screensaver_tick(&ctx);
    assert(exits == 1 && reclaims == 1); // Deferred cleanup is still serviced.

    reset();
    on_wake_word_detected();
    xiaozhi_screensaver_tick(&ctx);
    assert(!screensaver && exits == 0 && s_active && mic_running);

    for (int stage = 0; stage < 4; ++stage) {
        reset();
        if (stage == 0) s_view.state = XiaozhiState::Connecting;
        if (stage == 1) s_view.state = XiaozhiState::Listening;
        if (stage == 2) s_view.state = XiaozhiState::Speaking;
        if (stage == 3) s_task_running = true; // UI Ready, worker still tearing down.
        xiaozhi_screensaver_tick(&ctx);
        assert(!screensaver && exits == 0 && s_active);
    }
    std::puts("xiaozhi screensaver flow: PASS (host OS stubs)");
}
'''
with tempfile.TemporaryDirectory(prefix="xiaozhi-idle-") as tmp:
    cpp = Path(tmp) / "flow.cpp"
    binary = Path(tmp) / "flow"
    cpp.write_text(source, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-variable", "-fsanitize=address,undefined",
                    "-I" + str(root / "components/apps/pages/weather_clock"),
                    str(cpp), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
