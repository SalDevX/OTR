"""
Alias floor of a power stage into the hysteretic output transformer, versus
oversampling ratio -- measured, because milestone 2's 4x was chosen for a
diode clipper and does not transfer.

The question that matters here is not the raw alias floor but the floor *as
heard*. A power stage feeds an output transformer, whose leakage inductance
rolls off the top, and then a cabinet, which is dead above about 5 kHz. Alias
products landing up there are attenuated before anyone hears them, so a stage
that looks unusable at 1x on a bare spectrum may be perfectly fine in place.
That is worth measuring rather than assuming in either direction.

Method as milestone 2: the test tone sits exactly on an FFT bin at an odd
index so aliases cannot land on harmonics, an integer number of periods is
analysed so no window is needed, and enough samples are rendered that the
settling transient is discarded without zero padding.
"""

import os
import sys

import numpy as np
from scipy import signal as sg

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from dk import Circuit
from dknl import NLSolver
from ja import MU0
from transformer import MagCore
from triode import Triode

FS = 48000.0
N = 1 << 12
SETTLE = 1 << 12
K0 = 301                       # odd bin
F0 = K0 * FS / N

RK = 470.0                     # cathode bias, power-tube scale
RPRI = 60.0                    # primary DC resistance
RLOAD = 4200.0                 # speaker reflected through the turns ratio
VPP = 350.0


def build(fs, imp=True):
    ck = Circuit()
    ck.V("in", "0", "Vin")
    ck.V("vpp", "0", "Vpp")
    ck.R("in", "g", 5.6e3)             # grid stopper
    ck.R("k", "0", RK)
    # No cathode bypass in the test fixture. With 100 uF the bias settles over
    # 47 ms; the analysis window was 43 ms, so an unsettled DC drift was
    # smearing energy into every bin and being counted as alias. It read the
    # same at 1x and 2x, which is the tell -- alias must fall with
    # oversampling. Unbypassed changes the gain, not the aliasing question.
    ck.C("k", "0", 1e-9)
    ck.R("vpp", "p", RPRI)             # primary winding resistance
    ck.R("p", "vpp", RLOAD)            # reflected load across the primary
    core = MagCore(fs, implicit=imp)
    ports = [(ck.nodes["g"], ck.nodes["k"]),
             (ck.nodes["p"], ck.nodes["k"]),
             (ck.nodes["p"], ck.nodes["vpp"])]
    dk = NLSolver(ck, fs, ports, [Triode(), core], vstep=5.0, maxit=60)
    return ck, dk, core


def render(osr, amp):
    fs = FS * osr
    ck, dk, core = build(fs)
    o = ck.nodes["p"] - 1
    total = (N + SETTLE) * osr
    t = np.arange(total) / fs
    x = amp * np.sin(2 * np.pi * F0 * t)
    y = np.empty(total)
    u = np.array([0.0, VPP])
    for k in range(total):
        u[0] = x[k]
        y[k] = dk.step(u)[o]
    y = y[SETTLE * osr:SETTLE * osr + N * osr]
    return y, dk, osr


def alias_floor(y, osr, cab=False):
    """Decimate in the frequency domain, exactly.

    Using a polyphase decimator here was wrong: its transition band leaks, and
    the leakage was being counted as alias. It showed up as 2x measuring WORSE
    than 1x, which cannot happen physically -- more oversampling cannot create
    alias. Same class of mistake as the Black Bird alias test measuring Hann
    sidelobes instead of alias.

    An integer number of periods is analysed, so the length-(N*osr) DFT of the
    oversampled signal has the base-rate bins at exactly indices 0..N/2. Ideal
    decimation is then simply *reading those bins* -- a brickwall with no
    transition band and nothing to leak. Everything above FS/2 is discarded
    rather than folded, which is what an ideal decimator does.
    """
    z = y - y.mean()
    Y = np.abs(np.fft.rfft(z))[:N // 2 + 1]
    f = np.fft.rfftfreq(N, 1 / FS)[:N // 2 + 1]
    if cab:
        # a cabinet is dead above ~5 kHz; 4th order at 5 kHz as a stand-in,
        # applied as a magnitude mask so it cannot leak either
        w = 1.0 / np.sqrt(1.0 + (f / 5000.0) ** 8)
        Y = Y * w
    ok = np.zeros(len(f), bool)
    ok[:8] = True
    for h in range(1, 400):
        fh = h * F0
        if fh >= FS / 2:
            break
        i = int(round(fh * N / FS))
        ok[max(0, i - 2):i + 3] = True
    band = (f > 40) & (f < 15000) & (~ok)
    return 20 * np.log10(Y[band].max() / Y[K0])


if __name__ == "__main__":
    print("  power stage into hysteretic OT, %.1f Hz on bin %d\n" % (F0, K0))
    for amp in (2.0, 8.0):
        print("  grid drive %.0f V  (%s)"
              % (amp, "clean" if amp < 4 else "into grid conduction"))
        print("    %5s %14s %16s %10s" % ("OS", "bare dB", "behind a cab dB", "iters"))
        for osr in (1, 2, 4):
            y, dk, o = render(osr, amp)
            print("    %4dx %14.1f %16.1f %10.2f"
                  % (osr, alias_floor(y, o), alias_floor(y, o, cab=True),
                     np.mean(dk.iters)))
        print()
