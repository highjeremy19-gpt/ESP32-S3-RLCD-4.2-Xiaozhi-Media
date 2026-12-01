#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
cc_flags=(-std=c11 -Wall -Wextra -Werror -Icomponents/services/radio)
cc "${cc_flags[@]}" tests/radio/test_icy.c components/services/radio/radio_icy.c -o "$out/icy"
"$out/icy"
cc "${cc_flags[@]}" -DRADIO_TRANSPORT_HOST_TEST tests/radio/test_transport.c components/services/radio/radio_transport.c -o "$out/policy"
"$out/policy"
cc "${cc_flags[@]}" -Itests/radio/test_codec_stubs tests/radio/test_codec.c components/services/radio/radio_codec.c -o "$out/codec"
"$out/codec"
cc "${cc_flags[@]}" -DRADIO_TRANSPORT_HOST_TEST tests/radio/test_hls.c components/services/radio/radio_hls.c components/services/radio/radio_transport.c -o "$out/hls"
"$out/hls"
cc "${cc_flags[@]}" -Itests/radio/test_transport_stubs tests/radio/test_transport_runtime.c components/services/radio/radio_transport.c components/services/radio/radio_icy.c components/services/radio/radio_hls.c -o "$out/http"
"$out/http"
