"""Extract CodecPort slots (24kHz, signed LE16) and encode to Mono IMA ADPCM WAV."""
from pathlib import Path
import argparse
import hashlib
import json
import math
import struct

INDEX_TABLE = (-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8)
STEP_TABLE = (
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
    34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
    157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
    598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878,
    2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
    6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818,
    18500, 20350, 22385, 24623, 27086, 29794, 32767,
)
BLOCK_ALIGN = 256
SAMPLES_PER_BLOCK = (BLOCK_ALIGN - 4) * 2 + 1  # 505


def encode_ima_adpcm_wav(samples: tuple[int, ...], sample_rate: int = 24000) -> tuple[bytes, float]:
    n = len(samples)
    assert n > 0
    blocks = bytearray()
    decoded: list[int] = []
    step_index = 0
    for start in range(0, n, SAMPLES_PER_BLOCK):
        chunk = samples[start:start + SAMPLES_PER_BLOCK]
        predictor = chunk[0]
        blocks.extend(struct.pack("<hBB", predictor, step_index, 0))
        decoded.append(predictor)
        nibbles: list[int] = []
        for s in chunk[1:]:
            step = STEP_TABLE[step_index]
            diff = s - predictor
            code = 8 if diff < 0 else 0
            if diff < 0:
                diff = -diff
            delta = step >> 3
            if diff >= step:
                code |= 4
                diff -= step
                delta += step
            step >>= 1
            if diff >= step:
                code |= 2
                diff -= step
                delta += step
            step >>= 1
            if diff >= step:
                code |= 1
                delta += step
            predictor += -delta if (code & 8) else delta
            if predictor > 32767:
                predictor = 32767
            elif predictor < -32768:
                predictor = -32768
            step_index += INDEX_TABLE[code]
            if step_index < 0:
                step_index = 0
            elif step_index > 88:
                step_index = 88
            nibbles.append(code)
            decoded.append(predictor)
        # Pad incomplete final block to full BLOCK_ALIGN bytes
        while len(nibbles) < SAMPLES_PER_BLOCK - 1:
            nibbles.append(0)
        for i in range(0, len(nibbles), 2):
            blocks.append(nibbles[i] | (nibbles[i + 1] << 4))
    assert len(decoded) == n
    assert len(blocks) % BLOCK_ALIGN == 0
    sig_power = sum(s * s for s in samples)
    err_power = sum((a - b) * (a - b) for a, b in zip(samples, decoded))
    snr_db = 10.0 * math.log10(sig_power / max(err_power, 1))
    data_bytes = len(blocks)
    avg_bytes_per_sec = (sample_rate * BLOCK_ALIGN) // SAMPLES_PER_BLOCK
    header = struct.pack(
        "<4sI4s4sIHHIIHHHH4sII4sI",
        b"RIFF",
        52 + data_bytes,
        b"WAVE",
        b"fmt ",
        20,
        0x0011,  # WAVE_FORMAT_IMA_ADPCM
        1,
        sample_rate,
        avg_bytes_per_sec,
        BLOCK_ALIGN,
        4,
        2,
        SAMPLES_PER_BLOCK,
        b"fact",
        4,
        n,
        b"data",
        data_bytes,
    )
    assert len(header) == 60
    return header + bytes(blocks), round(snr_db, 2)


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("source", type=Path, help="Original port_bsp/pcm directory")
args = parser.parse_args()
out = Path(__file__).resolve().parents[1] / "components/apps/pages/weather_clock/sounds"
out.mkdir(parents=True, exist_ok=True)
entries = []
for name, slot in [("hourly_chime", 3), ("chime_1", 0), ("chime_2", 0), ("chime_3", 0)]:
    data = (args.source / f"{name}.pcm").read_bytes()
    assert data and len(data) % 8 == 0
    frames = len(data) // 8
    mono = tuple(struct.unpack_from("<h", data, frame * 8 + slot * 2)[0] for frame in range(frames))
    wav_bytes, snr_db = encode_ima_adpcm_wav(mono, 24000)
    path = out / f"{name}.wav"
    path.write_bytes(wav_bytes)
    entries.append({
        "name": name,
        "format": "ima-adpcm-wav",
        "sample_rate": 24000,
        "block_align": BLOCK_ALIGN,
        "samples_per_block": SAMPLES_PER_BLOCK,
        "pcm_samples": frames,
        "source_bytes": len(data),
        "slot": slot,
        "source_sha256": hashlib.sha256(data).hexdigest(),
        "wav_bytes": len(wav_bytes),
        "wav_sha256": hashlib.sha256(wav_bytes).hexdigest(),
        "snr_db": snr_db,
    })
(out / "manifest.json").write_text(json.dumps(entries, indent=2) + "\n", encoding="utf-8")
print(f"{sum(e['source_bytes'] for e in entries)} source bytes -> {sum(e['wav_bytes'] for e in entries)} IMA ADPCM WAV bytes")
for e in entries:
    print(f"  {e['name']:14s}: {e['wav_bytes']:6d} B  ({e['pcm_samples']} samples, SNR {e['snr_db']:.2f} dB)")
