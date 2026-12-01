#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

static inline uint16_t wav_pcm_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static inline uint32_t wav_pcm_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Canonical 44-byte PCM16 WAV header; no extra chunks. */
static inline bool wav_pcm_raw_memory_valid(const void *data, size_t len) {
    if (!data || len < 44) return false;
    const uint8_t *h = (const uint8_t *)data;
    unsigned channels = wav_pcm_u16(h + 22), rate = wav_pcm_u32(h + 24), bytes = wav_pcm_u32(h + 40);
    return !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVEfmt ", 8) && !memcmp(h + 36, "data", 4) &&
        wav_pcm_u32(h + 16) == 16 && wav_pcm_u16(h + 20) == 1 &&
        (channels == 1 || channels == 2) && wav_pcm_u16(h + 34) == 16 &&
        wav_pcm_u16(h + 32) == channels * 2 && rate >= 8000 && rate <= 48000 &&
        bytes > 0 && bytes <= len - 44 && bytes % (channels * 2) == 0;
}

/* Canonical 60-byte Mono IMA ADPCM WAV header (fmt=20, fact=4, data). */
static inline bool wav_pcm_adpcm_memory_valid(const void *data, size_t len) {
    if (!data || len < 60) return false;
    const uint8_t *h = (const uint8_t *)data;
    unsigned fmt = wav_pcm_u16(h + 20), channels = wav_pcm_u16(h + 22);
    unsigned rate = wav_pcm_u32(h + 24), block_align = wav_pcm_u16(h + 32);
    unsigned bits = wav_pcm_u16(h + 34), cb_size = wav_pcm_u16(h + 36);
    unsigned spb = wav_pcm_u16(h + 38), total_samples = wav_pcm_u32(h + 48);
    unsigned data_bytes = wav_pcm_u32(h + 56);
    if (memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVEfmt ", 8) ||
        memcmp(h + 40, "fact", 4) || memcmp(h + 52, "data", 4)) return false;
    if (wav_pcm_u32(h + 16) != 20 || wav_pcm_u32(h + 44) != 4) return false;
    if (fmt != 0x0011 || channels != 1 || bits != 4 || cb_size != 2) return false;
    if (rate < 8000 || rate > 48000) return false;
    if (block_align < 8 || block_align > 512 || (block_align & 3u) != 0) return false;
    if (spb != (block_align - 4u) * 2u + 1u) return false;
    if (data_bytes == 0 || data_bytes > len - 60 || data_bytes % block_align != 0) return false;
    uint64_t max_samples = (uint64_t)(data_bytes / block_align) * (uint64_t)spb;
    return total_samples > 0 && (uint64_t)total_samples <= max_samples;
}

static inline bool wav_pcm_memory_valid(const void *data, size_t len) {
    return wav_pcm_raw_memory_valid(data, len) || wav_pcm_adpcm_memory_valid(data, len);
}

/* Buffer capacity must be >= frames*2 samples. Expand backwards in-place. */
static inline void wav_pcm_expand_mono(int16_t *samples, size_t frames) {
    while (frames) {
        --frames;
        int16_t sample = samples[frames];
        samples[frames * 2] = sample;
        samples[frames * 2 + 1] = sample;
    }
}

/* Decode one Mono IMA ADPCM block into interleaved stereo int16 samples.
 * out_stereo capacity must be >= max_frames * 2 int16 values. */
static inline size_t wav_pcm_decode_ima_block(const uint8_t *block, size_t block_len,
                                              int16_t *out_stereo, size_t max_frames) {
    static const int8_t kIndexTable[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
    static const int16_t kStepTable[89] = {
        7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
        34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
        157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
        598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878,
        2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
        6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818,
        18500, 20350, 22385, 24623, 27086, 29794, 32767
    };
    if (!block || block_len < 4 || !out_stereo || max_frames == 0) return 0;
    int32_t pred = (int16_t)wav_pcm_u16(block);
    int idx = block[2];
    if (idx > 88) idx = 88;
    size_t produced = 0;
    out_stereo[0] = (int16_t)pred;
    out_stereo[1] = (int16_t)pred;
    produced = 1;
    for (size_t i = 4; i < block_len && produced < max_frames; ++i) {
        uint8_t byte = block[i];
        for (int shift = 0; shift <= 4 && produced < max_frames; shift += 4) {
            uint8_t code = (byte >> shift) & 0x0Fu;
            int step = kStepTable[idx];
            int diff = step >> 3;
            if (code & 1u) diff += step >> 2;
            if (code & 2u) diff += step >> 1;
            if (code & 4u) diff += step;
            pred += (code & 8u) ? -diff : diff;
            if (pred > 32767) pred = 32767;
            else if (pred < -32768) pred = -32768;
            idx += kIndexTable[code & 7u];
            if (idx < 0) idx = 0;
            else if (idx > 88) idx = 88;
            out_stereo[produced * 2] = (int16_t)pred;
            out_stereo[produced * 2 + 1] = (int16_t)pred;
            ++produced;
        }
    }
    return produced;
}
