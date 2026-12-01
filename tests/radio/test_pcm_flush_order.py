#!/usr/bin/env python3
"""Execute the real consumer flush branch with deterministic ACK hooks."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "components/services/audio_player/audio_player.c").read_text()
loop = source.index("while (s_audio_out_running)")
start = source.index("if (s_pcm_flush_requested) {", loop)
end = source.index("\n        }", start) + len("\n        }")
branch = source[start:end]
assert branch.count("s_pcm_flush_requested = false;") == 1
branch = branch.replace("__sync_synchronize();", "barrier_hook();")
branch = branch.replace("s_pcm_flush_requested = false;", "ack_hook(&head, &tail, &primed);")
program = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdatomic.h>
static uint32_t s_ring_head = 80, s_ring_tail = 40;
static atomic_uint s_pcm_fade_request = 3, s_pcm_fade_ack;
static bool s_pcm_flush_requested = true, barrier_seen;
static void barrier_hook(void) {
    assert(s_ring_head == 0 && s_ring_tail == 0);
    assert(s_pcm_flush_requested);
    barrier_seen = true;
}
static void ack_hook(uint32_t *head, uint32_t *tail, bool *primed) {
    assert(barrier_seen);
    assert(s_ring_head == 0 && s_ring_tail == 0);
    assert(*head == 0 && *tail == 0 && *primed);
    s_pcm_flush_requested = false;
    /* New owner observes ACK and immediately publishes its first PCM block. */
    s_ring_head = 16;
}
int main(void) {
    uint32_t head = s_ring_head, tail = s_ring_tail;
    bool primed = false;
''' + branch + r'''
    assert(!s_pcm_flush_requested && s_ring_head == 16 && s_ring_tail == 0);
    assert(atomic_load(&s_pcm_fade_ack) == 3);
    puts("PCM flush: reset and barrier precede ACK; new owner PCM preserved PASS");
}
'''
with tempfile.TemporaryDirectory(prefix="lintos-pcm-flush-") as directory:
    test = Path(directory) / "flush.c"
    binary = Path(directory) / "flush"
    test.write_text(program)
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-function", str(test), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
