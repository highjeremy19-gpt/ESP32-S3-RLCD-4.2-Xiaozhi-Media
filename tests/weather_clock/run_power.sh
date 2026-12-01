#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out="${TMPDIR:-/tmp}/lintos-power-tests"
mkdir -p "$out"
gcc -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/libs/power_status/include tests/weather_clock/test_power_status.c \
  components/libs/power_status/power_status.c -o "$out/test_power_status"
"$out/test_power_status"
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages/weather_clock tests/weather_clock/test_power_policy.cpp \
  -o "$out/test_power_policy"
"$out/test_power_policy"
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages/weather_clock -Icomponents/ui/fonts \
  -Icomponents/libs/power_status/include tests/weather_clock/test_power_render.cpp \
  components/apps/pages/weather_clock/weather_view.cpp components/libs/power_status/connection_status.c \
  components/libs/power_status/power_status.c \
  components/apps/pages/weather_clock/weather_core.cpp \
  components/apps/pages/weather_clock/xiaozhi_core.cpp \
  components/apps/pages/weather_clock/vendor/calendar_lunar.cpp -o "$out/test_power_render"
"$out/test_power_render"

g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages/weather_clock tests/weather_clock/test_xiaozhi_idle.cpp \
  -o "$out/test_xiaozhi_idle"
"$out/test_xiaozhi_idle"

python3 tests/weather_clock/test_xiaozhi_idle_flow.py

g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/ui/wallpapers -Icomponents/libs/power_status/include tests/weather_clock/test_wallpaper_pm.cpp \
  -o "$out/test_wallpaper_pm"
"$out/test_wallpaper_pm"
python3 tests/weather_clock/test_netc_power.py
python3 tests/weather_clock/test_mic_power.py
python3 tests/weather_clock/test_crash_record.py
python3 tests/weather_clock/test_shutdown_sleep.py

gcc -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/libs/power_status/include tests/weather_clock/test_connection_status.c \
  components/libs/power_status/connection_status.c -o "$out/test_connection_status"
"$out/test_connection_status"

python3 tests/weather_clock/test_web_gamepad_status.py
