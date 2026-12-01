"""Compile actual timer/controller functions with host RTOS/audio adapters."""
from pathlib import Path
import os
import subprocess
import tempfile

source = Path("components/apps/pages/page_pomodoro.c").read_text()
def function(name):
    start = source.index(name + "(")
    start = source.rfind("\n", 0, start) + 1
    opening = source.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]

adapters = r'''
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <thread>
#include <atomic>
struct Semaphore { std::mutex mutex; std::condition_variable cv; int count=0; };
using SemaphoreHandle_t = Semaphore*;
using portMUX_TYPE = std::mutex;
#define portMUX_INITIALIZER_UNLOCKED {}
#define portENTER_CRITICAL(p) (p)->lock()
#define portEXIT_CRITICAL(p) (p)->unlock()
#define pdTRUE true
#define pdMS_TO_TICKS(n) (n)
#define portMAX_DELAY 10000
#define ESP_LOGI(...) ((void)0)
bool xSemaphoreTake(Semaphore *s, int ms) {
    std::unique_lock<std::mutex> lock(s->mutex);
    if (!s->cv.wait_for(lock, std::chrono::milliseconds(ms), [&]{return s->count>0;})) return false;
    --s->count; return true;
}
void xSemaphoreGive(Semaphore *s) {
    { std::lock_guard<std::mutex> lock(s->mutex); ++s->count; }
    s->cv.notify_one();
}
uint32_t now_ms=1;
uint32_t os_millis() { return now_ms; }
bool muted=false, drained=true, notification=false, feed_blocked=false;
int volume=50, VIB_PAT_SUCCESS=0;
bool audio_player_is_muted() { return muted; }
int audio_player_get_volume() { return volume; }
bool audio_player_pcm_drained() { return drained; }
void audio_player_flush_pcm();
void os_notify_sound_flush() { audio_player_flush_pcm(); }
void os_notify_vibrate(const int*) {}
bool xiaozhi_prepare_notification(bool active) { notification=active; return true; }
size_t os_notify_sound_feed(const int16_t*,size_t n,int) { return feed_blocked?0:n; }
volatile uint32_t s_ring_head=0, s_ring_tail=0;
volatile bool s_pcm_output_busy=false, s_pcm_flush_requested=false;
using std::atomic_load;
using std::atomic_store;
std::atomic<uint32_t> s_pcm_fade_ack{0}, s_pcm_fade_request{0};
void *s_audio_out_task=nullptr;
bool lock_available=true;
bool ao_lock() { return lock_available; }
void ao_unlock() {}
void xTaskNotifyGive(void*) {}
int navigation_command=0;
void xiaozhi_service_schedule_pomodoro(bool open) { navigation_command=open?1:-1; }
'''
constants = source[source.index('#define POMO_STEP_MIN'):source.index('/* ---- NVS')]
functions = '\n'.join(function(name) for name in [
    'ring_start', 'ring_update', 'pomo_start', 'pomo_stop', 'pomo_tick',
    'pomodoro_control', 'pomodoro_background_tick'])
source = Path('components/services/audio_player/audio_player.c').read_text()
audio_functions = '#define PCM_RING_PRIME_FRAMES 8192\n' + '\n'.join(function(name) for name in
    ['pcm_ready_to_start', 'audio_player_pcm_drained', 'audio_player_flush_pcm'])
source = Path('components/apps/pages/home_desktop.cpp').read_text()
callback_function = function('mcp_pomodoro')
# The real drain function is used by the timer. `drained` below can emulate a queued chunk.
adapters = adapters.replace('bool audio_player_pcm_drained() { return drained; }',
                            'bool audio_player_pcm_drained();')
tests = r'''
int main() {
    uint32_t prime_wait=0;
    assert(!pcm_ready_to_start(960,100,&prime_wait));
    assert(!pcm_ready_to_start(960,219,&prime_wait));
    assert(pcm_ready_to_start(960,220,&prime_wait));
    prime_wait=0; assert(pcm_ready_to_start(8192,100,&prime_wait));
    assert(audio_player_pcm_drained());
    s_pcm_output_busy=true; assert(!audio_player_pcm_drained());
    s_pcm_output_busy=false; s_ring_head=4; assert(!audio_player_pcm_drained());
    audio_player_flush_pcm(); assert(audio_player_pcm_drained());
    lock_available=false;
    audio_player_flush_pcm(); assert(!audio_player_pcm_drained());
    lock_available=true;
    assert(audio_player_pcm_drained()); // Retry after concurrent stop removed the consumer.
    Semaphore mutex, done;
    mutex.count=1;
    s_command_mutex=&mutex; s_command_done=&done;
    auto command = [&](const char *action, uint32_t seconds) {
        bool ok=false;
        navigation_command=0;
        std::thread worker([&]{ char reply[192]; ok=mcp_pomodoro(nullptr,action,seconds,reply,sizeof(reply)); });
        for (;;) {
            bool pending;
            { std::lock_guard<std::mutex> lock(s_command_lock); pending=s_command_pending; }
            if (pending) break;
            std::this_thread::yield();
        }
        pomodoro_background_tick();
        worker.join(); assert(ok);
        assert(navigation_command==(!std::strcmp(action,"start")?1:!std::strcmp(action,"cancel")?-1:0));
    };
    command("start",60);
    assert(s_active && s_work && s_total_ms==60000);
    now_ms+=30000;
    command("status",0);
    assert(std::strstr(s_command_reply,"30000")==nullptr);
    assert(std::strstr(s_command_reply,"30}"));
    // Timer expires without ever entering its page; muted alerts release voice ownership.
    muted=true; now_ms+=30001;
    pomodoro_background_tick();
    assert(s_active && !s_work && !s_ring && !notification);
    muted=false;
    command("cancel",0);
    assert(!s_active);
    // Feed failure must not permanently disable voice.
    command("start",1); feed_blocked=true; now_ms+=1001;
    pomodoro_background_tick(); assert(s_ring && notification);
    now_ms+=20001; pomodoro_background_tick();
    assert(!s_ring && !notification);
    command("cancel",0);
    char reply[192];
    navigation_command=0;
    assert(!mcp_pomodoro(nullptr,"start",1,reply,sizeof(reply))); // No main tick => timeout.
    assert(navigation_command==0); // Failed settings must never navigate.
    pomodoro_background_tick(); assert(!s_active); // Timed-out request cannot run later.
    // Deadline subtraction remains correct across the 32-bit millisecond wrap.
    now_ms=UINT32_MAX-500;
    command("start",1); now_ms+=1001;
    pomodoro_background_tick(); assert(!s_work);
    pomo_start(); assert(s_work && s_active);
}
'''
out = Path(tempfile.gettempdir()) / 'lintos-weather-tests'
out.mkdir(exist_ok=True)
cpp = out / 'test_pomodoro.cpp'
cpp.write_text('\n'.join([adapters, audio_functions, constants, functions, callback_function, tests]))
subprocess.run(['g++', '-std=c++17', '-pthread', '-Wall', '-Wextra', '-Werror',
                '-Wno-unused-variable', '-fsanitize=address,undefined', str(cpp), '-o', str(out/'test_pomodoro')], check=True)
subprocess.run([str(out/'test_pomodoro')], check=True)
print('pomodoro background/controller host tests passed')
