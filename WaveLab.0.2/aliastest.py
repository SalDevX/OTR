#!/usr/bin/env python3
"""Aliasing in the TS-808 clipper, measured against the shipping .so.

    cd WaveLab.0.1 && make && cc -O2 otr-offline.c -o otr-offline -ldl -lm
    python3 aliastest.py

Writes the table in doc/aliasing.md. Runs offline, no host, no deadline --
but it does load a core for ~2 minutes, so do not run it during a take.

WHY NOT A NULL TEST. A residual measures group delay before it measures
anything else, and it cannot separate aliasing from any other difference.
Aliased energy is not "error against a reference": it is energy at frequencies
the continuous circuit never produces at all. So drive the stage with ONE sine
and classify the output spectrum instead -- a nonlinearity fed sin(2*pi*f0*t)
can only produce energy at k*f0, and anything above Nyquist folds to
|k*f0 - m*fs|, which is in general NOT a multiple of f0. Non-harmonic energy is
therefore aliasing, with no reference signal needed.

The tone is placed on an exact FFT bin (K whole periods inside the window), so
harmonics and their folded images land on exact bins too. A rectangular window
then leaks nothing, which removes the usual excuse for smeared skirts being
counted as alias energy.

THE CONTROL IS THE POINT. Every figure is taken twice, the second time with
clip_on=0. That path is linear and can produce no aliasing whatsoever, so what
it reports is the noise floor of the method itself -- the WAV round trip, the
tone stack, this script's own classifier. A clipped figure only means something
to the extent it stands above that floor.
"""
import subprocess
import sys
import numpy as np
from scipy.io import wavfile

N   = 1 << 18          # 5.46 s at 48k; bin spacing 0.183 Hz
FS  = 48000
SO  = "./WaveLab_v2.so"
OFF = "./otr-offline"
# Everything except the clipper is bypassed: the power stage and triode are
# nonlinear too, and would put their own aliasing into the same spectrum.
BASE = ["amp_on=0", "pre_on=0", "spk_on=0", "cab_on=0"]

# 3000 Hz is absent deliberately. 48000/3000 = 16 exactly, so every folded
# image lands precisely on a harmonic bin and the two cannot be distinguished.
# That is a limit of the method, not a property of the plugin.
FREQS = [110, 220, 330, 660, 1000, 1320, 2000, 3100, 5000, 7000]
AMP   = 0.9            # -1 dBFS: far hotter than a guitar delivers


def process(x, extra, tag):
    wavfile.write(f"/tmp/al_in_{tag}.wav", FS, x.astype(np.float32))
    r = subprocess.run([OFF, f"/tmp/al_in_{tag}.wav", f"/tmp/al_out_{tag}.wav",
                        "--so", SO] + BASE + extra,
                       capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(r.stdout + r.stderr)
    _, y = wavfile.read(f"/tmp/al_out_{tag}.wav")
    y = y.astype(np.float64)
    return y[:, 0] if y.ndim > 1 else y


def alias_db(f_target, extra, tag):
    K  = max(1, int(round(f_target * N / FS)))
    f0 = K * FS / N
    t  = np.arange(N + FS) / FS                 # 1 s of settling, then window
    y  = process(AMP * np.sin(2 * np.pi * f0 * t), extra, tag)[-N:]
    P  = np.abs(np.fft.rfft(y)) ** 2
    nb = len(P)

    harm = {k * K for k in range(1, int((FS / 2) / f0) + 1)}
    keep = np.ones(nb, bool)
    # Below 20 Hz is the clipper's bias settling rather than aliasing, and
    # above 20 kHz nobody hears it. Counting either inflated the low rows.
    keep[:int(20 * N / FS)] = False
    keep[int(20000 * N / FS):] = False
    for b in harm:
        if b < nb:
            keep[max(0, b - 1):b + 2] = False   # +/-1 bin of slack
    worst = int(np.argmax(np.where(keep, P, 0)))
    return (10 * np.log10(P[keep].sum() / P[K]),
            worst * FS / N, 10 * np.log10(P[worst] / P[K]))


def main():
    print("TS-808 clipper at full drive (clip_on=1, drive=1.0), "
          f"input {20*np.log10(AMP):.0f} dBFS")
    print("amp/pre/spk/cab bypassed. Non-harmonic energy, 20 Hz - 20 kHz,")
    print("relative to the output fundamental.\n")
    print(f"{'f0 Hz':>7} {'ALIASING':>10} {'control':>9} {'margin':>7}"
          f"   worst single image")
    print("-" * 64)
    for f in FREQS:
        on,  wf, wdb = alias_db(f, ["clip_on=1", "drive=1.0"], f"on{f}")
        off, _,  _   = alias_db(f, ["clip_on=0"], f"off{f}")
        print(f"{f:7d} {on:10.1f} {off:9.1f} {on-off:7.1f}"
              f"   {wdb:6.1f} dB @ {wf:7.1f} Hz")

    # Alias energy is made in the clipper and then SHAPED by the tone stack
    # behind it, so the loudest survivor sits at the stack's peak rather than
    # at the frequency that produced it. Worth printing, because it explains
    # why the worst image lands near 2-3 kHz whatever the input frequency.
    t = np.arange(N + FS) / FS
    y = process(1e-4 * np.random.RandomState(0).randn(len(t)),
                ["clip_on=1", "drive=1.0"], "resp")[-N:]
    Y = np.abs(np.fft.rfft(y))
    fr = np.fft.rfftfreq(N, 1 / FS)
    band = (fr > 50) & (fr < 20000)
    print(f"\npost-clipper network peaks at {fr[band][np.argmax(Y[band])]:.0f} Hz "
          "(small signal, clipper linear)")


if __name__ == "__main__":
    main()
