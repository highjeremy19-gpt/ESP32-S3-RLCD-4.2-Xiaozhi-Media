#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
  -I"$root/tests/radio/service_fakes" \
  -I"$root/components/services/radio" -I"$root/components/services/audio_focus" \
  "$root/tests/radio/test_radio_service.c" \
  "$root/components/services/radio/radio_model.c" \
  "$root/components/services/audio_focus/audio_focus.c" -o "$tmp/service"
"$tmp/service"
