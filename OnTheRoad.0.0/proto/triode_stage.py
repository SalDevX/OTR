"""
Common-cathode 12AX7 gain stage in the DK framework, cross-checked against
ngspice.

Both sides run the *same* Dempwolf-Zoelzer equations -- ngspice gets them as
B-sources rather than a Koren subcircuit -- so any difference is solver and
discretisation error, not a difference of device model. That separation is
deliberate: milestone 1 made the same distinction ("this validates the solver,
not the topology -- both sides run the same netlist"), and conflating the two
would make it impossible to tell a broken solve from a different curve fit.

Deluxe Reverb V1a values.
"""

import os
import subprocess
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from dk import Circuit
from dknl import NLSolver
from triode import Triode, ECC83

# --- component values (Deluxe Reverb first stage) --------------------
CI = 22e-9        # input coupling
RI = 1e6          # grid leak
RG = 68e3         # grid stopper
RP = 100e3        # plate load
RK = 1.5e3        # cathode bias
CK = 25e-6        # cathode bypass
VPP = 250.0       # B+ at the stage


def stage_circuit():
    ck = Circuit()
    ck.V("in", "0", "Vin")
    ck.V("vpp", "0", "Vpp")
    ck.C("in", "n", CI)
    ck.R("n", "0", RI)
    ck.R("n", "g", RG)
    ck.R("vpp", "p", RP)
    ck.R("k", "0", RK)
    ck.C("k", "0", CK)
    return ck


def build_stage(fs, **tube):
    ck = stage_circuit()
    ports = [("g", "k"), ("p", "k")]
    idx = [(ck.nodes[a], ck.nodes[b]) for a, b in ports]
    dk = NLSolver(ck, fs, idx, [Triode(**tube)], vstep=2.0, maxit=200)
    return ck, dk


# --- ngspice ---------------------------------------------------------

SPICE = """DZ triode common-cathode stage
.param G={G} mu={mu} gam={gamma} Cc={C} Gg={Gg} xi={xi} Cg={Cg}
Vin  in 0 SIN(0 {amp} {freq})
Vpp  vpp 0 DC {vpp}
Ci   in n {ci}
Ri   n 0 {ri}
Rg   n g {rg}
Rp   vpp p {rp}
Rk   k 0 {rk}
Ck   k 0 {ck}
Big  g k I = Gg*pow(ln(1+exp(Cg*v(g,k)))/Cg, xi)
Bip  p k I = G*pow(ln(1+exp(Cc*(v(g,k)+v(p,k)/mu)))/Cc, gam) \
           - Gg*pow(ln(1+exp(Cg*v(g,k)))/Cg, xi)
.options method=trap reltol=1e-6 abstol=1e-15 vntol=1e-9 chgtol=1e-16
.tran {dt} {stop} {start} {dt}
.print tran v(p)
.end
"""


def run_ngspice(amp, freq, fs, stop, start, workdir):
    net = SPICE.format(amp=amp, freq=freq, vpp=VPP, ci=CI, ri=RI, rg=RG,
                       rp=RP, rk=RK, ck=CK, dt=1.0 / fs, stop=stop,
                       start=start, **ECC83)
    path = os.path.join(workdir, "dz_stage.cir")
    with open(path, "w") as f:
        f.write(net)
    out = subprocess.run(["ngspice", "-b", path], capture_output=True,
                         text=True, timeout=600)
    rows = []
    for line in out.stdout.splitlines():
        p = line.split()
        if len(p) == 3:
            try:
                rows.append((float(p[1]), float(p[2])))
            except ValueError:
                pass
    if not rows:
        raise RuntimeError("ngspice produced no data:\n" + out.stdout[-2000:]
                           + out.stderr[-2000:])
    return np.array(rows)


def dc_operating_point():
    """Bias solution, for the load-line sanity check."""
    ck, dk = build_stage(192000.0)
    o_p, o_k = ck.nodes["p"] - 1, ck.nodes["k"] - 1
    for _ in range(400000):
        x = dk.step(np.array([0.0, VPP]))
    tri = Triode()
    vk = x[o_k]
    ip = tri.currents(np.array([-vk, x[o_p] - vk]))[1]
    return x[o_p], vk, ip


if __name__ == "__main__":
    work = os.environ.get("OTR_WORK", "/tmp")

    print("  common-cathode 12AX7, Deluxe Reverb V1a values")
    print("  Rp %.0fk  Rk %.1fk  Ck %.0fuF  B+ %.0fV\n"
          % (RP / 1e3, RK / 1e3, CK * 1e6, VPP))

    vp, vk, ip = dc_operating_point()
    print("  DC operating point from the DK solve")
    print("    plate  %8.2f V" % vp)
    print("    cathode%8.3f V" % vk)
    print("    Ip     %8.4f mA" % (ip * 1e3))
    print("    load line check: (B+ - Vp)/Rp = %.4f mA  %s\n"
          % ((VPP - vp) / RP * 1e3,
             "consistent" if abs((VPP - vp) / RP - ip) < 1e-7 else "MISMATCH"))

    fs = 192000.0
    freq, amp = 1000.0, 0.05
    stop, start = 0.60, 0.58

    print("  transient vs ngspice, same equations both sides")
    print("  %.0f Hz at %.2f V, %.0f kHz step, comparing %.0f-%.0f ms\n"
          % (freq, amp, fs / 1e3, start * 1e3, stop * 1e3))

    ng = run_ngspice(amp, freq, fs, stop, start, work)

    ck, dk = build_stage(fs)
    o = ck.nodes["p"] - 1
    n = int(stop * fs) + 2
    t = np.arange(n) / fs
    u = amp * np.sin(2 * np.pi * freq * t)
    y = np.empty(n)
    for k in range(n):
        y[k] = dk.step(np.array([u[k], VPP]))[o]

    # compare on ngspice's own time grid
    yi = np.interp(ng[:, 0], t, y)
    ref = ng[:, 1]
    err = yi - ref
    ac = ref - ref.mean()
    print("    ngspice plate swing   %8.3f V pk-pk" % (ref.max() - ref.min()))
    print("    DK plate swing        %8.3f V pk-pk" % (yi.max() - yi.min()))
    print("    DC offset difference  %8.4f V" % (yi.mean() - ref.mean()))
    print("    peak error            %8.4e V" % np.max(np.abs(err)))
    print("    rms error             %8.4e V" % np.sqrt((err ** 2).mean()))
    print("    peak error re signal  %8.2f dB"
          % (20 * np.log10(np.max(np.abs(err)) / (np.abs(ac).max() + 1e-30))))
    print("    Newton mean %.2f  max %d" % (np.mean(dk.iters), max(dk.iters)))
