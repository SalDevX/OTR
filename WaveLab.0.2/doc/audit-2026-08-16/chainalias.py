#!/usr/bin/env python3
"""Alias floor of the WHOLE chain, as configured rather than stage by stage.

Answers two operational questions the per-stage tables do not:
  1. what the shipping default actually measures, everything engaged
  2. how much the cabinet's HF cliff masks the power stage's fold-back
"""
import subprocess, sys, os
import numpy as np
from scipy.io import wavfile

N, FS = 1 << 17, 48000
SO, OFF = "./WaveLab_v2.so", "./otr-offline"
TMP = os.environ.get("TMPDIR", "/tmp")


def process(x, extra, tag):
    wavfile.write(f"{TMP}/ca_in_{tag}.wav", FS, x.astype(np.float32))
    r = subprocess.run([OFF, f"{TMP}/ca_in_{tag}.wav", f"{TMP}/ca_out_{tag}.wav",
                        "--so", SO] + extra, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(r.stdout + r.stderr)
    _, y = wavfile.read(f"{TMP}/ca_out_{tag}.wav")
    y = y.astype(np.float64)
    return y[:, 0] if y.ndim > 1 else y


def alias_db(f_target, extra, tag, amp=0.9, hi=20000):
    K  = max(1, int(round(f_target * N / FS)))
    f0 = K * FS / N
    t  = np.arange(N + FS) / FS
    y  = process(amp * np.sin(2 * np.pi * f0 * t), extra, tag)[-N:]
    P  = np.abs(np.fft.rfft(y)) ** 2
    nb = len(P)
    harm = {k * K for k in range(1, int((FS / 2) / f0) + 1)}
    keep = np.ones(nb, bool)
    keep[:int(20 * N / FS)] = False
    keep[int(hi * N / FS):] = False
    for b in harm:
        if b < nb:
            keep[max(0, b - 1):b + 2] = False
    w = int(np.argmax(np.where(keep, P, 0)))
    return (10*np.log10(P[keep].sum()/P[K]), w*FS/N, 10*np.log10(P[w]/P[K]))


CASES = [
    ("ships as-is (amp only, cab on)",      []),
    ("+ pedal on",                          ["clip_on=1"]),
    ("+ pedal + triode",                    ["clip_on=1", "pre_on=1"]),
    ("all on, amp_drive 30",                ["clip_on=1", "pre_on=1", "amp_drive=30"]),
    ("all on, amp_drive 40 (knob max)",     ["clip_on=1", "pre_on=1", "amp_drive=40"]),
    ("all on, drive 40, amp_os=2x",         ["clip_on=1", "pre_on=1", "amp_drive=40", "amp_os=1"]),
    ("all on, drive 40, amp_os=4x",         ["clip_on=1", "pre_on=1", "amp_drive=40", "amp_os=2"]),
    ("all on, drive 40, CAB OFF",           ["clip_on=1", "pre_on=1", "amp_drive=40", "cab_on=0"]),
    ("all on, drive 40, + bass boost",      ["clip_on=1", "pre_on=1", "amp_drive=40", "bass_boost=1"]),
]

print("Whole chain, probe 3100 Hz at -1 dBFS. Everything else at TTL default.")
print("Non-harmonic energy 20 Hz-20 kHz, relative to the fundamental.\n")
print(f"{'configuration':<34} {'alias':>8}   worst single image")
print("-" * 70)
for name, extra in CASES:
    v, wf, wdb = alias_db(3100, extra, name.replace(" ", "_").replace(",", ""))
    print(f"{name:<34} {v:8.1f}   {wdb:7.1f} dB @ {wf:8.1f} Hz")
