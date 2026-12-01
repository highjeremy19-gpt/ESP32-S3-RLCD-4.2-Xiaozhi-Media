#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
task_tmp=$(mktemp -d)
trap 'rm -rf "$task_tmp"' EXIT
cjson=/root/esp/rlcd-release/managed_components/espressif__cjson/cJSON
cc -std=gnu11 -Wall -Wextra -Werror -DESP_FAIL=-1 -Drename=spiffs_rename '-DCATALOG_PATH="stations.json"' \
  -DRADIO_TRANSPORT_HOST_TEST -Itests/radio/service_fakes \
  -Icomponents/services/radio -Icomponents/services/audio_focus -I"$cjson" \
  tests/radio/test_catalog.c components/services/radio/radio_catalog.c \
  components/services/radio/radio_transport.c "$cjson/cJSON.c" -lm -o "$task_tmp/catalog"
(cd "$task_tmp" && ./catalog)
(cd "$task_tmp" && rm -f stations.json.bak && mv stations.json stations.json.bak && ./catalog --recover)
(cd "$task_tmp" && printf '{broken json' > stations.json && ./catalog --recover)
mkdir "$task_tmp/legacy"
(cd "$task_tmp/legacy" && printf '[{"id":"legacy","name":"Legacy","url":"http://example.com/old.mp3"}]' > stations.json && ../catalog --legacy)
