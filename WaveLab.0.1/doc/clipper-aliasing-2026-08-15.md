# The clipper was the aliasing — 2026-08-15

**Reported as:** "a phaser kind of whuau whua sound" on chord attacks with the
clipper on, worse with the triode at full, worse again with both; "a morphing
aliasing sound kind of".

**Found:** two unrelated things, one a bug and one not.

## 1. The clipper's 4x aliasing had never been measured

Every other stage in this bundle carries an alias table. The clipper carried
only a note that **2x** measured -37 dB, and it ships pinned at 4x. Nobody had
measured the ratio it actually runs at.

Probe 3000.73 Hz at -6 dBFS, clipper alone, worst single alias line:

```
   drive       4x     4x+ADAA      8x     8x+ADAA     16x
    0.30     -64.6                -83.1              -106.9
    0.60     -60.1                -81.2              -104.5
    0.99     -58.3     -75.1      -80.3     -97.5    -103.3
```

Roughly 22 dB per doubling. **-58 dB is far outside what the rest of the
plugin holds** — the triode measures -154 dB at drive 1.0 — and it is
inharmonic, so on a chord it beats against the real partials and modulates as
the note decays. That is the reported sound exactly.

### The fix was already written and switched off

`ts.h` had a complete first-order ADAA implementation behind `TS_ADAA 0`,
commented *"prototype: measured -13..-21 dB alias, but worsened the honk"*.

The alias half was true and understated. **The honk half does not survive
being measured.** The odd series — which is the entire honk-and-fizz signature
of this stage — moves by at most **0.23 dB**:

```
   probe   drive      H3            H5            H7        (off / on)
   440 Hz   0.30   -9.4 / -9.3   -14.2/-14.2   -18.3/-18.2
   440 Hz   0.99   -9.3 / -9.2   -14.1/-14.0   -18.0/-17.9
   880 Hz   0.30  -14.0 /-13.9   -20.5/-20.4   -25.3/-25.1
   880 Hz   0.99  -14.0 /-13.8   -20.4/-20.2   -25.1/-24.9
```

The evens sit at -120 to -128 dB with matched diodes — numerically absent — so
the several dB they appear to move is noise about nothing. In-band magnitude
with the stage near-linear is within 0.1 dB to 6 kHz.

One guess at why the earlier listening test disagreed: it predates `c5_nf`
being corrected from 47 nF to the factory 0.22 uF, which is the change that
removed the harshness this stage was reported for. Judging honk through a
stage that was itself wrong is not a fair test.

### Cost is why ADAA wins and the ratio does not

Full chain, p50 cycles per 256-frame block:

```
   4x shipped   2564520     --
   4x + ADAA    2602622   +1.5%     16.8 dB better
   8x           4097740   +60%      22.0 dB better
   16x          6598036  +157%      45.0 dB better
```

**ADAA is on as of this date.** If -75 dB is ever not enough, 8x+ADAA measures
-97.5 dB and the two compose as expected.

## 2. The "whuaa" is not a fault

`pre.h` models grid conduction that genuinely loads the input coupling cap
(`ci = 22 nF`, `ri = 1 MΩ`). On a hard attack the grid conducts, charges that
cap, the bias shifts and the gain ducks, recovering over ~22 ms. That is
blocking distortion, and the header's first paragraph names it as a thing the
stage exists to reproduce. It gets stronger the harder V1a is driven, which
matches "with the triode at full".

Nothing was changed for it. If it is ever unwanted, `pre_ri` and the coupling
cap are ports.

## Method notes, because two measurements were wrong first

- **A harmonic test tone cannot measure aliasing.** Folded products land
  exactly on the harmonics and are indistinguishable from them. The probe has
  to be incommensurate with the sample rate — 3000.73 Hz here, and the first
  attempt at the bass shaper reported a nonsense "9 dB" for exactly this
  reason.
- **A two-tone test is worse, not better.** The legit intermodulation grid
  `|m·f1 ± n·f2|` is dense enough that masking it removes the aliases too: the
  measurement came out flat at -88 dB for 4x, 8x and 16x alike, which is the
  measurement saturating rather than the alias not moving.
- The 8x and 16x kernels were designed by the rule stated at the top of
  `fir.h` (Kaiser beta 9.0, cutoff 0.85/OS, 40 taps per phase, sum
  normalised). Verified by redesigning the shipped 4x kernel the same way and
  differencing: **5.6e-17**. Without that check the comparison would have been
  against an arbitrary filter.
