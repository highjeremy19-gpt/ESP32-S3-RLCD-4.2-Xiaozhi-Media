#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
enum {
    CONNECTION_BT_ON = 1u << 0,
    CONNECTION_BT_CONNECTED = 1u << 1,
    CONNECTION_WEB_ON = 1u << 2,
    CONNECTION_WEB_CONNECTED = 1u << 3,
    CONNECTION_WEB_LAN = 1u << 4,
    CONNECTION_WIFI_ON = 1u << 5,
    CONNECTION_WIFI_CONNECTED = 1u << 6,
    CONNECTION_AP_ON = 1u << 7,
    CONNECTION_RADIO_WEB_ON = 1u << 8
};
/* Install once before starting UI tasks. Reader must use RAM-only queries. */
void connection_status_set_reader(unsigned (*reader)(void));
unsigned connection_status_get(void);
int connection_status_width(unsigned state);
/* right is exclusive. Returns the left edge including 4px spacing per icon.
 * ink=true means foreground; caller maps it to normal/inverted panel colors. */
int connection_status_draw(unsigned state, int right, int y,
                           void (*pixel)(void *, int, int, bool), void *user);
static inline bool connection_status_web_active(bool running, int64_t last_us, int64_t now_us) {
    return running && last_us > 0 && now_us >= last_us && now_us - last_us < 15000000LL;
}
#ifdef __cplusplus
}
#endif
