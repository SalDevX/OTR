"""
Render a real DI through the validated common-cathode 12AX7 stage and write
WAVs, so the milestone-3 preamp can be heard before any of it is in the
plugin.

This is the *prototype* running offline in Python, not the plugin. It is the
same code path validated against ngspice at -69.5 dB in doc/milestone3.md,
driven at several input levels so the onset of grid conduction is audible as
well as measurable.

    python3 render_stage.py <in.f32> <out_dir> [seconds]
"""

import os
import sys
import wave

import numpy as np
from scipy import signal as sg

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from triode import Triode
from triode_stage import build_stage, VPP

OS = 4                      # not the measured choice; the oversampling study
                            # is still to come. Stated so it is not mistaken
                            # for a validated number.
FS = 44100.0


def dc_block(x, fs, hz=20.0):
    b, a = sg.butter(1, hz / (fs / 2), "high")
    return sg.filtfilt(b, a, x)


def write_wav(path, x, fs):
    peak = np.max(np.abs(x))
    if peak > 0:
        x = x / peak * 0.7                      # leave headroom, no limiting
    d = (np.clip(x, -1, 1) * 32767).astype("<i2")
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(int(fs))
        w.writeframes(d.tobytes())
    return peak


def render(x, gain, fs=FS):
    """One stage, oversampled, returning the plate voltage."""
    up = sg.resample_poly(x * gain, OS, 1)
    ck, dk = build_stage(fs * OS)
    o = ck.nodes["p"] - 1
    tri = Triode()
    y = np.empty(len(up))
    ig_peak = 0.0
    u = np.array([0.0, VPP])
    for k in range(len(up)):
        u[0] = up[k]
        st = dk.step(u)
        y[k] = st[o]
        vk = st[ck.nodes["k"] - 1]
        ig = tri.currents(np.array([st[ck.nodes["g"] - 1] - vk, st[o] - vk]))[0]
        if ig > ig_peak:
            ig_peak = ig
    return sg.resample_poly(y, 1, OS), ig_peak, dk


def main():
    src, outdir = sys.argv[1], sys.argv[2]
    secs = float(sys.argv[3]) if len(sys.argv) > 3 else 6.0
    x = np.fromfile(src, dtype=np.float32).astype(np.float64)
    x = x[:int(secs * FS)]
    os.makedirs(outdir, exist_ok=True)

    print("  input: %.1f s, peak %.4f (%.1f dBFS)"
          % (len(x) / FS, np.abs(x).max(), 20 * np.log10(np.abs(x).max())))
    print("  one 12AX7 common-cathode stage, %dx oversampled\n" % OS)
    print("  %-10s %10s %12s %12s %10s %8s"
          % ("drive", "in Vpk", "plate Vpp", "peak Ig uA", "iters", "file"))

    for name, gain in (("clean", 1.0), ("pushed", 4.0),
                       ("hot", 12.0), ("slammed", 40.0)):
        y, ig, dk = render(x, gain)
        y = dc_block(y, FS)
        path = os.path.join(outdir, "preamp_%s.wav" % name)
        write_wav(path, y, FS)
        print("  %-10s %10.4f %12.3f %12.4f %10.2f  %s"
              % (name, np.abs(x).max() * gain, y.max() - y.min(),
                 ig * 1e6, np.mean(dk.iters), os.path.basename(path)))

    print("\n  grid conduction is the thing to listen for in 'hot' and")
    print("  'slammed': once Ig is appreciable the coupling cap charges")
    print("  through the grid and the stage blocks, then recovers.")


if __name__ == "__main__":
    main()
