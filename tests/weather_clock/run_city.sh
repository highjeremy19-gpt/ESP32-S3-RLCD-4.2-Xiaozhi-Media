#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out="${TMPDIR:-/tmp}/lintos-city-tests"
mkdir -p "$out"
for test in city_search city_runtime; do
  g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -Icomponents/apps/pages/weather_clock "tests/weather_clock/test_${test}.cpp" \
    components/apps/pages/weather_clock/weather_core.cpp -o "$out/$test"
  "$out/$test"
done
g++ -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/apps/pages/weather_clock tests/weather_clock/test_xiaozhi.cpp \
  components/apps/pages/weather_clock/xiaozhi_core.cpp -o "$out/xiaozhi"
"$out/xiaozhi"
