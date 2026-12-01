#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out="$(mktemp -d "${TMPDIR:-/tmp}/lintos-radio-model.XXXXXX")"
trap 'rm -rf "$out"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -Icomponents/services/radio tests/radio/test_radio_model.c \
  components/services/radio/radio_model.c -o "$out/test_model"
"$out/test_model"
