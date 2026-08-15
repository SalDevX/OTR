# Plan — SRV chime

Started 2026-08-08. The CPU hunt is closed (see `handoff-2026-08-07.md`: it is
REAPER, not the plugin). This is the tone work.

---

## The target, in words the user used

> huge transient attack · sparkling highs · fat low mids ·
> just enough breakup when you dig in
>
> **glass · bell · steel**

Current complaint: *"still dull, the guitar sitting in the back a little,
missing some body"*.

Reference: **SRV** — Super Reverb (4×10), TS-808 in front, heavy strings in Eb,
played loud. *"You can hear the metal they are made of."*

## Translating it into things that can be measured

Three separate problems with three different fixes and one shared enemy.

| quality | what it actually is | where it lives | how to measure |
|---|---|---|---|
| **Glass** | transparency, nothing fogging the top | **aliasing** first, EQ second | alias floor vs fundamental, bin-centred unwindowed FFT |
| **Bell** | a resonance that *rings* — a peak, not a flat top | 4×10 presence peak, speaker Fs, reactive-load damping | frequency response; decay of the peak |
| **Steel** | the first 10 ms, the pick against a wound string | **compression** — core saturation, hysteresis, cathode bypass, power-stage sag | attack envelope; peak-to-steady ratio |

**Aliasing kills all three at once** — it replaces glass with hash, puts
inharmonic energy under the bell, and blunts the steel because the attack is the
widest-bandwidth part of the note and folds worst. Check it first, always.

The `pre_os` port already carries the numbers: at triode drive 2.0, 4× gives
−131.8 dB alias against −79.3 at 2×; at drive 8.0, −67.0 against −44.2. Digging
in at 2× means hearing hash.

**Body** is the other structural fact: the Fender FMV stack scoops exactly where
body lives. SRV's cure was a TS-808 in front. Our own TS notes say C105 at the
factory 0.22 µF gives *"a broader mid hump at 800–1600 Hz"* — that hump IS the
body, and the `FACTORY` voicing already sets `c5_nf` to 220.

---

## Phase 1 — turn on what is already there (free, do first)

The last screenshot had the two stages that make SRV's midrange switched **off**
and the mic aimed away from the chime. Before changing any component:

- [ ] **V1a TRIODE — IN.** Its asymmetric clip and bias shift under attack are
      the "breakup when you dig in". Currently `OUT`.
- [ ] **CLIPPER — ON**, `FACTORY` voicing. This is the mid hump that fills the
      FMV scoop. Currently `OFF`.
- [ ] **V1a Oversample — 4×.** Non-negotiable for glass once the triode is
      being driven.
- [ ] **Mic — on-axis, nearer centre.** Last seen at 0.5 cm / −7 cm off-cone /
      **50° off-axis**, which is a deliberately dark position.
- [ ] **Tone stack** — last seen BASS 1.0 / TREBLE 0.355. Worth re-dialling once
      the mids are back rather than compensating with the stack.

Then listen. This may be most of it. Record what changed before touching code.

## Phase 2 — measure the baseline

Do not tune by adjective. Establish what "dull" is:

- [ ] Render a **pick attack** and a **chord** through `otr-offline` at the
      Phase-1 settings
- [ ] Alias floor at the drive levels actually used
- [ ] Frequency response — where does the top actually roll off, and is there
      any presence peak at all?
- [ ] Attack envelope — peak-to-steady ratio, i.e. how much of the transient
      survives
- [ ] **Get an SRV reference** if possible. A recording turns this from taste
      into a null test, which is how the rest of this plugin was built.

## Phase 3 — the 4×10 (the one real gap)

`cab_type` offers 1×12 open, 2×12 open, 4×12 closed — a Deluxe, a Twin-ish and a
Marshall. **SRV is a Super Reverb, 4×10.** Its upper-mid presence peak is a large
part of "hear the metal", and chasing it through a 1×12 open back means the cab
fights every other change.

`cab.h` already has the machinery: baffle step, dipole cancellation, far-field
directivity, mic position. A 4×10 is four smaller drivers on a bigger baffle —
different baffle step frequency, different beaming, tighter bass, and the
presence peak that a 12" does not have.

- [ ] Derive the 4×10 baffle/driver parameters
- [ ] Add as a `cab_type` option, validated the same way as the others
- [ ] Re-measure Phase 2 against it

## Phase 4 — tune the three qualities

Only once 1–3 are done and measured:

- **Glass** — confirm the alias floor at real drive levels; raise oversampling
  where measurement (not taste) says it matters
- **Bell** — speaker Fs, `spk_re`/`spk_le`, reactive-load damping. A
  well-damped speaker does not ring; find the right amount
- **Steel** — headroom. `amp_drive`, `Core Hysteresis`, transformer
  `area`/`turns`, the 25 µF cathode bypass. Every one of these is a compressor

---

## Method — the traps this project has already paid for

- **Measure instructions, not cycles.** Cycle counts on this box are
  contention-dominated and not reproducible.
- **Close REAPER before measuring.** Stopping the transport is not enough — the
  track is record-armed with input monitoring, so the chain runs regardless.
- **Averages hide tails.** Mean iterations and total instructions both gave
  wrong answers today; the per-block distribution is what matters.
- **Null tests need delay alignment**, and never null-test for aliasing.
- **Ask whether anything else shows the symptom** before reading our own code.
- **The DK master is the oracle.** New stages get built here and validated
  before anything is tabulated.

## Open items, not on the tone critical path

- **Triode's 35 non-convergences** under max drive. Bimodal histogram —
  converges in ≤7 iterations or never — so more budget does nothing
  (`P_MAXIT 128` gave exactly 35 again). Stuck or cycling. Own investigation.
- **GUI motion → full repaint** (`wavelab_gui.c:2880`). 103 repaints over 10 ms,
  worst 244 ms, triggered by moving the pointer. Real defect, not the xrun
  cause. `draw_partial` already exists.
- **REAPER settings to test** for the spikes — anticipative FX processing, live
  FX multiprocessing, media buffering. See the handoff.
- **`dk_newton.h`** — largely moot now. The defect was one constant, not the
  shared policy the grilling session designed. What survives is the argument for
  sharing `MAXIT` and the health counters. Possibly just an ADR.
- **`docs/adr/`** at the repo root, still empty. First entries should be: only
  OnTheRoad 3 is tabulated; the power stage is not tabulable; why the solver
  extraction was narrowed.
