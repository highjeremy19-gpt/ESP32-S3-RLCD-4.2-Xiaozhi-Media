#include "weather_view.h"
#include "power_status.h"
#include "connection_status.h"
#include <array>
#include <cassert>
#include <cstdio>
using namespace weather_clock;
using Frame = std::array<unsigned char, 400*300>;
static void pixel(void *ctx,int x,int y,bool black) {
    assert(x>=0 && x<400 && y>=0 && y<300);
    (*static_cast<Frame *>(ctx))[y*400+x]=black;
}
static const uint8_t *glyph(void *,const char *s,int &width) {
    width=static_cast<unsigned char>(*s)<128?8:16;
    return nullptr;
}
static void check(const Frame &before,const Frame &after,int bx,int by) {
    unsigned differences=0;
    for(int y=0;y<300;++y)for(int x=0;x<400;++x) {
        if(before[y*400+x]==after[y*400+x])continue;
        assert(x>=bx && x<bx+28 && y>=by && y<by+12);
        ++differences;
    }
    assert(differences>0);
}
static unsigned transport;
static unsigned reader() { return transport; }
int main() {
    connection_status_set_reader(reader);
    for(int i=0;i<int(Page::Count);++i) {
        Frame before{},after{};Model m{};m.page=Page(i);
        transport=CONNECTION_BT_ON|CONNECTION_WEB_ON;
        render({&before,pixel,glyph},m);
        transport|=CONNECTION_BT_CONNECTED|CONNECTION_WEB_CONNECTED;
        render({&after,pixel,glyph},m);
        unsigned differences=0;
        for(int y=0;y<300;++y)for(int x=0;x<400;++x) {
            if(before[y*400+x]==after[y*400+x])continue;
            assert(x>=280 && x<356 && y>=16 && y<28);
            ++differences;
        }
        assert(differences>0);
    }
    transport=0;
    for(unsigned mode : {POWER_STATUS_LOW_FREQ, POWER_STATUS_LIGHT_READY,
                         POWER_STATUS_DEEP_PENDING, POWER_STATUS_OFF_PENDING}) {
        for(int i=0;i<int(Page::Count);++i) {
            Frame before{},after{};Model m{};m.page=Page(i);
            render({&before,pixel,glyph},m);

            render({&after,pixel,glyph},m);
            power_status_draw(POWER_STATUS_ECO|mode,240,16,pixel,&after);
            check(before,after,240,16);
        }
        Frame before{},after{};XiaozhiScreen m{};
        render_xiaozhi({&before,pixel,glyph},m);

        render_xiaozhi({&after,pixel,glyph},m);
        power_status_draw(POWER_STATUS_ECO|mode,70,9,pixel,&after);
        check(before,after,70,9);
    }
    puts("power status render tests passed (7 clock pages + Xiaozhi)");
}
