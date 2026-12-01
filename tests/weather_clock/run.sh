#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out="${TMPDIR:-/tmp}/lintos-weather-tests"
mkdir -p "$out"
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages/weather_clock -Icomponents/apps/pages/weather_clock/vendor \
  -Icomponents/services/audio_player \
  tests/weather_clock/test_core.cpp components/apps/pages/weather_clock/weather_core.cpp \
  components/apps/pages/weather_clock/vendor/calendar_lunar.cpp -o "$out/test_core"
"$out/test_core"
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages/weather_clock -Icomponents/apps/pages/weather_clock/vendor \
  tests/weather_clock/test_xiaozhi.cpp components/apps/pages/weather_clock/xiaozhi_core.cpp \
  -o "$out/test_xiaozhi"
"$out/test_xiaozhi"
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages/weather_clock tests/weather_clock/test_session.cpp \
  -o "$out/test_session"
"$out/test_session"
python3 tests/weather_clock/test_pomodoro.py
python3 tests/weather_clock/test_chime_menu.py
python3 tests/weather_clock/test_xiaozhi_menu.py
python3 tests/weather_clock/test_weather_menu.py
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages/weather_clock tests/weather_clock/test_weather_snapshot.cpp \
  components/apps/pages/weather_clock/weather_core.cpp -o "$out/test_weather_snapshot"
"$out/test_weather_snapshot"
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages/weather_clock tests/weather_clock/test_chime_policy.cpp -o "$out/test_chime_policy"
"$out/test_chime_policy"
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages/weather_clock -Icomponents/services/audio_player \
  tests/weather_clock/test_sound.cpp -o "$out/test_sound"
"$out/test_sound"
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages tests/weather_clock/test_book_nav.cpp -o "$out/test_book_nav"
"$out/test_book_nav"
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages tests/weather_clock/test_music.cpp -o "$out/test_music"
"$out/test_music"
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages tests/weather_clock/test_music_metadata.cpp \
  components/apps/pages/music_metadata.c -o "$out/test_music_metadata"
"$out/test_music_metadata"
python3 tests/weather_clock/test_music_scan.py
python3 tests/weather_clock/test_music_runtime.py
python3 tests/weather_clock/test_music_interaction.py
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/system/os/include tests/weather_clock/test_music_display.cpp -o "$out/test_music_display"
"$out/test_music_display"
python3 tests/weather_clock/test_music_display_render.py
python3 tests/weather_clock/test_service_registry.py
python3 tests/weather_clock/test_voice_shortcut.py
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages/weather_clock -Icomponents/ui/fonts -Icomponents/libs/power_status/include \
  tests/weather_clock/render_preview.cpp components/apps/pages/weather_clock/weather_view.cpp components/libs/power_status/connection_status.c \
  components/apps/pages/weather_clock/weather_core.cpp \
  components/apps/pages/weather_clock/xiaozhi_core.cpp \
  components/apps/pages/weather_clock/vendor/calendar_lunar.cpp -o "$out/render_preview"
mkdir -p previews/weather-clock
"$out/render_preview" components/ui/fonts/font_zh16.bin previews/weather-clock
