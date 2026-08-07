# Milestone 5 — plan: can a circuit-accurate Deluxe fit?

One question, answered by measurement in a day: **does the real AB763 Deluxe
Reverb topology fit in real time on this machine?** Nothing is built until that
number exists.

The reasoning behind it: Wave Lab is a single-ended 6V6 into a hysteretic
transformer. That is Champ territory — a legitimate, distinctive voice, and
milestone 4 §3 proves it (H2 = H3 at drive 50, residual −9.45 dB against the
push-pull). It is not a Deluxe. Deluxe chime comes from things Wave Lab does
not have: a **push-pull** 6V6 pair, **preamp triodes**, and a **bright cap**
across a modelled volume pot. None of those need a learned component; all three
are exact and cheap in the DK solver.

---

## Why re-pricing is worth a day

The 13-port chain was priced in milestone 3 §5b and killed the full-chain idea.
Two things have changed since, and both push the number down:

**1. Every milestone-3 cost was measured with the slow solver.** Verified today:
`amp.h` has no extrapolated warm start and still uses a 1e-10 inner flux
tolerance. Milestone 4 applied both to `amp3.h` and `ts.h` and measured:

| | before | after | |
|---|---|---|---|
| amp stage (3 ports) | 8.00 pts | 4.53 pts | −43% |
| TS-808 clipper | 10.21 pts | 7.37 pts | −28% |
| Newton evals/sample (amp) | 2.82 | 1.21 | |
| Langevin evals/sample | 7.64 | 1.24 | |

with residuals of −143 and −165 dB. If that transfers to a multi-port coupled
solve, the milestone-3 table is 30–40% pessimistic.

**2. A Deluxe is a simple amp.** Milestone 3 priced a six-triode worst case. The
AB763 normal channel is not six gain stages — that is part of why the amp is
loved. The real count is smaller, and it has never been priced.

Reference table (milestone 3 §5b, partitioned + block solver, cycles/sample,
TS-808 stage = 6151). Budget at 3.2 GHz / 48 kHz is **66 667 cycles/sample**
per core:

| | 1× | 2× | 4× |
|---|---|---|---|
| 1 tube + core (3 ports) | 7 067 | 13 930 | 26 036 |
| 2 tubes + core (5 ports) | 9 876 | 16 469 | 30 543 |
| 3 tubes + core (7 ports) | 13 338 | 19 536 | 37 551 |
| 6 tubes + core (13 ports) | 21 214 | 40 830 | 80 387 |

---

## Phase 0 — count the real circuit (first, and do not skip)

**Everything downstream depends on this number and I do not currently know it.**
Do not estimate it; read it off the schematic.

From the AB763 Deluxe Reverb **normal channel** signal path, count:

- preamp gain triodes actually in the normal-channel path
- phase inverter triodes (LTP = 2)
- power tubes (6V6 pair = 2)
- whether a bright cap sits across the normal-channel volume pot, and its value
- the tone stack: Deluxe normal is treble/bass with a **fixed** mid resistor,
  not the three-pot FMV stack currently in the plugin

Write it down as a port count: each triode is a genuine two-port (grid, plate),
each power tube likewise, plus one magnetising port for the core.

**Deliverable:** one line — "AB763 normal channel = N tubes = 2N+1 ports" —
and the row of the table above it lands between.

Do this before touching code. If the answer is 5 tubes (11 ports) the outlook
is very different from 3 tubes (7 ports), and it changes what is worth building.

---

## Phase 1 — port the milestone-4 optimisations to `amp.h`

The push-pull stage is the Deluxe's power section and it is still running the
old solver. Two changes, both already proven in `amp3.h`:

1. Extrapolated warm start: `v + (v − v_prev)`, clamped to `A_VSTEP`.
2. Inner flux tolerance 1e-10 → 1e-6.

**Gates before accepting** (same standard as milestone 4):

- audio residual against the current build **≤ −140 dB** at two drive levels
- non-convergences **no worse** than the current build over the validated box
- a silence→full-scale step still converges and lands on the same peak

**Deliverable:** the 5-port push-pull re-measured at 1×, 2×, 4×, against the
30 543 / 16 469 / 9 876 baseline. This alone may decide the question.

Note: do **not** combine the warm start with a looser Newton tolerance. Measured
in milestone 4, that combination is *worse* than the warm start alone (8.14 vs
7.48 points) — stopping earlier degrades the next sample's extrapolation.

---

## Phase 2 — price the actual Deluxe chain

Extend `loadtest/` (or a fresh harness) with the Phase 1 optimisations and
measure the Phase 0 port count at 1×, 2×, 4×.

Two cautions from experience:

- **The load-test port control silently did nothing once** (milestone 3 §5b) and
  nearly produced a fake table. Verify the port count changes the cost before
  trusting any row.
- **Measure with `perf`-style cycles or min-of-N on an idle core.** Milestone 4
  had wall-clock numbers swing 3.6× from a browser starting mid-run.

**Decision gate:** total budget must leave headroom for the rest of the chain
and the host. Target **≤ 50% of one core at 48 kHz** for the whole plugin
(Wave Lab today is ~13.9%), i.e. ≤ 33 000 cycles/sample including the tone
stack and any pedal stage in front.

---

## Phase 3 — does the preamp need oversampling?

Milestone 4 established the **transformer** needs none: residual identical at
1×, 2× and 4× (−9.32 dB each). **That result does not transfer to triodes.**
Triodes are the harmonic generators; they are the reason the TS-808 clipper
still runs at 4×, where dropping to 2× cost 11.5 dB of alias rejection.

Measure alias rejection for a triode gain stage alone at 1×, 2×, 4×, using the
bin-centred unwindowed FFT method from milestone 4 §4.2 — and generate each
oversampling filter at **constant taps per phase**. Comparing ratios at fixed
total taps silently shortens each polyphase branch: 160 taps at 8× is 20 per
phase, a −25.2 dB stopband, which invalidated an earlier comparison.

This decides whether the Phase 2 numbers should be read off the 1× column
(cheap, likely fine for the power stage) or the 4× column (expensive, likely
needed for preamp triodes). **The honest answer may be a split ratio: preamp at
4×, power stage at 1×**, since they have different alias behaviour and are
separate blocks.

---

## Phase 4 — the cheap chime wins, regardless of the verdict

These are linear, nearly free, and are missing today. Worth doing even if the
full Deluxe does not fit.

**Bright cap across a modelled volume pot.** Verified today: the volume is
`pow(10, level/20)` — a plain gain multiply. There is no pot in the network and
therefore no bright cap. A few hundred pF across a real pot is a large part of
"chime": it passes treble at low settings and closes as you turn up, and that
interaction is exactly what a gain multiply cannot produce. This needs the pot
put into the DK network so it loads the stages around it correctly.

**The correct Deluxe tone stack.** The plugin ships the three-pot FMV stack.
The Deluxe normal channel is treble/bass with a fixed mid resistor — a
different network with different loading.

Both are exact in the existing solver and cost close to nothing.

---

## What "done" looks like tomorrow

A single table: the real Deluxe port count, priced at 1×/2×/4× with the
milestone-4 solver, against a 66 667 cycles/sample budget — plus a yes/no on
whether it fits with headroom.

Then one of:

- **It fits** → milestone 5 becomes a build, with milestone 4 §4 as the
  acceptance standard and a reference amp to A/B against.
- **It does not** → the boundary is now mapped from both sides (circuit sim too
  slow, neural NO-GO on criterion 4), and the honest product is what exists:
  a shipping single-ended power-stage colourer, plus an offline simulator of
  the full chain that is a genuine design and reference tool. In that case
  Phase 4 still lands, and Wave Lab gets named for what it is.

---

## One correction to carry into tomorrow

The neural NO-GO does **not** bear on any of the above. Criterion 4 failed on
the transformer's magnetisation drift — a missing conservation law, not a
capacity or memory-horizon problem, which is why 5.37× the parameters bought
13.2%. Chime is preamp gain stages, a bright cap and push-pull symmetry. None
of that is transformer hysteresis, and all of it is exact in the DK solver.
