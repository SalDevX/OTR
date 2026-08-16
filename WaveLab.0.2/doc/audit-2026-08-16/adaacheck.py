#!/usr/bin/env python3
"""Is ADAA delivering in the shipping binary, and on which metric?

doc/clipper-aliasing-2026-08-15.md claims 4x -58.3 dB -> 4x+ADAA -75.1 dB.
That figure is the WORST SINGLE LINE. This reports both that and the total
non-harmonic energy, for the shipped .so and for a TS_ADAA=0 control build,
so the two metrics can be told apart.
"""
import subprocess, sys, os
import numpy as np
from scipy.io import wavfile

N, FS = 1 << 17, 48000
OFF = "./otr-offline"
TMP = os.environ.get("TMPDIR", "/tmp")
SHIP = "./WaveLab_v2.so"
CTRL = os.path.dirname(os.path.abspath(__file__)) + "/noadaa.so"
BASE = ["amp_on=0", "pre_on=0", "spk_on=0", "cab_on=0", "bass_boost=0"]


def process(x, so, extra, tag):
    wavfile.write(f"{TMP}/ad_in_{tag}.wav", FS, x.astype(np.float32))
    r = subprocess.run([OFF, f"{TMP}/ad_in_{tag}.wav", f"{TMP}/ad_out_{tag}.wav",
                        "--so", so] + BASE + extra, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(r.stdout + r.stderr)
    _, y = wavfile.read(f"{TMP}/ad_out_{tag}.wav")
    y = y.astype(np.float64)
    return y[:, 0] if y.ndim > 1 else y


def alias(f_target, so, extra, tag, amp=0.5):
    K  = max(1, int(round(f_target * N / FS)))
    f0 = K * FS / N
    t  = np.arange(N + FS) / FS
    y  = process(amp * np.sin(2 * np.pi * f0 * t), so, extra, tag)[-N:]
    P  = np.abs(np.fft.rfft(y)) ** 2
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


print("TS-808 clipper alone, probe 3100 Hz, input -6 dBFS.")
print("everything else bypassed. ADAA on = shipping .so, off = -DTS_ADAA=0.\n")
print(f"{'drive':>6}  {'TOTAL non-harmonic':^25}  {'WORST SINGLE LINE':^27}")
print(f"{'':>6}  {'ADAA off':>8} {'ADAA on':>8} {'d':>6}   "
      f"{'ADAA off':>8} {'ADAA on':>8} {'d':>6}")
print("-" * 66)
for d in [0.3, 0.5, 0.99]:
    e = [f"drive={d}", "clip_on=1"]
    t_off, w_off, _  = alias(3100, CTRL, e, f"off{d}")
    t_on,  w_on,  wf = alias(3100, SHIP, e, f"on{d}")
    print(f"{d:6.2f}  {t_off:8.1f} {t_on:8.1f} {t_on-t_off:6.1f}   "
          f"{w_off:8.1f} {w_on:8.1f} {w_on-w_off:6.1f}   (@ {wf:.0f} Hz)")
