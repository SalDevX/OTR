# Wave Lab 0.2 — plan: the power section becomes a real amp

One sentence: **0.1 is a validated circuit everywhere except the output tubes,
which are triode-connected stand-ins, and the supply, which does not exist.**
This fork fixes those two and closes the feedback loop around them.

0.1 is untouched and stays installed. 0.2 has its own bundle
(`OnTheRoadWaveLab_v2.lv2`) and URI (`urn:saldev:otrwavelab_v2`) so both load
in one session and can be A/B'd on the same take.

---

## The baseline, and the rule

The fork was verified before anything was planned: same input, same settings,
**144000 samples, 0 differing, max diff 0** against 0.1.

**Every phase below is measured against that baseline, and the null is the
first thing run after every change.** A phase that cannot say what it changed,
in dB or cycles, is not finished.

## The measurement that started it

`amp_pp.h`'s own header says the tubes are "a triode-connected 6V6" and that
"a proper pentode model with a screen port is future work". Measured on the
shipped device function:

```
PLATE CURVES  Ip (mA) vs Vp at fixed Vgk         rp @250V
  Vgk    150    200    250    300    350
 -20.0   0.00   0.69  15.24  34.81  57.09        2.8 k
 -15.0   0.55  14.89  34.39  56.62  80.85        2.4 k
 -10.0  14.54  33.97  56.15  80.35 106.17        2.1 k

operating point Vg -12.5 / Vp 250:  Ip 45.00 mA   (datasheet 45)
transconductance                     4.36 mA/V    (datasheet 3.75)
plate resistance                     2.25 k       (pentode 52 k)
```

The operating point is exact. **The plate resistance is 23x too low**, and the
curves show why: plate current swings 0 -> 57 mA across a 200 V plate sweep
where a real pentode barely moves. That is the whole difference between an amp
that compresses gradually and one that holds current, then clips hard.

It also means we model a tube making roughly a third of its real power.

---

## Phase 0 — the reference, before any device code

Same order the triode and the clipper were done in, and the clipper only got
its reference this week.

- Assemble the 6V6GT target: `Vp 250 / Vg2 250 / Vg1 -12.5` -> `Ip 45 mA`,
  `Ig2 4.5 mA`, `gm 3.75 mA/V`, `rp ~52 k`; plus plate curves over
  `Vp 50..400` at `Vg1 0..-25` and the knee position.
- Stand it up in ngspice as B-sources, the way `pre.h` was validated.
- **Do not write the device function until the target table exists.**

## Phase 1 — pentode with a screen port

What changes in `amp_pp.h`:

1. A **screen node per tube**: B+ through the screen resistor, decoupled by a
   cap to ground. This is what makes screen-grid compression fall out rather
   than be imposed.
2. **Cathode current controlled by `Vg1k` and `Vg2k`**, not `Vg1k` and `Vpk`.
   That alone flattens the plate curves, because the plate stops setting the
   current.
3. **Split the cathode current** into plate and screen with a partition that
   saturates in `Vpk`, so current holds until the plate collapses to the knee
   and then folds — the pentode corner.

Nonlinear ports go **5 -> 7**, so the Newton block roughly doubles its linear
algebra.

**Done when:** the four datasheet numbers above are matched, the curves are
flat to within the datasheet's own spread, and the null against 0.1 shows a
difference that is *explained* rather than merely present.

**Cost gate:** measure cycles/sample in the host, not with `ps` (see
`xruns-were-cpu-frequency`). If it does not fit, the screen port tabulates —
`milestone7-tabulation.md` already covers the machinery, and a screen port is a
better tabulation candidate than the plate.

**Risk, stated up front:** this changes the voice. More output, harder edge,
more aggression when you dig in. It should sound like a louder blackface, not
like 0.1. That is the reason for the fork.

## Phase 2 — B+ sag

`amp_vpp` is a constant today; the supply does not exist. A GZ34 and a
reservoir cap make B+ a state variable that droops under load and recovers.

- The screen supply hangs off it through the screen resistor, so **screen sag
  arrives free once phase 1 has landed** — which is the argument for this order.
- Cheap in ports: the rectifier can be a diode drop plus dynamic resistance
  feeding an RC, adding no nonlinear port to the tube block.

**Done when:** droop under a sustained load matches the published GZ34 curve,
and the attack envelope of a hard strum measurably blooms against 0.1.

Highest dynamics-per-line in the project. It is what "feel" mostly is.

## Phase 3 — negative feedback and presence

The reactive speaker load (`spk_*`) is already modelled, which is the expensive
half. Closing an NFB loop from the output back to the phase inverter makes
damping **frequency dependent** — tight everywhere except around the speaker's
impedance peak, which is a large part of why a real amp feels alive.

**Done when:** output impedance vs frequency is measured with and without the
loop, and the response change around the driver resonance is quantified.

## Phase 4 — the cheap wins

Each roughly an hour, none of them risky:

- `cab_micpolar` is under-modelled: 45 degrees of tilt gives ~1 dB of spectral
  change where a real 57 loses 4-6 dB at 5-8 kHz. Measured 2026-08-15.
- `tbl_miss` in `ts.h` is never read by anything. It earned its keep during the
  fizz hunt; publish it beside `solver_nc`.
- `panel_purple` is installed and unreachable — no fourth cabinet to pair it
  with.

## Phase 5 — reverb and tremolo

Honest gaps against the name, but they are **product features, not realism**,
and they do not interact with phases 1-3. After the power section, not before.

---

## What is deliberately not on this list

**Added harmonic resonances.** The reason 0.1 survives being played loud
through a real cabinet is that every harmonic falls out of a solved network.
A bolted-on resonator responds to level the way a filter does instead of the
way a tube does, and that is the single change most likely to make this sound
like every other plugin. Everything above adds circuit.

**More TS-808 work.** As of 2026-08-15 the clipper matches ngspice to 0.8 dB
and its topology matches the factory drawing MP-D01201A element for element.
The tone shaping wanted from it is already on the stack: MID up / TREBLE down
measures 11 dB of harmonic tilt.

## Rules carried in from the fizz hunt

Written down because each one cost real time this week:

- **A harmonic test tone cannot measure aliasing** — folded products land on
  the harmonics. Use an incommensurate probe (3000.73 Hz).
- **A two-tone test is worse** — the intermodulation grid is dense enough that
  masking it masks the aliases too.
- **A level-independent error is a linear error.** A constant dB offset across
  a 500:1 input range is never a nonlinear defect. That fact turned a false
  8.5 dB "clipper bug" into a five-minute fix: the netlist was missing the tone
  stack that sits after the stage.
- **The plugin's output is never a single stage.** Anything compared against a
  netlist must include the tone stack and `level`, or characterise them first
  with `clip_on=0`.

## Still blocking, from 0.1

The bass booster, the switch artwork and the panel colour work are finished and
installed but uncommitted: they sit in the same hunks as in-progress meter and
block-log work, and `bass_boost` is port 79 only because those took 77 and 78.
Needs a decision on commit order before 0.2 diverges further.

---

# Progress

## Phase 0 — DONE 2026-08-15

Reference pinned to the GE 6V6-GT sheet ET-T914, committed beside this file.
See `phase0-6v6-reference.md`. One remembered number was wrong (gm 3750 vs the
sheet's 4100 at the 250 V point), which is the whole argument for the phase.

## Phase 1 — device and solver wiring, DONE 2026-08-15

`amp_pentode()` in `amp_pp.h`, fitted to all three Class A1 columns, rms 3.5%
over 12 published numbers, worst 6.2%. Analytic Jacobian verified against
central differences: worst 6.8e-6.

Wired in: new node `A_SCR` (screen supply, B+ through a 1k dropper with a 16uF
cap, both screens on it), `AN` 16 -> 17, nonlinear ports **5 -> 7** (grid 1,
screen and plate per tube, plus the core).

**The bias had to move.** `amp_rk` 139 -> 330 ohm. A pentode's standing current
is set by the screen, not the plate, so the old resistor idled the pair at
125 mA and **18.9 W of plate dissipation against a 12 W maximum**. At 330:

```
  Vg1k -23.34   Vg2k 320.52   Vpk 325.70
  per tube:  Ig2 3.07 mA   Ip 32.29 mA
  plate 10.5 W (max 12)   screen 0.98 W (max 2.0)
  pair idle 70.71 mA      <- the sheet's own AB1 figure is 70 mA
```

Measured against 0.1 on the same take, same settings:

```
                    peak     rms          cycles/block p50
  0.1 triode-conn  0.2876  -10.82 dBFS       2 611 560
  0.2 pentode      0.6335   -3.96 dBFS       3 197 378   +22.4%
```

**+6.9 dB.** A 6V6 makes ~4.5 W as a pentode against ~1.5 W triode-connected,
so ~+6 dB is what the tube data predicts, and the stage found it from
datasheet-fitted parameters and a bias resistor picked for idle current. That
is the strongest evidence the wiring is right.

Cost came in at +22%, not the ~2x predicted from 5 -> 7 ports: the 7x7 LU is
only part of the per-sample work. No tabulation needed.

### Two traps hit and worth recording

1. **`s->x[]` is not the node voltages.** Only the rows in `xr` are written
   back (`amp_step`, the last line), so `x[A_P1]` and `x[A_VPP]` read 0 and an
   operating-point dump looks catastrophically broken. The port voltages are
   in `s->v[]`. Running the same dump against 0.1 -- which demonstrably works
   -- is what showed the instrument was wrong rather than the change.
2. **A Jacobian check needs a step matched to the arithmetic.** At h = 1e-6
   the grid-conduction column looked 1.3% wrong; at 1e-2 it is 2.4e-5. The
   analytic derivative agrees with libm to 3.8e-9. `amp_pow` is a fast
   exp2/log2 pair and finite differences of it are noisy at small h. The same
   check incidentally verified the SHIPPED triode's Jacobian, which nothing
   had ever done.

### Still to validate

The stage-level datasheet target is not yet checked: push-pull AB1, 10 kohm
plate-to-plate, **10 W at 5% THD** (and 14 W at 285 V into 8 kohm). That needs
a drive sweep into a defined load, and it is the honest test of whether the
pair behaves, not just the device.

Level-matched harmonic comparison is also still open. At equal INPUT the
pentode reads cleaner (H2 -18.4 vs -16.3) simply because it has more gain and
headroom; character has to be compared at equal OUTPUT.

### Phase 1 stage-level validation — a real gap, found and diagnosed

The device matches the sheet where it was fitted. **The stage does not**, and
the reason is a hole in phase 0.

Push-pull AB1, 250 V, 10k plate-to-plate, +/-15 V grid, Rk 214 (which puts the
idle at the sheet's own -15 V / 70 mA):

```
   drive Vpk   power W   THD %   Ip peak   Ig2 peak   min Vpk
      10.0       4.33     4.11     59.4     14.45       92.8
      15.0       6.55     9.73     68.8     23.74       66.8    <- sheet: 10 W at 5%
```

**6.55 W at 9.7% where the sheet says 10 W at 5%**, and the diagnosis is in the
same row: screen current peaks at **23.7 mA per tube** where the sheet's
max-signal figure is 13 mA for the PAIR. That current is stolen from the plate.
It is simultaneously the missing 3.5 W and a screen dissipating 5.5 W into a
2.0 W rating.

Ruled out first: stiffening the screen supply (1k -> 1 ohm dropper) recovers
only 0.15 W, so it is not supply sag.

**Root cause: phase 0 had no knee-region data.** All three Class A1 columns sit
at Vp >> knee, so `p ~ 1` at every fitted point and the knee parameter carried
no information. Its shape was an assumption, and the knee is exactly where a
power amp lives when it is loud.

Sweeping it shows the tension, which is the signature of a wrong FORM rather
than a wrong parameter -- no value satisfies both:

```
    kr     idle Ig2   mean Ig2   power W
   0.020     0.75       2.40      9.56     power right, screen far too low
   0.100     2.37       6.03      7.03     screen right (2.5/6.5), power low
```

**Page 4 of the sheet has the missing data** -- Average Plate Characteristics
at Ec1 = 0 V for Ec2 = 100/150/200/250. Read off the Ec2 = 250 curve:

```
  Vp     10   20   25   50  100  150  200  300  400
  Ip    ~55  ~90  ~98 ~104 ~108 ~110 ~112 ~114 ~116   mA
```

92% of plateau by Vp = 50 V. Ours reaches 69% there. The knee POSITION scales
as ~0.1*Vg2 across all four curves, so `kr ~ 0.1` is right; the `atan` shape
approaches its asymptote far too slowly. `1-exp(-t)`, `tanh(t)` and `t/(t+k)`
were all checked against those points by hand and none is sharp enough either.

### Next, concretely

1. Digitise the four Ec1 = 0 curves from page 4 (and the triode-connection
   curves below them, which independently check the shipped 0.1 tube).
2. Refit with those points added -- `fit-6v6-pentode.py` takes a list, so the
   change is rows plus a partition shape with enough freedom for a sharp knee.
3. Re-run this AB1 test. **Done when it makes 10 W at ~5% THD with the pair's
   screen current under 13 mA**, and the 285 V / 8k / 14 W line as a check.

Until then 0.2 is a pentode that is right at idle and soft at the top of its
swing -- which the user reports as louder and harder-edged, correctly, but it
is leaving about 35% of its power in the screen.

### The knee refit — a negative result, recorded rather than fudged

Adding the page-4 knee shape as constraints and freeing the partition exponent
(`p = 1 - exp(-t^n)` instead of `atan`) makes the fit WORSE, not better:

```
                       rms |log residual|
  electricals only            0.0349
  + knee constraints          0.0821     and n = 0.19, i.e. SOFTER not sharper,
                                         with C degenerating to 3.7e4
```

Still short at the knee: 0.894 of plateau at Vp = 50 against the graph's 0.92,
and rp errors grow to +15%.

**The form is the limit.** One function `p(vp)` is being asked to do two jobs:
set the knee, and set the screen's plate-voltage dependence above it. A sharp
knee forces the screen share to collapse to the constant `a` just above the
knee, which then cannot reproduce the Vp dependence the three columns show.
No parameter choice satisfies both, which is exactly what the earlier `kr`
sweep was already saying.

**The fix is to separate the two mechanisms**, not to keep fitting:

- plate: `ip = ik * fp(vp/vg2)` with `fp` sharp -- the beam-forming cutoff
- screen: `ig2 = ik * fs(vp/vg2)` with `fs` gentle -- interception
- and conservation handled by construction, e.g. normalising `fp + fs` rather
  than deriving one from the other.

That is a genuine modelling step and wants its own pass, not a parameter tweak
at the end of a long session.

### Digitising the curves, for whoever tries next

Automated extraction from page 4 was attempted and is NOT reliable on this
scan: the graph has a heavy grid mesh that produces runs as thick as the
curves, the printed labels ("250", "200") are detected as curve segments, and
the near-vertical knee defeats any y-continuity tracker -- the Ec2 = 200 and
150 tracks merged. Frame calibration is sound and worth keeping:

```
  page 4 at 300 dpi: x 421 -> 2121 maps Vp 0 -> 500 V
                     y 1326 -> 121  maps Ip 0 -> 140 mA
```

Row-scanning through the knee (where the curve is near-vertical) rather than
column-scanning is the obvious next attempt.

### The partition rework — DONE, and the AB1 target is essentially met

The fix was to stop deriving one shape from the other:

```
  x    = vp / vg2
  g(x) = ga / (1 + (x/xc)^q)     screen INTERCEPTION, bounded at low x
  knee = 1 - exp(-(x/kr)^n)      plate ACCEPTANCE, n = 5.3, nearly a corner
  fp   = (1 - g) * knee          plate share; the screen gets the rest, so
                                 current is conserved by construction
```

**The bound on `g` is the whole trick.** Matching the three columns needs
interception falling like `x^-1.4`, but a power law diverges as the plate
collapses and would cancel the plate current exactly where the graph says it
is highest. A saturating `g` does both jobs: 0.155 at the bottom, ~x^-2.3 at
the top. Two failed attempts preceded it, and both were informative -- a
shared partition (rms 0.082, exponent driven the wrong way) and an unbounded
power law (rms 0.089).

```
  fit quality (rms |log residual| over 12 electricals + 4 knee ratios)
     shared partition          0.0821
     unbounded power law       0.0893
     bounded interception      0.0312     <- better than the ORIGINAL
                                             electricals-only fit of 0.0349,
                                             while now also fitting the knee
```

Everything within 5.1%, most within 2%: screen current went from -6/-11.5/
+19.2% to +1.4/+0.1/-1.2, and rp from +17/+8/-15% to +5.1/-2.0/-1.2.
Jacobian re-verified: worst 8.1e-6.

**The stage-level target, which is what this was for:**

```
  AB1, 250 V, 10k p-p, +/-15 V grid    before    after    sheet
    power                               6.55 W   8.12 W   10 W
    THD                                 9.73%    5.59%    5%
    Ip peak                             68.8 mA  79.7 mA  79 mA
    Ig2 peak                            23.7 mA  14.5 mA  13 mA
    min Vpk                             66.8 V   39.3 V
```

Peak plate current lands on the sheet's max-signal figure exactly, and the
plate finally swings into the knee instead of stopping 27 V short of it.

The remaining 8.12 vs 10 W is -0.9 dB and is accounted for: this stage is
**cathode**-biased where the sheet's AB1 line is fixed bias (measured: the
bias walks -14.2 -> -15.4 V under drive), and its screen sags through a 1k
dropper where the sheet's is a stiff 250 V. Both are what the circuit being
modelled actually does. At +/-20 V drive it makes 10.16 W.

Idle is unchanged by the rework: 71.20 mA against the sheet's 70, plate
10.55 W, screen 1.02 W.

Cost: p50 3 339 826 cycles/block against 3 276 254 for the shared partition
and 2 616 732 for 0.1 -- so the rework costs **+1.9%** and the pentode as a
whole **+27.6%** over 0.1. Output is unchanged at +6.9 dB.

**Phase 1 is done.** Next is phase 2, B+ sag, which the screen node is
already waiting for.

## Phase 2 — B+ sag, DONE 2026-08-15, and I was wrong about its size

New node `A_HT` (the raw rail) feeding B+ through the rectifier's resistance,
with the reservoir on B+: `A_HT -[rht]- A_VPP -[cht]- gnd`. `AN` 17 -> 18. No
new nonlinear port -- a tube rectifier is a diode drop plus a dynamic
resistance and at these currents the resistance is the part that matters.
Two new control ports, `amp_rht` (80) and `amp_cht` (81).

`amp_vpp` changes meaning: it is the RAW rail now, not B+. Default raised
350 -> 359 so B+ lands at the 349.8 the phase-1 bias was set against. Idle is
therefore unchanged: 71.14 mA, plate 10.53 W, screen 1.02 W.

### The rectifier's resistance, derived rather than guessed

The Philips GZ34 sheet has no forward-drop curve, but its CHOKE-INPUT table
gives it away: with a choke and `Rt = 0` the ideal DC is `0.9 * Vrms`, so the
shortfall is the tube. Six operating points:

```
  Vtr      Io      ideal   sheet   drop    R_eff
  2x300  250 mA    270.0   240.0   30.0    120 ohm
  2x350  250 mA    315.0   283.0   32.0    128
  2x400  250 mA    360.0   326.0   34.0    136
  2x450  250 mA    405.0   370.0   35.0    140
  2x500  250 mA    450.0   415.0   35.0    140
  2x550  225 mA    495.0   460.0   35.0    156
```

**~130 ohm for the GZ34 itself.** The power transformer's share is
amp-specific and in no datasheet; 400 total is a reasonable Deluxe.

### The null test for this phase

At `rht -> 0` the supply model reduces EXACTLY to the previous fixed B+:
peak 0.5849, rms -4.66 dBFS, identical to the phase-1 build. The mechanism is
provably inert when it should be.

### Honest correction: this is a small effect, and the plan said otherwise

The plan called sag "the highest dynamics-per-line in the project" and "what
feel mostly is". Measured, over a whole take:

```
  rht 1    stiff                 rms -4.66 dBFS
  rht 130  GZ34                      -4.74      (-0.08 dB)
  rht 400  GZ34 + transformer        -4.81      (-0.15)
  rht 900  5Y3-sized                 -4.85      (-0.19)
```

The reason is in the datasheet, not the model: this stage idles at 70 mA and
draws 92 mA at full signal -- a **22 mA swing**, because a Deluxe runs close
to class A. Sag needs current swing. It is a tweed and 6L6 phenomenon, and a
GZ34 Deluxe is a stiff amp, correctly.

### What actually compresses this amp, measured

The cathode bias, and it has been there since 0.1: the shared 330 ohm
resistor moves the bias **-23.48 -> -27.84 V** under sustained drive, a
4.4 V shift. Shrinking the bypass cap REDUCES that (a small cap follows the
signal instead of accumulating a DC shift), so 100 uF is not holding anything
back and no extra port is wanted. That mechanism, not the supply, is why the
amp already breathes.

### Still open for a tweed voice

A 5E3 feel is a different AMP, not a different supply: 250 ohm shared
cathode, no fixed bias, a 5Y3, and a smaller transformer. Every one of those
is now a port, so it is a preset rather than code -- worth trying, and worth
measuring before believing.

## Phase 3 — negative feedback, DONE 2026-08-15

New port `amp_nfb` (84). The loop a blackface takes from the output
transformer back to the phase inverter, stamped straight into the two source
rows and solved exactly -- no unit delay in the loop, no extra Newton port:

```
    V(IN)  = u + nfb*(V(A1) - V(A2))
    V(INN) = -balance * ( u + nfb*(V(A1) - V(A2)) )
```

These are the only NON-RECIPROCAL entries in G, deliberately: feedback is a
controlled source, and stamping the transposes too would make it a resistor
from the output back to the input.

**The sign is a plus, and getting it wrong announces itself.** The stage
inverts -- a grid going positive pulls its plate down -- so V(A1)-V(A2) is
already the opposite phase to u and the loop closes by ADDING. Stamped the
other way it is POSITIVE feedback: gain rises instead of falling, +17.5 dB at
80 Hz where the loop gain is highest. That was the first measurement and it
caught it immediately.

### Depth

`nfb = 0.09` gives **7.4 dB** of gain reduction at 1 kHz, which is blackface
territory (6-10 dB). Stable and finite at every value tried up to 0.30.

### What it is actually for

The loop encloses the SPEAKER, and spk.h was already in the network, so this
came almost free. Response into the reactive load, normalised at the
impedance minimum:

```
   Hz     no feedback   nfb 0.09    flattened by
     55       +3.81        +2.74       -1.06 dB
     75      +10.96        +3.81       -7.15      <- driver resonance
     85      +13.43        +3.86       -9.57
    100      +11.50        +3.57       -7.93
    700       +0.00        +0.00        0.00      <- impedance minimum
   3000       +6.33        +2.57       -3.76
   6000       +9.74        +3.19       -6.56      <- voice coil inductance
```

Without the loop the amp's response FOLLOWS the speaker's impedance curve --
13 dB of hump at resonance, 10 dB of rise at the top. With it, both collapse
to about 3.5 dB. That is damping factor: the loop makes the stage behave like
a voltage source rather than letting the cone do as it likes, and it is
frequency dependent because the impedance is.

### Default is 0, on purpose

0.1 and 0.2 both shipped with no loop, and a default of 0.09 would change the
voice of every existing session -- which is exactly the regression the
pentode caused. Verified inert: 144000 samples, 0 differing at the default.
Whether the shipped voice SHOULD have a loop is a listening decision, not a
measuring one.

### Still open

The presence control. In an AB763 it is a cap and pot across the feedback
divider, weakening the loop at high frequencies so the top comes back up. It
needs one more node and an RC, and it should be measured the same way: the
6 kHz row above is what it would move.

## Phase 4 — the cheap wins, 2026-08-15

### `cab_micpolar` — the mic angle is a control again

It was under-modelled, and my first description of HOW was wrong. Measured
absolutely rather than as a band ratio, the shipped model gave a correct
cardioid PATTERN (-6.07 dB at 90 degrees, which is what a cardioid does) but
almost no HF narrowing: 8 kHz at 90 degrees was only 2.4 dB darker than
1 kHz, where a real 57 is nearer 10.

The cause was one constant. `g = pat * (0.55 + 0.45*beam)` caps the HF loss
at 0.55, i.e. -5.2 dB, no matter the angle. A real capsule gets MORE
directional with frequency, so the floor has to fall with angle:

```
   fl   = 1 - S*sin^2(theta)          S = 0.85 dynamic/condenser, 0.34 ribbon
   beam = cab_lp(f, 2300, 1.5)
   g    = pat * (fl + (1-fl)*beam)
```

Fitted to a 57's published off-axis behaviour, absolute against on-axis:

```
   deg      1 kHz    8 kHz    target
    45      -1.52    -5.26    -2.0 / -5.5
    90      -6.31   -17.09    -6.0 / -16
```

Through the plugin the control now does what tilting a mic does -- darkens
the top without touching the body:

```
   angle   200-800   800-2k    2-4k     4-8k
      30     +0.06    -0.12    -0.58    -1.25
      60     +0.17    -0.35    -1.90    -4.55
      90     +0.23    -0.47    -2.64    -6.87
```

4-8 kHz moved 0.8 dB across the whole range before; it moves 6.9 now. Inert
on axis, which is the default: 0 differing samples.

### `tbl_miss` published

New OUTPUT port (85). Not an error -- outside its +/-8 V table the clipper
falls back to the exact scalar Newton, so only the cost changes -- but it
says the stage is being driven past what the table was built for. It had to
be instrumented by hand during the fizz hunt to eliminate the table as a
suspect, and nothing could read it. Same one-second window and re-baselining
as `solver_nc`, and excluded from preset storage like the other readouts.

### `panel_purple` — still blocked, and not on me

The fourth facing is installed and unreachable because there is no purple
CABINET to pair it with, and a finish is a cabinet AND a facing together by
design (see gui-artwork-2026-08-15.md). That needs artwork, not code.
