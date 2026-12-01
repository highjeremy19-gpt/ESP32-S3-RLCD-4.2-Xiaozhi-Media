"""Run production voice lifecycle transitions with RTOS/audio adapters."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SERVICE = (ROOT / 'components/apps/pages/weather_clock/xiaozhi_service.cpp').read_text(encoding='utf-8')
PAGE = (ROOT / 'components/apps/pages/home_desktop.cpp').read_text(encoding='utf-8')

def function(source, signature):
    start = source.index(signature)
    pos = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[pos] == '{') - (source[pos] == '}')
        pos += 1
    return source[start:pos]

prefix = r'''
#include <atomic>
#include <cassert>
#include <cstdint>
std::atomic<bool> s_page_active{true},s_task_running{true},s_wake_triggered{true};
std::atomic<bool> s_stop_requested{false},s_conversation_requested{true};
std::atomic<bool> s_listen_shortcut_pending{false},s_music_playback_cancelled{false};
std::atomic<bool> s_pomodoro_navigation_ready{true},s_wake_standby_pending{false};
std::atomic<int> s_pomodoro_navigation_command{1},s_music_handoff_command{1};
std::atomic<bool> s_interrupt_requested{false},s_exit_app_requested{true};
bool s_menu_paused=false,wake=false,mic=true;
int listen_requests=0;
void xiaozhi_service_request_listen(){++listen_requests;s_listen_shortcut_pending=true;}
uint64_t s_radio_voice_focus=7;
int stops=0,cancels=0;
bool s_resume_audio_pending=true;
int resumes=0,releases=0;
constexpr int AUDIO_FOCUS_VOICE=1;
void radio_service_focus_release(int,uint64_t){++releases;}
void music_resume_after_xiaozhi(){++resumes;}
bool xiaozhi_voice_wake_active(){return wake;}
bool audio_player_mic_active(){return mic;}
void xiaozhi_voice_stop(){++stops;wake=false;mic=false;}
void music_cancel_pending_playback(){++cancels;}
'''
transitions = '\n'.join(function(SERVICE, name) for name in (
    'bool xiaozhi_service_quiescent()', 'void xiaozhi_service_pause_menu(',
    'void xiaozhi_service_interrupt_to_listen()'))
transitions += '\nvoid cleanup(bool inactive_stopped) {' + function(
    SERVICE, 'if (inactive_stopped && s_resume_audio_pending)') + '}\n'
test = r'''
int main(){
 assert(!xiaozhi_service_quiescent());
 xiaozhi_service_interrupt_to_listen();
 assert(!s_stop_requested && s_conversation_requested && !s_listen_shortcut_pending);
 assert(s_interrupt_requested && !s_exit_app_requested && !s_wake_triggered);
 s_stop_requested=true;xiaozhi_service_interrupt_to_listen();
 assert(s_listen_shortcut_pending && listen_requests==1);
 assert(s_music_playback_cancelled && cancels==2 && s_music_handoff_command==-1);
 assert(s_pomodoro_navigation_command==-1 && !s_pomodoro_navigation_ready);
 xiaozhi_service_pause_menu(true);
 assert(s_menu_paused && !s_listen_shortcut_pending && stops==0); // Worker owns capture until it exits.
 xiaozhi_service_interrupt_to_listen();assert(cancels==2);
 s_task_running=false;xiaozhi_service_pause_menu(false);
 assert(s_wake_standby_pending);
 xiaozhi_service_pause_menu(true);assert(stops==1 && !mic);
 assert(!xiaozhi_service_quiescent()); // Focus must be returned before unlocking.
 s_radio_voice_focus=0;assert(xiaozhi_service_quiescent());
 s_radio_voice_focus=7;
 cleanup(false);assert(s_radio_voice_focus==7 && resumes==0 && releases==0);
 cleanup(true);assert(s_radio_voice_focus==0 && resumes==1 && releases==1);
 cleanup(true);assert(resumes==1 && releases==1); // Recovery happens once.
 s_page_active=false;s_menu_paused=false;
 xiaozhi_service_interrupt_to_listen();assert(cancels==2);
}
'''
assert 's_resume_audio_pending = false;' in SERVICE
assert 'if (s_menu_paused) return; // Menus must not restart' in SERVICE
assert 's_closing && xiaozhi_service_quiescent()' in PAGE
assert 'os_register(&' not in PAGE
assert not (ROOT / 'components/apps/pages/page_xiaozhi.cpp').exists()
with tempfile.TemporaryDirectory(prefix='home-lifecycle-') as folder:
    path = Path(folder) / 'test.cpp'
    path.write_text(prefix + transitions + test, encoding='utf-8')
    binary = Path(folder) / 'test'
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', str(path), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print('Home voice: interrupt/menu/capture ownership/focus teardown passed')
