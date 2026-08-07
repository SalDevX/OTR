# On The Road Wave Lab — Milestone 4: the amp in a shipping plugin

Milestone 3 proved the physics and then measured that it did not fit. This one
gets it into a plugin that plays: pedal, tone stack, power tube and hysteretic
output transformer in one LV2, running live on the target machine.

    input -> TS-808 clipper (4x oversampled) -> Fender tone stack
          -> power tube + gapped hysteretic output transformer -> out

**`urn:saldev:otrwavelab_v0`, 43 ports, ~13.9% of a core at 48 kHz.**

The original OnTheRoad is untouched and still installed alongside.

---

## 1. Separation, verified rather than asserted

Wave Lab keeps its own copies of `ts.h`, `amp3.h` and `fir.h`, so the original
tree is never a build dependency that gets edited underneath it.

The check that matters is behavioural: with the amp stage bypassed, Wave Lab
must be the pedal. Both plugins loaded through the real LV2 API, same input:

| | max \|orig − wavelab\| | residual |
|---|---|---|
| at first build | **0.000e+00** | bit-identical |
| after the `ts.h` solver work (§4) | 1.192e-07 | −173.7 dB |

1.192 × 10⁻⁷ is **one float32 LSB** — the smallest difference the output format
can represent. Not the exact equality first claimed, so it is stated as what it
is.

---

## 2. Port ranges locked to what was measured

`amp3.h` had `amp_ja_stability()` defined and **never called**, despite
milestone3 §3.2 stating it must be clamped in C rather than assumed. Both are
now enforced in `amp_rebuild()` — the only path that installs parameters, so no
caller can reach the solver outside the box.

Boundaries come from a sweep, not judgement. Non-convergences per 300k samples
across drive 20–60 dB and 60 Hz–8 kHz:

```
area cm2 ->  0.03    0.06    0.10    0.15    0.20    0.25    0.35    0.50
gap 0.06   34014   19109    9022    6324    4413    3275     950     410
gap 0.10   26238   13069    5766    2571    1091     688     269       3
gap 0.15   16058    7761    1898     312      78       8       4      10
gap 0.25    4890    1173      17       6       5       7       5       1
gap 0.50    3080      33      11       3       5       3       4       1
```

`gap ≥ 0.15 mm`, `area ≥ 0.25 cm²`. Two things worth recording:

- The failures are **not saturation**. Peak flux runs 0.75–0.90 of Bs across the
  whole area range, so the core is nowhere near pinned when the small-core
  corner falls over.
- An earlier sweep reporting 36804 non-convergences was dominated by areas of
  0.03–0.09 cm² — a **3 mm² core**, which nobody would wind. Excluding that
  corner, the stage was always well behaved.

J–A stability is enforced by raising `jk`: a requested `jk = 1.0` gives
α(1−c)Ms/k = 24.75 (singular, the set that once diverged to 1.92 Ms) and is
clamped to 0.900, after which it runs with zero non-convergences.

---

## 3. Single-ended against the milestone-3 push-pull

The cut-down is **a different amplifier**, not a cheaper approximation, and the
harmonics say so. Push-pull cancels even harmonics by symmetry; single-ended
cannot:

| drive | | H2 | H3 | flux %Bs |
|---|---|---|---|---|
| 20 dB | push-pull 8× | −101.3 | −54.9 | 0 |
| | single-ended 1× | **−60.9** | −50.2 | 41 |
| 50 dB | push-pull 8× | −110.6 | −26.7 | 15 |
| | single-ended 1× | **−27.8** | −27.6 | 49 |

At drive 50 the single-ended H2 (−27.8) equals its H3 — the classic
single-ended signature. On a real DI, 12 s at drive 40:

| | rms | flux %Bs | nonconv |
|---|---|---|---|
| push-pull 5-port 8× | 37.25 dBFS | 24 | 12 |
| single-ended 3-port 1× | 33.95 dBFS | 44 | 2 |

Residual **−9.45 dB** after alignment (−9.32 on a sweep). Two results worth
keeping:

- The single-ended stage **works the transformer harder** — 44% flux against
  24% — because the gap holds a DC bias the push-pull cancels. The hysteresis
  milestone 3 was built for is *more* present here, not less.
- **Oversampling buys it nothing**: the residual is −9.32 dB at 1×, 2× and 4×
  identically, so it runs at 1×.

Alignment was validated rather than assumed: cross-correlation found lags of
112/48/16 samples against predicted FIR group delays of 111.1/47.6/15.9. That
check is what was missing when an earlier comparison reported a phantom
+4.2 dB.

---

## 4. CPU: 21.9% → 13.9%

Measured pinned to an idle core, minimum of N runs, 48 kHz.

| stage | before | after |
|---|---|---|
| tone stack alone | 0.41% | 0.43% |
| + TS-808 clipper (4×) | +10.18 | **+8.68** |
| + amp stage (1×) | +8.00 | **+4.82** |
| **total** | **~21.9%** | **~13.9%** |

Both gains came from the same two observations, and neither changed the sound.

**The amp stage** was doing 2.82 Newton evaluations and 7.64 Langevin
evaluations per sample with **zero** non-convergences — accurate work nobody
could hear. Extrapolating the port trajectory (`v + (v − v_prev)`, clamped to
the existing step limit) instead of restarting from the last solution gets
Newton to converge on its first evaluation most samples: **2.82 → 1.21**.
Loosening the inner flux tolerance from 1e-10 to 1e-6 — M reaches the port
current through `le/N` = 1e-4, so it was resolving three orders finer than
anything audible — took the inner loop from 2.7 passes to 1.02. Langevin
evaluations **7.64 → 1.24**. Residual **−143.6 dB**.

**The clipper** was worse: **12.36 Newton evaluations per audio sample**
(3.09 per subsample × 4), never converging on the first try. The same
extrapolated warm start gives 2.26 per subsample. Residual **−165 dB**, zero
non-convergences, identical peak output across 11 drive settings × 2 voicings.

Notably the warm start alone beat warm start *plus* a looser tolerance
(7.48 vs 8.14 points): stopping earlier leaves a less accurate solution, which
makes the next sample's extrapolation worse and costs more iterations than it
saves.

### 4.1 Three optimisations that did not work

Recorded because a negative result measured is worth more than an untried idea.

- **Replacing libm `exp`/`log1p` with polynomials** in the tube's softplus:
  4.96 vs 4.98 points — no gain, 43 dB worse accuracy. glibc is already as fast.
- **Guarding the op-amp rail clamp** to skip two `exp` calls that compute
  ~1e-11: 8.58 vs 8.50 points, no gain.
- **A rational `tanh`**: 9.10 vs 8.50 — a regression.

An earlier single-shot run had suggested the rail guard gave 8.49 → 7.84
"bit-identical". That was noise from a browser starting mid-measurement.
Interleaved A/B in one process is the only way these numbers mean anything on
this machine.

### 4.2 Oversampling was not the lever

Dropping the clipper to 2× was measured and rejected. Alias rejection:

| | moderate drive | high drive |
|---|---|---|
| 2× | −79.8 dB | −69.1 dB |
| 4× (kept) | −114.0 dB | −80.6 dB |

It is fundamental, not a filter problem — at 2× the harmonics fold before any
filter can help. It also only saved 3.53 points, because the FIR cost is
~2 × NTAP per sample regardless of ratio; the solve is 77% of the clipper and
the FIR only 13%.

One measurement error worth recording: an 8× comparison initially looked
*worse* than 4×. 160 taps split 8 ways is 20 per phase, a **−25.2 dB**
stopband. Comparing ratios at fixed total taps silently shortens each polyphase
branch. The filters used here were validated by regenerating the shipped 4×
table to 3.2 × 10⁻¹⁷.

---

## 5. The crackling was the oscilloscope

This took far too long, and the route to it is the useful part.

The symptom was intermittent dropouts every few minutes with the GUI open, and
none with it closed. Ruled out by measurement, in order: `amp_rebuild` on
parameter change (0.59 µs, 0.01% of a block), denormals (silence costs **0.66×**
steady, so FTZ works), warm-up transients (flat 13.8% from the first block),
thermal throttling (all counters zero, `performance` governor), and CPU
frequency (see §5.1).

The answer came from adding counters to the UI that recorded **why** each
repaint happened:

```
WHY: port 13  motion 14  click 0  cfg 0  scope 2866  other 3
```

2866 of 2850 full re-renders were triggered by **scope frames**. The
oscilloscope had been disengaged in the UI — its panel is `PANEL_OFF`, never
drawn, never hit-tested — but the DSP still emitted a frame 25 times a second,
and the UI still marked itself for a full re-render on each one. Every 25th of
a second the GUI rebuilt all ~41 fields, the plate, the badge and the fonts for
a panel that is not on screen. Worst repaint **59.9 ms** against a 5.33 ms
audio deadline.

Fixed at both ends with the plumbing intact: `OTR_SCOPE_EMIT 0` stops the DSP
emitting, `SCOPE_PANEL_ON 0` stops the UI repainting for a frame it receives.
Set either to 1 and the scope works again. Audio residual **exactly 0.00e+00** —
this only removes work nobody consumed.

### 5.1 Two wrong diagnoses on the way

**A frequency collapse that never happened.** A 1 Hz log showed average CPU
frequency dropping 2862 → 1098 MHz during episodes, which read as power
limiting. It is an averaging artefact: **(7 × 798 + 3200) / 8 = 1098.25**. The
sampler averages all eight cores, so 1098 MHz means *seven cores idle and one
busy*, not a clock drop. Every throttle counter was zero throughout.

**A GUI thread that was the audio thread.** The same log labelled the busiest
non-`mediaafx` thread `reaper_gui`. It is `SCHED_FIFO` priority 75 — higher
than the `mediaafx` workers at `SCHED_RR` 73 — i.e. REAPER's JACK callback
thread, doing the main audio work. Several rounds of "it's graphics" rested on
that label.

Both mistakes share a cause: a derived number was trusted without checking what
it was derived from.

---

## 6. Repaint cost

Even after the scope fix, a full re-render cost 4–27 ms — fine when rare, but a
dropout whenever one landed. Three changes, each measured:

| | before | after |
|---|---|---|
| tolex background | 4.14 ms | **0.203 ms** (cached, 20.4×) |
| hover | 13.21 ms | **1.91 ms** |
| turning a knob | 6.80 ms, 21.79 worst | **1.04 ms, 1.95 worst** |

The last two come from keeping a copy of the last finished frame: a hover or a
single parameter change repaints only the affected control's rectangle over
that copy, instead of rebuilding the window. Turning a knob went from four
times the audio deadline to comfortably inside it.

Verified by pixels, not by eye — each change rendered through the partial path,
then a full re-render of the identical state, compared image to image:

```
port  2 : 0 differing pixels of 660800
...
worst case 0 differing pixels
```

A clip rectangle even slightly too small would have shown up here.

Also fixed: `instantiate` ran a full second of bias settling — **23.8 ms** in
one call. The bias is settled at 200 ms (plate 350.000060 V against
350.000000 V at a second), so it is now 7.2 ms. Spreading it across blocks was
tried and reverted: it needs the stage bypassed and muted, and even then the
settled state did not match settling in silence (−45.9 dB).

---

## 7. REAL IC, and why it did nothing

The switch was working the whole time. The macromodel runs — its input node
sits at 8.5 mV engaged, exactly 0 with the nullor — but **neither of its
nonlinearities can reach threshold**, because D1/D2 sit in the feedback loop
and clamp before the op-amp can move:

| tuned settings | slew (needs 53 mV) | rail (needs 3.50 V) | |
|---|---|---|---|
| drive 0.85 | 8.5 mV | 1.296 V | linear |
| drive max, hot 2 V in | 19 mV | 2.882 V | linear |
| diodes lifted, hot 2 V | 150 mV | 3.645 V | **clipping** |

That is correct TS-808 behaviour, and precisely why the circuit sounds soft:
the diodes protect the op-amp. With them in place, switching between an ideal
op-amp and a JRC4558 changes only finite gain and bandwidth — about −33 dB.

Two changes make it a real control:

**IC1 rail baked at 0.5 V** (from 3.5). The op-amp now clips before the diodes
do, and the switch moves −32.6 dB → −6.5 dB. This is the starved-rail mod,
chosen by ear; `OP_VRAIL` documents the measurement and 3.5 restores the
textbook part.

**D1/2 LIFT** (port 42), a true open circuit rather than a shrunken saturation
current, so no exponential with an enormous derivative is left in the matrix.

With the diodes lifted, the ideal op-amp has nothing bounding it — measured
peak **830.8** against 0.646. The real op-amp is therefore forced on whenever
D1/2 LIFT is engaged:

```
D1/2     REAL IC     peak
in       on         1.445
in       off        1.751
LIFTED   on         1.505
LIFTED   off        1.505   <- interlock
```

### 7.1 An arithmetic error worth recording

The tuned voicing was said to imply ~1961× gain, from 1 + Rf/R4. That ignores
**C3**, which sits in series with R5 and dominates that leg at audio
frequencies. Correct prediction ~120×; measured 125×. The model was right; the
hand calculation was not.

---

## 8. Pre-existing bug: the op-amp switch blew up

Reported by the user as predating Wave Lab, and confirmed — the original
behaves byte-identically.

The two op-amp topologies do not share a state space. Node `TS_C` carries the
macromodel's compensation capacitor and is held equal to `TS_OUT` by the output
buffer row. The nullor has neither, so `TS_C` was left dangling on `OP_RC` =
100 MΩ and free-floated:

```
switch -> nullor      x[C] = 0.9101   x[OUT] =  0.9101
switch -> macromodel  x[C] = 3.891    x[OUT] = -0.9899
```

Re-imposing V(out) − V(c) = 0 across a 4.88 V gap in one sample is a step — and
`w[TS_C]` still held trapezoidal history for a capacitor that had not existed
for seconds. Fixed by parking the node where its constraint will put it, and by
tying it to `TS_OUT` through 100 Ω while in nullor mode so it cannot rot.
Sound-neutral: REAL IC on is bit-identical, off is −286.75 dB.

---

## 9. Known limitations

- The **preamp chain is not here**. Milestone 3 measured six triodes plus core
  at 80 387 cycles/sample; one tube plus core is 26 036 and runs. The brief
  named the power stage and transformer as the primary goal, so that is what
  this is.
- A **pentode model with a screen port** is future work, stated rather than
  implied — the power tube is a triode-connected 6V6 fit.
- **Diagnostic instrumentation is still in the UI** by request: the panel shows
  idle rate, repaint counts and repaint triggers, with a COPY button that also
  writes `/tmp/wavelab_stats.txt`. It should come out before this is called
  finished.
- **No "bake settings as defaults" button.** The IC1 rail was baked by editing
  the source. A real bake needs LV2 state persistence to survive reload.
- The neural route was evaluated and rejected — see
  `transformer_neural_feasibility.md`. Criteria 1–3 passed at 7241 parameters
  including the DC-bias asymmetry; criterion 4 failed, and 5.37× the parameters
  bought a 13.2% MSE reduction, so capacity is not the lever.

---

## 10. Tools left behind

| | |
|---|---|
| `render/compare/` | single-ended vs push-pull renders, both normalised to −3 dBFS |
| `glitchlog.py` | 1 Hz recorder: per-thread CPU, frequency, temperature, context switches. 1.25% of a core |
| `spikewatch.sh` | prints which thread moved when something spikes |
| `WaveLabNoGUI.0.0/` | identical DSP with no `X11UI` declared — the control that proved the GUI was at fault |

That last one is the single most useful thing built this milestone. One
A/B — same DSP, no UI — turned days of speculation into a fact in ten minutes.
