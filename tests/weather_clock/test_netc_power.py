"""Exercise production netc lock helpers with IDF API failure injection."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "components/services/net_client/net_client.c").read_text(encoding="utf-8")

def extract(signature):
    start = source.index(signature)
    opening = source.index("{", start)
    end, depth = opening + 1, 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]

code = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
typedef int esp_err_t;
typedef void *esp_pm_lock_handle_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_PM_CPU_FREQ_MAX 1
static int create_error, acquire_error, held, allocated;
esp_err_t esp_pm_lock_create(int type, int arg, const char *name, esp_pm_lock_handle_t *h) {
    assert(type == ESP_PM_CPU_FREQ_MAX && arg == 0 && name);
    if (create_error) return ESP_FAIL;
    *h = &allocated; ++allocated; return ESP_OK;
}
esp_err_t esp_pm_lock_acquire(esp_pm_lock_handle_t h) {
    assert(h && allocated == 1);
    if (acquire_error) return ESP_FAIL;
    ++held; return ESP_OK;
}
esp_err_t esp_pm_lock_release(esp_pm_lock_handle_t h) {
    assert(h && held == 1); --held; return ESP_OK;
}
esp_err_t esp_pm_lock_delete(esp_pm_lock_handle_t h) {
    assert(h && !held && allocated == 1); --allocated; return ESP_OK;
}
''' + extract("static esp_err_t netc_power_begin(") + "\n" + extract("static void netc_power_end(") + r'''
int main(void) {
    esp_pm_lock_handle_t lock = NULL;
    create_error = 1;
    assert(netc_power_begin(&lock) != ESP_OK && !lock && !allocated && !held);
    netc_power_end(&lock);
    create_error = 0; acquire_error = 1;
    assert(netc_power_begin(&lock) != ESP_OK && !lock && !allocated && !held);
    netc_power_end(&lock);
    acquire_error = 0;
    for (int i = 0; i < 100; ++i) {
        assert(netc_power_begin(&lock) == ESP_OK && lock && allocated == 1 && held == 1);
        netc_power_end(&lock); // same cleanup for success, HTTP failure and cancellation
        assert(!lock && !allocated && !held);
        netc_power_end(&lock);
    }
    puts("netc CPU lock lifecycle: PASS");
}
'''
with tempfile.TemporaryDirectory(prefix="netc-power-") as tmp:
    c = Path(tmp) / "test.c"
    binary = Path(tmp) / "test"
    c.write_text(code, encoding="utf-8")
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", str(c), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
