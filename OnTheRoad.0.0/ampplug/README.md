# OnTheRoad Power Amp (milestone 3 preview)

A **single-ended** power tube driving an output transformer whose core is a
Jiles-Atherton hysteresis model. Three nonlinear ports solved simultaneously,
so the plate genuinely loads the primary rather than seeing an assumed
impedance.

Shipped as a **separate** plugin, not folded into OnTheRoad, because OnTheRoad
is working. Folding it in is the last step, not the first.

## Why single-ended, when push-pull is the more faithful amp

Push-pull was built first and is the better circuit: two tubes in opposition,
DC cancelling in the core to 1e-16 of saturation, differential gain 4.756
against a load-line prediction of 4.891.

It measured **15.4-18.7% of a core** and did not fit in a live chain. The
Newton solve is essentially the whole cost, and cost scales with the number of
nonlinear ports, so one tube instead of two is three ports instead of five:

| | ports | cycles/sample | % of a core at 48 kHz |
|---|---|---|---|
| push-pull, 2x | 5 | ~11 700 | 15.4-18.7 |
| **single-ended, 1x** | **3** | **6141** | **9.8** |
| TS-808 pedal, for scale | 3 | ~6200 | ~10 |

## The gap is what makes it possible

Push-pull cancels the standing plate current in the core. A single-ended stage
cannot, so the bias current alone would saturate it -- measured at 94% of
saturation at idle on the first attempt, which is useless.

That is solved physically rather than by subtracting the standing current: the
core is **gapped**, and the gap goes in series with the iron in the magnetic
path.

```
N*i = H_core*le + (B/mu0)*lg
```

The gap dominates the reluctance, so it sets where the idle point sits.
Measured on a real DI at drive 52:

| gap | idle flux | peak flux | |
|---|---|---|---|
| 1.00 mm | 11% | 27% | barely uses the core |
| 0.50 mm | 22% | 49% | |
| **0.25 mm** | **42%** | **82%** | default |
| 0.12 mm | 72% | 129% | runs away |

0.25 mm saturates on transients without living there. Below about 0.12 mm the
idle point is high enough that a transient drives the magnetisation past Ms and
it does not come back -- measured at 765% of saturation. `CORE GAP` is
therefore clamped at 0.2 mm, and there is a hard clamp at |M| <= Ms in the
solver as a second line, counted rather than silent.

## Why it defaults to 1x

Rendered the same DI through the same circuit at 1x and at 8x, and compared:

| | |
|---|---|
| correlation | 1.000000 |
| peak error re signal | **-42.6 dB** |
| rms error re signal | **-60.3 dB** |
| peak flux | 81.9% both |

1x is reference quality for this circuit, so it is the default. 2x is offered
and costs roughly double. Switching refactors the matrices, so it fades down,
switches at the bottom, and fades back up over about 24 ms -- a bare switch
measured as a 1.38 full-scale step, which is a loud click.

## What to listen for

- `CORE FLUX` reads peak |B| as a percentage of saturation, with a 250 ms
  decaying peak hold. At the default it idles near 42% and peaks in the 80s.
- `HYSTERESIS` off replaces the core with its single-valued anhysteretic curve
  (c = 1 exactly, taken as a limit -- substituting c = 1 divides by zero and
  reads as exactly 0% flux). Same saturation, no memory. That is the A/B that
  isolates what the hysteresis itself contributes.
- Smaller `CORE GAP`, smaller `CORE AREA` or fewer `TURNS` all saturate
  earlier. The gap is the one with the most authority.

## Validation

Every control range in the TTL was swept before being shipped: gap 0.2-2.0 mm
x area 0.1-20 cm2 x drive -20..60 dB x 82..8000 Hz, 1890 configurations,
22.7 M samples. See `../doc/milestone3.md` for the convergence table and the
residual distribution.

## Not done yet

This is the power stage only. The preamp triode chain, the tone stack
reconnection and the phase inverter from the milestone 3 brief are not in this
plugin, and it is not yet chained to Black Bird.
