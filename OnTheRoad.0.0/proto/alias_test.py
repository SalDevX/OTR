"""Aliasing of the TS-808 clipper versus oversampling ratio.

The test signal sits exactly on an FFT bin and an integer number of periods
is analysed, so no window is needed and there is no spectral leakage to be
mistaken for aliasing.  Enough samples are rendered that the settling
transient can be discarded without any zero padding -- padding creates a
discontinuity that smears energy into every bin and swamps the measurement.
"""
import numpy as np
import sys
sys.path.insert(0, '.')
from scipy import signal as sg
from dk import Circuit
from dknl import DiodePair, build

FS = 48000.0
N = 1 << 14                 # analysis length, base rate
SETTLE = 1 << 13            # discarded before analysis
k0 = 301                    # odd bin -> aliases cannot land on harmonics
f0 = k0 * FS / N


def ts808(fs, drive):
    ck = Circuit()
    ck.V("in", "0", "Vin")
    ck.OA("in", "n", "out")
    ck.R("out", "n", 51e3 + drive * 500e3)
    ck.R("n", "a", 4.7e3)
    ck.C("a", "0", 47e-9)
    return ck, build(ck, fs, [("out", "n")], [DiodePair()])


def alias_floor(osr, drive=0.7, amp=0.3):
    fs = FS * osr
    ck, dk = ts808(fs, drive)
    o = ck.nodes["out"] - 1

    total = (N + SETTLE) * osr
    t = np.arange(total) / fs
    x = amp * np.sin(2 * np.pi * f0 * t)
    y = np.array([dk.step(v)[o] for v in x])

    if osr > 1:
        y = sg.resample_poly(y, 1, osr, window=('kaiser', 14.0))

    y = y[SETTLE:SETTLE + N]            # exact N samples, no padding
    assert len(y) == N, len(y)

    Y = np.abs(np.fft.rfft(y))          # bin centred: rectangular is correct
    f = np.fft.rfftfreq(N, 1 / FS)

    ok = np.zeros(len(f), bool)
    ok[:8] = True
    for k in range(1, 400):
        fk = k * f0
        if fk >= FS / 2:
            break
        i = int(round(fk * N / FS))
        ok[max(0, i - 2):i + 3] = True

    band = (f > 40) & (f < 15000) & (~ok)
    fund = Y[k0]
    return 20 * np.log10(Y[band].max() / fund), np.mean(dk.iters)


if __name__ == "__main__":
    print("  TS-808 clipper: worst alias below 15 kHz vs oversampling")
    print("  drive 0.7, input 0.3 V, f0 = %.1f Hz" % f0)
    print("  %5s %14s %12s" % ("OSR", "alias (dB)", "mean iters"))
    prev = None
    for osr in [1, 2, 4, 8]:
        a, it = alias_floor(osr)
        d = "" if prev is None else "  (%+.1f dB)" % (a - prev)
        print("  %5d %14.1f %12.2f%s" % (osr, a, it, d), flush=True)
        prev = a
