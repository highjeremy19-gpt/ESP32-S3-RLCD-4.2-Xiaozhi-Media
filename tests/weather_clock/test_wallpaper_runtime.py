"""Exercise production screensaver branches with host-side device stubs."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
shell = (ROOT / "main/main.c").read_text(encoding="utf-8")
wallpaper = (ROOT / "components/ui/wallpapers/wallpapers.c").read_text(encoding="utf-8")
driver = (ROOT / "components/drivers/st7305/st7305.c").read_text(encoding="utf-8")


def run_cpp(source):
    with tempfile.TemporaryDirectory() as out:
        src = Path(out) / "test.cpp"
        exe = Path(out) / "test"
        src.write_text(source, encoding="utf-8")
        subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


class WallpaperRuntime(unittest.TestCase):
    def test_release_action_exits_before_background_wait(self):
        start = shell.index("            os_action_t act =", shell.index("if (os_screensaver_active()) {", shell.index("static void os_shell_loop")))
        end = shell.index("            /* 屏保态下由主任务", start)
        branch = shell[start:end]
        run_cpp(r'''
#include <cassert>
using os_action_t = int;
constexpr int OS_ACTION_NONE=0, OS_ACTION_CONFIRM=1;
bool active=true, ss_keys_released=true, reached_wait=false;
int last_input_ms=0;
constexpr int portTICK_PERIOD_MS=1;
int xTaskGetTickCount() { return 100; }
int input_get_action() { return OS_ACTION_CONFIRM; }
bool input_any_hw_pressed() { return false; }
bool input_any_non_rel_hw_pressed() { return false; }
bool os_screensaver_active() { return active; }
void os_handle_action(void*,int) { active=false; }
int main() {
    void *ctx=nullptr;
    for(int i=0;i<1;++i) {
''' + branch + r'''
        reached_wait=true;
    }
    assert(!active && !reached_wait);
}
''')

    def test_usb_does_not_shorten_wait_to_expired_shutdown(self):
        start = wallpaper.index("                        uint32_t run_lim =", wallpaper.index("bool steady ="))
        end = wallpaper.index("                    } else {", start)
        branch = wallpaper[start:end]
        run_cpp(r'''
#include <cassert>
#include <cstdint>
bool usb=false, busy=false;
uint32_t s_ss_enter_ms=0, limit=180000;
bool usb_hid_host_mounted() { return usb; }
bool usb_serial_jtag_is_connected() { return usb; }
bool wp_shutdown_busy() { return busy; }
uint32_t wp_ss_run_ms() { return limit; }
uint32_t wait(uint32_t now) {
    uint32_t dly=10000;
''' + branch + r'''
    return dly;
}
int main() {
    usb=true; assert(wait(181000)==10000);
    usb=false; assert(wait(179500)==500);
    assert(wait(181000)==100);
    busy=true; assert(wait(181000)==10000);
    busy=false; limit=UINT32_MAX; assert(wait(181000)==10000);
}
''')

    def test_wallpaper_flush_preserves_panel_mode(self):
        self.assertTrue("st7305_flush_override_keep_mode(s_ss_lcd)" in wallpaper)
        self.assertRegex(driver, r"st7305_flush_override_keep_mode\([^{}]+\)\s*\{[^{}]+st7305_flush_from_raw\(dev, dev->fb, true\)")
        definition = re.search(r"static esp_err_t st7305_flush_from_raw\([^;{}]+\)\s*\{", driver)
        start = driver.index("    if (s_lpm_on &&", definition.start())
        statement = driver[start:driver.index("\n", start)]
        run_cpp(r'''
#include <cassert>
bool s_lpm_on=true;
int s_lpm_force=-1;
void st7305_set_lpm(void*,bool mode) { s_lpm_on=mode; }
void flush(bool keep_mode) {
    void *dev=nullptr;
''' + statement + r'''
}
int main() {
    flush(true); assert(s_lpm_on);
    flush(true); assert(s_lpm_on);
    flush(false); assert(!s_lpm_on);
    s_lpm_on=true; s_lpm_force=1; flush(false); assert(s_lpm_on);
}
''')


if __name__ == "__main__":
    unittest.main()
