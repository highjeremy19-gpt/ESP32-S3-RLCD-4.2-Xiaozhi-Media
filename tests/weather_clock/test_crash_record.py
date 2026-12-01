"""Exercise the production NVS reader with old, current and corrupt records."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "components/services/svc_log/svc_crash.c").read_text(encoding="utf-8")
start = source.index("static bool crash_load_nvs(")
opening = source.index("{", start)
end, depth = opening + 1, 1
while depth:
    depth += (source[end] == "{") - (source[end] == "}")
    end += 1
code = r'''
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "svc_crash.h"
_Static_assert(SVC_CRASH_FRAMES >= 32, "logging wrappers must not truncate caller");
typedef int nvs_handle_t;
typedef int esp_err_t;
#define ESP_OK 0
#define NVS_READONLY 0
static unsigned char blob[sizeof(svc_crash_rec_t)];
static size_t blob_size;
static int nvs_open(const char *n, int m, nvs_handle_t *h) {
    (void)n; (void)m; *h = 1; return ESP_OK;
}
static void nvs_close(nvs_handle_t h) { (void)h; }
static int nvs_get_blob(nvs_handle_t h, const char *k, void *out, size_t *len) {
    (void)h; (void)k;
    if (!out) { *len = blob_size; return ESP_OK; }
    if (*len < blob_size) return -1;
    memcpy(out, blob, blob_size); *len = blob_size; return ESP_OK;
}
''' + source[start:end] + r'''
int main(void) {
    svc_crash_rec_t in = { .magic = SVC_CRASH_MAGIC, .ver = SVC_CRASH_VER,
                          .nframes = SVC_CRASH_FRAMES, .uptime_ms = 245720 };
    strcpy(in.task, "main"); in.frames[0] = 0x403856c4;
    in.frames[SVC_CRASH_FRAMES - 1] = 0x42001234;
    memcpy(blob, &in, sizeof(in)); blob_size = sizeof(in);
    svc_crash_rec_t out;
    assert(crash_load_nvs(&out));
    assert(out.frames[SVC_CRASH_FRAMES - 1] == 0x42001234);
    in.ver = 3; in.nframes = 12;
    blob_size = offsetof(svc_crash_rec_t, frames) + 12 * sizeof(uint32_t);
    memcpy(blob, &in, blob_size);
    memset(&out, 0xff, sizeof(out));
    assert(crash_load_nvs(&out));
    assert(out.ver == SVC_CRASH_VER && out.nframes == 12);
    assert(out.uptime_ms == 245720 && !strcmp(out.task, "main"));
    assert(out.frames[0] == 0x403856c4 && out.frames[12] == 0);
    in.ver = 99; memcpy(blob, &in, blob_size);
    assert(!crash_load_nvs(&out));
    in.ver = 3; in.nframes = 13; memcpy(blob, &in, blob_size);
    assert(!crash_load_nvs(&out));
    in.nframes = 12; in.magic = 0; memcpy(blob, &in, blob_size);
    assert(!crash_load_nvs(&out));
    blob_size = sizeof(in) + 1;
    assert(!crash_load_nvs(&out));
    puts("crash record depth, v3 migration and corrupt NVS rejection: PASS");
}
'''
with tempfile.TemporaryDirectory(prefix="crash-record-") as tmp:
    c, binary = Path(tmp) / "test.c", Path(tmp) / "test"
    c.write_text(code, encoding="utf-8")
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-I" + str(root / "components/services/svc_log/include"),
                    str(c), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
