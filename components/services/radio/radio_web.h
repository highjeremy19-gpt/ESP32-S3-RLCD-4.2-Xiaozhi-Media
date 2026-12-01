#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Explicit native-menu opt-in. Uses shared web_core, /radio/ prefix; no OTA. */
esp_err_t radio_web_start(void);
/* Cooperative asynchronous close. is_running stays true until handlers, own
 * sockets and search job are gone. Start while closing returns INVALID_STATE. */
void radio_web_stop(void);
bool radio_web_is_running(void);
void radio_web_get_url(char *out, size_t cap);
#ifdef __cplusplus
}
#endif
