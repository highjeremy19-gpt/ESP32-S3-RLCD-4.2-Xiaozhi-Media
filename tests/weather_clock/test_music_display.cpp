#include "text_marquee.h"
#include <cassert>
#include <cstring>

static int width(const char *s) {
    int result=0;
    while (*s) {
        unsigned char c=*s;
        int n=c<128?1:c<224?2:c<240?3:4;
        s+=n;result+=n==1?8:16;
    }
    return result;
}

int main() {
    text_marquee_t state{};
    char out[128];
    text_marquee_reset(&state,100);
    assert(!text_marquee_tick(&state,"短歌",48,width,2000));
    text_marquee_window(&state,"短歌",48,width,out,sizeof(out));
    assert(!strcmp(out,"短歌"));
    text_marquee_reset(&state,100);
    assert(!text_marquee_tick(&state,"中文歌曲ABCD",48,width,1299));
    assert(text_marquee_tick(&state,"中文歌曲ABCD",48,width,1300));
    assert(state.offset==3);
    text_marquee_window(&state,"中文歌曲ABCD",48,width,out,sizeof(out));
    assert(!strcmp(out,"文歌曲"));
    assert(!text_marquee_tick(&state,"中文歌曲ABCD",48,width,1799));
    assert(text_marquee_tick(&state,"中文歌曲ABCD",48,width,1800));
    assert(text_marquee_tick(&state,"中文歌曲ABCD",48,width,2300));
    assert(!text_marquee_tick(&state,"中文歌曲ABCD",48,width,2800));
    text_marquee_window(&state,"中文歌曲ABCD",48,width,out,sizeof(out));
    assert(!strcmp(out,"曲ABCD"));
    assert(!text_marquee_tick(&state,"中文歌曲ABCD",48,width,3499));
    assert(text_marquee_tick(&state,"中文歌曲ABCD",48,width,3500));
    assert(state.offset==0);
    text_marquee_reset(&state,0xfffffff0u);
    assert(text_marquee_tick(&state,"123456",16,width,1184));
    text_marquee_reset(&state,0);
    text_marquee_window(&state,"中AB",8,width,out,sizeof(out));
    assert(out[0]=='\0');
}
