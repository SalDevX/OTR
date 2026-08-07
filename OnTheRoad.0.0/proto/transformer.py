"""
Output-transformer magnetising branch as a DK port device.

The discretised branch turns out to be affine in the port voltage:

    lambda[n] = lambda[n-1] + (T/2)(v[n] + v[n-1])
    B[n]      = B_hist + kB*v[n],           kB = T/(2*N*A)
    H[n]      = B[n]/mu0 - M[n]
    i[n]      = H[n]*le/N
              = G_m*v[n] + (le/N)(B_hist/mu0 - M[n]),  G_m = le*kB/(N*mu0)

so G_m is a constant conductance and every bit of the nonlinearity lives in
M. That gives two implementations worth comparing:

  LAGGED    M taken from the previous sample during the solve. The branch is
            then a plain linear element -- it adds no Newton unknown at all.
            The state itself is still converged after the solve, so only the
            coupling is first order.

  IMPLICIT  M solved to convergence inside currents(), making i(v) a genuine
            nonlinear function of the port voltage. Its derivative is

                di/dv = (le*kB/N) * (1/mu0 - dM/dB)

            which needs only dM/dB -- already available. No second derivatives
            of the Langevin function, and still one port, not two.

Yeh leaves hysteresis as open work precisely because it "cannot be represented
as static". This is the extension: the device is memoryless *within a sample*
by construction, and the memory is carried in B_prev/M_prev across samples.
"""

import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ja import MU0, JilesAtherton

# A push-pull output transformer: ~8 k primary, 3000 turns, 6 cm2 core,
# 30 cm magnetic path. Deluxe-Reverb class iron.
OT = dict(N=3000.0, A=6e-4, le=0.30)


class MagCore:
    """Nonlinear magnetising inductance. One DK port."""

    nports = 1

    def __init__(self, fs, ja=None, implicit=True, **geom):
        g = dict(OT)
        g.update(geom)
        self.N, self.A, self.le = g["N"], g["A"], g["le"]
        self.ja = ja if ja is not None else JilesAtherton()
        self.implicit = implicit
        self.T = 1.0 / fs
        self.kB = self.T / (2.0 * self.N * self.A)
        self.Gm = self.le * self.kB / (self.N * MU0)
        self.reset()

    def reset(self):
        self.B_prev = 0.0
        self.v_prev = 0.0
        self.M_prev = 0.0
        self.g_prev = self.ja.dm_db(0.0, 0.0, 1.0)
        self.B_hist = 0.0
        self.inner = []

    # ---- state ---------------------------------------------------

    def _solve_M(self, B, iters=60):
        """Trapezoidal in B for M given the new flux density."""
        dB = B - self.B_prev
        d = 1.0 if dB >= 0.0 else -1.0
        M = self.M_prev + self.g_prev * dB
        n = 0
        for n in range(1, iters + 1):
            g = self.ja.dm_db(B / MU0 - M, M, d)
            new = self.M_prev + 0.5 * (self.g_prev + g) * dB
            if abs(new - M) < 1e-13 * max(1.0, abs(new)):
                M = new
                break
            M = new
        g = self.ja.dm_db(B / MU0 - M, M, d)
        return M, g, n

    # ---- DK device interface -------------------------------------

    def begin(self):
        """Called once per sample, before the Newton solve."""
        self.B_hist = self.B_prev + self.kB * self.v_prev

    def currents(self, v):
        B = self.B_hist + self.kB * v[0]
        if self.implicit:
            M, _, n = self._solve_M(B)
            self.inner.append(n)
        else:
            M = self.M_prev
        return np.array([(B / MU0 - M) * self.le / self.N])

    def jac(self, v):
        if not self.implicit:
            return np.array([[self.Gm]])
        B = self.B_hist + self.kB * v[0]
        _, g, _ = self._solve_M(B)
        return np.array([[self.le * self.kB / self.N * (1.0 / MU0 - g)]])

    def commit(self, v):
        """Called once per sample, after the solve. The state is always
        converged here, so the lagged variant differs only in the coupling."""
        B = self.B_hist + self.kB * v[0]
        M, g, _ = self._solve_M(B)
        self.B_prev, self.M_prev, self.g_prev = B, M, g
        self.v_prev = v[0]

    # ---- readout -------------------------------------------------

    @property
    def B(self):
        return self.B_prev

    @property
    def H(self):
        return self.B_prev / MU0 - self.M_prev
