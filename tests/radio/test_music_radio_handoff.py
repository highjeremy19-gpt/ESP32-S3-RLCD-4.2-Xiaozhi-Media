"""Explicit voice music requests must override a suspended radio intention."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
text = (ROOT / "components/apps/pages/page_mp3.c").read_text(encoding="utf-8")

def function(signature):
    start = text.index(signature)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]

source = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
static int s_deferred_play_idx=-1,s_deferred_seek=-1,s_count=3;
static bool s_suspended_active,s_suspended_was_playing,s_bg_track_changed;
static int s_suspended_idx,s_suspended_progress,s_sel,s_current;
static bool radio_active;
static int radio_stops,plays,releases,played_index,played_seek;
static char order[16];static size_t used;
static bool radio_app_active(void) { return radio_active; }
static void radio_app_audio_release(unsigned owner) { assert(owner==1);++releases; }
static void radio_service_stop(void) { ++radio_stops;radio_active=false;order[used++]='R'; }
static void audio_player_stop(void) { order[used++]='A'; }
static int mp3_play_from_progress(int index,int seek) { assert(!radio_active);++plays;played_index=index;played_seek=seek;s_current=index;order[used++]='P';return 0; }
static void mp3_set_playing_toast(int index) { assert(index==played_index); }
'''
source += function("void music_resume_after_xiaozhi(")
source += function("void music_cancel_pending_playback(")
source += r'''
static void reset(void) {
    s_deferred_play_idx=s_deferred_seek=-1;s_suspended_active=s_suspended_was_playing=true;
    s_suspended_idx=0;s_suspended_progress=200;radio_active=true;
    radio_stops=plays=releases=0;used=0;memset(order,0,sizeof(order));s_bg_track_changed=false;
}
int main(void) {
    (void)radio_service_stop;
    reset();s_deferred_play_idx=2;s_deferred_seek=410;music_resume_after_xiaozhi();
    assert(plays==1 && played_index==2 && played_seek==410 && radio_stops==1);
    assert(!strcmp(order,"RAP") && !radio_active && s_deferred_play_idx==-1);
    assert(!s_suspended_active && !s_suspended_was_playing && s_bg_track_changed);
    reset();music_resume_after_xiaozhi();
    assert(!plays && !radio_stops && radio_active && releases==1);
    reset();radio_active=false;music_resume_after_xiaozhi();
    assert(plays==1 && played_index==0 && played_seek==200 && !radio_stops);
    reset();s_deferred_play_idx=99;music_resume_after_xiaozhi();
    assert(!plays && !radio_stops && radio_active);
    reset();s_deferred_play_idx=2;music_cancel_pending_playback();music_resume_after_xiaozhi();
    assert(!plays && !radio_stops && radio_active);
    reset();radio_active=false;s_deferred_play_idx=1;s_deferred_seek=0;music_resume_after_xiaozhi();
    assert(plays==1 && played_index==1 && played_seek==0 && !radio_stops);
    puts("voice music/radio: explicit request overrides radio; automatic/cancelled requests preserve radio PASS");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src, exe = Path(tmp) / "test.c", Path(tmp) / "test"
    src.write_text(source, encoding="utf-8")
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                    str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
