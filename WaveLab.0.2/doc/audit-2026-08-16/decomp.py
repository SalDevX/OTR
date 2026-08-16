#!/usr/bin/env python3
"""Which stage owns the chain's alias floor? Turn them on one at a time at
the SAME input level, so the answer is not confounded by drive."""
import subprocess, sys, os
import numpy as np
from scipy.io import wavfile

N, FS = 1 << 17, 48000
OFF, SO = "./otr-offline", "./WaveLab_v2.so"
TMP = os.environ.get("TMPDIR", "/tmp")


def process(x, extra, tag):
    wavfile.write(f"{TMP}/dc_in_{tag}.wav", FS, x.astype(np.float32))
    r = subprocess.run([OFF, f"{TMP}/dc_in_{tag}.wav", f"{TMP}/dc_out_{tag}.wav",
                        "--so", SO] + extra, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(r.stdout + r.stderr)
    _, y = wavfile.read(f"{TMP}/dc_out_{tag}.wav")
    y = y.astype(np.float64)
    return y[:, 0] if y.ndim > 1 else y


def alias(f_target, extra, tag, amp):
    K = max(1, int(round(f_target * N / FS)))
    f0 = K * FS / N
    t = np.arange(N + FS) / FS
    y = process(amp * np.sin(2 * np.pi * f0 * t), extra, tag)[-N:]
    P = np.abs(np.fft.rfft(y)) ** 2
    nb = len(P)
    harm = {k * K for k in range(1, int((FS / 2) / f0) + 1)}
    keep = np.ones(nb, bool)
    keep[:int(20 * N / FS)] = False
    keep[int(20000 * N / FS):] = False
    for b in harm:
        if b < nb:
            keep[max(0, b - 1):b + 2] = False
    w = int(np.argmax(np.where(keep, P, 0)))
    return 10*np.log10(P[keep].sum()/P[K]), 10*np.log10(P[w]/P[K]), w*FS/N


OFFALL = ["clip_on=0", "pre_on=0", "amp_on=0", "cab_on=0", "bass_boost=0"]

def cfg(**kw):
    d = dict(clip_on=0, pre_on=0, amp_on=0, cab_on=0, bass_boost=0)
    d.update(kw)
    return [f"{k}={v}" for k, v in d.items()]

for lvl, tag in [(0.9, "-1 dBFS"), (0.25, "-12 dBFS (a real guitar)")]:
    print(f"\ninput {tag}, probe 3100 Hz, cab off throughout")
    print(f"{'engaged':<40} {'alias':>8}   worst image")
    print("-" * 68)
    rows = [
        ("nothing (control, linear)",           cfg()),
        ("clipper only, drive 0.5",             cfg(clip_on=1)),
        ("clipper only, drive 1.0",             cfg(clip_on=1, drive=1.0)),
        ("triode only",                         cfg(pre_on=1)),
        ("power amp only, drive 12 (1x)",       cfg(amp_on=1)),
        ("power amp only, drive 12 (4x)",       cfg(amp_on=1, amp_os=2)),
        ("clipper + power amp (1x)",            cfg(clip_on=1, amp_on=1)),
        ("clipper + power amp (4x)",            cfg(clip_on=1, amp_on=1, amp_os=2)),
        ("clipper + triode + amp (1x)",         cfg(clip_on=1, pre_on=1, amp_on=1)),
        ("clipper + triode + amp (4x)",         cfg(clip_on=1, pre_on=1, amp_on=1, amp_os=2)),
    ]
    for name, extra in rows:
        v, wdb, wf = alias(3100, extra, name.replace(" ", "_").replace(",", "").replace("(", "").replace(")", "").replace(".", ""), lvl)
        print(f"{name:<40} {v:8.1f}   {wdb:7.1f} dB @ {wf:8.1f} Hz")
