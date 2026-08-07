# OnTheRoad 0.0 — Milestone 1: DK framework + Fender tone stack

Nodal DK-method circuit simulation. Milestone 1 is deliberately linear so the
MNA assembly and discretisation are validated before any nonlinear solver
exists to confuse the picture.

## What is built

`proto/dk.py`

- `Circuit` — netlist entry, stamps R / C / V into modified nodal analysis
- `DKSolver` — trapezoidal (bilinear) integration, per-sample linear solve
- `fender_stack()` — FMV topology with the three pots as parameters

System solved each sample:

```
(G + 2C/T)·x[n] = B·u[n] + (2C/T)·x[n-1] + w[n-1]
w[n]            = (2C/T)·(x[n] - x[n-1]) - w[n-1]
```

## Validation against ngspice

Identical netlist in `spice/fender_stack.cir`, ngspice `.ac` versus the
impulse response of the running discrete implementation.

| freq | ngspice | DK 48k | DK 96k | DK 192k |
|---|---|---|---|---|
| 20 | −6.470 | −6.470 | −6.471 | −6.471 |
| 100 | −11.250 | −11.268 | −11.219 | −11.219 |
| 400 | −22.633 | −22.634 | −22.634 | −22.634 |
| 1600 | −11.187 | −11.185 | −11.207 | −11.211 |
| 6400 | −6.117 | −6.046 | −6.098 | −6.111 |
| 15000 | −5.595 | −5.524 | −5.575 | −5.590 |

Max error 20 Hz–15 kHz: **0.072 dB at 48 kHz**, 0.055 dB at 192 kHz. The
residual is dominated by bin-nearest comparison between a log-spaced AC sweep
and a linear FFT grid, not by the solver.

Note this validates the **solver**, not the **topology** — both sides run the
same netlist. Topology is corroborated separately by the response having the
correct FMV character (see below).

## Control behaviour

All at 96 kHz, others at 50%, dB:

```
TREBLE      80Hz    200     400     800    2000    5000
   0.0     -9.66  -15.47  -20.12  -23.33  -24.42  -23.95
   1.0    -10.18  -18.68  -19.32  -11.28   -4.26   -0.99

BASS
   0.0    -25.63  -23.68  -20.22  -15.43   -9.49   -6.41
   1.0     -9.28  -17.24  -23.07  -17.11   -9.80   -6.47

MID
   0.0    -10.17  -18.06  -30.84  -19.05  -10.61   -7.08
   1.0     -9.60  -15.71  -18.74  -15.24   -9.07   -5.96
```

Correct FMV signature:

- Fixed ~−6 dB insertion loss even wide open — the stack is passive and lossy.
- Deep mid scoop centred ~400 Hz.
- **Controls interact.** Bass at 0 moves the 400 Hz region by 2.4 dB; treble
  changes the depth of the mid notch. This interdependence is the whole point
  of modelling the network instead of using three independent filters.
- Mid control spans only ~12 dB (−30.8 to −18.7 at 400 Hz) because the stock
  mid pot is 10 kΩ. This is the classic Fender limitation; a 25 kΩ mid pot is
  the usual modification and is a one-line change here.

## Architecture decision: pot changes

Rebuilding the matrices and re-inverting on a pot move costs **41 µs** for the
6×6 system in numpy. A hand-rolled 6×6 LU in C is roughly 1–2 µs. Against a
256-sample block at 48 kHz (5.3 ms) that is under 0.04% — so recomputing
directly on parameter change is affordable and **no precomputed interpolation
grid is needed**. That was the main open architectural question and it is
settled for circuits of this size.

Larger circuits (a full amp with several nonlinear stages) will need
re-checking, since the inverse is O(n³).

## Next

- Milestone 2: nonlinear ports. Newton–Raphson with analytic Jacobian, warm
  started from the previous sample, step limiting on the diode exponential.
- Validate against ngspice `.tran` on a diode clipper with a known
  Lambert-W closed form, then a Tube Screamer feedback-clipper stage.
- Port to C once the maths is settled. Eigen is available, but at 6×6 a
  hand-rolled solve will beat it.
