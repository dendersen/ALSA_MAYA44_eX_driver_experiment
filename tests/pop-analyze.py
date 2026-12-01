#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Find sample discontinuities (pops) in WAV recordings and report their timing.

A 32nd-order linear predictor is fitted per 100 ms block; samples it cannot
predict (residual > THRESHOLD x local residual RMS) are reported as events.
Events that sit on an exact 1024-frame grid were produced in the card's clock
domain (driver or the PipeWire cycle for this card); a grid that drifts against
1024 frames comes from a block process on another clock (e.g. the player).
"""
import sys

import numpy as np
import scipy.io.wavfile as wavfile
import scipy.signal as signal

THRESHOLD = 20
ORDER = 32
BLOCK = 4800


def residual(s):
    res = np.zeros_like(s)
    for st in range(ORDER, len(s) - BLOCK, BLOCK):
        seg = s[st - ORDER:st + BLOCK]
        x = np.stack([seg[ORDER - k - 1:len(seg) - k - 1] for k in range(ORDER)], 1)
        y = seg[ORDER:]
        coef, *_ = np.linalg.lstsq(x, y, rcond=None)
        res[st:st + BLOCK] = y - x @ coef
    return res


def events(s, rate):
    res = residual(s)
    rms = np.sqrt(np.convolve(res ** 2, np.ones(BLOCK) / BLOCK, "same")) + 1e-9
    peaks, _ = signal.find_peaks(np.abs(res) / rms, height=THRESHOLD, distance=rate // 100)
    return peaks


def grid(peaks):
    """Best block period in frames (1000-1050) and how strongly events lock to it."""
    best = (0.0, 0.0)
    for period in np.arange(1000, 1050, 0.01):
        lock = abs(np.exp(2j * np.pi * peaks / period).mean())
        if lock > best[1]:
            best = (period, lock)
    return best


def main():
    if len(sys.argv) < 2:
        sys.exit("usage: pop-analyze.py FILE.wav [...]")
    for name in sys.argv[1:]:
        rate, data = wavfile.read(name)
        data = data.reshape(len(data), -1).astype(float)
        level = 20 * np.log10(np.sqrt((data ** 2).mean()) / 32768 + 1e-12)
        print(f"{name}: {len(data) / rate:.1f} s, {rate} Hz, RMS {level:.1f} dBFS")
        if level < -60:
            print("  signal too quiet or missing; check routing")
            continue
        both = None
        for ch in range(data.shape[1]):
            peaks = events(data[:, ch], rate)
            both = set(peaks) if both is None else both & set(peaks)
            line = f"  ch{ch}: {len(peaks)} pops ({len(peaks) / (len(data) / rate):.2f}/s)"
            if len(peaks) >= 8:
                period, lock = grid(peaks)
                lock1024 = abs(np.exp(2j * np.pi * peaks / 1024).mean())
                line += (f", best grid {period:.2f} frames (lock {lock:.2f}),"
                         f" 1024-frame lock {lock1024:.2f}")
            print(line)
            if len(peaks):
                print("    first at s:", " ".join(f"{p / rate:.3f}" for p in peaks[:12]))
        if data.shape[1] > 1:
            print(f"  pops at the same frame on every channel: {len(both)}")


if __name__ == "__main__":
    main()
