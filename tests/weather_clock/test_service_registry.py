"""Compile the real OS service registrar and exercise the integrated boot services."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "components/system/os/kernel/os_core.c").read_text(encoding="utf-8")
limit = re.search(r"^#define OS_SERVICE_MAX\s+\d+", source, re.M).group()
start = source.index("void os_register_service(")
end = source.index("\n}", start) + 2
registrar = source[start:end]
program = r'''
#include <cassert>
#include <cstdio>
struct ui_ctx_t {};
struct os_service_t { const char *name; void (*tick)(ui_ctx_t *); };
int errors = 0, ticks = 0;
void tick(ui_ctx_t *) { ++ticks; }
#define TAG "test"
#define ESP_LOGD(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGE(...) (++errors)
''' + limit + r'''
const os_service_t *s_services[OS_SERVICE_MAX];
int s_service_count = 0;
''' + registrar + r'''
int main() {
    // Core services + settings/gamepad/music/Lua gate/pomodoro/weather/Xiaozhi.
    const char *names[] = {"statusbar", "modtool", "wifi_conn", "webpad_wifi",
                           "mp3", "lua_wifi_gate", "pomodoro", "weather_clock", "xiaozhi"};
    os_service_t services[sizeof(names) / sizeof(names[0])];
    os_register_service(nullptr);
    assert(s_service_count == 0);
    for (unsigned i = 0; i < sizeof(services) / sizeof(services[0]); ++i) {
        services[i] = {names[i], tick};
        os_register_service(&services[i]);
    }
    assert(s_service_count == 9 && "Xiaozhi must not be dropped after music registration");
    for (int i = 0; i < s_service_count; ++i) s_services[i]->tick(nullptr);
    assert(ticks == 9);
    os_service_t extra{"overflow", tick};
    while (s_service_count < OS_SERVICE_MAX) os_register_service(&extra);
    os_register_service(&extra);
    assert(s_service_count == OS_SERVICE_MAX && errors == 1);
    puts("OS service registration: integrated services tick; overflow is reported");
}
'''
with tempfile.TemporaryDirectory(prefix="service-registry-") as tmp:
    cpp = Path(tmp) / "test.cpp"
    exe = Path(tmp) / "test"
    cpp.write_text(program, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-g",
                    "-fsanitize=address,undefined", str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
