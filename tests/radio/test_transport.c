#include "radio_transport.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    assert(radio_transport_url_valid("https://example.org/live.mp3"));
    assert(radio_transport_url_valid("http://192.168.1.2:8000/live"));
    assert(!radio_transport_url_valid("file:///etc/passwd"));
    assert(!radio_transport_url_valid("http://user:secret@example.org/live"));
    assert(!radio_transport_url_valid("http://"));
    assert(!radio_transport_url_valid("https://example.org/\r\nx"));
    assert(radio_transport_probe("application/vnd.apple.mpegurl", NULL, 0) == RADIO_FORMAT_HLS);
    assert(radio_transport_probe("audio/mpeg", (const uint8_t *)"#EXTM3U", 7) == RADIO_FORMAT_HLS);
    assert(radio_transport_probe("audio/mpeg", (const uint8_t *)"<html>", 6) == RADIO_FORMAT_UNKNOWN);
    const uint8_t mp3[] = {0xff, 0xfb, 0x90, 0x64};
    const uint8_t aac[] = {0xff, 0xf1, 0x50, 0x80};
    assert(radio_transport_probe("application/octet-stream", mp3, sizeof(mp3)) == RADIO_FORMAT_MP3);
    assert(radio_transport_probe(NULL, aac, sizeof(aac)) == RADIO_FORMAT_AAC);
    assert(radio_transport_probe("audio/aacp; charset=binary", NULL, 0) == RADIO_FORMAT_AAC);
    uint8_t ts[564]={0};ts[0]=ts[188]=ts[376]=0x47;
    ts[80]=0xff;ts[81]=0xf1;ts[82]=0x50;ts[83]=0x80;
    assert(radio_transport_probe(NULL,ts,188)==RADIO_FORMAT_UNKNOWN);
    assert(radio_transport_probe(NULL,ts,sizeof(ts))==RADIO_FORMAT_TS);
    const uint8_t id3[] = {'I', 'D', '3', 4, 0, 0, 0, 0, 1, 0, 0xff, 0xf1, 0x50, 0x80};
    assert(radio_transport_probe("audio/mpeg", id3, sizeof(id3)) == RADIO_FORMAT_MP3);
    const uint8_t midframe_mp3[] = {0x12, 0xff, 0xf1, 0x50, 0x80, 0xff, 0xfb, 0x90, 0x64};
    assert(radio_transport_probe("audio/mpeg", midframe_mp3, sizeof(midframe_mp3)) == RADIO_FORMAT_MP3);
    const uint8_t midframe_lt[] = {'<', 0x80, 0xff, 0xfb, 0x90, 0x64};
    assert(radio_transport_probe("audio/mpeg", midframe_lt, sizeof(midframe_lt)) == RADIO_FORMAT_MP3);
    puts("radio transport URL/format policy tests passed");
    return 0;
}
