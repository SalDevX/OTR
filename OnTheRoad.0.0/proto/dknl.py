"""
OnTheRoad — nonlinear nodal DK, prototype (milestones 2-3).

Adds nonlinear ports to the linear framework in dk.py.

With the linear system A·x = b + (nonlinear contributions), and the nonlinear
devices attached at ports whose voltages are v = Nv·x, KCL puts -Nv'·i(v) on
the right-hand side:

    A·x = b - Nv'·i(v)                       (1)
    v   = Nv·x                               (2)

Substituting (1) into (2) collapses the whole circuit to a fixed-point
equation in the port voltages alone, whatever the circuit size:

    v = p + K·i(v)      p = Nv·A^-1·b       K = -Nv·A^-1·Nv'

Solved by Newton:  F(v) = v - p - K·i(v),  J = I - K·(di/dv).

Milestone 3 generalises di/dv from a diagonal to a full matrix. A triode is a
two-port device whose plate current depends on the grid voltage -- that partial
is the transconductance -- so a diagonal derivative cannot express it. Devices
declare `nports` and supply `currents(v)` and `jac(v)` over their own slice.

p changes every sample; K is constant until a component value changes, so it
is precomputed alongside A^-1.
"""

import numpy as np
from dk import Circuit, DKSolver


# ---------------------------------------------------------------------
# devices
# ---------------------------------------------------------------------

class _OnePort:
    """Adapter so a scalar device presents the multi-port interface."""

    nports = 1

    def currents(self, v):
        return np.array([self.i(v[0])])

    def jac(self, v):
        return np.array([[self.di(v[0])]])


class DiodePair(_OnePort):
    """Antiparallel diodes: i = 2·Is·sinh(v / (n·Vt)).

    Symmetric, so it produces odd harmonics only -- the classic soft
    feedback clipper. `single()` gives one diode instead."""

    def __init__(self, Is=2.52e-9, n=1.752, Vt=0.02585, single=False):
        self.Is, self.n, self.Vt, self.single = Is, n, Vt, single
        self.vth = n * Vt

    def i(self, v):
        a = np.clip(v / self.vth, -80.0, 80.0)
        if self.single:
            return self.Is * (np.exp(a) - 1.0)
        return 2.0 * self.Is * np.sinh(a)

    def di(self, v):
        a = np.clip(v / self.vth, -80.0, 80.0)
        if self.single:
            return (self.Is / self.vth) * np.exp(a)
        return (2.0 * self.Is / self.vth) * np.cosh(a)


# ---------------------------------------------------------------------
# solver
# ---------------------------------------------------------------------

class NLSolver(DKSolver):
    """Linear DK plus Newton-solved nonlinear ports."""

    def __init__(self, circuit, fs, ports, devices,
                 tol=1e-12, maxit=100, vstep=0.5, rtol=1e-12):
        self.ports = ports          # [(node_a, node_b), ...] 0 == ground
        self.devices = devices
        self.tol, self.maxit, self.vstep, self.rtol = tol, maxit, vstep, rtol
        self._sl = None
        super().__init__(circuit, fs)
        self._sl = self._slices()
        got = sum(getattr(d, "nports", 1) for d in devices)
        if got != len(ports):
            raise ValueError("devices declare %d ports, %d given"
                             % (got, len(ports)))
        self.vprev = np.zeros(len(ports))
        self.iters = []

    def factor(self):
        super().factor()
        Nsys = self.G.shape[0]
        P = len(self.ports)
        Nv = np.zeros((P, Nsys))
        for k, (a, b) in enumerate(self.ports):
            if a: Nv[k, a - 1] = 1.0
            if b: Nv[k, b - 1] -= 1.0
        self.Nv = Nv
        self.K = -Nv @ self.Ainv @ Nv.T
        self.I_P = np.eye(P)

    def step(self, u):
        for d in self.devices:
            if hasattr(d, "begin"):
                d.begin()
        b = self.B @ np.atleast_1d(u)
        rhs = b + self.twoC @ self.x + self.w
        p = self.Nv @ (self.Ainv @ rhs)

        # Newton on the port voltages, warm started from the last sample
        v = self.vprev.copy()
        it = 0
        for it in range(1, self.maxit + 1):
            i_nl = self._currents(v)
            F = v - p - self.K @ i_nl
            # Scale-aware: milestone 2's ports swing ~1 V, so an absolute
            # 1e-12 was fine. A plate or transformer primary swings hundreds
            # of volts, where the same absolute figure is ~1e-14 relative --
            # below double precision, so the loop can never satisfy it and
            # silently runs to the iteration cap on every sample. The scale
            # has to include p as well as v: at a zero crossing v is tiny
            # while the open-circuit drive behind it is still hundreds of
            # volts, and the residual carries that magnitude.
            scale = max(np.max(np.abs(v)), np.max(np.abs(p)))
            if np.max(np.abs(F)) < self.tol + self.rtol * scale:
                it -= 1
                break
            # J = I - K (di/dv). The derivative block is a full matrix, not a
            # diagonal: a triode's dIp/dVgk is the transconductance, so a
            # diagonal Jacobian cannot represent a two-port device at all.
            J = self.I_P - self.K @ self._jac(v)
            dv = np.linalg.solve(J, -F)
            big = np.max(np.abs(dv))
            if big > self.vstep:
                dv *= self.vstep / big
            v = v + dv
        self.iters.append(it)
        self.vprev = v

        i_nl = self._currents(v)
        xn = self.Ainv @ (rhs - self.Nv.T @ i_nl)
        self.w = self.twoC @ (xn - self.x) - self.w
        self.x = xn
        # devices carrying state across samples commit it here, once the port
        # voltages are final -- this is where hysteresis memory lives
        for d, sl in zip(self.devices, self._sl):
            if hasattr(d, "commit"):
                d.commit(v[sl])
        return xn

    # ---- device assembly over possibly multi-port devices ----------

    def _slices(self):
        out, k = [], 0
        for d in self.devices:
            n = getattr(d, "nports", 1)
            out.append(slice(k, k + n))
            k += n
        return out

    def _currents(self, v):
        out = np.zeros(len(v))
        for d, sl in zip(self.devices, self._sl):
            out[sl] = d.currents(v[sl])
        return out

    def _jac(self, v):
        J = np.zeros((len(v), len(v)))
        for d, sl in zip(self.devices, self._sl):
            J[sl, sl] = d.jac(v[sl])
        return J

def build(circuit, fs, ports, devices, **kw):
    return NLSolver(circuit, fs, [(circuit.nodes[str(a)],
                                   circuit.nodes[str(b)]) for a, b in ports],
                    devices, **kw)
