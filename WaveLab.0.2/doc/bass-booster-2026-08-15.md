# The bass booster — 2026-08-15

**A low shelf and a soft saturator at the end of the chain, on the switch that
used to be the wide-mid mod.** New port `bass_boost` (79), new `bass.h`. With
the switch off the DSP is bit-identical to before: 144000 samples, 0 differing.

## Why it exists

The Tube Screamer is a bass-cut pedal by design — C3 into the inverting leg
high-passes the signal before the clipper sees it — so the drive it adds
arrives with the bottom already gone. Through a 1x12 that reads as thin.

The user had been fixing it with a JS plug-in (Liteon's Bass Manager/Booster)
in the FX chain, and asked for the same thing built in.

## What the reference screenshot actually specified

The screenshot was the spec, and two things in it were not what they looked
like:

1. **Chain order.** In the FX list the JS sits *after* On The Road, not before
   it. So the booster goes after the cabinet — the last thing in `run()` —
   not in front of the pedal. It is putting the bottom back where it went
   missing, and in front of the cab it would only be feeding the cone's own
   low-end alignment.

2. **`Boost (dB) = 5.34` is not the shelf's gain.** That JS builds its shelf
   with `A = 10^(dB/20)` where the Bristow-Johnson cookbook uses
   `10^(dB/40)`, so the number on the slider is the gain **at the corner** and
   the plateau is twice it in dB. Measured off its own coefficients:

   ```
        10 Hz  +10.49      125.05 Hz  +5.34   <- the slider's number
        50 Hz   +8.04         400 Hz  +1.97
       100 Hz   +5.98         800 Hz  +0.67
   ```

   So the target is a **+10.68 dB plateau**, midpoint 125 Hz, slope S = 0.30.

## Licence

That JS is GPL; this bundle is ISC (`WaveLab_v1.ttl:28`). None of its code is
here. The shelf is the public-domain Audio EQ Cookbook — and the two are the
same filter: the JS's `beta = sn*sqrt((A²+1)/S − (A−1)²)` expands algebraically
to the cookbook's `2√A·alpha`, which is why feeding the cookbook form a
plateau of 10.68 dB reproduces the curve **to 0.000000 dB** across the band.
The saturator is the published Tarrabia/de Jong rational curve.

## What it is

`bass.h`: a cookbook low shelf, then `y = (1+k)x/(1+k|x|)` at k = 0.31.

- **S = 0.30 is the important number.** Below 1 the shelf transition is
  *gentler* than Butterworth, so it is still handing back +2 dB at 400 Hz and
  +0.7 dB at 800. That is what makes it read as body rather than as a bump.
- **The shaper is mostly a compressor here** — 0.3 dB at a tenth of full
  scale, 1.3 dB at half — which stops the boosted bottom swamping the
  transient it is meant to support.
- **Its +2.4 dB small-signal gain is deliberately NOT normalised away.** The
  whole stage is one switch, so the comparison a player makes is in/out. A
  level-matched booster is a tone control.

Verified through the built plugin, not just in the header: rendering the same
noise with the switch off and on and taking the ratio,

```
   freq    measured   predicted
     60     +9.88      +9.86
    125     +7.67      +7.71
    500     +3.77      +3.81
   3000     +2.39      +2.42
```

## Oversampled 2x, measured both ways

Worst single alias line, full-scale sine, before and after:

```
             1x        2x
    80 Hz  -108      -108
   220 Hz  -110      -110
   1.2 kHz  -79      -107
     3 kHz  -57       -86
     6 kHz  -41       -67
```

1x at the top is over the line this bundle already drew — the triode was moved
off 1x for measuring -39.8 dB, reported as paper cracking. The cabinet's HF
cliff normally sits directly in front of this stage and no full-scale 6 kHz
ever arrives, **but CABINET is a switch**, and with it off the power stage's
full band lands here unfiltered. -67 dB is where the triode's own table puts
4x, which this bundle already calls clean under everything.

Only the shaper is oversampled; the shelf is linear and cannot alias.

Note the first alias measurement was wrong and flattered the 1x case badly
(it reported "9 dB"): with a harmonic test tone the folded products land
exactly on the harmonics and cannot be told apart from them. The test needs an
incommensurate tone — 1234.567 Hz.

## What was left out

- **The JS's limiter** (hard clip at ±0.98). Nothing else in this plugin
  clips internally, and `out_peak`'s own TTL comment promises exactly that.
- **The JS's 2x scheme** — a half-sample power series, a 3-tap bandlimit and a
  `(1, −0.75, 0.17)×4.5` restoration FIR. It has a significant response of its
  own. Ours is the polyphase kernel already in `fir.h`.
- Its Muffle, Highpass, Spread and Output controls: all at defaults/off in the
  reference screenshot.

## `mid_pot` is retired

Port 6 drove the wide-mid mod (25k mid pot for the stock 10k) and owned the
BOOST switch. The tone stack is now built with the mid pot NORMAL always,
whatever the port says. The port stays in the TTL — inert, not absent — so
sessions and automation written against it still load. Verified: `mid_pot=1`
against `mid_pot=0` is 0 differing samples.

`ctl_active()` no longer dims BOOST with the tone-stack switch. That coupling
existed because both hung off the mid leg; the bass booster has nothing to do
with the tone stack.

## Still open

1. The switch sits **inside the TUBE SCREAMER sub-panel plate** — `TSP_W` is
   defined to hug it. It was already misplaced there (it was the amp's mid
   pot, not a pedal control) and is now a post-cabinet stage sitting in the
   pedal's box. Moving it out shrinks the plate, so it is a layout decision
   for the user rather than a quiet fix.
2. The tuning is baked in `bass_defaults()`. `bass_set()` already takes
   frequency, plateau, slope and drive, so exposing any of them as ports is a
   TTL entry each if the fixed setting turns out to be wrong for other rigs.
3. `clap_params.inc` had drifted from its generator before this change — the
   three readouts' module strings were stale. Regenerating fixed that too, so
   that part of the diff is not from this work.
