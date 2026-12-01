#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Icomponents/services/radio tests/radio/test_bitrate.c -o "$tmp/bitrate"
"$tmp/bitrate"
