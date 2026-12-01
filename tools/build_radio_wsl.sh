#!/usr/bin/env bash
# Run inside WSL. Build an isolated copy of the current Windows worktree;
# never flash a device or write the existing weather-clock build mirror.
set -euo pipefail
src="$(cd "$(dirname "$0")/.." && pwd)"
mirror="${RADIO_BUILD_DIR:-/root/esp/rlcd-radio-20261129}"
deps="${RADIO_DEPENDENCY_DIR:-/root/esp/rlcd-release}"
mirror="$(realpath -m "$mirror")"
if ! [[ "$mirror" =~ ^/root/esp/rlcd-radio-[[:alnum:]_.-]+$ ]]; then
    echo "Use a dedicated /root/esp/rlcd-radio-* directory" >&2
    exit 1
fi
test "$src" != "$mirror"
mkdir -p "$mirror"
# Refuse to overwrite an unrelated populated directory. This build owns only
# its marked snapshot. Deletions are confined to that verified snapshot.
if test -f "$mirror/.radio-source"; then
    test "$(cat "$mirror/.radio-source")" = "$src"
elif test -n "$(find "$mirror" -mindepth 1 -maxdepth 1 -print -quit)"; then
    echo "Unmarked build directory: $mirror" >&2
    exit 1
else
    printf '%s\n' "$src" > "$mirror/.radio-source"
fi
exec 9>"$mirror/.radio-build.lock"
flock -n 9 || { echo "Radio build already running" >&2; exit 1; }
rsync -a --delete --filter='P /.radio-source' --filter='P /.radio-build.lock' \
    --filter='P /components/apps/pages/store_index_builtin.h' \
    --exclude=/.git/ --exclude='/build*/' --exclude=/managed_components/ \
    --exclude=/sdkconfig --exclude=/sdkconfig.old --exclude=/dependencies.lock \
    --exclude=__pycache__/ --exclude=.radio-data/ "$src/" "$mirror/"
if ! test -d "$mirror/managed_components"; then cp -a "$deps/managed_components" "$mirror/"; fi
if ! test -f "$mirror/sdkconfig"; then cp "$deps/sdkconfig" "$mirror/"; fi
if ! test -f "$mirror/dependencies.lock"; then cp "$deps/dependencies.lock" "$mirror/"; fi
if ! test -f "$mirror/components/apps/pages/store_index_builtin.h"; then
    cp "$deps/components/apps/pages/store_index_builtin.h" "$mirror/components/apps/pages/"
fi
export IDF_PATH="${IDF_PATH:-/root/esp/esp-idf-v6.0.3}"
export IDF_PYTHON_ENV_PATH="${IDF_PYTHON_ENV_PATH:-/root/.espressif/python_env/idf6.0_py3.10_env}"
export IDF_SKIP_CHECK_SUBMODULES=1
export ESP_IDF_VERSION="${ESP_IDF_VERSION:-6.0.3}"
export PATH="${TOOLCHAIN_BIN_DIR:-/root/.espressif/tools/xtensa-esp-elf/esp-15.2.0_20251204/xtensa-esp-elf/bin}:$IDF_PYTHON_ENV_PATH/bin:$PATH"
cd "$mirror"
# The radio management websocket is required even when reusing an older sdkconfig.
sed -i '/^# CONFIG_HTTPD_WS_SUPPORT is not set$/d; /^CONFIG_HTTPD_WS_SUPPORT=/d' sdkconfig
printf '\nCONFIG_HTTPD_WS_SUPPORT=y\n' >> sdkconfig
# Live HTTPS servers may emit full-size TLS records; migrate older 4 KiB configs.
sed -i '/^CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN=/d' sdkconfig
printf '\nCONFIG_MBEDTLS_SSL_IN_CONTENT_LEN=16384\n' >> sdkconfig
python "$IDF_PATH/tools/idf.py" reconfigure
python "$IDF_PATH/tools/idf.py" build
python "$IDF_PATH/tools/idf.py" size
