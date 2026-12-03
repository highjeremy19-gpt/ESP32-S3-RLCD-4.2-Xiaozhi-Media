"""Exercise the production music state transitions with a fake audio device."""
from pathlib import Path
import subprocess
import tempfile
import re

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "components/apps/pages/page_mp3.c").read_text(encoding="utf-8")


def function(name, source=source):
    start = re.search(r"^(?:static )?(?:int|void|bool) " + name + r"\(", source, re.M).start()
    start = source.rfind("\n", 0, start) + 1
    brace = source.index("{", start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


prefix = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <atomic>
std::atomic<bool> s_music_playback_cancelled{false}, s_stop_requested{false}, s_interrupt_requested{false};
std::atomic<int> s_music_handoff_command{0};
enum audio_state_t { AUDIO_STATE_IDLE, AUDIO_STATE_PLAYING, AUDIO_STATE_PAUSED, AUDIO_STATE_STOPPED };
int state = AUDIO_STATE_STOPPED, progress = 0, played = -1, seeks = -1;
uint32_t generation = 1;
bool ended = false, running = false;
int s_count = 3, s_current = 0, s_sel = 0, s_pending_next = -1;
bool s_in_player = true, s_suspended_active = false, s_suspended_was_playing = false;
int s_suspended_idx = -1, s_suspended_progress = 0;
int s_deferred_play_idx = -1, s_deferred_seek = -1, s_pending_seek = -1;
uint32_t s_pending_seek_ready_ms = 0, s_music_playback_id = 1;
bool s_bg_track_changed = false, s_cmd_pending = false;
uint32_t s_sleep_end_ms = 0; int s_sleep_preset_idx = 0;
bool s_toast_pending = false; char s_toast_msg[96] = {0};
int s_cmd_lock = 0, s_cmd_done = 0;
struct music_track_t { char filename[128]; uint8_t directory; };
music_track_t files[3] = {{"a.mp3",0}, {"b.mp3",0}, {"c.mp3",0}};
music_track_t *s_tracks = files;
const char *s_mp3_dirs[] = {"/sdcard/mp3"};
#define MP3_DIR_COUNT 1
#define MP3_DIR "/sdcard/mp3"
#define TAG "test"
#define ESP_LOGD(...) ((void)0)
#define portENTER_CRITICAL(x) ((void)0)
#define portEXIT_CRITICAL(x) ((void)0)
void xSemaphoreGive(int) {}
uint32_t fake_ms = 1000;
uint32_t os_millis() { return fake_ms; }
audio_state_t audio_player_get_state() { return (audio_state_t)state; }
uint32_t audio_player_get_playback_id() { return generation; }
int audio_player_get_progress() { return progress; }
void audio_player_stop() { ++generation; ended = false; state = AUDIO_STATE_STOPPED; running = false; }
int audio_player_play(const char *path) {
    ++generation; played = path[strlen(path)-5] - 'a'; progress = 0;
    state = AUDIO_STATE_PLAYING; running = true; ended = false; return 0;
}
void audio_player_pause() { state = AUDIO_STATE_PAUSED; }
void audio_player_resume() { state = AUDIO_STATE_PLAYING; }
void audio_player_seek_to(int p) { seeks = p; }
bool audio_player_is_running() { return running; }
bool audio_player_track_ended() { bool e = ended; ended = false; return e; }
int mp3_next_index() { return (s_current + 1) % s_count; }
void mp3_set_playing_toast(int) {}
void mp3_save_last_track(const char *) {}
void mp3_apply_mcp_command() {}
bool radio_app_audio_acquire(int) { return true; }
void radio_app_audio_release(int) {}
bool radio_app_active() { return false; }
void radio_service_stop() {}
struct ui_ctx_t { bool needs_redraw; };
'''

names = ["mp3_play_at"]
for optional in ["mp3_owns_playback", "mp3_play_from_progress", "mp3_resume_at"]:
    if optional + "(" in source:
        names.append(optional)
names += ["music_suspend_for_xiaozhi", "music_resume_after_xiaozhi", "music_is_active_playback", "music_background_tick"]
body = "\n".join(function(name) for name in names)
if "void music_cancel_pending_playback(" in source:
    body += "\n" + function("music_cancel_pending_playback")
else:
    body += "\nvoid music_cancel_pending_playback() {}\n"

service = (ROOT / "components/apps/pages/weather_clock/xiaozhi_service.cpp").read_text(encoding="utf-8")
body += "\n" + function("xiaozhi_service_begin_music_command", service)
body += "\n" + function("xiaozhi_service_schedule_music_handoff", service)

# Exercise the real physical confirm-key branch, not a duplicate of its policy.
confirm = source.split("case OS_ACTION_CONFIRM:", 1)[1].split("case ", 1)[0]
body += "\nvoid confirm_key(ui_ctx_t *ctx) { do {" + confirm + "} while (false); }\n"
body += r'''
int main(int argc, char **argv) {
    assert(argc == 2);
    if (!strcmp(argv[1], "foreign_eof")) {
        ++generation; ended = true; // Another feature completed an MP3.
        music_background_tick();
        assert(played == -1);
        assert(ended); // Do not consume another owner's completion.
    } else if (!strcmp(argv[1], "foreign_pending")) {
        ++generation; s_pending_next = 1; s_pending_seek = 500;
        music_background_tick();
        assert(played == -1 && seeks == -1 && s_pending_next == -1 && s_pending_seek == -1);
    } else if (!strcmp(argv[1], "own_eof")) {
        ended = true;
        music_background_tick();
        assert(played == 1);
    } else if (!strcmp(argv[1], "cancel")) {
        s_deferred_play_idx = 2;
        music_cancel_pending_playback();
        music_resume_after_xiaozhi();
        assert(played == -1);
    } else if (!strcmp(argv[1], "cancel_preserves_previous")) {
        s_suspended_active = true; s_suspended_was_playing = true;
        s_suspended_idx = 0; s_suspended_progress = 310;
        s_deferred_play_idx = 2;
        music_cancel_pending_playback();
        music_resume_after_xiaozhi();
        fake_ms += 200; music_background_tick();
        assert(played == 0 && seeks == 310);
    } else if (!strcmp(argv[1], "cancel_during_command")) {
        xiaozhi_service_begin_music_command();
        s_music_playback_cancelled.store(true); // Confirm/exit while MCP waits for the main task.
        xiaozhi_service_schedule_music_handoff(true);
        assert(s_music_handoff_command.load() == -1);
        s_interrupt_requested.store(true);
        xiaozhi_service_begin_music_command();
        assert(s_music_playback_cancelled.load());
    } else if (!strcmp(argv[1], "manual_resume")) {
        state = AUDIO_STATE_PLAYING; running = true; progress = 420;
        music_suspend_for_xiaozhi();
        s_suspended_was_playing = false; // Voice pause keeps the saved position.
        music_resume_after_xiaozhi();
        assert(played == -1);
        ui_ctx_t ctx{};
        confirm_key(&ctx);
        fake_ms += 200;
        music_background_tick();
        assert(played == 0 && seeks == 420);
    } else if (!strcmp(argv[1], "voice_resume")) {
        state = AUDIO_STATE_PLAYING; running = true; progress = 610;
        music_suspend_for_xiaozhi();
        music_resume_after_xiaozhi();
        fake_ms += 200;
        music_background_tick();
        assert(played == 0 && seeks == 610);
    } else if (!strcmp(argv[1], "foreign_suspend")) {
        ++generation; state = AUDIO_STATE_PLAYING; running = true;
        s_pending_next = 1; // A queued transition from the previous music session.
        assert(!music_is_active_playback());
        music_suspend_for_xiaozhi();
        assert(!s_suspended_active && running);
    } else if (!strcmp(argv[1], "sleep_timer")) {
        state = AUDIO_STATE_PLAYING; running = true;
        s_sleep_end_ms = fake_ms + 500;
        music_background_tick();
        assert(state == AUDIO_STATE_PLAYING && s_sleep_end_ms != 0);
        fake_ms += 500;
        music_background_tick();
        assert(state == AUDIO_STATE_STOPPED && s_sleep_end_ms == 0 && s_toast_pending);
    }
}
'''

with tempfile.TemporaryDirectory(prefix="music-runtime-") as tmp:
    cpp = Path(tmp) / "test.cpp"
    exe = Path(tmp) / "test"
    cpp.write_text(prefix + body, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-g",
                    "-fsanitize=address,undefined", str(cpp), "-o", str(exe)], check=True)
    failed = []
    for case in ["foreign_eof", "foreign_pending", "own_eof", "cancel", "cancel_preserves_previous", "cancel_during_command", "manual_resume", "voice_resume", "foreign_suspend", "sleep_timer"]:
        result = subprocess.run([str(exe), case], capture_output=True, text=True)
        print(f"{case}: {'FAIL' if result.returncode else 'PASS'}")
        if result.returncode:
            failed.append(case)
            print(result.stderr)
    assert not failed, failed
