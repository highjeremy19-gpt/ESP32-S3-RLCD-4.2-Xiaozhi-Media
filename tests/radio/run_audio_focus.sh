#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out="$(mktemp -d "${TMPDIR:-/tmp}/lintos-audio-focus.XXXXXX")"
trap 'rm -rf "$out"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/services/audio_focus \
  tests/radio/test_audio_focus.c components/services/audio_focus/audio_focus.c \
  -o "$out/test_audio_focus"
"$out/test_audio_focus"
