#!/usr/bin/env bash
# Build in an isolated Linux mirror; source repository and connected board untouched.
set -euo pipefail
src="$(cd "$(dirname "$0")/.." && pwd)"
mirror="${WEATHER_BUILD_DIR:-/root/esp/rlcd-release}"
export IDF_PATH="${IDF_PATH:-/root/esp/esp-idf-v6.0.3}"
export IDF_PYTHON_ENV_PATH="${IDF_PYTHON_ENV_PATH:-/root/.espressif/python_env/idf6.0_py3.10_env}"
export ESP_IDF_VERSION=6.0.3 IDF_SKIP_CHECK_SUBMODULES=1
export TMPDIR="${WEATHER_TMPDIR:-/root/esp/rlcd-build-tmp}"
export PATH="${TOOLCHAIN_BIN_DIR:-/root/.espressif/tools/xtensa-esp-elf/esp-15.2.0_20251204/xtensa-esp-elf/bin}:$IDF_PYTHON_ENV_PATH/bin:$PATH"
test -d "$mirror/.git" || { echo "Prepare an isolated Linux clone at WEATHER_BUILD_DIR first" >&2; exit 1; }
mkdir -p "$TMPDIR"
for component in libs/power_status apps system/os system/input system/app_board system/power_mgr system/engine_manager services/net_client services/audio_focus services/audio_player services/radio services/web_gamepad services/wifi_manager services/hw_cfg services/svc_log services/svc_rtc services/svc_time services/vibrator services/haptic drivers/board_pins drivers/st7305 drivers/touch_panel drivers/espsdr drivers/gps engines/gam4980 engines/book_reader ui/ui_common ui/wallpapers ui/virtual_keys; do
    rsync -a "$src/components/$component/" "$mirror/components/$component/"
done
for f in CMakeLists.txt main/CMakeLists.txt main/main.c main/remcon.c main/idf_component.yml tools/partitions.csv; do
    cmp -s "$src/$f" "$mirror/$f" || cp "$src/$f" "$mirror/$f"
done
cd "$mirror"
set_cfg() {
    local sym="$1" val="$2"
    if [ "$val" = "y" ]; then
        if grep -q "^# ${sym} is not set$" sdkconfig; then
            sed -i "s/^# ${sym} is not set$/${sym}=y/" sdkconfig
        elif ! grep -q "^${sym}=y$" sdkconfig; then
            echo "${sym}=y" >> sdkconfig
        fi
    else
        if grep -q "^${sym}=y$" sdkconfig; then
            sed -i "s/^${sym}=y$/# ${sym} is not set/" sdkconfig
        elif ! grep -q "^# ${sym} is not set$" sdkconfig; then
            echo "# ${sym} is not set" >> sdkconfig
        fi
    fi
}
set_cfg CONFIG_HTTPD_WS_SUPPORT y
set_cfg CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC y
set_cfg CONFIG_MBEDTLS_DYNAMIC_BUFFER y
# Migrate reused configs too: defaults do not replace an existing 4 KiB limit.
sed -i '/^CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN=/d' sdkconfig
printf '\nCONFIG_MBEDTLS_SSL_IN_CONTENT_LEN=16384\n' >> sdkconfig
set_cfg CONFIG_MODEL_IN_FLASH y
set_cfg CONFIG_SR_WN_WN9S_NIHAOXIAOZHI y
set_cfg CONFIG_LINTOS_TOUCH n
set_cfg CONFIG_LINTOS_BOARD_WEIXUE_ONLY y
set_cfg CONFIG_LINTOS_GPS n
set_cfg CONFIG_LINTOS_VIBRATOR n
# Keep standard light sleep, avoid CPU/cache context power-down & Octal PSRAM half-sleep until validated.
# Preserve cache assertions; collect actual automatic light-sleep residency.
set_cfg CONFIG_PM_POWER_DOWN_CPU_IN_LIGHT_SLEEP n
set_cfg CONFIG_PM_SLP_SPIRAM_HALFSLEEP_ENABLED n
set_cfg CONFIG_ESP_SLEEP_CACHE_SAFE_ASSERTION y
set_cfg CONFIG_GPIO_CTRL_FUNC_IN_IRAM y
set_cfg CONFIG_PM_PROFILING y
touch components/system/os/kernel/os_version.c
python "$IDF_PATH/tools/idf.py" build
