"""
The pass table. Criteria fixed before the first training run.

  1  loop area   within 10%  of s3.3 on held-out symmetric loops
  2  coercivity  within 10%  on the same
  3  DC-bias asymmetry within 15%   <- the one that matters
  4  slow-drift tracking, max |M_model - M_truth|/Ms < 5%

ON CRITERION 4 BEING DEGENERATE AS WRITTEN
------------------------------------------
It is stated on M, but the model predicts H (neural_data.py explains why it has
to). M is then recovered as M = B/mu0 - H, where B is the exact input. So

    |M_model - M_truth| = |H_model - H_truth|

and the threshold 0.05*Ms = 8.5e4 A/m is met by any H error under 85000 A/m,
against an H that never leaves +-430 A/m on these clips. As written it is
passed by a model that outputs a constant zero. That is a property of the
parameterisation the arithmetic forces, not a loophole to lean on, so it is
reported as specified AND alongside the non-degenerate form of the same
question, at the same 5%:

  4a  max |M_model - M_truth| / Ms                      < 5%   (as written)
  4b  max |H_model - H_truth| / max|H_truth| over run   < 5%   (what it means)
  4c  per-second RMS H error, to show whether it grows  -- drift is the point

4b/4c are fixed here, before any result is looked at, and are not moved
afterwards. The verdict is taken on 4b.

ESR is computed and reported for context only. It is energy-weighted and the
hysteresis is a low-energy effect, so a model can post an excellent ESR while
flattening the loop. It decides nothing here.
"""

import os
import sys

import numpy as np
import torch

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
# batch 64 x hidden 40 is small: 4 threads measured 2x SLOWER than 2
# (33k vs 75k sample-steps/s), so the default is actively wrong here.
torch.set_num_threads(2)

import neural_data as nd
from neural_train import Net, features
from ja import GOSS, MU0, JilesAtherton, invariants

MS = GOSS["Ms"]

DOC = {0.4: (28.41, 38.84), 0.8: (35.97, 105.31),
       1.4: (39.71, 223.24), 1.9: (40.08, 327.30)}

TOL_AREA, TOL_HC, TOL_ASYM, TOL_DRIFT = 0.10, 0.10, 0.15, 0.05


def predict(net, b):
    x = torch.tensor(features(b)[None], dtype=torch.float32)
    with torch.no_grad():
        y, _ = net(x)
    return nd.decode(y[0].numpy().astype(np.float64))


def esr(a, ref):
    return float(np.sum((a - ref) ** 2) / np.sum(ref ** 2))


def peak_asym(h):
    """(|+peak| - |-peak|) / (|+peak| + |-peak|) -- 0 for a symmetric loop."""
    p, n = np.max(h), abs(np.min(h))
    return (p - n) / (p + n)


def h2_ratio(h, f, fs=nd.FS):
    """2nd-harmonic energy relative to fundamental, on H."""
    n = len(h)
    w = np.hanning(n)
    sp = np.abs(np.fft.rfft((h - np.mean(h)) * w))
    k1 = int(round(f * n / fs))
    k2 = 2 * k1
    band = lambda k: np.sqrt(np.sum(sp[max(0, k - 2):k + 3] ** 2))
    return band(k2) / max(band(k1), 1e-30)


def main(ckpt="neural_core.pt"):
    d = torch.load(ckpt, map_location="cpu", weights_only=True)
    net = Net(d["hidden"])
    net.load_state_dict(d["state"])
    net.eval()
    npar = sum(p.numel() for p in net.parameters())
    hid = d["hidden"]

    print("  transformer-neural feasibility gate: pass table")
    print("  LSTM hidden %d, %d parameters, held-out clips only\n" % (hid, npar))

    fails = []

    # ---- criteria 1 and 2 -------------------------------------------
    print("  [1][2] loop invariants, symmetric drive at %.2f Hz (1024 pts/cycle)"
          % nd.F_LOOP)
    print("      %6s | %8s %8s %7s | %9s %9s %7s"
          % ("Bmax", "Hc doc", "Hc net", "err", "area doc", "area net", "err"))
    for bmax in (0.4, 0.8, 1.4, 1.9):
        b = nd.sym(bmax, nd.F_LOOP, 6.0 / nd.F_LOOP)
        _, ht, _ = nd.ground_truth(b)
        hp = predict(net, b)
        n = 1024
        hc_t, _, _, ar_t = invariants(ht[-n:], b[-n:])
        hc_p, _, _, ar_p = invariants(hp[-n:], b[-n:])
        e_hc = abs(hc_p - hc_t) / hc_t
        e_ar = abs(ar_p - ar_t) / ar_t
        if e_hc > TOL_HC:
            fails.append("Hc @Bmax %.1f (%.1f%%)" % (bmax, 100 * e_hc))
        if e_ar > TOL_AREA:
            fails.append("area @Bmax %.1f (%.1f%%)" % (bmax, 100 * e_ar))
        print("      %6.1f | %8.2f %8.2f %6.1f%% | %9.2f %9.2f %6.1f%%  %s%s"
              % (bmax, hc_t, hc_p, 100 * e_hc, ar_t, ar_p, 100 * e_ar,
                 "" if e_hc <= TOL_HC else "HC ",
                 "" if e_ar <= TOL_AREA else "AREA"))
    print("      thresholds: Hc 10%, area 10%\n")

    # ---- criterion 3 -------------------------------------------------
    print("  [3] DC-bias asymmetry under offset drive  (the decisive one)")
    print("      %8s | %9s %9s %7s | %8s %8s"
          % ("offset", "asym GT", "asym net", "err", "H2 GT", "H2 net"))
    for off, bmax in ((0.30, 1.20), (0.60, 1.20), (-0.45, 1.20)):
        f = 64.0
        b = nd.offset(bmax, off, f, 0.8)
        _, ht, _ = nd.ground_truth(b)
        hp = predict(net, b)
        n = int(nd.FS / f) * 4
        a_t, a_p = peak_asym(ht[-n:]), peak_asym(hp[-n:])
        e = abs(a_p - a_t) / max(abs(a_t), 1e-9)
        if e > TOL_ASYM:
            fails.append("asymmetry @offset %+.2f (%.1f%%)" % (off, 100 * e))
        print("      %+8.2f | %9.4f %9.4f %6.1f%% | %8.4f %8.4f  %s"
              % (off, a_t, a_p, 100 * e,
                 h2_ratio(ht[-n:], f), h2_ratio(hp[-n:], f),
                 "" if e <= TOL_ASYM else "FAIL"))
    print("      threshold: 15% relative on peak asymmetry of H\n")

    # ---- criterion 4 -------------------------------------------------
    print("  [4] slow-drift tracking over multi-second stimulus")
    print("      %12s %6s | %10s | %10s | %s"
          % ("clip", "sec", "4a M/Ms", "4b H rel", "4c per-second RMS H err (A/m)"))
    slow = [("slow_sweep", nd.sweep(1.60, 18.0, 260.0, 5.0)),
            ("slow_env", nd.envelope(1.75, 52.0, 5.0)),
            ("slow_drift", nd.drift(1.15, -0.70, 0.70, 41.0, 5.0))]
    for name, b in slow:
        mt, ht, _ = nd.ground_truth(b)
        hp = predict(net, b)
        mp = b / MU0 - hp
        c4a = np.max(np.abs(mp - mt)) / MS
        c4b = np.max(np.abs(hp - ht)) / np.max(np.abs(ht))
        secs = []
        for s in range(0, len(b) - int(nd.FS) + 1, int(nd.FS)):
            e = hp[s:s + int(nd.FS)] - ht[s:s + int(nd.FS)]
            secs.append(np.sqrt(np.mean(e ** 2)))
        if c4b > TOL_DRIFT:
            fails.append("drift %s (4b %.1f%%)" % (name, 100 * c4b))
        print("      %12s %6.1f | %9.2e | %9.1f%% | %s  %s"
              % (name, len(b) / nd.FS, c4a, 100 * c4b,
                 " ".join("%.1f" % v for v in secs),
                 "" if c4b <= TOL_DRIFT else "FAIL"))
    print("      thresholds: 4a 5% of Ms (degenerate, see header), 4b 5% -- verdict on 4b\n")

    # ---- context only ------------------------------------------------
    print("  ESR on H over all held-out clips  -- CONTEXT, NOT A CRITERION")
    tot_n, tot_d = 0.0, 0.0
    for name, b in nd.eval_clips():
        _, ht, _ = nd.ground_truth(b)
        hp = predict(net, b)
        e = esr(hp, ht)
        tot_n += np.sum((hp - ht) ** 2)
        tot_d += np.sum(ht ** 2)
        print("      %12s  ESR %.3e  (%.1f dB)" % (name, e, 10 * np.log10(max(e, 1e-30))))
    agg = tot_n / tot_d
    print("      %12s  ESR %.3e  (%.1f dB)\n"
          % ("AGGREGATE", agg, 10 * np.log10(max(agg, 1e-30))))

    # ---- what flattening the loop would score ------------------------
    #
    # k -> 0 collapses J-A onto the anhysteretic curve (milestone3 s3.3
    # validates that limit). Same constitutive shape, no history dependence at
    # all -- i.e. exactly the failure mode the brief warns about. Running the
    # criteria against it shows they discriminate, rather than asserting it.
    print("  memoryless baseline (anhysteretic, k->0) -- the flattened-loop"
          " failure mode, scored")
    flat = JilesAtherton(k=1e-6)
    print("      %6s | %9s %9s | %10s %10s"
          % ("Bmax", "Hc GT", "Hc flat", "area GT", "area flat"))
    for bmax in (0.4, 0.8, 1.4, 1.9):
        b = nd.sym(bmax, nd.F_LOOP, 6.0 / nd.F_LOOP)
        _, ht, _ = nd.ground_truth(b)
        hf = b / MU0 - flat.integrate_b(b)
        n = 1024
        hc_t, _, _, ar_t = invariants(ht[-n:], b[-n:])
        hc_f, _, _, ar_f = invariants(hf[-n:], b[-n:])
        print("      %6.1f | %9.2f %9.2f | %10.2f %10.2f   (%.0f%%, %.0f%% off)"
              % (bmax, hc_t, hc_f, ar_t, ar_f,
                 100 * abs(hc_f - hc_t) / hc_t, 100 * abs(ar_f - ar_t) / ar_t))
    bn, bd = 0.0, 0.0
    for off in (0.30, 0.60, -0.45):
        b = nd.offset(1.20, off, 64.0, 0.8)
        _, ht, _ = nd.ground_truth(b)
        hf = b / MU0 - flat.integrate_b(b)
        bn += np.sum((hf - ht) ** 2)
        bd += np.sum(ht ** 2)
    print("      flattened-loop ESR on the offset clips: %.3e (%.1f dB)"
          % (bn / bd, 10 * np.log10(bn / bd)))
    print("      -- a model with NO hysteresis still posts that ESR, which is"
          " why ESR is not the criterion\n")

    # ---- cost --------------------------------------------------------
    mac = 4 * (hid * 3 + hid * hid) + hid
    print("  cost, for context against the 3-port DSP block (9.8%% of a core)")
    print("      parameters          %d" % npar)
    print("      MAC/sample          %d  ->  %.0f MMAC/s at 44.1 kHz" % (mac, mac * 44100 / 1e6))
    print("      transcendental/sample %d (5 per gate-set per unit)" % (5 * hid))
    print("      estimate only -- not a measured plugin figure\n")

    # ---- verdict -----------------------------------------------------
    print("  " + "=" * 62)
    if not fails:
        print("  VERDICT: GO -- all four criteria met on held-out data")
    else:
        print("  VERDICT: NO-GO")
        for f in fails:
            print("      failed: %s" % f)
    print("  " + "=" * 62)
    return fails


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "neural_core.pt")
