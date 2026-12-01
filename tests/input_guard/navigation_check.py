#!/usr/bin/env python3
"""Compile the production RIGHT normalization block with host input stubs.

This checks action routing, not GPIO timing or on-device game execution.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


def main():
    root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[2]
    source = (root / "components/system/os/kernel/os_core.c").read_text(encoding="utf-8")
    source = re.sub(r"/\*.*?\*/|//[^\n]*", "", source, flags=re.S)
    blocks = re.findall(
        r"if\s*\(a == OS_ACTION_RIGHT\b[^{}]+\{\s*a = OS_ACTION_DOWN;\s*\}", source)
    if len(blocks) != 1:
        print("FAIL: expected one production RIGHT normalization block")
        return 1
    compiler = shutil.which(os.environ.get("CC", "cc"))
    if not compiler:
        print("SKIP: host C compiler unavailable")
        return 2
    harness = r'''
#include <stdbool.h>
#include <stdio.h>
typedef enum { OS_ACTION_NONE, OS_ACTION_UP, OS_ACTION_DOWN, OS_ACTION_LEFT,
               OS_ACTION_RIGHT, OS_ACTION_CONFIRM, OS_ACTION_BACK } os_action_t;
typedef enum { OS_PAGE_MAIN, OS_PAGE_LUA, OS_PAGE_SELECT_GAME } os_page_t;
typedef struct { os_page_t page_id; bool fullscreen; } os_module_t;
static bool touch, bluetooth, web;
bool input_has_touch(void) { return touch; }
bool bt_manager_is_connected(void) { return bluetooth; }
bool web_gamepad_is_running(void) { return web; }
bool web_gamepad_is_connected(void) { return web; }
''' + re.search(r'bool os_is_two_key_nav\(void\)\s*\{[^}]+\}', source)[0] + r'''
static os_action_t route(os_action_t a, const os_module_t *m) {
''' + blocks[0] + r'''
    return a;
}
int main(void) {
    int checks = 0, failures = 0;
    for (int flags = 0; flags < 16; ++flags) {
        touch = (flags & 1) != 0;
        bluetooth = (flags & 2) != 0;
        web = (flags & 4) != 0;
        for (int page = OS_PAGE_MAIN; page <= OS_PAGE_SELECT_GAME; ++page) {
            os_module_t m = {page, (flags & 8) != 0};
            for (int a = OS_ACTION_NONE; a <= OS_ACTION_BACK; ++a) {
                /* Only a physical-only secondary menu repurposes RIGHT. */
                os_action_t expected = a;
                if (flags == 0 && page == OS_PAGE_SELECT_GAME && a == OS_ACTION_RIGHT)
                    expected = OS_ACTION_DOWN;
                os_action_t actual = route(a, &m);
                ++checks;
                if (actual != expected) {
                    printf("FAIL flags=%d page=%d action=%d: got %d expected %d\n",
                           flags, page, a, actual, expected);
                    ++failures;
                }
            }
        }
    }
    printf("Navigation routing: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
'''
    with tempfile.TemporaryDirectory(prefix="lintos-navigation-") as tmp:
        src = Path(tmp) / "navigation.c"
        binary = Path(tmp) / ("navigation.exe" if os.name == "nt" else "navigation")
        src.write_text(harness, encoding="utf-8")
        subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                        str(src), "-o", str(binary)], check=True)
        return subprocess.run([str(binary)], check=False).returncode


if __name__ == "__main__":
    sys.exit(main())
