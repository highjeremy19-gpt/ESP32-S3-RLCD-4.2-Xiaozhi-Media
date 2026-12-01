#include "connection_status.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static bool image[20][400];
static void pixel(void *user, int x, int y, bool ink) {
    (void)user;
    assert(x >= 0 && x < 400 && y >= 0 && y < 20);
    image[y][x] = ink;
}
static unsigned snapshot;
static unsigned read_state(void) { return snapshot; }
int main(void) {
    assert(connection_status_get() == 0);
    connection_status_set_reader(read_state);
    snapshot = CONNECTION_BT_ON;
    assert(connection_status_get() == snapshot);
    assert(connection_status_width(0) == 0);
    assert(connection_status_width(CONNECTION_BT_ON) == 28);
    assert(connection_status_width(CONNECTION_WEB_ON | CONNECTION_WEB_LAN) == 28);
    assert(connection_status_width(CONNECTION_RADIO_WEB_ON)==20);
    memset(image,0,sizeof(image));
    assert(connection_status_draw(CONNECTION_RADIO_WEB_ON,100,2,pixel,NULL)==80);
    assert(image[4][86]);
    unsigned both = CONNECTION_BT_ON | CONNECTION_WEB_ON | CONNECTION_WIFI_ON;
    assert(connection_status_width(both) == 76);
    for (int mode = 0; mode < 3; ++mode) {
        unsigned on = mode == 0 ? CONNECTION_BT_ON : CONNECTION_WEB_ON | (mode == 2 ? CONNECTION_WEB_LAN : 0);
        unsigned connected = mode == 0 ? CONNECTION_BT_CONNECTED : CONNECTION_WEB_CONNECTED;
        bool outline[12][24];
        memset(image, 0, sizeof(image));
        assert(connection_status_draw(on, 100, 0, pixel, NULL) == 72);
        for (int y = 0; y < 12; ++y) for (int x = 0; x < 24; ++x) outline[y][x] = image[y][76+x];
        assert(outline[5][6]); /* D-pad */
        assert(!outline[5][10]); /* hollow interior */
        memset(image, 0, sizeof(image));
        connection_status_draw(on | connected, 100, 0, pixel, NULL);
        assert(!image[5][82] && image[5][86]); /* D-pad knocked out of solid shell */
        for (int y = 1; y <= 9; ++y) for (int x = 3; x <= 20; ++x)
            assert(image[y][76+x] != outline[y][x]);
    }
    /* Connection flags without enabled services must not produce ghost icons. */
    assert(connection_status_width(CONNECTION_BT_CONNECTED | CONNECTION_WEB_CONNECTED) == 0);
    assert(connection_status_web_active(true, 100, 14999999 + 100));
    assert(!connection_status_web_active(true, 100, 15000000 + 100));
    assert(!connection_status_web_active(false, 100, 200));
    assert(!connection_status_web_active(true, 0, 200));
    assert(!connection_status_web_active(true, 300, 200));
    for (int width = 300; width <= 400; width += 100) {
        memset(image, 0, sizeof(image));
        assert(connection_status_draw(both, width - 32, 2, pixel, NULL) >= width/2 + 24);
    }
    puts("connection status: PASS");
}
