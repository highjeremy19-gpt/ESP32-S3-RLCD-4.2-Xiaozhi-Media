#include "connection_status.h"
#include "connection_icons.inc"
static unsigned (*s_reader)(void);
void connection_status_set_reader(unsigned (*reader)(void)) { s_reader = reader; }
unsigned connection_status_get(void) { return s_reader ? s_reader() : 0; }
int connection_status_width(unsigned state) {
    return ((state & CONNECTION_BT_ON) ? 28 : 0) +
           ((state & CONNECTION_WEB_ON) ? 28 : 0) +
           ((state & CONNECTION_WIFI_ON) ? 20 : 0) +
           ((state & CONNECTION_RADIO_WEB_ON) ? 20 : 0);
}
static void pad(const uint32_t rows[12], int x, int y,
                void (*pixel)(void *,int,int,bool), void *user) {
    for (int j=0;j<12;++j) for (int i=0;i<24;++i)
        pixel(user,x+i,y+j,(rows[j] & (1u << (23-i))) != 0);
}
int connection_status_draw(unsigned state, int right, int y,
                           void (*pixel)(void *,int,int,bool), void *user) {
    static const uint16_t wifi[16] = {
        0,0,0x07e0,0x3ffc,0x7ffe,0xf00f,0xc003,0x0ff0,
        0x1ff8,0x1818,0,0x03c0,0x07e0,0x03c0,0x0180,0};
    static const uint16_t wifi_off[16] = {
        0,0x6000,0x37e0,0x1bfc,0x6dfe,0xf60f,0xc303,0x0db0,
        0x1ed8,0x1868,0x0030,0x03d8,0x07ec,0x03c6,0x0180,0};
    if (state & CONNECTION_WIFI_ON) {
        right -= 20;
        const uint16_t *rows = (state & CONNECTION_WIFI_CONNECTED) ? wifi : wifi_off;
        for (int j=0;j<16;++j) for (int i=0;i<16;++i)
            pixel(user,right+4+i,y-2+j,(rows[j] & (1u << (15-i))) != 0);
    }
    if (state & CONNECTION_RADIO_WEB_ON) {
        static const uint16_t radio[16]={0,0x0008,0x0010,0x0020,0x7ffc,0x4004,0x5f34,0x5114,0x5114,0x5f04,0x4034,0x4034,0x4004,0x7ffc,0,0};
        right-=20;
        for(int j=0;j<16;++j) for(int i=0;i<16;++i)
            pixel(user,right+4+i,y-2+j,(radio[j] & (1u << (15-i))) != 0);
    }
    if (state & CONNECTION_WEB_ON) {
        right -= 28;
        pad((state & CONNECTION_WEB_LAN ? connection_pad_lan : connection_pad_ap)
            [(state & CONNECTION_WEB_CONNECTED) != 0],right+4,y,pixel,user);
    }
    if (state & CONNECTION_BT_ON) {
        right -= 28;
        pad(connection_pad_bt[(state & CONNECTION_BT_CONNECTED) != 0],right+4,y,pixel,user);
    }
    return right;
}
