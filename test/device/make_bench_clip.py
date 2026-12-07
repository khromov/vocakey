#!/usr/bin/env python3
"""Make test/device/bench_speech.wav, the canned dictation `stt bench` uploads (bring-up builds embed it).

  python3 test/device/make_bench_clip.py        # macOS only: it speaks with `say`

One English sentence from macOS's Samantha voice at 16 kHz mono 16-bit, brought down to where the microphone puts
speech (about -42 dBFS for the level stage's measure, so the device's level stage raises it as it does a real
dictation), with 0.2 s of a quiet, deterministic hiss before and after, as a recording has. The committed file is the
reference: regenerating it on another macOS may give other samples, and transcripts and timings measured with the old
one no longer compare.
"""
import array
import math
import os
import subprocess
import sys
import tempfile
import wave

SENTENCE = "The quick brown fox jumps over the lazy dog, and then it naps in the sun."
RATE = 16000
SPEECH_DBFS = -42.0  # what core/cleanup.c measures, as the power mean of the frames that stand out
PAD_S = 0.2
HISS_LSB = 4.0       # RMS: about -78 dBFS
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "bench_speech.wav")


def frame_levels(x, n=320):
    out = []
    for i in range(0, len(x) - n + 1, n):
        ms = sum(v * v for v in x[i:i + n]) / n
        out.append(10 * math.log10(max(ms, 1e-3) / 32768.0 ** 2))
    return out


def speech_level(x):
    """cleanup.c's measure, roughly: the power mean of frames within 25 dB of the 95th percentile."""
    lv = sorted(frame_levels(x))
    top = lv[int(0.95 * (len(lv) - 1))]
    act = [l for l in lv if l >= top - 25.0]
    return 10 * math.log10(sum(10 ** (l / 10) for l in act) / len(act))


def main():
    with tempfile.TemporaryDirectory() as tmp:
        raw = os.path.join(tmp, "say.wav")
        subprocess.run(["say", "-v", "Samantha", "-o", raw, "--data-format=LEI16@%d" % RATE, "--channels=1",
                        SENTENCE], check=True)
        with wave.open(raw) as w:
            assert (w.getnchannels(), w.getsampwidth(), w.getframerate()) == (1, 2, RATE)
            x = array.array("h", w.readframes(w.getnframes()))
    # The voice's own silence at either end goes; the padding below replaces it
    loud = [i for i, v in enumerate(x) if abs(v) > 64]
    x = x[max(0, loud[0] - 160):loud[-1] + 160]
    gain = 10 ** ((SPEECH_DBFS - speech_level(x)) / 20)
    seed = 1
    out = array.array("h")
    pad = [0] * int(PAD_S * RATE)
    for v in pad + list(x) + pad:
        seed = (seed * 1103515245 + 12345) & 0xFFFFFFFF
        hiss = HISS_LSB * 1.732 * (2.0 * ((seed >> 8) & 0xFFFF) / 65535.0 - 1.0)
        out.append(max(-32768, min(32767, int(round(v * gain + hiss)))))
    with wave.open(OUT, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(out.tobytes())
    peak = max(abs(v) for v in out)
    print("%s: %.2f s, speech %.1f dBFS, peak %.1f dBFS" % (OUT, len(out) / RATE, speech_level(out),
                                                           20 * math.log10(peak / 32768)))


if __name__ == "__main__":
    sys.exit(main())
