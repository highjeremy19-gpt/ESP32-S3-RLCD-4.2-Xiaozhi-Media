"""Run the production microphone stop path with instrumented I2S channels."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "components/services/audio_player/audio_player.c").read_text(encoding="utf-8")
start = source.index("void audio_player_mic_stop(void)")
opening = source.index("{", start)
end, depth = opening + 1, 1
while depth:
    depth += (source[end] == "{") - (source[end] == "}")
    end += 1

code = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#define portMAX_DELAY 0
#define ESP_LOGI(...) ((void)0)
static bool s_mic_active, s_amp_on, playing, tx, rx;
static int s_i2s_mutex = 1, locked, adc_stops, tx_stops, rx_stops;
static int xSemaphoreTake(int m, int ticks) {
    (void)ticks; assert(m && !locked); locked = 1; return 1;
}
static void xSemaphoreGive(int m) { assert(m && locked); locked = 0; }
static void es7210_deinit(void) { ++adc_stops; }
bool audio_player_any_playing(void) { return playing; }
static void i2s_rx_disable(void) { assert(locked); rx = false; ++rx_stops; }
void i2s_tx_disable(void) { assert(locked); tx = false; ++tx_stops; }
''' + source[start:end] + r'''
int main(void) {
    /* Standby microphone needs TX clocks, even though the speaker is idle. */
    for (int i = 0; i < 100; ++i) {
        s_mic_active = tx = rx = true;
        s_amp_on = playing = false;
        audio_player_mic_stop();
        assert(!s_mic_active && !tx && !rx && !locked);
        audio_player_mic_stop(); /* Idempotent after shutdown. */
    }
    assert(adc_stops == 100 && tx_stops == 100 && rx_stops == 100);
    /* PCM output and a starting file player still own the shared TX clock. */
    s_mic_active = tx = rx = s_amp_on = true;
    audio_player_mic_stop(); assert(tx && !rx && !s_mic_active);
    s_amp_on = false; playing = true; s_mic_active = rx = true;
    audio_player_mic_stop(); assert(tx && !rx && !s_mic_active);
    puts("microphone idle TX release and playback preservation: PASS");
}
'''
with tempfile.TemporaryDirectory(prefix="mic-power-") as tmp:
    c = Path(tmp) / "test.c"
    binary = Path(tmp) / "test"
    c.write_text(code, encoding="utf-8")
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", str(c), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
