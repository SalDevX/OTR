"""
Dempwolf-Zoelzer triode model (DAFx-11), with analytic Jacobian.

Chosen over Koren and over Child-Langmuir because the DK solver consumes the
Jacobian directly, and Yeh's own conclusion is that available tube models
"result in unreliable simulations due to discontinuities in the model or
poorly behaved regions in the curve fits". This model is smooth everywhere by
construction: every branch goes through a softplus rather than a max() or a
region test.

    Ig = Gg * softplus_Cg(Vgk)^xi
    Ik = G  * softplus_C (Vgk + Vpk/mu)^gamma
    Ip = Ik - Ig

with softplus_C(x) = ln(1 + exp(C*x)) / C.

The triode is a genuine two-port: Ip depends on Vgk as well as Vpk, and that
partial is the transconductance. A diagonal Jacobian cannot represent it,
which is why the solver's derivative had to be generalised first.
"""

import numpy as np

# ECC83 / 12AX7, Dempwolf & Zoelzer 2011 Table 1
ECC83 = dict(G=2.242e-3, mu=103.2, gamma=1.26, C=3.40,
             Gg=6.177e-4, xi=1.314, Cg=11.99)


def _softplus(x, c):
    """ln(1 + exp(c*x)) / c, evaluated without overflowing for large c*x."""
    z = c * np.asarray(x, dtype=float)
    # ln(1+e^z) = max(z,0) + ln(1+e^-|z|)
    return (np.maximum(z, 0.0) + np.log1p(np.exp(-np.abs(z)))) / c


def _sigmoid(x, c):
    """d/dx of _softplus, i.e. 1/(1+exp(-c*x)), overflow-safe."""
    z = c * np.asarray(x, dtype=float)
    out = np.empty_like(z)
    pos = z >= 0
    out[pos] = 1.0 / (1.0 + np.exp(-z[pos]))
    e = np.exp(z[~pos])
    out[~pos] = e / (1.0 + e)
    return out


class Triode:
    """Two-port nonlinear device. Ports are (Vgk, Vpk), currents (Ig, Ip)."""

    nports = 2

    def __init__(self, **kw):
        p = dict(ECC83)
        p.update(kw)
        self.__dict__.update(p)

    # ---- currents -------------------------------------------------

    def currents(self, v):
        vgk, vpk = v[0], v[1]
        sg = _softplus(vgk, self.Cg)
        sk = _softplus(vgk + vpk / self.mu, self.C)
        ig = self.Gg * sg ** self.xi
        ik = self.G * sk ** self.gamma
        return np.array([ig, ik - ig])

    # ---- analytic Jacobian  d(i_m)/d(v_c) -------------------------

    def jac(self, v):
        vgk, vpk = v[0], v[1]
        sg = _softplus(vgk, self.Cg)
        sk = _softplus(vgk + vpk / self.mu, self.C)

        # d(softplus)/dx * chain, guarding s=0 where s^(p-1) would be 0/0
        dig_dvgk = (self.Gg * self.xi * _pow_safe(sg, self.xi - 1.0)
                    * _sigmoid(vgk, self.Cg))
        dik_du = (self.G * self.gamma * _pow_safe(sk, self.gamma - 1.0)
                  * _sigmoid(vgk + vpk / self.mu, self.C))

        dik_dvgk = dik_du
        dik_dvpk = dik_du / self.mu

        return np.array([
            [dig_dvgk,            0.0],
            [dik_dvgk - dig_dvgk, dik_dvpk],
        ])

    # ---- small-signal parameters at an operating point -------------

    def small_signal(self, vgk, vpk):
        """Returns (Ip, gm, rp, mu_eff) the way a datasheet quotes them."""
        J = self.jac(np.array([vgk, vpk]))
        gm = J[1, 0]                 # dIp/dVgk
        gp = J[1, 1]                 # dIp/dVpk = 1/rp
        ip = self.currents(np.array([vgk, vpk]))[1]
        rp = np.inf if gp == 0 else 1.0 / gp
        return ip, gm, rp, gm * rp


def _pow_safe(s, p):
    """s**p with s >= 0, returning 0 rather than nan when s underflows."""
    s = np.asarray(s, dtype=float)
    out = np.zeros_like(s)
    nz = s > 0.0
    out[nz] = s[nz] ** p
    return out if out.ndim else float(out)


# -------------------------------------------------------------------
# validation
# -------------------------------------------------------------------

def check_jacobian(tri, pts, h=1e-6):
    """Analytic Jacobian against central differences."""
    worst = 0.0
    for vgk, vpk in pts:
        v = np.array([vgk, vpk], dtype=float)
        Ja = tri.jac(v)
        Jn = np.zeros((2, 2))
        for c in range(2):
            vp, vm = v.copy(), v.copy()
            vp[c] += h; vm[c] -= h
            Jn[:, c] = (tri.currents(vp) - tri.currents(vm)) / (2 * h)
        scale = np.maximum(np.abs(Jn), 1e-12)
        worst = max(worst, np.max(np.abs(Ja - Jn) / scale))
    return worst


def datasheet_table(tri):
    """12AX7 published operating point: Va=250 V, Vg=-2 V ->
       Ia = 1.2 mA, gm = 1.6 mA/V, ra = 62.5 kohm, mu = 100."""
    rows = []
    for vgk, vpk, ip_d, gm_d, rp_d in [
        (-2.0, 250.0, 1.2e-3, 1.6e-3, 62.5e3),
        (-1.0, 100.0, None,   None,   None),
        (-3.0, 300.0, None,   None,   None),
    ]:
        ip, gm, rp, mu = tri.small_signal(vgk, vpk)
        rows.append((vgk, vpk, ip, gm, rp, mu, ip_d, gm_d, rp_d))
    return rows


if __name__ == "__main__":
    tri = Triode()

    print("  Dempwolf-Zoelzer ECC83 triode\n")
    print("  analytic Jacobian vs central differences")
    pts = [(vg, vp) for vg in (-5, -3, -2, -1, -0.2, 0.0, 0.5, 2.0)
           for vp in (10, 50, 100, 250, 400)]
    err = check_jacobian(tri, pts)
    print("    worst relative error over %d points: %.2e  %s\n"
          % (len(pts), err, "OK" if err < 1e-6 else "FAIL"))

    print("  operating points (datasheet values in brackets)")
    print("    %6s %6s %10s %12s %12s %8s" % ("Vgk", "Vpk", "Ip mA", "gm mA/V", "rp kohm", "mu"))
    for vgk, vpk, ip, gm, rp, mu, ipd, gmd, rpd in datasheet_table(tri):
        def cmp(val, ref, scale, unit):
            if ref is None:
                return "%10.3f%*s" % (val / scale, 12, "")
            return "%10.3f [%5.2f%s]" % (val / scale, ref / scale, unit)
        print("    %6.1f %6.0f %s %s %s %8.1f"
              % (vgk, vpk,
                 cmp(ip, ipd, 1e-3, ""), cmp(gm, gmd, 1e-3, ""),
                 cmp(rp, rpd, 1e3, ""), mu))

    print("\n  plate curves, Ip in mA")
    vps = [50, 100, 150, 200, 250, 300, 350, 400]
    print("    %5s" % "Vgk" + "".join("%8d" % v for v in vps))
    for vgk in (0.0, -0.5, -1.0, -1.5, -2.0, -2.5, -3.0, -4.0):
        row = "".join("%8.3f" % (tri.currents(np.array([vgk, float(v)]))[1] * 1e3)
                      for v in vps)
        print("    %5.1f" % vgk + row)

    print("\n  grid conduction onset, Ig in uA")
    print("    %6s %10s" % ("Vgk", "Ig"))
    for vgk in (-1.0, -0.5, -0.2, 0.0, 0.2, 0.5, 1.0, 2.0):
        ig = tri.currents(np.array([vgk, 250.0]))[0]
        print("    %6.1f %10.4f" % (vgk, ig * 1e6))

    print("\n  monotonicity / sign checks (must all hold for a Newton solve)")
    ok_gm = ok_gp = ok_pos = True
    for vgk in np.linspace(-6, 3, 60):
        for vpk in np.linspace(1, 450, 60):
            J = tri.jac(np.array([vgk, vpk]))
            i = tri.currents(np.array([vgk, vpk]))
            if J[1, 0] < -1e-15: ok_gm = False
            if J[1, 1] < -1e-15: ok_gp = False
            if i[1] < -1e-15 or i[0] < -1e-15: ok_pos = False
    print("    dIp/dVgk >= 0 everywhere : %s" % ("OK" if ok_gm else "FAIL"))
    print("    dIp/dVpk >= 0 everywhere : %s" % ("OK" if ok_gp else "FAIL"))
    print("    Ip, Ig >= 0 everywhere   : %s" % ("OK" if ok_pos else "FAIL"))
