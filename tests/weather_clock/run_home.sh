#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out="${TMPDIR:-/tmp}/lintos-home-tests"
mkdir -p "$out"
g++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -Icomponents/apps/pages/weather_clock tests/weather_clock/test_home_policy.cpp \
    -o "$out/test_home_policy"
"$out/test_home_policy"
python3 tests/weather_clock/test_home_lifecycle.py
python3 tests/weather_clock/test_home_system_menu.py
python3 tests/weather_clock/test_home_interrupt.py
python3 tests/weather_clock/test_home_render.py
python3 tests/weather_clock/test_voice_shortcut.py
python3 tests/weather_clock/test_xiaozhi_idle_flow.py
python3 tests/weather_clock/test_xiaozhi_menu.py
python3 tests/weather_clock/test_pomodoro.py
