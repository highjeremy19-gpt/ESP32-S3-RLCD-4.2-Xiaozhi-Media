#include "weather_chime.h"
#include "wav_pcm.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

static void put_u16(uint8_t *p, uint16_t v) { p[0] = v & 0xffu; p[1] = (v >> 8) & 0xffu; }
static void put_u32(uint8_t *p, uint32_t v) {
    p[0] = v & 0xffu; p[1] = (v >> 8) & 0xffu; p[2] = (v >> 16) & 0xffu; p[3] = (v >> 24) & 0xffu;
}

int main() {
    weather_clock::ChimeClock clock;
    constexpr int64_t hour = 1800000000; // divisible by 3600
    assert(!clock.due(hour - 1, true, true));     // entering does not ring
    assert(clock.due(hour, true, true));          // top of hour rings
    assert(!clock.due(hour + 1, true, true));     // no duplicate
    assert(clock.due(hour + 3600, true, true));   // current hour window, even after a delayed poll
    assert(!clock.due(hour - 1, true, true));     // backwards correction
    assert(!clock.due(hour + 5, true, true));     // outside the original 2-second window
    assert(!clock.due(hour + 6, true, true));     // no duplicate after delayed tick
    assert(!clock.due(hour, false, true));
    assert(!clock.due(hour - 1, true, false));
    assert(!clock.due(hour, true, false));

    // Fixed Beijing-time window includes 07:00 and 22:00 only.
    constexpr int64_t day = 1800057600; // UTC midnight, divisible by 86400.
    static_assert(day % 86400 == 0);
    for (int local_hour : {6, 7, 22, 23}) {
        weather_clock::ChimeClock window;
        assert(window.due(day + (local_hour - 8) * 3600, true, true) ==
               (local_hour >= 7 && local_hour <= 22));
    }

    int16_t pcm[6] = {-32768, 123, 32767, 0, 0, 0};
    wav_pcm_expand_mono(pcm, 3);
    assert(pcm[0] == -32768 && pcm[1] == -32768);
    assert(pcm[2] == 123 && pcm[3] == 123);
    assert(pcm[4] == 32767 && pcm[5] == 32767);

    // Canonical PCM16 WAV validation
    uint8_t wav[48]{};
    std::memcpy(wav, "RIFF", 4); std::memcpy(wav + 8, "WAVEfmt ", 8); std::memcpy(wav + 36, "data", 4);
    put_u32(wav + 16, 16); put_u16(wav + 20, 1); put_u16(wav + 22, 1);
    put_u32(wav + 24, 24000); put_u16(wav + 32, 2); put_u16(wav + 34, 16); put_u32(wav + 40, 4);
    assert(wav_pcm_memory_valid(wav, sizeof(wav)));
    assert(!wav_pcm_memory_valid(wav, 47));
    wav[34] = 8; assert(!wav_pcm_memory_valid(wav, sizeof(wav)));

    // Canonical Mono IMA ADPCM WAV validation & decoding (block_align=256, spb=505)
    std::vector<uint8_t> adpcm(60 + 256, 0);
    std::memcpy(adpcm.data(), "RIFF", 4);
    put_u32(adpcm.data() + 4, 52 + 256);
    std::memcpy(adpcm.data() + 8, "WAVEfmt ", 8);
    put_u32(adpcm.data() + 16, 20);
    put_u16(adpcm.data() + 20, 0x0011);
    put_u16(adpcm.data() + 22, 1);
    put_u32(adpcm.data() + 24, 24000);
    put_u16(adpcm.data() + 32, 256);
    put_u16(adpcm.data() + 34, 4);
    put_u16(adpcm.data() + 36, 2);
    put_u16(adpcm.data() + 38, 505);
    std::memcpy(adpcm.data() + 40, "fact", 4);
    put_u32(adpcm.data() + 44, 4);
    put_u32(adpcm.data() + 48, 3);
    std::memcpy(adpcm.data() + 52, "data", 4);
    put_u32(adpcm.data() + 56, 256);
    // Block header: predictor = 1000, step_index = 10 (step = 19)
    put_u16(adpcm.data() + 60, 1000);
    adpcm[62] = 10;
    // First byte of nibbles: low=4 (+step + step>>3 = +21 -> 1021), high=12 (-(step + step>>3))
    adpcm[64] = 0xC4;
    assert(wav_pcm_adpcm_memory_valid(adpcm.data(), adpcm.size()));
    assert(wav_pcm_memory_valid(adpcm.data(), adpcm.size()));
    assert(!wav_pcm_memory_valid(adpcm.data(), adpcm.size() - 1));

    int16_t stereo[6]{};
    size_t decoded = wav_pcm_decode_ima_block(adpcm.data() + 60, 256, stereo, 3);
    assert(decoded == 3);
    assert(stereo[0] == 1000 && stereo[1] == 1000);
    assert(stereo[2] == 1021 && stereo[3] == 1021);
    assert(stereo[4] == stereo[5] && stereo[4] < 1021);

    // Invalid ADPCM: total_samples > max_samples
    put_u32(adpcm.data() + 48, 506);
    assert(!wav_pcm_adpcm_memory_valid(adpcm.data(), adpcm.size()));

    // Verify all 4 packed sound assets decode cleanly with zero out-of-bounds
    const char *files[] = {
        "components/apps/pages/weather_clock/sounds/hourly_chime.wav",
        "components/apps/pages/weather_clock/sounds/chime_1.wav",
        "components/apps/pages/weather_clock/sounds/chime_2.wav",
        "components/apps/pages/weather_clock/sounds/chime_3.wav",
    };
    for (const char *path : files) {
        std::FILE *f = std::fopen(path, "rb");
        assert(f != nullptr);
        std::fseek(f, 0, SEEK_END);
        long sz = std::ftell(f);
        assert(sz > 60);
        std::fseek(f, 0, SEEK_SET);
        std::vector<uint8_t> data(static_cast<size_t>(sz));
        assert(std::fread(data.data(), 1, data.size(), f) == data.size());
        std::fclose(f);
        assert(wav_pcm_adpcm_memory_valid(data.data(), data.size()));
        uint16_t ba = wav_pcm_u16(data.data() + 32);
        uint16_t spb = wav_pcm_u16(data.data() + 38);
        uint32_t total = wav_pcm_u32(data.data() + 48);
        uint32_t dlen = wav_pcm_u32(data.data() + 56);
        std::vector<int16_t> out(spb * 2u);
        uint32_t left = total;
        size_t pos = 60, end = 60u + dlen;
        while (left > 0 && pos + ba <= end) {
            size_t want = left < spb ? left : spb;
            size_t got = wav_pcm_decode_ima_block(data.data() + pos, ba, out.data(), want);
            assert(got == want);
            pos += ba;
            left -= static_cast<uint32_t>(got);
        }
        assert(left == 0);
    }
}
