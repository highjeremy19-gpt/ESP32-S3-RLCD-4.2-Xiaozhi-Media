#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Icomponents/services/audio_player tests/radio/test_pcm_fade.c -o "$tmp/fade"
"$tmp/fade"
echo 'PCM fade: stereo endpoints, monotonic gain, empty/one frame, 20ms limit PASS'
python3 tests/radio/test_pcm_fade_api.py
