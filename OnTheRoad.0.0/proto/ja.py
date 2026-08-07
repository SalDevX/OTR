"""
Jiles-Atherton ferromagnetic hysteresis for the output transformer core,
integrated against FLUX rather than field.

This is the device the DK method cannot absorb as published. Yeh states the
limitation twice -- section 4.3.1, "nonlinearities with DC hysteresis such as
remanence flux in magnetic cores of ferrite core inductors and transformers
... cannot be represented as static", and again in his own future work,
"further work is still to be done to implement these in an efficient way".

Constitutive law, with He = H + alpha*M:

    M_an(He) = Ms * L(He/a),      L(x) = coth(x) - 1/x        (Langevin)
    dMirr/dHe = (M_an - Mirr) / (delta*k)                     delta = sign(dH)
    M    = c*M_an + (1-c)*Mirr
    chi := dM/dH = S / (1 - alpha*S),   S = c*dMan/dHe + (1-c)*dMirr/dHe

WHY B IS THE INDEPENDENT VARIABLE
---------------------------------
The obvious thing is to drive H and integrate dM/dH. That was tried first and
it diverged. Measured, not guessed: chi reaches ~5e4 near the coercive point,
so a step of only 29 A/m moved M by 1.07*Ms in one go -- the trace showed
M/Ms going 0.06 -> 0.65 in a single step. That overshoots past saturation, and
a scan of the visited plane found alpha*S = 7.5 at M/Ms = 1.2, where the
denominator (1 - alpha*S) has changed sign. chi flips large and negative and M
then integrates away from saturation instead of towards it, ending at 5.65*Ms.

Driving flux fixes it, and is also what the circuit actually does -- the
magnetising branch sees v = N*A*dB/dt, so flux is the integral of a voltage
and H is derived:

    H = B/mu0 - M                        explicit, no inversion needed
    dM/dB = chi / (mu0 * (1 + chi))

That ratio is bounded by 1/mu0 for chi >= 0, so a step can never move M by
more than the flux change allows. The overshoot is not merely damped, it is
unreachable.

It also settles the branch direction exactly. delta is defined as sign(dH),
and from the same relation

    dH = dB/mu0 - dM = dB / (mu0 * (1 + chi)),

so with chi >= 0 the sign of dH is the sign of dB, always. Taking delta from
dB is therefore not an approximation -- it is the same quantity, without the
circularity of needing dH before dM is known. Deriving it from a stale H
instead left the trapezoidal and RK4 integrators selecting different branches,
which showed up as a convergence error that stayed flat at 0.138 no matter how
fine the step got.
"""

import numpy as np

MU0 = 4e-7 * np.pi

# Soft transformer steel (Jiles' own published set for this material).
# Bs = mu0*Ms = 2.14 T, Hc ~ k, and it satisfies the stability criterion below.
GOSS = dict(Ms=1.70e6, a=44.4, k=47.7, c=0.09, alpha=1.6e-5)

# Flux scale over which the branch direction turns over. Well below a working
# flux swing, so |dB| >> DB_EPS almost everywhere and the standard model is
# recovered exactly; it only acts in the few samples either side of a turn.
DB_EPS = 2.0e-5


def stability(p):
    """alpha*(1-c)*Ms/k must stay below 1.

    dM/dH = S/(1 - alpha*S) is singular at alpha*S = 1, and S is largest when
    the irreversible term is, i.e. S_max ~ (1-c)|Man-Mirr|/k with |Man-Mirr|
    reaching ~Ms. An earlier parameter set sat at 3.14 by this measure and
    diverged to 1.92*Ms; it survived a spot check at H = 0 only because there
    M lies on the anhysteretic curve, which is the one place |Man-Mirr| is
    small and the criterion is never violated. Every one of these is a control
    port, so this has to be checked rather than assumed.
    """
    return p["alpha"] * (1.0 - p["c"]) * p["Ms"] / p["k"]


def langevin(x):
    """coth(x) - 1/x, with the series near 0 where both terms blow up."""
    x = np.asarray(x, dtype=float)
    out = np.empty_like(x)
    small = np.abs(x) < 1e-3
    xs = x[small]
    out[small] = xs / 3.0 - xs ** 3 / 45.0 + 2.0 * xs ** 5 / 945.0
    xl = np.clip(x[~small], -700.0, 700.0)
    out[~small] = 1.0 / np.tanh(xl) - 1.0 / xl
    return out if out.ndim else float(out)


def dlangevin(x):
    """d/dx of the above: 1/x^2 - csch^2(x)."""
    x = np.asarray(x, dtype=float)
    out = np.empty_like(x)
    small = np.abs(x) < 1e-3
    xs = x[small]
    out[small] = 1.0 / 3.0 - xs ** 2 / 15.0 + xs ** 4 * (2.0 / 189.0)
    xl = np.clip(x[~small], -350.0, 350.0)
    sh = np.sinh(xl)
    out[~small] = 1.0 / xl ** 2 - 1.0 / (sh * sh)
    return out if out.ndim else float(out)


class JilesAtherton:
    def __init__(self, modified=True, **kw):
        p = dict(GOSS)
        p.update({k2: v2 for k2, v2 in kw.items() if k2 != "db_eps"})
        self.__dict__.update(p)
        # Lederer et al.: drop the irreversible term when it would drive the
        # magnetisation against the field. Without it dM/dH goes negative at
        # turning points, which is unphysical and would put a wrong-signed
        # entry in the Newton Jacobian.
        self.modified = modified
        self.db_eps = kw.get("db_eps", DB_EPS)
        self.alpha_s_max = 0.0        # diagnostic: distance to the singularity

    def m_an(self, he):
        return self.Ms * langevin(he / self.a)

    def dm_an(self, he):
        return (self.Ms / self.a) * dlangevin(he / self.a)

    def chi(self, h, m, delta):
        """dM/dH at the current state. `delta` is sign(dH)."""
        he = h + self.alpha * m
        man = self.m_an(he)
        dman = self.dm_an(he)
        mirr = (m - self.c * man) / (1.0 - self.c)
        diff = man - mirr
        # For delta = +-1 the Lederer-clamped irreversible term
        #     dMirr/dHe = 0                if delta*diff < 0
        #                 diff/(delta*k)   otherwise
        # is exactly max(0, delta*diff)/k, since 1/delta == delta there. Written
        # that way it also accepts a *smooth* delta in [-1,1], which is what
        # removes the turning-point chatter: a bare sign(dB) makes dMirr jump by
        # |diff|/k the instant dB changes sign, and that discontinuity showed up
        # as a rate-independent non-harmonic floor 14 dB above the same circuit
        # with hysteresis disabled. A real reversal is not instantaneous either,
        # so smoothing it is a model improvement rather than a numerical patch.
        if self.modified:
            dmirr = max(0.0, delta * diff) / self.k
        else:
            dmirr = diff / ((1.0 if delta >= 0 else -1.0) * self.k)
        S = self.c * dman + (1.0 - self.c) * dmirr
        aS = self.alpha * S
        if aS > self.alpha_s_max:
            self.alpha_s_max = aS
        return S / (1.0 - aS)

    def dm_db(self, h, m, delta):
        """dM/dB, bounded by 1/mu0 -- this is what makes flux driving safe."""
        c = self.chi(h, m, delta)
        return c / (MU0 * (1.0 + c))

    # ---- integration, flux driven --------------------------------

    def integrate_b(self, b_seq, m0=0.0, iters=40):
        """Trapezoidal in B, the rule the solver will use."""
        m = m0
        out = np.empty(len(b_seq))
        out[0] = m
        h = b_seq[0] / MU0 - m
        g_prev = self.dm_db(h, m, 1.0)
        for n in range(1, len(b_seq)):
            db = b_seq[n] - b_seq[n - 1]
            d = np.tanh(db / self.db_eps)         # smooth sign(dH) == sign(dB)
            mm = m + g_prev * db
            for _ in range(iters):
                gn = self.dm_db(b_seq[n] / MU0 - mm, mm, d)
                new = m + 0.5 * (g_prev + gn) * db
                if abs(new - mm) < 1e-12 * max(1.0, abs(new)):
                    mm = new
                    break
                mm = new
            m = mm
            g_prev = self.dm_db(b_seq[n] / MU0 - m, m, d)
            out[n] = m
        return out

    def integrate_b_rk4(self, b_seq, m0=0.0, sub=50):
        """Reference: RK4 on dM/dB with `sub` substeps per interval."""
        m = m0
        out = np.empty(len(b_seq))
        out[0] = m
        for n in range(1, len(b_seq)):
            b0, b1 = b_seq[n - 1], b_seq[n]
            db = (b1 - b0) / sub
            b = b0
            d = np.tanh((b1 - b0) / self.db_eps)

            def g(bb, mm, d=d):
                return self.dm_db(bb / MU0 - mm, mm, d)

            for _ in range(sub):
                k1 = g(b, m)
                k2 = g(b + db / 2, m + db * k1 / 2)
                k3 = g(b + db / 2, m + db * k2 / 2)
                k4 = g(b + db, m + db * k3)
                m += db * (k1 + 2 * k2 + 2 * k3 + k4) / 6.0
                b += db
            out[n] = m
        return out


def h_of(b, m):
    return b / MU0 - m


def loop(ja, bmax, n, cycles=4, rk4=False, sub=50):
    """Drive flux sinusoidally; return H, B, M over the last closed cycle."""
    t = np.arange(n * cycles) / n
    b = bmax * np.sin(2 * np.pi * t)
    m = ja.integrate_b_rk4(b, sub=sub) if rk4 else ja.integrate_b(b)
    return h_of(b[-n:], m[-n:]), b[-n:], m[-n:]


def _cross(xs, ys, ascending=True):
    """y where x crosses zero, on the branch where x moves in `ascending`."""
    best = 0.0
    for i in range(1, len(xs)):
        a, b = xs[i - 1], xs[i]
        if (b > a) != ascending:
            continue
        if (a <= 0.0 <= b) or (b <= 0.0 <= a):
            f = 0.0 if b == a else -a / (b - a)
            best = ys[i - 1] + f * (ys[i] - ys[i - 1])
    return best


_trapz = np.trapezoid if hasattr(np, "trapezoid") else np.trapz


def invariants(h, b):
    """Coercivity, remanence, saturation and loop area from a closed cycle."""
    hc = abs(_cross(b, h, ascending=True))
    br = abs(_cross(h, b, ascending=True))
    return hc, br, np.max(np.abs(b)), abs(_trapz(h, b))


# -------------------------------------------------------------------
# validation
# -------------------------------------------------------------------

if __name__ == "__main__":
    ja = JilesAtherton()
    print("  Jiles-Atherton, grain-oriented silicon steel, flux driven")
    print("  Ms %.3g A/m  a %.0f  k %.0f  c %.3f  alpha %.1e"
          % (ja.Ms, ja.a, ja.k, ja.c, ja.alpha))
    crit = stability(dict(Ms=ja.Ms, a=ja.a, k=ja.k, c=ja.c, alpha=ja.alpha))
    print("  implies Bs = mu0*Ms = %.3f T" % (MU0 * ja.Ms))
    print("  stability alpha(1-c)Ms/k = %.3f  %s\n"
          % (crit, "ok" if crit < 1 else "SINGULAR"))

    print("  [1] convergence of trapezoidal-in-B against RK4 (50 substeps)")
    print("      %10s %14s %8s" % ("pts/cycle", "max |dM|/Ms", "order"))
    prev = None
    for n in (64, 128, 256, 512):
        _, _, m = loop(ja, 1.8, n, cycles=3)
        _, _, mr = loop(ja, 1.8, n, cycles=3, rk4=True)
        e = np.max(np.abs(m - mr)) / ja.Ms
        print("      %10d %14.3e %8s"
              % (n, e, "" if prev is None else "%.2f" % np.log2(prev / e)))
        prev = e
    print("      trapezoidal is 2nd order; the slope is the check\n")

    print("  [2] loop invariants from a closed symmetric cycle")
    print("      %8s %10s %10s %10s %12s"
          % ("Bmax T", "Hc A/m", "Br T", "Bs T", "area J/m3"))
    for bmax in (0.4, 0.8, 1.4, 1.9):
        h, b, _ = loop(ja, bmax, 1024)
        hc, br, bs, area = invariants(h, b)
        print("      %8.2f %10.2f %10.4f %10.4f %12.2f" % (bmax, hc, br, bs, area))
    print("      Hc should approach k(1-c) = %.1f A/m as the loop opens\n"
          % (ja.k * (1 - ja.c)))

    print("  [3] closure, symmetry, and saturation not exceeded")
    h, b, m = loop(ja, 1.8, 1024, cycles=5)
    print("      M(start)-M(end)          %.3e A/m  (%.2e of Ms)"
          % (m[0] - m[-1], abs(m[0] - m[-1]) / ja.Ms))
    half = len(m) // 2
    asym = np.max(np.abs(m[:half] + m[half:2 * half][::-1])) / ja.Ms
    print("      worst |M(t)+M(t+T/2)|/Ms %.2e" % asym)
    print("      max |M|/Ms               %.4f  %s"
          % (np.max(np.abs(m)) / ja.Ms,
             "OK" if np.max(np.abs(m)) <= ja.Ms * 1.001 else "EXCEEDS SATURATION"))
    print("      worst alpha*S reached    %.4f  %s\n"
          % (ja.alpha_s_max,
             "OK" if ja.alpha_s_max < 1.0 else "SINGULAR"))

    print("  [4] degenerate limits, pass/fail rather than judgement")
    h, b, m = loop(ja, 1.8, 1024)
    hc0, _, _, area0 = invariants(h, b)
    jk = JilesAtherton(k=1e-6)
    h, b, m = loop(jk, 1.8, 1024)
    hck, _, _, areak = invariants(h, b)
    man = jk.m_an(h + jk.alpha * m)
    print("      k -> 0 collapses onto the anhysteretic curve")
    print("        Hc    %8.2f -> %.3e A/m" % (hc0, hck))
    print("        area  %8.2f -> %.3e J/m3" % (area0, areak))
    print("        max |M-M_an|/Ms = %.2e  %s"
          % (np.max(np.abs(m - man)) / jk.Ms,
             "OK" if np.max(np.abs(m - man)) / jk.Ms < 1e-3 else "FAIL"))
    jb = JilesAtherton(Ms=1.28e12)
    h, b, _ = loop(jb, 1.8, 1024)
    resid = np.max(np.abs(b - np.polyval(np.polyfit(h, b, 1), h))) / np.max(np.abs(b))
    print("      Ms -> huge makes B(H) linear: residual %.2e  %s\n"
          % (resid, "OK" if resid < 1e-2 else "FAIL"))

    print("  [5] energy: loop area by two independent routes")
    h, b, _ = loop(ja, 1.8, 2048)
    a1 = abs(_trapz(h, b))
    a2 = abs(_trapz(b, h))
    print("      |oint H dB| = %10.3f J/m3" % a1)
    print("      |oint B dH| = %10.3f J/m3" % a2)
    print("      relative difference %.2e  %s\n"
          % (abs(a1 - a2) / a1, "OK" if abs(a1 - a2) / a1 < 1e-3 else "FAIL"))

    print("  [6] why the Lederer clamp is needed")
    for name, mod in (("modified (used)", True), ("unmodified", False)):
        j = JilesAtherton(modified=mod)
        h, b, m = loop(j, 1.8, 1024)
        hh = h_of(b, m)
        neg = sum(1 for i in range(1, len(m))
                  if j.chi(hh[i], m[i], 1.0 if hh[i] > hh[i - 1] else -1.0) < 0)
        print("      %-16s negative dM/dH at %4d of %d points"
              % (name, neg, len(m) - 1))
