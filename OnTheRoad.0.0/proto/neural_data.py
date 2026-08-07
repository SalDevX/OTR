"""
Data generator for the transformer-neural feasibility gate.

The simulator is the data source: proto/ja.py driven over stimulus designed to
exercise the history dependence, not just the constitutive shape.

WHAT THE MODEL IS ASKED TO PREDICT, AND WHY IT IS NOT M
------------------------------------------------------
The obvious framing is B -> M. It is unusable, and the reason is arithmetic
rather than aesthetic. Measured on the four milestone3 s3.3 loops:

    Bmax T    max|H|/max|M|
    0.4         1.84e-4
    0.8         1.45e-4
    1.4         1.50e-4
    1.9         2.83e-4

H = B/mu0 - M is a difference of two quantities that agree to four decimal
places. Hc is ~40 A/m against Ms = 1.7e6 A/m, so recovering Hc to 10% via M
would need M predicted to ~2.4e-6 relative. No LSTM regresses to 2e-6; float32
barely holds it. A model could nail M to 1e-4 -- which would look like a superb
fit -- and produce an H that is pure noise, with the loop area and coercivity
meaningless. Every one of the four pass criteria is defined on H, so:

    input   B/Bs and dB (the flux path)
    target  asinh(H/H0), H0 = 50 A/m

B itself is exact and needs no learning: the magnetising branch gives
B[n] = B[n-1] + kB*(v[n]+v[n-1]) from the drive voltage, a linear discrete
integrator (transformer.py). Feeding B rather than v removes only that exactly
invertible linear part, so this is the *favourable* framing -- a model that
fails here fails a fortiori end to end.

asinh compresses the dynamic range: |H| is ~40 A/m around the coercive point
but runs to 1e5 A/m past saturation, where M pins at Ms and B/mu0 keeps
climbing. asinh is smooth, odd, invertible, and near the coercive point
dH/dy = H0*cosh(y) ~ 64, so a 0.01 error in the target is 0.64 A/m, 1.6% of Hc.
"""

import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ja import MU0, GOSS, JilesAtherton, DB_EPS

FS = 44100.0
BS = MU0 * GOSS["Ms"]          # 2.1363 T
H0 = 50.0                      # asinh scale, ~Hc

# 1024 points per cycle at 44.1 kHz -- the resolution milestone3 s3.3 reported
# its loop invariants at, so ground truth here reproduces those numbers rather
# than a discretisation variant of them.
F_LOOP = FS / 1024.0            # 43.066 Hz


# ----------------------------------------------------------------------
# scalar J-A integrator
#
# ja.integrate_b is written against numpy arrays and spends its time in
# asarray/masking on scalars. This is the same recurrence unrolled for scalars;
# it is validated against ja.integrate_b below rather than assumed equivalent.
# ----------------------------------------------------------------------

def _dm_db(b, m, d, Ms, a, k, c, alpha):
    he = (b / MU0 - m) + alpha * m
    x = he / a
    if abs(x) < 1e-3:
        L = x / 3.0 - x ** 3 / 45.0 + 2.0 * x ** 5 / 945.0
        dL = 1.0 / 3.0 - x ** 2 / 15.0 + x ** 4 * (2.0 / 189.0)
    else:
        xl = min(700.0, max(-700.0, x))
        L = 1.0 / math.tanh(xl) - 1.0 / xl
        xd = min(350.0, max(-350.0, x))
        sh = math.sinh(xd)
        dL = 1.0 / (xd * xd) - 1.0 / (sh * sh)
    man = Ms * L
    dman = (Ms / a) * dL
    mirr = (m - c * man) / (1.0 - c)
    diff = man - mirr
    dmirr = max(0.0, d * diff) / k            # Lederer clamp, smooth delta
    S = c * dman + (1.0 - c) * dmirr
    aS = alpha * S
    chi = S / (1.0 - aS)
    return chi / (MU0 * (1.0 + chi))


def integrate_b(b_seq, m0=0.0, p=None, db_eps=DB_EPS, iters=40):
    """Trapezoidal in B. Returns M. Same recurrence as ja.integrate_b."""
    p = p or GOSS
    Ms, a, k, c, alpha = p["Ms"], p["a"], p["k"], p["c"], p["alpha"]
    n_all = len(b_seq)
    out = np.empty(n_all)
    m = m0
    out[0] = m
    g_prev = _dm_db(b_seq[0], m, 1.0, Ms, a, k, c, alpha)
    for n in range(1, n_all):
        bn = b_seq[n]
        db = bn - b_seq[n - 1]
        d = math.tanh(db / db_eps)
        mm = m + g_prev * db
        for _ in range(iters):
            gn = _dm_db(bn, mm, d, Ms, a, k, c, alpha)
            new = m + 0.5 * (g_prev + gn) * db
            if abs(new - mm) < 1e-12 * max(1.0, abs(new)):
                mm = new
                break
            mm = new
        m = mm
        g_prev = _dm_db(bn, m, d, Ms, a, k, c, alpha)
        out[n] = m
    return out


def h_of(b, m):
    return b / MU0 - m


def encode(h):
    return np.arcsinh(h / H0)


def decode(y):
    return H0 * np.sinh(y)


_GT_CACHE = {}


def ground_truth(b, m0=0.0):
    """B -> (M, H, encoded target). Memoised: the integrator runs at ~8k
    samples/s, so eval would otherwise spend minutes recomputing the same
    clips."""
    key = (hash(b.tobytes()), len(b), m0)
    hit = _GT_CACHE.get(key)
    if hit is not None:
        return hit
    m = integrate_b(b, m0=m0)
    h = h_of(b, m)
    _GT_CACHE[key] = (m, h, encode(h))
    return _GT_CACHE[key]


# ----------------------------------------------------------------------
# stimulus
#
# Every clip returns B(t) in tesla. Peak |B| is held under 2.0 T (Bs = 2.136)
# so H stays inside a few hundred A/m; past Bs, M pins and H runs away by
# thousands, which is a different regime and is called out in the writeup
# rather than quietly mixed in.
# ----------------------------------------------------------------------

SOFT_MS = 100.0


def t_of(sec):
    return np.arange(int(sec * FS)) / FS


def soft_start(b, ms=SOFT_MS):
    """Raised-cosine rise so B(0) = 0 and dB stays bounded.

    Flux is the integral of a voltage, so it cannot step. Any clip built as
    `offset + amplitude*sin(...)` starts at B = offset with M = 0, which is an
    unmagnetised core already carrying flux -- a state the circuit cannot reach.
    Measured on the first version of these stimuli:

        clip                B[0]        H[0] A/m     asinh target
        offset +0.60      +0.600 T      477465          9.86
        drift  -0.70      -0.700 T     -557042         10.01
        sym 1.9 (ok)      +0.000 T           0          2.84

    H[0] is ~1100x the working range of +-430 A/m, and 9.86 against a typical
    target of 1.92. Trained on that, MSE spends its capacity on an opening
    transient that cannot physically occur. It also made ESR ~1.0 on every
    offset clip, which is how it was caught.
    """
    n = int(ms * 1e-3 * FS)
    if n < 2 or n > len(b):
        return b
    w = np.ones(len(b))
    w[:n] = 0.5 - 0.5 * np.cos(np.pi * np.arange(n) / n)
    return b * w


def sym(bmax, f, sec):
    """Closed symmetric loop -- the s3.3 invariant case."""
    return bmax * np.sin(2 * np.pi * f * t_of(sec))


def offset(bmax, off, f, sec):
    """Asymmetric drive: the loop is no longer symmetric about B = 0, so the
    positive and negative excursions see different parts of the curve. The bias
    is ramped in rather than applied as a step -- see soft_start."""
    return soft_start(off + bmax * np.sin(2 * np.pi * f * t_of(sec)))


def envelope(bmax, f, sec, floor=0.02):
    """Quiet -> loud -> quiet over the whole clip. The model has to hold state
    through the level change, not just settle into a steady loop."""
    t = t_of(sec)
    env = floor + (1.0 - floor) * np.sin(np.pi * t / sec) ** 2
    return bmax * env * np.sin(2 * np.pi * f * t)


def sweep(bmax, f0, f1, sec):
    """Log sweep, multi-second, down into the tens of Hz so the slow behaviour
    is actually present in the signal."""
    t = t_of(sec)
    k = np.log(f1 / f0)
    ph = 2 * np.pi * f0 * sec * (np.exp(k * t / sec) - 1.0) / k
    return bmax * np.sin(ph)


def drift(bmax, off_lo, off_hi, f, sec):
    """Slow wander of the operating point under a faster carrier -- the closest
    thing here to bias accumulation on real playing."""
    t = t_of(sec)
    off = off_lo + (off_hi - off_lo) * (0.5 - 0.5 * np.cos(2 * np.pi * t / sec))
    return soft_start(off + bmax * np.sin(2 * np.pi * f * t))


def burst(bmax, f, sec, duty=0.35):
    """Hard on/off gating: saturating excursion, then silence, then again.
    Return-point memory means what happens after the gap depends on the
    excursion before it."""
    t = t_of(sec)
    g = (np.sin(2 * np.pi * t / sec * 3.0) > (1.0 - 2.0 * duty)).astype(float)
    # de-click the gate so dB stays bounded
    w = int(0.005 * FS)
    g = np.convolve(g, np.hanning(w) / np.sum(np.hanning(w)), mode="same")
    return bmax * g * np.sin(2 * np.pi * f * t)


def noise(bmax, fc, sec, seed=0):
    """Lowpassed noise flux -- broadband path through the loop, no periodicity
    for the model to latch onto."""
    rng = np.random.default_rng(seed)
    x = rng.standard_normal(int(sec * FS))
    a = math.exp(-2 * math.pi * fc / FS)
    y = np.empty_like(x)
    acc = 0.0
    for i, xi in enumerate(x):
        acc = a * acc + (1 - a) * xi
        y[i] = acc
    y -= np.mean(y)
    return soft_start(bmax * y / np.max(np.abs(y)))


# ----------------------------------------------------------------------
# the two sets, genuinely disjoint
# ----------------------------------------------------------------------

def train_clips():
    """Frequencies, amplitudes, offsets and envelopes all distinct from eval."""
    c = []
    for bmax in (0.25, 0.55, 1.05, 1.60, 1.78):
        for f in (31.0, 57.0, 88.0, 150.0, 240.0, 620.0):
            c.append(("sym%.2f_%.0f" % (bmax, f), sym(bmax, f, 0.5)))
    for off, bmax in ((0.15, 1.30), (0.50, 1.10), (0.75, 0.95),
                      (-0.35, 1.25), (-0.65, 1.00)):
        for f in (37.0, 95.0, 310.0):
            c.append(("off%+.2f_%.0f" % (off, f), offset(bmax, off, f, 0.7)))
    for bmax, f in ((1.70, 45.0), (1.20, 130.0), (0.80, 70.0)):
        c.append(("env%.2f_%.0f" % (bmax, f), envelope(bmax, f, 3.0)))
    c.append(("sweep_a", sweep(1.55, 22.0, 320.0, 4.0)))
    c.append(("sweep_b", sweep(0.95, 45.0, 900.0, 3.0)))
    c.append(("drift_a", drift(1.10, -0.55, 0.55, 82.0, 4.0)))
    c.append(("drift_b", drift(0.70, 0.00, 0.85, 190.0, 3.0)))
    c.append(("burst_a", burst(1.72, 66.0, 3.0)))
    for i, (bmax, fc) in enumerate(((1.65, 120.0), (1.00, 400.0), (0.45, 60.0))):
        c.append(("noise%d" % i, noise(bmax, fc, 2.5, seed=11 + i)))
    return c


def eval_clips():
    """Held out. Different frequencies, different offsets, different envelopes
    -- not a random split of the training clips."""
    c = []
    # criteria 1 and 2: the s3.3 drive levels, at 1024 pts/cycle
    for bmax in (0.4, 0.8, 1.4, 1.9):
        c.append(("loop%.1f" % bmax, sym(bmax, F_LOOP, 6.0 / F_LOOP)))
    # criterion 3: offsets and amplitudes absent from training
    for off, bmax in ((0.30, 1.20), (0.60, 1.20), (-0.45, 1.20)):
        c.append(("asym%+.2f" % off, offset(bmax, off, 64.0, 0.8)))
    # criterion 4: multi-second, slow, with level and bias movement
    c.append(("slow_sweep", sweep(1.60, 18.0, 260.0, 5.0)))
    c.append(("slow_env", envelope(1.75, 52.0, 5.0)))
    c.append(("slow_drift", drift(1.15, -0.70, 0.70, 41.0, 5.0)))
    return c


# ----------------------------------------------------------------------
# how far back does M actually depend on history?
#
# This sets the truncated-BPTT window. Rather than assert a timescale, join two
# different histories to an identical suffix and watch the difference decay.
# ----------------------------------------------------------------------

def memory_horizon(sat=1.95, probe=0.35, f=43.0, sec=1.5, thresh=0.05):
    """Two histories ending at B = 0, one saturated +, one saturated -, then a
    common small-amplitude suffix that never re-saturates. Returns the time for
    |H1-H2| to fall under `thresh` of the suffix's own |H| range."""
    n_h = int(0.15 * FS)
    th = np.arange(n_h) / FS
    pos = sat * np.sin(2 * np.pi * 20.0 * th) * np.hanning(n_h)
    neg = -pos
    suf = probe * np.sin(2 * np.pi * f * np.arange(int(sec * FS)) / FS)

    out = []
    for hist in (pos, neg):
        b = np.concatenate([hist, suf])
        m = integrate_b(b)
        out.append(h_of(b, m)[n_h:])
    d = np.abs(out[0] - out[1])
    span = max(np.ptp(out[0]), np.ptp(out[1]))
    rel = d / span
    below = np.where(rel < thresh)[0]
    # first index after which it stays below
    t_settle = None
    for i in below:
        if np.all(rel[i:] < thresh):
            t_settle = i / FS
            break
    return rel, t_settle, span


if __name__ == "__main__":
    print("  data generator for the transformer-neural feasibility gate")
    print("  fs %.0f Hz   Bs = mu0*Ms = %.4f T   asinh scale H0 = %.0f A/m\n"
          % (FS, BS, H0))

    print("  [1] scalar integrator against ja.integrate_b (the validated one)")
    ja = JilesAtherton()
    for name, b in (("sym 1.9 T @43 Hz", sym(1.9, F_LOOP, 3.0 / F_LOOP)),
                    ("offset +0.6 @64 Hz", offset(1.2, 0.6, 64.0, 0.05)),
                    ("noise 1.65 T", noise(1.65, 120.0, 0.05, seed=3))):
        m_ref = ja.integrate_b(b)
        m_fast = integrate_b(b)
        e = np.max(np.abs(m_ref - m_fast)) / ja.Ms
        eh = np.max(np.abs(h_of(b, m_ref) - h_of(b, m_fast)))
        print("      %-20s max|dM|/Ms %.2e   max|dH| %.2e A/m  %s"
              % (name, e, eh, "OK" if e < 1e-12 else "MISMATCH"))

    print("\n  [2] ground truth reproduces milestone3 s3.3 loop invariants")
    from ja import invariants
    ref = {0.4: (28.41, 38.84), 0.8: (35.97, 105.31),
           1.4: (39.71, 223.24), 1.9: (40.08, 327.30)}
    print("      %8s %10s %10s %10s %10s"
          % ("Bmax T", "Hc doc", "Hc here", "area doc", "area here"))
    for bmax in (0.4, 0.8, 1.4, 1.9):
        b = sym(bmax, F_LOOP, 4.0 / F_LOOP)
        m, h, _ = ground_truth(b)
        n = 1024
        hc, br, _, area = invariants(h[-n:], b[-n:])
        print("      %8.1f %10.2f %10.2f %10.2f %10.2f"
              % (bmax, ref[bmax][0], hc, ref[bmax][1], area))

    print("\n  [3] memory horizon -- how long two histories stay distinguishable")
    rel, t_settle, span = memory_horizon()
    print("      suffix |H| span %.1f A/m" % span)
    for t in (0.01, 0.05, 0.1, 0.25, 0.5, 1.0, 1.49):
        i = min(int(t * FS), len(rel) - 1)
        print("        t = %5.0f ms   |H+ - H-| / span = %.4f" % (t * 1e3, rel[i]))
    print("      settles under 5%% at: %s"
          % ("%.0f ms" % (t_settle * 1e3) if t_settle is not None
             else "NEVER within 1.5 s -- unbounded return-point memory"))

    print("\n  [4] clip inventory")
    tr, ev = train_clips(), eval_clips()
    nt = sum(len(b) for _, b in tr)
    ne = sum(len(b) for _, b in ev)
    print("      train %3d clips  %8d samples  %6.2f s" % (len(tr), nt, nt / FS))
    print("      eval  %3d clips  %8d samples  %6.2f s" % (len(ev), ne, ne / FS))
    print("      peak |B| train %.3f T   eval %.3f T   (Bs %.3f T)"
          % (max(np.max(np.abs(b)) for _, b in tr),
             max(np.max(np.abs(b)) for _, b in ev), BS))
