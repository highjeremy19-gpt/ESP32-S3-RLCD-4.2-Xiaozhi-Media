#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out="${TMPDIR:-/tmp}/lintos-wallpaper-tests"
mkdir -p "$out"
python3 tests/weather_clock/test_wallpaper_runtime.py

python3 tests/weather_clock/test_wifi_intent.py
python3 tests/weather_clock/test_weather_cache_runtime.py
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages/weather_clock tests/weather_clock/test_weather_cache.cpp -o "$out/cache"
"$out/cache"
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined -Icomponents/apps/pages/weather_clock tests/weather_clock/test_minute_wallpaper.cpp -o "$out/policy"
"$out/policy"
g++ -std=c++17 -Wall -Wextra -Werror -Wno-unused-variable -g -fsanitize=address,undefined -Icomponents/apps/pages/weather_clock tests/weather_clock/test_wallpaper_runtime.cpp -o "$out/runtime"
"$out/runtime"
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages/weather_clock -Icomponents/ui/fonts -Icomponents/libs/power_status/include \
  tests/weather_clock/render_wallpaper_preview.cpp \
  components/apps/pages/weather_clock/weather_wallpaper_view.cpp \
  components/apps/pages/weather_clock/weather_core.cpp \
  components/libs/power_status/power_status.c components/libs/power_status/connection_status.c \
  -o "$out/preview"
mkdir -p artifacts/minute-wallpaper-20261130/preview
"$out/preview" components/ui/fonts/font_zh16.bin artifacts/minute-wallpaper-20261130/preview
