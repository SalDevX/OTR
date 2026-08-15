# The clipper, finally validated against ngspice — 2026-08-15

**Result: the clipper matches ngspice on the same netlist to within 0.8 dB
across H3..H9.** It is the last stage in the bundle that had no reference
validation — the tone stack has 0.072 dB, the triode -74.8 dB, and `ts.h`
claimed nothing.

## Why it was run

The user reported "pronounced fizz" and a "morphing, phasing whauu whauu" on
chord attacks, worse with the clipper on and worse again with the triode at
full. Ruled out first, each by measurement:

| suspect | test | result |
|---|---|---|
| the ADAA just switched on | harmonic-vs-time with it off | identical |
| oversampling ratio | same test at 4x, 8x, 16x | identical to 0.1 dB |
| the nullor lookup table | instrumented `tbl_miss` | 0 at every drive |
| the triode | stage in isolation | smooth, monotonic, 2-11 dB |
| the power stage | stage in isolation | smooth, monotonic, 2-14 dB |
| the cab, mic, voicing | user confirmed CABINET off, FACTORY | not in the path |

That left the clipper, and it had never been checked against anything.

## The measurement, and the mistake in it

Netlist built from `ts.h`'s own constants and stamps: RF 51k, RDRV 500k
(linear taper, `rf + drive*rdrv`), R4 4.7k, C3 47n, C4 51p across the
feedback, diodes across the feedback resistor, R8 1k, C5 0.22u, Is 2.52n,
n 1.752, ideal op-amp as a 1e6 VCVS for the nullor.

**First pass showed an 8.5 dB deficit in H3 and a harmonic series falling off
less than half as fast** — which reads exactly like a fizz defect:

```
        H3      H5      H7      H9     H3->H9 falloff
spice  -13.9   -21.4   -27.2   -32.1      18.2 dB
ours   -22.4   -25.2   -28.3   -30.7       8.3 dB
```

Both sides were verified converged before believing it — ngspice identical
across a 4x finer timestep, 100x tighter `reltol` and a 10x different op-amp
gain; ours identical at 4x/8x/16x.

**It was wrong, and the tell was that the error was CONSTANT.** Output level
sat 7.58 dB below spice at every input from 0.0005 to 0.25 — a 500:1 range,
spanning no conduction to hard clipping. A nonlinear defect cannot be
level-independent. A linear one can.

The plugin's output is not the clipper's output. It is clipper -> **FMV tone
stack** -> `level` makeup, and the netlist stopped at the clipper. Measuring
that path on its own and putting spice's harmonics through it:

```
   H    spice raw   +stack    ours     residual
  H3      -13.9     -22.5    -22.4    +0.13 dB
  H5      -21.4     -25.6    -25.2    +0.41 dB
  H7      -27.2     -27.5    -28.3    -0.84 dB
  H9      -32.1     -30.0    -30.7    -0.67 dB
```

## And that is where the fizz comes from

The correction is the answer. The tone stack at noon:

```
   H1   147 Hz  -10.1 dB
   H3   440 Hz  -18.7 dB   <- the scoop lands on the third harmonic
   H7  1028 Hz  -10.3 dB
   H9  1322 Hz   -8.0 dB   <- 10.7 dB louder than the third
```

The clipper generates a 3rd-dominant series. The FMV scoop attenuates the 3rd
by 10.7 dB more than the 9th, and hands on an upper-harmonic-heavy one. That
is fizz, it is what a real blackface stack does to a real overdrive, and it is
on the tone controls:

```
  bass mid treble    H3      H9     H9-H3
  0.5 0.5 0.5      -18.7    -8.0   +10.7 dB
  0.5 0.9 0.3      -15.3    -9.8    +5.5 dB
  0.5 1.0 0.0      -13.2   -13.8    -0.6 dB
```

MID up and TREBLE down flattens the tilt by 11 dB and returns the harmonic
series to the shape the clipper actually produces.

## For whoever measures this stage next

- **The plugin's output is never a single stage.** Anything compared against a
  netlist has to include the tone stack and `level`, or be taken with
  `clip_on=0` first to characterise what follows.
- **A level-independent error is a linear error.** That one fact turned a
  false defect into a five-minute fix. Sweep the drive before believing any
  nonlinear discrepancy.
- The `tbl_miss` counter in `ts.h` is never read by anything. It was useful
  here and cost three lines to instrument; consider publishing it like
  `solver_nc`.
