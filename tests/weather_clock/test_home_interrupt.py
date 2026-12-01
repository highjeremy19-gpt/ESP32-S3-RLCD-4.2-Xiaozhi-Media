"""Exercise the worker's actual KEY restart block in each live conversation state."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT/'components/apps/pages/weather_clock/xiaozhi_service.cpp').read_text(encoding='utf-8')
start = source.index('if (s_interrupt_requested.exchange(false)) {')
pos = source.index('{', start)+1
depth = 1
while depth:
    depth += (source[pos] == '{') - (source[pos] == '}')
    pos += 1
block = source[start:pos]
prefix = r'''
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <cstdint>
enum class XiaozhiState { Listening };
std::atomic<bool> s_interrupt_requested{true};
int aborts=0,listens=0,flushes=0,resets=0,streaming=0,reads=0;
bool send_ok=true;
void xiaozhi_format_abort(char *out,size_t,const char*,const char*){std::strcpy(out,"abort");}
void xiaozhi_format_listen_start(char *out,size_t,const char*){std::strcpy(out,"listen:start");}
bool ws_send_text(int,const char *text){if(!std::strcmp(text,"abort"))++aborts;else ++listens;return send_ok;}
void audio_player_flush_pcm(){++flushes;}
int esp_opus_dec_reset(int){++resets;return 0;}
void xiaozhi_voice_set_streaming(bool v){assert(v);++streaming;}
int audio_player_mic_read(int*,int,int){++reads;return 0;}
void set_snapshot(XiaozhiState,const char*,const char*){}
template<typename... T> void log(T...){}
#define ESP_LOGI(...) log(__VA_ARGS__)
const char *kTag="test";
void scenario(bool speaking,bool processed,bool ok){
 bool server_speaking=speaking,tts_stop_pending=speaking,discard_tts_audio=false;
 bool user_text_hold_set=true,empty_reply_continuation_pending=true;
 bool turn_user_text_received=true,turn_assistant_text_received=true,turn_assistant_audio_received=true;
 bool exit_after_reply_requested=true,exit_reply_started=true;
 bool use_processed_voice=processed;
 uint32_t tts_stop_ms=1,user_text_hold_until_ms=1,last_activity_ms=0,now_ms=1234;
 size_t mic_filled=100;
 char pending_assistant_text[32]="old reply",ctrl_msg[32],session_id[32]="session";
 struct Buffers {int mic_stereo[256];} storage,*buf=&storage;
 int ws=1,dec=1;
 s_interrupt_requested=true;send_ok=ok;
 for(int tick=0;tick<2;++tick){
'''
test = r'''
 }
 assert(!server_speaking && !tts_stop_pending && discard_tts_audio);
 assert(!user_text_hold_set && !empty_reply_continuation_pending);
 assert(!turn_user_text_received && !turn_assistant_text_received && !turn_assistant_audio_received);
 assert(!exit_after_reply_requested && !exit_reply_started);
 assert(tts_stop_ms==0 && user_text_hold_until_ms==0 && mic_filled==0 && pending_assistant_text[0]=='\0');
 assert(last_activity_ms==1234);
}
int main(){
 scenario(false,true,true); // KEY during silent listening must send a fresh listen:start.
 scenario(true,true,true); // Speaking uses the same session and clears pending farewell.
 scenario(false,false,true); // Direct capture follows the same behavior.
 scenario(true,false,false); // Network failure must leave the loop, not publish stale text.
 assert(aborts==4 && listens==4 && flushes==4 && resets==4 && streaming==2 && reads==2);
}
'''
with tempfile.TemporaryDirectory(prefix='home-interrupt-') as folder:
    path = Path(folder)/'test.cpp'
    path.write_text(prefix+block+test, encoding='utf-8')
    binary = Path(folder)/'test'
    subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror',
                    '-fsanitize=address,undefined',str(path),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
print('KEY live-session restart: listening/speaking/direct capture/network failure passed')
