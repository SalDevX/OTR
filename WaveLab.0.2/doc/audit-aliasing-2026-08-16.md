# Fold-back and digital garbage: a full-chain audit — 2026-08-16

Every nonlinear stage re-measured against the shipping `WaveLab_v2.so`, plus a
sweep for non-aliasing artefacts (stalls, steps, stale state, denormals, NaN).

**Headline: the clipper's ADAA stopped working above about −2 dBFS and made the
stage 14 dB WORSE than having no ADAA at all. The cause was the ±8 V table
boundary. Fixed the same day — one line, no cost, voice unchanged.**
Everything else found is smaller and is listed in severity order below.

**Status 2026-08-16, after the fix:** §1 applied and confirmed. The chain with
the pedal engaged improved by **25 dB** and `amp_os` finally buys what it costs
(§7). Two findings were promoted by it, because removing the loudest source
exposed what was underneath: the power stage at 1x with the cabinet bypassed
(§2), and **the bass booster, which is the chain's floor whenever it is on and
the amp is driven hard** (§2b, new). §3–§5 are untouched and still open.

Method is the one this bundle already uses: one bin-centred sine, harmonic bins
excluded ±1, whatever is left in 20 Hz–20 kHz is fold-back. Every table below
carries the linear control that makes it mean something. Reproduce with the
scripts named per section.

---

## 1. The clipper's ADAA inverts on hot input — **fix this first**

`ts.h` looks up the nullor clipper in a table spanning `TS_TBL_LO..TS_TBL_HI`
= **±8 V**. Inside the table it runs ADAA. Outside it, `ts.h:844` sets
`adaa_ok = 0` and the stage point-samples instead.

So on any signal that crosses ±8 V, the stage alternates between two different
estimators from one sample to the next. That switching is itself broadband, and
it is worse than the aliasing ADAA was added to remove.

Clipper alone, probe 3100 Hz, everything else bypassed:

| drive | build | 0 dBFS | −1 dBFS | −2 dBFS | −4 dBFS | −6 dBFS |
|---:|---|---:|---:|---:|---:|---:|
| 0.3 | **shipped (±8 V)** | −41.0 | −47.2 | −79.6 | −77.6 | −76.3 |
| 0.3 | ±16 V | −80.8 | −80.5 | −79.6 | −77.6 | −76.3 |
| 0.5 | **shipped (±8 V)** | −39.5 | −47.8 | −74.6 | −73.7 | −73.1 |
| 0.5 | ±16 V | −75.4 | −75.0 | −74.6 | −73.7 | −73.1 |
| 1.0 | **shipped (±8 V)** | −39.7 | −37.2 | −41.4 | −71.2 | −70.5 |
| 1.0 | ±16 V | −72.8 | −72.5 | −72.0 | −71.2 | −70.5 |

The widened table is **flat**. The shipping build falls off a cliff above
−2 dBFS (above −4 dBFS at full drive) and loses 33–40 dB there.

It is worse than that: at −1 dBFS, drive 1.0, ADAA is a **net loss**.

| input | ADAA off | shipped | ±16 V |
|---:|---:|---:|---:|
| −1 dBFS | −51.4 | **−37.2** | −72.5 |
| −2 | −51.3 | −41.4 | −72.0 |
| −3 | −51.2 | −71.6 | −71.6 |
| −6 | −51.3 | −70.5 | −70.5 |
| −12 | −54.4 | −71.1 | — |
| −20 | −69.1 | −87.6 | — |

−37.2 dB is past the −39.8 dB this project already named as the audible
"paper cracking" that moved the triode off 1x.

### The fix — APPLIED

`TS_TBL_LO/HI` from ±8 to ±12 in `ts.h`. That is the whole change.

Confirmed on the rebuilt shipping `.so`, clipper alone, probe 3100 Hz:

| drive | build | 0 dBFS | −1 dBFS | −2 dBFS | −6 dBFS |
|---:|---|---:|---:|---:|---:|
| 0.5 | ADAA off | −51.7 | −51.6 | −51.4 | −51.6 |
| 0.5 | **shipped, ±12 V** | −75.4 | −75.0 | −74.6 | −73.1 |
| 1.0 | ADAA off | −51.6 | −51.4 | −51.3 | −51.3 |
| 1.0 | **shipped, ±12 V** | −72.8 | −72.5 | −72.0 | −70.5 |

Flat across level, 21–24 dB clear of the no-ADAA control everywhere. The cliff
is gone.

- **±12 V is enough.** ±12, ±16, ±24 and ±32 all measure −72.5 dB identically.
- **Resolution is irrelevant** — range is the entire story. Holding the range
  at ±32 and taking `TS_TBL_N` from 4096 to 16384 moved the figure by 0.1 dB.
  So the coarser grid a wider table implies costs nothing measurable.
- **Free.** Same table size, same lookup, same memory, same instruction count.
- **The voice does not change.** Against the shipped build, odd harmonics are
  identical to 0.01 dB at both −6 and −1 dBFS:

  ```
  -6 dBFS   H3  -9.21/-9.21   H5 -13.95/-13.95   H7 -17.92/-17.92   H9 -21.22/-21.22
  -1 dBFS   H3 -11.57/-11.57  H5 -16.25/-16.25   H7 -20.15/-20.15   H9 -23.40/-23.40
  ```
  Null residual against shipped: −102 dB at −6 dBFS, −109 dB at −1 dBFS.

### Why it was missed

`doc/aliasing.md` and `doc/clipper-aliasing-2026-08-15.md` are both right for
what they measured, and neither could have caught this:

- `aliasing.md` predates ADAA. Its −51.4 dB at 3100 Hz reproduces **exactly**
  on a `-DTS_ADAA=0` control build today. It is not stale, it is pre-ADAA — but
  it no longer describes the shipping stage and should say so.
- `clipper-aliasing-2026-08-15.md` measured ADAA at **−6 dBFS**, one dB below
  where the cliff starts at drive 0.3–0.5 and two below full drive. Its
  −75.1 dB reproduces exactly too. The level was simply never varied.

The `tbl_miss` port exists and would have shown this, but it is a *rate*
readout on the panel and nothing was watching it at −1 dBFS. The note at
`wavelab.c:1444` that it "counted zero through the whole fizz hunt" is evidence
about the levels that hunt used, not about the stage.

---

## 2. The power stage runs at 1x by default and had no alias table

`amp_os` defaults to 0 — base rate — and `amp_on` defaults to 1. So the
shipping configuration has a nonlinear push-pull output stage, transformer
saturation and all, running unoversampled. The only figures on record were two
numbers in a comment at `wavelab.c:277`. Here is the axis.

Power stage alone, probe 3100 Hz at −1 dBFS, clipper/triode/cab out:

| amp_drive | **1x (ships)** | 2x | 4x | worst image at 1x |
|---:|---:|---:|---:|---|
| 0 | −83.1 | −84.2 | −126.5 | −83.5 dB @ 99 Hz |
| 12 *(default)* | −71.9 | −85.9 | −113.0 | −72.4 dB @ 99 Hz |
| 20 | −74.0 | −76.0 | −104.4 | −76.8 dB @ 99 Hz |
| 26 | −51.3 | −63.1 | −80.1 | −55.7 dB @ 7700 Hz |
| 30 | **−40.8** | −56.3 | −73.6 | −42.0 dB @ 13900 Hz |
| 34 | −34.1 | −48.7 | −65.3 | −35.4 dB @ 13900 Hz |
| 36 | −33.6 | −45.5 | −62.9 | −36.1 dB @ 7700 Hz |
| 40 *(knob max)* | **−23.2** | −41.0 | −55.5 | −25.1 dB @ 13900 Hz |

Control, `amp_on=0`: −148.2 dB.

### The drive axis alone understates it by 23 dB — the FREQUENCY axis is worse

Added after the user reported a sizzling buzz — *"from the fretting string buzz
it comes a lot"* — on power chords at mid-to-high distortion with low action.

Fret buzz is broadband multi-kHz content, and it goes into the plugin as
**signal**. Same stage, same 1x, now swept in frequency:

| probe | amp_drive | **1x (ships)** | 2x | 4x |
|---:|---:|---:|---:|---:|
| 3100 | 20 | −71.8 | −82.7 | −109.6 |
| 3100 | 30 | −50.0 | −65.9 | −82.2 |
| 5000 | 30 | −41.5 | −59.0 | −73.8 |
| **7000** | **30** | **−26.8** | −47.2 | −63.4 |
| 9000 | 30 | −29.6 | −48.4 | −54.4 |

**−26.8 dB.** The table above, taken at 3100 Hz only, reports −40.8 dB at
drive 30 and misses this by 23 dB. The stage is far more sensitive to input
*frequency* than to drive, and every previous measurement of it used a probe
in the guitar's fundamental range.

It needs both conditions at once, which is exactly the reported symptom:
at `amp_drive` 20 the same 7 kHz probe measures −68.2 dB and is fine. Drive
alone is fine, buzz alone is fine, buzz **into** a driven power stage is not.

**The cabinet does not save you.** Fold-back from 7 kHz lands at
`|k·7000 − m·48000|` — the 7th harmonic folds to 1000 Hz, straight into the
midband the cab passes at full level. A low-pass after the event cannot undo it.

This is also the **structural assumption that failed**. `doc/aliasing.md` §4
dismissed its own worst rows — 5 kHz at −42.6 dB, 7 kHz at −37.5 dB — as "not
operating conditions", on two grounds: that the clipper is first in the chain,
and that "a guitar has no 5 kHz fundamental". The second is true of a *note*
and false of a *guitar*. Fret rattle, pick attack and string noise are all
multi-kHz, they are all real signal, and low action produces them on every
chord. The rows were never unreachable.

The clipper shows the same shape, though 25 dB less severe now that §1 is
fixed — at −6 dBFS, drive 0.8: 7 kHz is −53.3 dB at the shipping 4x and
−77.7 dB with `os_hi=1`. So **`os_hi` is worth 20–26 dB at exactly the
frequencies fret buzz occupies**, which is what that switch was for.

Read it against this project's own line — the triode was moved off 1x for
measuring −39.8 dB:

- **Below amp_drive ≈ 20 the stage is fine at 1x.** −72 to −83 dB.
- **It crosses the line at about 30** and reaches **−23.2 dB at the knob's
  maximum**, which is 16 dB past the level already judged unacceptable.
- The 99 Hz image at low drive is real fold-back, not an artefact: it is the
  31st harmonic, `31 × 3100 − 2 × 48000 = 100 Hz`.

2x buys 12–18 dB, 4x about 30 dB. Cost, p50 cycles per 512-frame block, amp
only: 1x 3.90 M, **2x 6.60 M (+69%)**, **4x 12.36 M (+217%)**. That is
consistent with the 80–99% DSP load reported for 2x, and it is why this is a
switch. There is no cheap ADAA equivalent here — the power stage is an implicit
MNA solve, not a memoryless map, so the trick that rescues the clipper does not
transfer.

**The actionable part is the knob, not the ratio.** The top 10 dB of
`amp_drive` cannot be used at 1x without audible hash. Either the range is
wrong, or crossing ~26 should force oversampling on.

**This is the sizzle, and it was already confirmed by ear.** On 2026-08-15 the
user ran `amp_os=2x` and reported it *"sounding crystal clear, much better"*
before CPU forced it back off. That is this table: −26.8 → −47.2 dB at 7 kHz.
The listening test and the measurement agree, and they were made four days
apart without either knowing about the other.

So the open question is not *whether* to oversample the power stage — that is
settled from both directions — it is whether 2x is affordable. And **that has
still never been tested at full clock**: every 2x CPU reading on record was
taken before `cpu-audio-floor` was actually installed on 2026-08-16, i.e. with
every core pinned at 800 MHz. See [[xruns-were-cpu-frequency]].

---

## 2b. The bass booster is the chain's floor when the amp is cranked

Found only *after* §1 was fixed — the clipper was 17 dB louder and hiding it.

Probe 3100 Hz at −1 dBFS, clipper + triode on, `amp_drive` 40:

| configuration | alias | worst image |
|---|---:|---|
| cab on, boost off | −59.7 | −65.1 dB @ 1500 Hz |
| **cab on, boost ON** | **−42.4** | −48.0 dB @ 18500 Hz |
| cab on, boost ON, amp_os 4x | −43.1 | −48.3 dB @ 18500 Hz |
| cab on, boost ON, amp_drive 12 | −72.6 | −78.8 dB @ 99 Hz |

Switching the booster in costs **17.3 dB**, and `amp_os` cannot touch it — so
this is the booster's own shaper, not the power stage leaking through. It sits
*after* the cabinet (`wavelab.c:1411`), so the cab's HF cliff is upstream of it
and cannot filter what it makes; hence the 18.5 kHz image.

`bass.h` measured this stage at 2x and recorded −67 dB worst line at 6 kHz, and
that measurement is not wrong — it was taken with a **full-scale sine**. A
cranked power amp hands it something far denser, and milestone 6 already
recorded that sine and sweep inputs flatter every figure they produce. At
`amp_drive` 12 the stage measures −72.6 dB and is fine; it is only the top of
the drive range that exposes it.

Not fixed. The stage is cheap (160 MACs a sample) so 4x is affordable, but it
should be measured against real amp output rather than a sine before choosing.

---

## 2c. THE SIZZLE: nothing in the drive path limits high frequency at all

**This is the answer to the reported buzz.** Corrected after the user pointed
out that they run with `cab_on=0` into a real Peavey cab — so §2d below, which
blamed the cabinet model, is irrelevant to their signal path. Two wrong guesses
preceded this one, both from inferring a setup instead of asking.

Small-signal (so every stage is linear — no distortion involved), `cab_on=0`,
relative to 200–400 Hz:

| path | 440 | 1k | 2k | 3k | 5k | 8k | 12k | 16k | 20k |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| tone stack only | −1.3 | +6.6 | +12.4 | +14.5 | +17.2 | +18.9 | +20.0 | +20.4 | **+20.5** |
| bright cap off | −1.3 | +6.5 | +12.0 | +13.7 | +15.4 | +16.0 | +16.3 | +16.3 | +16.3 |
| **power amp on, drive 30** | −2.2 | +7.0 | +15.9 | +20.4 | +25.7 | +29.1 | +31.0 | +31.7 | **+32.0** |
| pedal only | +1.1 | +10.0 | +12.7 | +11.8 | +10.0 | +6.6 | +2.5 | −1.3 | −14.3 |

**The response rises monotonically to Nyquist and never turns over.** No
physical amplifier does this. +32 dB of ultrasonic lift ahead of and around
the distortion stages is why fret buzz — which is 2–8 kHz signal — arrives as
hash: it is lifted 15–25 dB before anything clips it, and the products of
clipping it are lifted again.

It is also why **raising oversampling changed nothing**: this is linear. There
was never any fold-back to remove.

Note the pedal row: the TS-808 **turns over correctly** (−14.3 dB at 20 kHz)
because its real capacitors are all modelled. It is not the problem. The fault
is specific to the tone stack output and the power amp.

### Three capacitances that exist in the circuit and not in the model

1. **The volume wiper has no grid capacitance.** `NODE_W` is the next tube's
   grid, and in `rebuild()` (`wavelab.c:508–511`) it carries *only* resistors:
   `rv·vol`, `rleak`. A real 12AX7 grid there presents Miller
   `Cgp·(1+A)` ≈ 100 pF, plus Cgk and wiring — call it 130–170 pF — fed from a
   1 MΩ pot whose source impedance reaches ~250 kΩ at mid rotation. That is a
   low-pass in the low kHz, sitting directly on the buzz band.

   Measured, adding `stamp(Cm, NODE_W, -1, C)`:

   | grid C | 3k | 5k | 8k | 12k | 20k |
   |---|---:|---:|---:|---:|---:|
   | none (ships) | +14.5 | +17.2 | +18.9 | +20.0 | +20.5 |
   | 47 pF | +14.0 | +16.1 | +17.1 | +17.5 | +16.1 |
   | 100 pF | +13.2 | +14.7 | +15.1 | +15.1 | +11.9 |
   | 150 pF | +12.5 | +13.4 | +13.4 | +13.1 | **+9.0** |
   | 220 pF | +11.3 | +11.8 | +11.4 | +10.9 | +6.1 |

   Real, and worth ~11 dB at 20 kHz — but on its own it does not finish the
   job. With the power amp engaged, 150 pF takes 20 kHz from +32.0 to +20.5.

2. **The output transformer has no leakage inductance and no interwinding
   capacitance.** `grep` for either in `amp_pp.h` returns nothing. The OT is
   primary DCR + the core + the reflected load, and that combination has
   **no upper bandwidth limit at all**. A real guitar OT is deliberately narrow
   and is the single biggest reason a cranked amp is not fizzy.

3. **The power tube grids have no Miller capacitance either.** The phase
   inverter drives them directly.

### What is NOT at fault

- Aliasing. The whole §1/§2 axis is real and worth fixing, but it is not this.
- The cabinet model (§2d) — switched off in this rig.
- The pedal. It rolls off correctly.
- The solvers. `solver_nc` and `tbl_miss` read 0 through a chord attack.

### Proposed fix

Add the three capacitances, in that order of value: OT bandwidth first (it is
worth the most and is the most physically wrong), then the wiper grid
capacitance, then the power-tube grids. All three are real components with
defensible values, not voicing tweaks — this is a **missing-physics** bug, not
a taste question, which is why the model sounds brighter than the circuit it
copies at every setting.

---

## 2d. The cabinet model is also 15 dB too bright at 8 kHz (not this rig)

Kept because it is a real defect and will matter to anyone using `cab_on=1`,
but it is **not** the cause of the reported buzz — this rig runs the cab off.

**Found after the oversampling fixes did NOT remove the reported buzz.** That
negative result is the important one: it rules fold-back out as the cause and
points at something linear passing high frequency that should not be there.

Compared against a real IR on this machine — `AMPS/Celestion Vintage 30 - 2002
Mesa Boogie Traditional 4x12 - SM57`, dead centre, on axis — with the model
matched to it as closely as it allows (`cab_type=2` 4x12 closed,
`mic_type=0` dynamic). On-axis magnitude relative to 200–400 Hz:

| | 1k | 2k | 3k | 4k | 5k | 6k | 8k | 10k |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| **REAL V30 4x12 SM57** | −5.0 | −1.0 | −0.2 | −0.5 | +1.5 | **−9.8** | **−28.4** | −21.1 |
| **MODEL, matched** | −0.9 | +5.0 | +7.0 | +1.4 | +0.2 | −3.1 | −13.0 | −22.0 |
| **error** | +4.1 | **+6.0** | **+7.2** | +1.9 | −1.4 | **+6.8** | **+15.5** | −0.9 |

Two separate faults, and they compound:

1. **A +6 to +7 dB presence bump at 2–3 kHz that the real speaker does not
   have.** The V30 is flat through there (−1.0, −0.2 dB). In `cab_driver()`
   the bump is hand-placed: `cab_bell(f, 1800, 1.5, 3.5)` and
   `cab_bell(f, 3000, 2.2, 5.0)`, +3.5 and +5 dB of "presence bite". The
   header's reasoning — *"a driver that is flat to 10 kHz sounds like a
   hi-fi"* — is right about the cliff and wrong about the bump.

2. **There is no cliff.** The real V30 falls **18.6 dB between 6 and 8 kHz**.
   The model falls 9.9 dB. `cab_lp(f, 4800.0, 3.2)` is roughly half the order
   it needs; a real guitar speaker's collapse above breakup is far more
   savage than third-order.

So the band fret buzz occupies is boosted at the bottom and not removed at the
top. **That is the reported symptom exactly**: rattle arriving as hash instead
of as music, because on a real rig the speaker destroys the rattle's high end
and here it does not.

`cab_highcut` **defaults to 18 kHz**, which leaves the whole error exposed.
Pulling it down is an immediate, no-rebuild mitigation:

| | 6k | 8k | 10k |
|---|---:|---:|---:|
| real V30 | −9.8 | −28.4 | −21.1 |
| model, highcut 18 kHz (default) | −3.1 | −13.0 | −22.0 |
| model, highcut 5 kHz | −7.9 | −21.6 | −33.9 |
| **model, highcut 4 kHz** | **−10.8** | **−25.1** | −37.6 |

At 4 kHz the highcut tracks the real speaker at 6 and 8 kHz to about a dB.
It does **not** fix the 2–3 kHz bump, which needs those two bells reduced.

**Caveats, stated because this area has misled before** (see
`speaker-and-cab-gotchas`): one IR, one cab, one mic position. Speakers vary —
but not by 15 dB at 8 kHz, because they all cliff hard above breakup, and that
is the property being missed. Note also that `mic_type` **defaults to 2
(condenser)**, brighter still than the dynamic used for this comparison, so
the shipping default is worse than the table above.

---

## 3. Switching `amp_os` stalls the audio thread for 15–19 ms

`wavelab.c:1200` calls `amp_settle()` on every `amp_os` change, and
`amp_settle` runs `AMP_SETTLE_SEC × fs` = **9600 full Newton solves inside one
`run()` call**.

Measured first-block cost, 512-frame blocks:

| | p50 | first block | ratio |
|---|---:|---:|---:|
| amp_os = 0 | 3.90 M | 6.55 M | 1.7x |
| amp_os = 2x | 6.60 M | **42.21 M** | 6.4x |
| amp_os = 4x | 12.36 M | **53.71 M** | 4.3x |

42.2 M cycles is ~15 ms; 53.7 M is ~19 ms. The deadline at 512 frames / 48 kHz
is **10.67 ms**. So flipping the power-amp oversampling switch is a guaranteed
xrun, every time, independent of whether the new ratio fits.

This matters for interpreting past testing: some of what looked like "2x
xruns" is this one-shot stall at the moment of the flip, which is a separate
problem from the steady-state +69%.

Nothing else does this. `amp_rebuild` fired every block by a knob drag costs
+6% (4.15 M vs 3.90 M). `pre_settle` is instantiate-time only. The cabinet's
0.7 ms rebuild is already rate-limited to 20 ms and coalesces correctly.

---

## 4. No parameter smoothing anywhere in the plugin

Every gain is read once per block and applied as a constant for that whole
block: `g` (LEVEL), `a_in`/`a_out` (amp drive, master), `pre_in`/`pre_out`,
`ts.tlev`. There is no smoothing, ramping or interpolation anywhere —
`grep -c smooth wavelab.c` returns 0.

LV2 control ports are block-rate by construction, so the host cannot fix this;
the plugin has to. Measured step per block on a steady 440 Hz tone while the
knob is dragged across its full range:

| knob | 1 s drag @ 512 | 0.3 s drag @ 512 | 1 s drag @ 128 |
|---|---:|---:|---:|
| LEVEL (−24..+24 dB) | 0.50 dB | 1.65 dB | 0.13 dB |
| MASTER (−60..+12 dB) | 0.77 dB | 2.56 dB | 0.19 dB |
| AMP DRIVE (−20..40 dB) | 0.63 dB | 1.94 dB | 0.17 dB |

At the 512-frame buffer this rig runs, an ordinary one-second knob move steps
half a dB every 10.7 ms and a quick one steps over 2 dB. That is audible
stepping on a sustained note, and it is on every gain in the plugin. At 128
frames it falls to roughly a tenth of a dB and stops mattering — which is why
this has probably read as "the small buffer sounds cleaner".

The tone controls are **not** affected: they go through `rebuild()`, which
changes conductances only. `twoC` and the capacitor history `w` stay valid, so
pot moves through the DK stack are charge-continuous.

---

## 5. Smaller: the pedal clicks slightly when switched back in

Toggling `clip_on` off and on again during a chirp produces a peak
sample-to-sample jump 2.4x the largest the signal makes on its own.

Region A's polyphase histories only advance when the region runs
(`wavelab.c:1281`), so on re-enable the interpolator convolves 40 stale
samples. Clearing them on the off→on edge was tested and moves it 2.4x → 2.0x,
so the stale history is real but is **not** the main term — most of it is the
honest discontinuity of inserting a gain stage. Low severity; not worth a fix
on its own evidence.

`cab_on`, `pre_on`, `amp_on` and `bass_boost` all measured at or below 1.0x —
no transient. The cabinet's 25%-per-block coefficient fade behaves.

---

## 6. Checked and clean

- **Denormals.** FTZ+DAZ set at `run()` entry (`0x8040`) and the caller's MXCSR
  restored on exit. Correct, and correctly scoped.
- **NaN.** All three solvers guard: `ts.h:870`, `pre.h:472`, `amp_pp.h:1326`,
  each falling back to the previous port voltages. The power stage — the one
  with no table to fall off — is pure Newton and has no boundary to cross.
- **Triode.** −148.3 dB alone at −1 dBFS, i.e. at the control floor. The
  `pre_os` default of 4x holds everywhere; nothing to do.
- **Bass booster.** 2x on the shaper only, already measured in `bass.h`;
  reconfirmed at −42.8 dB in-chain at max amp drive with the cab off, which is
  the power stage's number and not its own.
- **Tone stack and cabinet.** Linear; cannot alias.
- **`amp_rebuild` under a knob drag.** +6%, fine.

---

## 7. What the whole chain measures, as configured

Probe 3100 Hz at −1 dBFS, everything else at TTL default, before and after the
§1 fix:

| configuration | before | **after** | Δ |
|---|---:|---:|---:|
| ships as-is (amp only, cab on) | −77.5 | −77.5 | — |
| + pedal on | −51.2 | **−76.3** | **+25.1** |
| + pedal + triode | −51.3 | **−76.6** | **+25.3** |
| all on, amp_drive 30 | −52.2 | **−73.5** | **+21.3** |
| all on, amp_drive 40 | −51.2 | **−59.7** | +8.5 |
| all on, drive 40, amp_os 2x | −51.8 | **−65.1** | +13.3 |
| all on, drive 40, amp_os 4x | −52.1 | **−80.6** | **+28.5** |
| all on, drive 40, cab OFF | −40.0 | −42.2 | +2.2 |
| all on, drive 40, + bass boost | −42.8 | −42.4 | −0.4 |

The first row is unchanged because it has no clipper in it, which is the
control this table needed and did not have before.

**`amp_os` now buys what it costs.** Before the fix the three drive-40 rows
read −51.2 / −51.8 / −52.1 — a 1 dB span, i.e. the switch did nothing at any
price. They now read −59.7 / −65.1 / −80.6, a 21 dB span. The clipper's cliff
had been masking the expensive fix with a free one, which is why §1 had to go
first.

The two rows that did not move are §2 and §2b, and both are now attributed:
cab-off is the power stage at 1x (amp_os 4x takes it to −66.3), boost-on is the
booster's own shaper (amp_os 4x does nothing to it).

The 2901 Hz line that dominated every "before" row is the clipper's known
signature: alias energy is generated broadband and then shaped by the
post-clipper network, so the loudest survivor sat at the network's peak rather
than at the frequency that made it. It is gone from the "after" rows.

---

## 8. Order of work

1. ~~`TS_TBL_LO/HI` → ±12 V.~~ **Done.** +25 dB on the chain, confirmed in §7.
2. Take `amp_settle` off the audio thread, or drop it from the `amp_os` path.
   Fifteen milliseconds inside `run()` is an xrun by construction, and it fires
   on the very switch you reach for to test whether 2x fits.
3. **The bass booster (§2b).** Now the chain's floor whenever it is on and the
   amp is up — 17 dB, and the cheapest of the three remaining. Measure it
   against real cranked-amp output, not a sine, then pick a ratio.
4. Decide what to do about the top of `amp_drive` at 1x (§2). Range, or an
   automatic ratio bump above ~26. This is the expensive one and it is now
   worth spending on, which it was not this morning.
5. Smooth the six gain scalars. A one-pole per block boundary is enough to take
   2.5 dB steps down to inaudible.
6. Rewrite `doc/aliasing.md`'s header to say it is a pre-ADAA document, and
   add the level axis to `clipper-aliasing-2026-08-15.md`.

## 9. Reproducing

Scripts used, all in the session scratchpad, all offline against the shipping
`.so` through `otr-offline`:

| script | what it produces |
|---|---|
| `ampalias.py` | §2, the power stage drive axis |
| `chainalias.py` | §7, whole-chain configurations |
| `decomp.py` | which stage owns the chain's floor |
| `adaacheck.py` | §1, ADAA on/off on both metrics |
| `otr-toggle.c` | §5, switch transients (`--toggle SYM`) |
| `otr-ramp.c` | §4, knob drags (`--sweep SYM`, `OTR_RAMP/LO/HI`) |

Control builds: `-DTS_ADAA=0`, and `ts.h` copies with `TS_TBL_LO/HI` at ±12,
±16, ±24, ±32 and `TS_TBL_N` at 16384.

**Do not run these during a take** — each loads a core for up to a couple of
minutes.
