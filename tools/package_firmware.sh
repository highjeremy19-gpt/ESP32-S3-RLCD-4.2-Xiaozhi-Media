#!/usr/bin/env bash
# Build and package from an activated ESP-IDF 6.0.3 environment, without flashing.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
output="${PACKAGE_OUTPUT_DIR:-$root/dist}"
mkdir -p "$output"
output="$(cd "$output" && pwd)"

# Keep ESP-IDF/CMake build paths free of spaces, including the project name.
if [[ "$root" == *" "* ]]; then
    command -v rsync >/dev/null || { echo 'Install rsync to stage this project.' >&2; exit 1; }
    stage="$(mktemp -d "${TMPDIR:-/tmp}/xiaozhi-media.XXXXXX")"
    rsync -a --exclude=.git --exclude='/build*/' --exclude=managed_components \
        --exclude=dist --exclude=firmware --exclude=artifacts --exclude=__pycache__ \
        --exclude=.env --exclude='.env.*' "$root/" "$stage/"
    echo "Build workspace: $stage (retained for inspection)"
    PACKAGE_OUTPUT_DIR="$output" bash "$stage/tools/package_firmware.sh"
    exit
fi

: "${IDF_PATH:?Activate ESP-IDF 6.0.3 before packaging}"
py="${PYTHON:-python3}"
version="$("$py" "$IDF_PATH/tools/idf.py" --version)"
[[ "$version" == *"v6.0.3"* ]] || { echo "Expected ESP-IDF v6.0.3, got: $version" >&2; exit 1; }
cd "$root"
if [ -f store/index.json ]; then
    "$py" tools/gen_store_index_builtin.py
else
    mkdir -p components/apps/pages
    printf '#pragma once\nstatic const char STORE_INDEX_BUILTIN[] = "";\n' \
        > components/apps/pages/store_index_builtin.h
fi
"$py" "$IDF_PATH/tools/idf.py" -B build -DIDF_TARGET=esp32s3 build
PYTHON="$py" BUILD_DIR="$root/build" OUT_FILE="$output/ESP32-S3-RLCD-4.2-Xiaozhi-Media-16MB.bin" \
    bash tools/merge_flash.sh
"$py" tools/package_manifest.py "$root" "$output"
echo "Firmware package: $output/ESP32-S3-RLCD-4.2-Xiaozhi-Media.zip"
