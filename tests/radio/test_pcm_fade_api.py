"""Execute the actual public fade-request implementation against a fake consumer.

The PCM curve is tested separately; this verifies ACK and timeout semantics,
without claiming to emulate I2S DMA or FreeRTOS SMP scheduling.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'components/services/audio_player/audio_player.c').read_text(encoding='utf-8-sig')
start = source.index('bool audio_player_fade_out_pcm(uint32_t timeout_ms)')
end = source.index('\n/* ===', start)
api = source[start:end]
program = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>
static atomic_uint s_pcm_fade_request,s_pcm_fade_ack;
static unsigned s_ring_head=24,s_ring_tail=0;
static bool s_pcm_output_busy;
static void *s_audio_out_task;
static bool lock_ok=true,consumer_ack;
static unsigned flushes,notifies;
static int64_t clock_us;
static bool ao_lock(void){return lock_ok;}
static void ao_unlock(void){}
static int64_t esp_timer_get_time(void){return clock_us;}
static void xTaskNotifyGive(void *task){assert(task);++notifies;}
static void audio_player_flush_pcm(void){++flushes;}
static void vTaskDelay(unsigned ticks){
    clock_us+=ticks*1000;
    if(consumer_ack){s_ring_head=s_ring_tail=0;s_pcm_output_busy=false;
        atomic_store(&s_pcm_fade_ack,atomic_load(&s_pcm_fade_request));}
}
''' + api + r'''
int main(void){
    assert(audio_player_fade_out_pcm(0));
    assert(s_ring_head==0 && s_ring_tail==0 && !notifies && !flushes);
    s_audio_out_task=(void*)1;s_ring_head=24;s_pcm_output_busy=true;consumer_ack=true;
    assert(audio_player_fade_out_pcm(20));
    assert(notifies==1 && !s_pcm_output_busy && !s_ring_head && !flushes);
    consumer_ack=false;s_ring_head=24;s_pcm_output_busy=true;clock_us=0;
    assert(!audio_player_fade_out_pcm(3));assert(clock_us==3000 && flushes==1);
    assert(s_ring_head==24 && s_pcm_output_busy); /* timeout does not fake drain */
    consumer_ack=true;assert(audio_player_fade_out_pcm(10));
    assert(!s_ring_head && !s_pcm_output_busy);
    lock_ok=false;assert(!audio_player_fade_out_pcm(10));assert(flushes==2);
    return 0;
}
'''
with tempfile.TemporaryDirectory() as folder:
    src = Path(folder) / 'fade_api.c'
    exe = Path(folder) / 'fade_api'
    src.write_text(program)
    subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('PCM fade API: no consumer, consumer ACK, timeout retains busy, retry, lock failure PASS')
