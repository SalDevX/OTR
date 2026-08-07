# Milestone 6 — making Wave Lab 0.1 actually playable

**`urn:saldev:otrwavelab_v1`, 61 ports. 1174 missed deadlines → 0, and the
TS-808 finally has its tone control.**

Milestone 5 built the Deluxe voice and the user liked it. It was also
unplayable: continuous xruns at every buffer size, for weeks. This milestone is
the hunt for why, and it splits cleanly in two — **three host misconfigurations
that hid the problem, and two places where the DSP was doing work the circuit
never asked for.**

Nothing here changes the voice. The macromodel signal path is bit-identical to
milestone 5, verified sample-for-sample on 1 478 400 samples of real playing.

---

## 0. The measurement that made everything else possible

Every number in milestone 5 was taken with sine sweeps, noise and silence. All
of them were optimistic, and that is why the plugin measured fine and sounded
broken.

The fix was to drive it with **a real DI take** — `01-260802_1350-01.wav`,
mono 48 kHz, 30.8 s of the user actually playing — and report the *distribution*
of block times rather than a mean:

| stage, alone, real DI | p50 | p90 | max |
|---|---|---|---|
| power amp | 0.298 ms | 0.441 | 0.617 |
| clipper | 0.645 | 2.532 | 2.795 |
| triode 4× | 0.698 | 2.503 | 3.009 |
| **all three chained** | **4.463** | **7.103** | **7.841** |

Each stage is cheap. Together they cost **2.7× the sum of their parts**
(1.641 → 4.463 ms), because the clipper drives the triode harder than the raw
DI does and the triode drives the power stage harder still. Every downstream
stage runs in a stiffer regime than it does in isolation.

**Testing stages one at a time understated the real cost by nearly 3×.**

### Wall time is not measurable on this machine

With `isolcpus=2,3,6,7` all non-audio work is confined to two physical cores.
The same binary measured **1.317, 2.257 and 4.468 ms in three consecutive
rounds**. Every timing conclusion in this document therefore comes from
`perf stat -e instructions:u` divided by sample count, which repeats exactly,
or from `perf record` sampling over 25 s.

---

## 1. Three host bugs, none of them the DSP

### `jackd -s` (softmode) — the big one

`start-jack.sh` ended with `-s`, i.e. `--softmode`, *"no xrun handling"*. It
does two things and the second is worse:

- suppresses xrun **reporting**, so a JACK xrun-callback client measured
  **0 xruns in 60 s while the glitching was plainly audible**;
- disables xrun **recovery**, so JACK never resyncs and the streams drift
  without bound. Measured on a 768-frame buffer: playback `delay: -52672`,
  capture sawtoothing 62 → 23646 frames.

That second point is why a fresh boot sounded fine and degraded over hours.
Removing two characters fixed it, and the UI load meter fell from 40% to 1% —
the meter had been timing itself against a drifting clock.

### `isolcpus=3` reserved half a core

Cores pair as (0,4) (1,5) (2,6) (3,7). `isolcpus=3` isolates **one hyperthread**,
so cpu7 — the other half of the same silicon — stayed open to everything. Worse,
`isolcpus` strips the reserved core from every process's *default* affinity
mask, so REAPER's audio thread was locked **out** of the core reserved for it
while jackd sat there using 2.8%.

Signature, from the profiling build: identical work, same settings, medians of
**10.23 ms and 20.63 ms in alternating multi-minute stretches — a ratio of
2.012.** A clean factor of two is hyperthread sibling contention.

Now `isolcpus=2,3,6,7 nohz_full=2,3,6,7 rcu_nocbs=2,3,6,7` — whole physical
cores — with jackd on `3,7` and REAPER's RT threads pinned there after it
starts. Result: **7501 consecutive blocks, window ratio 1.017, zero misses.**

Two things learned the hard way here. Pinning all 8 REAPER RT threads to one
physical core made it *worse* (p50 10.27 → 20.63 ms): REAPER genuinely
parallelises its FX chain, and a spot check showing `mediaafx` at 0.7% each
does not mean they are idle. And `taskset` on named processes cannot reserve a
core — 187 of 282 processes still had the "audio" cores in their mask. Only
`isolcpus` does that.

### `start-jack.sh` discarded its own arguments

```sh
exec taskset -c 3 jackd -R -P "$RT_PRIO" -S \
    -d alsa -d "hw:$CARD" \
 #   -r "$RATE" -p "$PERIOD" ...
```

bash joins the continuation first, then sees ` #` at a word boundary and
comments out **the rest of the command**. `-r`, `-p` and `-n` were never
passed; jackd ran on its own defaults (1024/2) no matter what the variables
said. This is why every buffer-size experiment for weeks was meaningless.

**Always read the real command line:** `ps -o args= -p $(pgrep -x jackd)`.

---

## 2. Where the CPU actually went

Baseline, real DI, all stages, nullor: **21 388 instructions/sample,
~20 600 cycles, IPC 1.43, 27.8 branch-misses/sample.**

| | share |
|---|---|
| `run` — clipper inlined, plus FIR and tone stack | **48.5%** |
| power stage (`amp_step` + `amp_devices` + `amp_solve_M`) | 20.1% |
| triode (`pre_step` + `pre_devices`) | 10.7% |
| libm `exp` + `tanh` | 6.2% |

**7 nonlinear solves per audio sample** — 4 clipper (4× OS) + 2 triode (2×) +
1 power — at **1.5–2.1 Newton iterations each.** The solver was already near
optimal, so iteration count was never the target. Cost was also essentially
**level-independent**: across a 32× DI gain sweep it moved only 80% → 93%.

---

## 3. The clipper never needed Newton

With the nullor (`real_opamp` off) the op-amp's input stage and rail clamp
carry no current at all. The fixed point is **scalar**:

```
v = p + K00 · 2·Is·sinh(v/Vth)
```

One unknown, monotonic, and `K00` changes only when a knob moves — precisely
the condition that already triggers a matrix refactor. So it does not need
iteration at run time; it needs **a table built once per refactor**, exactly
like the matrix inverse beside it.

The diode current then follows from the fixed point itself, `i = (v − p)/K00`,
so **the run-time path evaluates nothing transcendental.**

Sizing came from measurement, not guesswork. Over **17.7 M solves** of the real
DI at three drive settings, `p` spans **−1.86 … +2.68 V** and `v` spans
−0.426 … +0.446 V. The table covers ±8 V — a 3× margin — in 4096 floats
(16 kB, half of this Haswell's 32 kB L1):

| N | rms error | vs signal |
|---|---|---|
| 2048 | 4.6e-06 V | −99.8 dB |
| **4096** | **1.2e-06 V** | **−111.9 dB** |
| 8192 | 2.9e-07 V | −123.9 dB |

Through the full chain: **−90.4 dB, max sample delta 9.4e-06.** Newton is kept
as a fallback outside the table range, so no drive setting can walk off the end.

**Also a real bug, found the same way:** ports that carry no current still fed
`worst` and, worse, fed `big` — and since the limiter computes
`sc = TS_VSTEP/big`, a large step on a port that does not exist was scaling down
the step for the diode, which does. Symptom was bimodal timing, 0.95 or 4.96 ms
on identical input.

---

## 4. The Langevin cutoff was 500× too conservative

`amp_langevin` switched to the `exp()` form for `|a| ≥ 1e-3`. Measured over
**18 M calls: 92.6% took the exp path — while `a` never left ±0.059.** It is
called from `amp_chi` inside `amp_solve_M` inside `amp_devices`, i.e. inside the
power stage's Newton loop, so that `exp()` was paid several times a sample for
nothing.

Two more terms (to `a⁷`) and a cutoff at 0.5:

| \|a\| | relative error |
|---|---|
| 0.05 (the operating range) | **−228 dB** |
| 0.25 | −160 dB |
| 0.50 (the cutoff) | −104 dB |

The exact form still runs beyond 0.5, so no drive setting can leave the
approximation. `amp_solve_M` fell from **6.7% of runtime to under 2%**.
Residual: **−164 dB**, the double-precision floor.

---

## 5. Result

Real DI, 256-frame blocks, 5.333 ms budget:

| config | p50 | p90 | p99 | max | over |
|---|---|---|---|---|---|
| all on, 4× | 1.126 | 1.448 | 1.624 | 1.737 | **0** |
| all on, 2× | 0.948 | 1.308 | 1.374 | 1.416 | **0** |
| all on, pre_drive 24 | 0.951 | 1.310 | 1.394 | 1.491 | **0** |

**21 388 → 15 707 instructions/sample.** p99 is 30% of budget. The 4× rows now
pass too, so the triode's alias margin no longer has to be traded for CPU.

`real_opamp` defaults **off** (nullor) — chosen by ear, and it is the path with
the table. The macromodel path is **bit-identical to milestone 5**, so the
switch is a true A/B between the old voice and the fast one.

---

## 6. What was tried and did not work

Recorded because the negative results were expensive to obtain.

- **Sparsifying `A⁻¹·rhs`.** The power stage has one capacitor entry, so the
  multiply is 196 MACs against a vector that is 10/14 zeros — 196 → 56 looked
  free. Measured **29 418 → 29 499 instructions/sample: slightly worse.** The
  indirection costs more than the multiplies it skips, and the dense loop
  vectorises while a gather does not. Proven mathematically exact first
  (bit-identical with `-ffp-contract=off`; −162.6 dB at `-O3 -mfma` purely from
  FMA contraction). Reverted. Sparsity only pays when the reduction is large —
  the `twoC` sparsification won ~5% because ~88% of its entries are zero.
- **Parameterising the Newton loop bounds** to size the system to the active
  ports. Correct, and it fixed the step-limiter bug — but replacing the
  compile-time `3` with a runtime count cost the macromodel path **5%** by
  blocking unrolling. The nullor got its own branch instead.
- **The IC1b tone-stage framework** (milestone 5's remaining Phase 4 item) is
  built and verified — 5 nonlinear ports, generalised `K` from port tables, LU
  replacing hand-expanded Cramer, `tone_stage` OFF bit-identical to the 3-port
  build. It is **+38%** (21 388 → 29 499) because `TSN` 8 → 12 inflates the
  clipper, which is half the runtime, and both `A⁻¹` and the back-substitution
  scale with `TSN²`. **Parked in `WaveLabIC1b.0.1/`, not installed**, until the
  real tone network justifies the four extra nodes.

---

## 7. Method

Both wins came from the same move: **instrument a scratch copy to record the
operating RANGE of a quantity before optimising it.** In both cases the range
was far narrower than the code assumed — `p` within ±2.7 V of a ±8 V table,
`a` within ±0.059 of a 1e-3 cutoff. Neither was findable by reading the code.

And keep the exact path as a fallback, so no parameter setting can walk off the
end of an approximation.

## Tools (in `standalone/`, and scratch)

- **`wavelab-jack`** — standalone JACK host with the plugin's own GUI. Loads any
  bundle by path and URI, control ports by LV2 symbol name from a hot-reloaded
  text file, per-block timing to a log, auto-pins to the kernel-isolated cores.
  The LV2 UI is already `ui:X11UI` with `idleInterface`, so "standalone" needed
  only a URID map, an `instantiate`, and a timer calling `ui_idle`.
- **`ditest`** — config matrix against a real DI, block-time distribution.
- **`iters`** — whole-file timing plus Newton iterations per solve per stage.
- **`dirender`** — dump output for residual comparison.
- **`audio-affinity.sh verify N`** — reads the profiling log and reports the
  worst/best window median ratio. Near 2.0 means hyperthread contention.

Convert a take with `sox IN -t f32 -r 48000 -c 1 out.f32`.

## 8. The TS-808 tone/level section — done

Transcribed from the Ibanez factory schematic **MP-D01201A**, not inferred:

```
CP-4 out --[R107 1K]--+-- pin 5 (+)
                      +--[C105 0.22uF]-- gnd
                      +--[R109 10K]----- gnd
                      +-- TONE lug 7
TONE wiper (lug 8) --[C106 0.22uF]--[R108 220]-- gnd
TONE lug 6 -- pin 6 (-) --[R110 1K]-- pin 7 (out)     <- R110 IS the feedback
pin 7 --[C107 1uF]--[R111 1K]-- LEVEL 100KB
```

IC1b is non-inverting and modelled as a **nullor** — the stage is linear, so it
adds nodes (TSN 8 -> 14) but **no nonlinear ports**, leaving the Newton system
untouched. That is why it costs +9.5% rather than the +38% the macromodel-based
IC1b framework did.

**The bug that had been audible for weeks was one capacitor.** `c5_nf`
defaulted to **47 nF** where the factory part is **0.22 uF** — a roll-off at
3386 Hz instead of 723 Hz, with nothing restoring the mids. That is exactly the
"harsh, naked clipping" the stage had been reported for. And the "first-order
stand-in" turned out to BE the real R107/C105 all along, just mis-valued.

Measured, clipper alone, shape relative to 400 Hz:

| Hz | tone down | tone up |
|---|---|---|
| 1600 | −1.47 | **+4.03** |
| 3200 | −4.70 | +0.14 |
| 6400 | −10.18 | −6.13 |

Mid hump at 800–1600 Hz, ~5.5 dB of travel, brighter clockwise.

**Three published sources each had it partly wrong**, which is why this took so
long: two analyses put the 723 Hz pole in the feedback (it is passive, ahead of
the stage) and called R109 a bias resistor to Vref (it is a plain shunt); the
Stomp Box Cookbook's "pure active treble" describes a genuinely different
circuit with the wiper RC on the summing node — built, measured at ±11 dB, and
discarded as not this pedal. Only the factory drawing settled it.

## Still open

Nothing in the TS-808. For the Deluxe Reverb: the book's Fig. A30-7 gives the
**AA763** ladder with **.033 uF** where our `c3f_nf` carries **47 nF** — but the
non-reverb 'DELUXE' AB763 in the same figure shows **.047**, so the two models
genuinely differ and the blackface Deluxe Reverb is AB763. It is a live control
port; worth trying by ear. Our stack otherwise validates against the published
Fender curve: notch at **319 Hz** against "near 300 Hz", dip **−21.1 dB**
against "approaching 20 dB".

Beyond that: reverb tank, tremolo, and the phase inverter.
