#include <assert.h>
#include <limits.h>
#include "pcm_fade.h"
int main(void){
    int16_t stereo[]={32767,-32768,32767,-32768,32767,-32768,32767,-32768};
    pcm_fade_out_stereo(stereo,4);
    assert(stereo[0]==32767 && stereo[1]==-32768);
    assert(stereo[2]>stereo[4] && stereo[4]>0);
    assert(stereo[3]<stereo[5] && stereo[5]<0);
    assert(stereo[6]==0 && stereo[7]==0);
    int16_t one[]={1234,-1234};pcm_fade_out_stereo(one,1);assert(!one[0]&&!one[1]);
    pcm_fade_out_stereo(NULL,0);
    assert(pcm_fade_frame_limit(44100)==882);
    assert(pcm_fade_frame_limit(8000)==160);
    assert(pcm_fade_frame_limit(96000)==1024);
    return 0;
}
