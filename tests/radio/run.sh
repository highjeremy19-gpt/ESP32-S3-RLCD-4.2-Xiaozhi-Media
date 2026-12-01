#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
bash tests/radio/run_audio_focus.sh
bash tests/radio/run_model.sh
bash tests/radio/run_transport.sh
bash tests/radio/run_bitrate.sh
bash tests/radio/run_radio_service.sh
python3 tests/radio/test_pcm_flush_order.py
python3 tests/radio/test_decoder_symbols.py
python3 tests/radio/test_native.py
python3 tests/radio/test_native_stations.py
python3 tests/radio/test_native_sleep.py
python3 tests/radio/test_native_idle.py
python3 tests/radio/test_management_url.py
python3 tests/radio/test_settings_volume.py
python3 tests/radio/test_music_radio_handoff.py
