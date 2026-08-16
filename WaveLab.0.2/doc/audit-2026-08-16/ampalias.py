#!/usr/bin/env python3
"""Alias audit of the POWER STAGE, which ships at base rate (amp_os=0).

Same classifier as aliastest.py: one bin-centred sine, exclude harmonic bins,
what is left in 20 Hz..20 kHz is fold-back. Control run with amp_on=0 gives
the method's own floor.
"""
import subprocess, sys, os
import numpy as np
from scipy.io import wavfile

N   = 1 << 17            # 2.73 s at 48k
FS  = 48000
SO  = "./WaveLab_v2.so"
OFF = "./otr-offline"
TMP = os.environ.get("TMPDIR", "/tmp")

# Everything nonlinear except the power stage is off. Cab off too: it is a
# linear FIR, but its HF cliff would mask the images and flatter the result.
BASE = ["clip_on=0", "pre_on=0", "cab_on=0", "bass_boost=0", "amp_on=1"]


def process(x, extra, tag):
    wavfile.write(f"{TMP}/aa_in_{tag}.wav", FS, x.astype(np.float32))
    r = subprocess.run([OFF, f"{TMP}/aa_in_{tag}.wav", f"{TMP}/aa_out_{tag}.wav",
                        "--so", SO] + BASE + extra,
                       capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(r.stdout + r.stderr)
    _, y = wavfile.read(f"{TMP}/aa_out_{tag}.wav")
    y = y.astype(np.float64)
    return y[:, 0] if y.ndim > 1 else y


def alias_db(f_target, extra, tag, amp=0.9):
    K  = max(1, int(round(f_target * N / FS)))
    f0 = K * FS / N
    t  = np.arange(N + FS) / FS
    y  = process(amp * np.sin(2 * np.pi * f0 * t), extra, tag)[-N:]
    P  = np.abs(np.fft.rfft(y)) ** 2
    nb = len(P)
    harm = {k * K for k in range(1, int((FS / 2) / f0) + 1)}
    keep = np.ones(nb, bool)
    keep[:int(20 * N / FS)] = False
    keep[int(20000 * N / FS):] = False
    for b in harm:
        if b < nb:
            keep[max(0, b - 1):b + 2] = False
    worst = int(np.argmax(np.where(keep, P, 0)))
    if P[K] <= 0:
        return float("nan"), 0.0, float("nan")
    return (10 * np.log10(P[keep].sum() / P[K]),
            worst * FS / N, 10 * np.log10(P[worst] / P[K]))


def main():
    f0 = 3100
    print(f"POWER STAGE alias vs amp_drive, probe {f0} Hz at -1 dBFS")
    print("clip_on=0 pre_on=0 cab_on=0 bass_boost=0; amp_master pinned so the")
    print("ratio is not confused by output level.\n")
    print(f"{'amp_drive':>10} {'1x (ships)':>11} {'2x':>9} {'4x':>9}"
          f"   {'worst image @ 1x':>22}")
    print("-" * 70)
    for d in [0, 12, 20, 26, 30, 34, 36, 40]:
        row = []
        worst = None
        for os_ in [0, 1, 2]:
            v, wf, wdb = alias_db(f0, [f"amp_drive={d}", f"amp_os={os_}"],
                                  f"d{d}o{os_}")
            row.append(v)
            if os_ == 0:
                worst = (wdb, wf)
        print(f"{d:10d} {row[0]:11.1f} {row[1]:9.1f} {row[2]:9.1f}"
              f"   {worst[0]:8.1f} dB @ {worst[1]:7.1f} Hz")

    ctl, _, _ = alias_db(f0, ["amp_drive=12", "amp_on=0"], "ctl")
    print(f"\ncontrol (amp_on=0, linear path): {ctl:.1f} dB "
          "-- the floor of the method")


if __name__ == "__main__":
    main()
