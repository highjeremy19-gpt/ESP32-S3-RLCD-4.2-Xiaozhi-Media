#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RADIO_CATALOG_MAX 64
typedef struct {
    char id[64], name[96], url[1024], category[64], note[192];
    bool disabled;
} radio_catalog_station_t;

/* Call once, before radio_service_init. Copies are safe across list updates. */
esp_err_t radio_catalog_init(void);
size_t radio_catalog_count(void);
bool radio_catalog_get(size_t index, radio_catalog_station_t *out);
bool radio_catalog_play_id(const char *id);
/* Returned JSON is caller-owned. Replace accepts an array; minimum one station.
 * Metadata/order updates preserve the current enabled ID and playback. */
char *radio_catalog_json(void);
char *radio_catalog_json_snapshot(uint32_t *revision);
uint32_t radio_catalog_revision(void);
esp_err_t radio_catalog_replace_json_if_revision(const char *json, uint32_t revision);
esp_err_t radio_catalog_favorite_json(const char *station_object);
esp_err_t radio_catalog_replace_json(const char *json);
esp_err_t radio_catalog_import_m3u(const char *text);
esp_err_t radio_catalog_import_m3u_if_revision(const char *text, uint32_t revision);
