"""
OnTheRoad — nodal DK framework, prototype.

Netlist -> modified nodal analysis -> trapezoidal discretisation -> a
per-sample linear solve.  Linear elements only at this milestone; the
nonlinear port machinery hangs off the same MNA system later.

MNA system, with n node unknowns and m voltage-source currents:

    [ G   B ] [ v ]   [ i ]
    [ B'  0 ] [ j ] = [ e ]

Reactive elements go into a parallel C matrix and are integrated with the
trapezoidal rule, which is the bilinear transform:

    C dv/dt  ~  (2C/T)(v[n] - v[n-1]) - w[n-1]
    w[n]      =  (2C/T)(v[n] - v[n-1]) - w[n-1]

so each step solves  (G + 2C/T) x[n] = b[n] + (2C/T) x[n-1] + w[n-1].
"""

import numpy as np


class Circuit:
    def __init__(self):
        self.elements = []          # (kind, nodes, value/name)
        self.nodes = {"0": 0}       # ground is always index 0
        self.vsrc = []              # names, in stamp order

    def _node(self, name):
        name = str(name)
        if name not in self.nodes:
            self.nodes[name] = len(self.nodes)
        return self.nodes[name]

    # ---- element entry -------------------------------------------------
    def R(self, a, b, ohms):     self.elements.append(("R", self._node(a), self._node(b), float(ohms)))
    def C(self, a, b, farads):   self.elements.append(("C", self._node(a), self._node(b), float(farads)))
    def V(self, a, b, name="V"):
        self.elements.append(("V", self._node(a), self._node(b), name))
        self.vsrc.append(name)

    def OA(self, np_, nn, nout, name="OA"):
        """Ideal op-amp (nullor): forces V(+) == V(-) and sources whatever
        current the output node needs. One extra unknown, like a source."""
        self.elements.append(("OA", self._node(np_), self._node(nn),
                              self._node(nout)))
        self.vsrc.append(name)

    # ---- matrix assembly ----------------------------------------------
    def build(self):
        n = len(self.nodes) - 1          # ground excluded
        m = len(self.vsrc)                # extra rows: sources AND op-amps
        nsrc = sum(1 for e in self.elements if e[0] == "V")
        G = np.zeros((n + m, n + m))
        Cm = np.zeros((n + m, n + m))
        Bs = np.zeros((n + m, max(nsrc, 1)))   # only real sources are driven

        def stamp(M, a, b, g):
            # node indices are 1-based in `self.nodes`; ground (0) is dropped
            if a: M[a - 1, a - 1] += g
            if b: M[b - 1, b - 1] += g
            if a and b:
                M[a - 1, b - 1] -= g
                M[b - 1, a - 1] -= g

        k = 0; j = 0
        for el in self.elements:
            kind = el[0]
            if kind == "OA":
                _, a, b, o = el
                row = n + k
                if a: G[row, a - 1] += 1.0      # V(+) - V(-) = 0
                if b: G[row, b - 1] -= 1.0
                if o: G[o - 1, row] += 1.0      # output current
                k += 1
                continue
            _, a, b, val = el
            if kind == "R":
                stamp(G, a, b, 1.0 / val)
            elif kind == "C":
                stamp(Cm, a, b, val)
            elif kind == "V":
                row = n + k
                if a: G[row, a - 1] += 1.0; G[a - 1, row] += 1.0
                if b: G[row, b - 1] -= 1.0; G[b - 1, row] -= 1.0
                Bs[row, k] = 1.0
                k += 1
        return G, Cm, Bs, n, m


class DKSolver:
    """Trapezoidal-integrated linear solve, refactorised only when the
    component values change (i.e. when a pot moves)."""

    def __init__(self, circuit, fs):
        self.G, self.C, self.B, self.n, self.m = circuit.build()
        self.fs = float(fs)
        self.reset()
        self.factor()

    def factor(self):
        self.A = self.G + 2.0 * self.fs * self.C
        self.Ainv = np.linalg.inv(self.A)
        self.twoC = 2.0 * self.fs * self.C

    def reset(self):
        N = self.G.shape[0]
        self.x = np.zeros(N)
        self.w = np.zeros(N)

    def step(self, u):
        b = self.B @ np.atleast_1d(u)
        rhs = b + self.twoC @ self.x + self.w
        xn = self.Ainv @ rhs
        self.w = self.twoC @ (xn - self.x) - self.w
        self.x = xn
        return xn

    def run(self, sig):
        out = np.empty((len(sig), self.x.shape[0]))
        for i, s in enumerate(sig):
            out[i] = self.step(s)
        return out


# ---------------------------------------------------------------------
# Fender tone stack (FMV topology)
#
# Nodes:  in -> input     t  -> top of treble pot (after the treble cap)
#         out-> treble wiper / stack output
#         s  -> after the slope resistor
#         b  -> bottom of treble pot, top of bass pot
#         m  -> bottom of bass pot, top of mid pot
# ---------------------------------------------------------------------
def fender_stack(fs, treble=0.5, bass=0.5, mid=0.5,
                 RT=250e3, RB=250e3, RM=10e3, Rs=100e3,
                 C1=250e-12, C2=100e-9, C3=47e-9):
    t = min(max(treble, 1e-4), 1 - 1e-4)
    bq = min(max(bass, 1e-4), 1 - 1e-4)
    mq = min(max(mid, 1e-4), 1e0 - 1e-4)

    ck = Circuit()
    ck.V("in", "0", "Vin")
    ck.C("in", "t", C1)              # treble cap
    ck.R("in", "s", Rs)              # slope resistor
    ck.R("t", "out", RT * (1 - t))   # treble pot, above wiper
    ck.R("out", "b", RT * t)         # treble pot, below wiper
    ck.C("s", "b", C2)               # bass cap
    ck.R("b", "m", RB * bq)          # bass pot
    ck.C("s", "m", C3)               # mid cap
    ck.R("m", "0", RM * mq)          # mid pot
    return ck, DKSolver(ck, fs)


def response(fs, nfft=1 << 16, **kw):
    """Impulse response of the discrete system -> magnitude in dB.
    Tests the running implementation, not an idealised transfer function."""
    ck, dk = fender_stack(fs, **kw)
    out_idx = ck.nodes["out"] - 1
    imp = np.zeros(nfft); imp[0] = 1.0
    y = dk.run(imp)[:, out_idx]
    H = np.fft.rfft(y)
    f = np.fft.rfftfreq(nfft, 1.0 / fs)
    return f, 20 * np.log10(np.abs(H) + 1e-30)


if __name__ == "__main__":
    fs = 96000.0
    f, mag = response(fs, treble=0.5, bass=0.5, mid=0.5)
    print("Fender tone stack, all controls at 50 pct, fs=%g" % fs)
    for hz in [50, 100, 200, 400, 800, 1600, 3200, 6400, 12800]:
        i = np.argmin(np.abs(f - hz))
        print("  %6d Hz  %7.2f dB" % (hz, mag[i]))
