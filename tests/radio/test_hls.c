#include "radio_hls.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int playlists, segments, waits, boundaries;
static bool cancelled;
static int segment_failures;
static char urls[8][1024];
static const char *lists[8];
static radio_stream_result_t fetch(const char *url,const radio_transport_callbacks_t *cb,
    void *ctx,char **text,char resolved[1024]) {
    (void)cb;(void)ctx;snprintf(resolved,1024,"%s",url);
    if(text){const char *s=lists[playlists++];*text=malloc(strlen(s)+1);strcpy(*text,s);}
    else {assert(segments<8);strcpy(urls[segments++],url);
        if(segment_failures>0){--segment_failures;return RADIO_STREAM_HTTP;}}
    return RADIO_STREAM_OK;
}
static bool wait_ms(unsigned ms,const radio_transport_callbacks_t *cb,void *ctx) {
    (void)cb;(void)ctx;assert(ms>=250&&ms<=15000);++waits;return !cancelled;
}
static bool boundary(void *ctx){(void)ctx;++boundaries;return true;}
static bool is_cancelled(void *ctx){(void)ctx;return cancelled;}
static void reset(void){playlists=segments=waits=boundaries=segment_failures=0;cancelled=false;}
int main(void) {
    radio_transport_callbacks_t cb={.cancelled=is_cancelled,.discontinuity=boundary};
    reset();lists[0]="#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=64000\nsub/list.m3u8\n";
    lists[1]="#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:12\n#EXT-X-TARGETDURATION:2\n#EXTINF:2,\n../a.ts?key=x\n#EXTINF:2,\n/b.ts\n";
    lists[2]="#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:13\n#EXTINF:2,\n/b.ts\n#EXT-X-DISCONTINUITY\n#EXTINF:2,\n//cdn.example/c.ts\n#EXT-X-ENDLIST\n";
    assert(radio_hls_run("https://example.org/r/master.m3u8",&cb,NULL,fetch,wait_ms)==RADIO_STREAM_OK);
    assert(playlists==3&&segments==3&&waits==0&&boundaries==1);
    assert(!strcmp(urls[0],"https://example.org/r/a.ts?key=x"));
    assert(!strcmp(urls[1],"https://example.org/b.ts"));
    assert(!strcmp(urls[2],"https://cdn.example/c.ts"));
    reset();lists[0]="#EXTM3U\n#EXT-X-KEY:METHOD=AES-128,URI=\"key\"\n#EXTINF:2,\na.ts\n";
    assert(radio_hls_run("https://x/list",&cb,NULL,fetch,wait_ms)==RADIO_STREAM_UNSUPPORTED&&segments==0);
    reset();lists[0]="#EXTM3U\n#EXT-X-MAP:URI=\"init.mp4\"\n#EXTINF:2,\na.m4s\n";
    assert(radio_hls_run("https://x/list",&cb,NULL,fetch,wait_ms)==RADIO_STREAM_UNSUPPORTED);
    reset();cancelled=true;
    assert(radio_hls_run("https://x/list",&cb,NULL,fetch,wait_ms)==RADIO_STREAM_CANCELLED&&playlists==0);
    reset();lists[0]="#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:7\n#EXTINF:1,\na.ts\n";
    lists[1]="#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:9\n#EXTINF:1,\nc.ts\n#EXT-X-ENDLIST\n";
    assert(radio_hls_run("https://x/list",&cb,NULL,fetch,wait_ms)==RADIO_STREAM_OK&&boundaries==1);
    reset();lists[0]="#EXTM3U\n#EXTINF:1,\nfile:///bad\n#EXT-X-ENDLIST\n";
    assert(radio_hls_run("https://x/list",&cb,NULL,fetch,wait_ms)==RADIO_STREAM_INVALID&&segments==0);
    reset();lists[0]="#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:1\n#EXTINF:1,\n?token=a\n";
    lists[1]=lists[0];
    lists[2]="#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:2\n#EXTINF:1,\n?token=b\n#EXT-X-ENDLIST\n";
    assert(radio_hls_run("https://x/path/list",&cb,NULL,fetch,wait_ms)==RADIO_STREAM_OK&&waits==1);
    assert(!strcmp(urls[0],"https://x/path/list?token=a")&&!strcmp(urls[1],"https://x/path/list?token=b"));
    reset();segment_failures=1;
    lists[0]="#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:5\n#EXTINF:1,\nexpired.ts\n";
    lists[1]="#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:6\n#EXTINF:1,\nnew.ts\n#EXT-X-ENDLIST\n";
    assert(radio_hls_run("https://x/list",&cb,NULL,fetch,wait_ms)==RADIO_STREAM_OK);
    assert(segments==2&&playlists==2&&boundaries==1&&!strcmp(urls[1],"https://x/new.ts"));
    reset();segment_failures=10;
    lists[0]="#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:1\n#EXTINF:1,\na.ts\n";
    lists[1]="#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:2\n#EXTINF:1,\nb.ts\n";
    lists[2]="#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:3\n#EXTINF:1,\nc.ts\n";
    assert(radio_hls_run("https://x/list",&cb,NULL,fetch,wait_ms)==RADIO_STREAM_HTTP);
    assert(segments==3&&playlists==3);
    reset();lists[0]="#EXTM3U\n#EXTINF:1,\nfile.ts?redirect=http://other/path\n#EXT-X-ENDLIST\n";
    assert(radio_hls_run("https://x/list",&cb,NULL,fetch,wait_ms)==RADIO_STREAM_OK);
    assert(!strcmp(urls[0],"https://x/file.ts?redirect=http://other/path"));
    puts("HLS master/relative URL/refresh/dedup/gap/discontinuity/encryption/cancel passed");
}
