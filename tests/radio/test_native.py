"""Compile actual title selection helpers against copied service snapshots."""
from pathlib import Path
import subprocess, tempfile
ROOT=Path(__file__).resolve().parents[2]
def function(file, signature):
    text=(ROOT/file).read_text(encoding="utf-8")
    start=text.index(signature); body=text.index("{",start); depth=1; end=body+1
    while depth:
        depth+=(text[end]=="{")-(text[end]=="}");end+=1
    return text[start:end]
source=r'''#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include "radio_service.h"
#include "utf8_util.h"
enum { OS_PAGE_MAIN, OS_PAGE_RADIO, OS_PAGE_MP3_PLAYER };
static int page; static bool available=true, music;
static radio_snapshot_t snapshot;
static bool radio_service_get_snapshot_stub(radio_snapshot_t *out) { *out=snapshot;return available; }
#define radio_service_get_snapshot radio_service_get_snapshot_stub
static int sb_effective_page(void) { return page; }
static bool music_get_current_title_impl(char *out,size_t cap) { if(music)snprintf(out,cap,"Local song");return music; }
static bool (*music_get_current_title)(char *,size_t)=music_get_current_title_impl;
'''
source+=function("components/apps/pages/page_radio.c","bool radio_get_background_title(")
# Function-pointer nullable weak hook in production; both availability paths tested.
source=source.replace("bool radio_get_background_title(","bool radio_title_impl(")
source+="\nstatic bool (*radio_get_background_title)(char *,size_t)=radio_title_impl;\n"
source+=function("components/system/os/services/svc_statusbar.c","static bool svc_music_title(")
source+=r'''
int main(void) {
    char out[128]; strcpy(snapshot.station_name,"上海动感101");
    snapshot.state=RADIO_STATE_PLAYING;snapshot.requested=true;
    assert(svc_music_title(out,sizeof(out)) && !strcmp(out,"上海动感101"));
    page=OS_PAGE_RADIO;assert(!svc_music_title(out,sizeof(out)));
    page=OS_PAGE_MAIN;snapshot.requested=false;assert(!svc_music_title(out,sizeof(out)));
    snapshot.requested=true;snapshot.state=RADIO_STATE_ERROR;assert(!svc_music_title(out,sizeof(out)));
    snapshot.state=RADIO_STATE_BUFFERING;assert(svc_music_title(out,sizeof(out)));
    strcpy(snapshot.station_name,"中国之声");assert(svc_music_title(out,sizeof(out)) && !strcmp(out,"中国之声"));
    music=true;assert(svc_music_title(out,sizeof(out)) && !strcmp(out,"Local song"));
    page=OS_PAGE_MP3_PLAYER;assert(svc_music_title(out,sizeof(out)) && !strcmp(out,"中国之声"));
    music=false; available=false;assert(!svc_music_title(out,sizeof(out)));
    available=true;assert(radio_title_impl(out,2) && out[0]==0);
    assert(!radio_title_impl(NULL,0));
    puts("native background title: page ownership, stop/error, station changes, music priority and UTF-8 PASS");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    c=Path(tmp)/"test.c"; exe=Path(tmp)/"test";c.write_text(source,encoding="utf-8")
    subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror","-fsanitize=address,undefined",
        "-I"+str(ROOT/"tests/radio/service_fakes"),"-I"+str(ROOT/"components/services/radio"),
        "-I"+str(ROOT/"components/services/audio_focus"),"-I"+str(ROOT/"components/ui/fonts"),
        str(c),str(ROOT/"components/ui/fonts/utf8_util.c"),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
