# Aliasing in the TS-808 clipper

**Measured 2026-08-13 against the shipping `.so`. At full drive, across the
frequency range a guitar actually occupies, aliasing runs −134 dB to −55 dB.
4x oversampling with the 160-tap FIR is adequate for this stage. The 5–7 kHz
figures in the table are stress tests the clipper cannot meet in the signal
chain as built.**

This is the frequency-axis companion to the triode's drive-axis table, which
lives in the region B comment in `wavelab.c` and is reproduced at the bottom.
Reproduce everything here with `python3 aliastest.py`.

---

## 1. Why this is not a null test

A null residual measures group delay before it measures anything else, and it
cannot separate aliasing from any other difference between two signals.
Aliased energy is not "error against a reference" — it is energy at frequencies
the continuous circuit never produces at all. Nulling is the wrong instrument
and would give a number that mixes filter phase, solver error and aliasing into
one figure that means none of them.

Instead: drive the stage with **one sine** and classify the output spectrum. A
nonlinearity fed `sin(2πf₀t)` can only produce energy at `k·f₀`. Anything above
Nyquist folds back to `|k·f₀ − m·fs|`, which is in general *not* a multiple of
`f₀`. So non-harmonic energy is aliasing, unambiguously, with no reference
signal needed.

The tone is placed on an exact FFT bin — K whole periods inside a 2¹⁸-sample
window — so harmonics and their folded images land on exact bins too. A
rectangular window then leaks nothing, which removes the usual excuse for
smeared skirts being counted as alias energy.

## 2. The control is the point

Every figure is taken twice, the second time with `clip_on=0`. That path is
linear and can produce no aliasing whatsoever, so what it reports is the noise
floor of the *method*: the WAV round trip, the tone stack, the classifier
itself. A clipped figure means something only to the extent that it stands
above that floor.

It stands well above it. The margin column below is the whole argument that
these numbers are real.

## 3. Results

`clip_on=1`, `drive=1.0`, input −1 dBFS, `amp_on=0 pre_on=0 spk_on=0 cab_on=0`.
Non-harmonic energy in 20 Hz–20 kHz, relative to the output fundamental.

| f₀ | aliasing | control | margin | worst single image |
|---:|---:|---:|---:|---|
| 110 Hz | **−134.5 dB** | −143.6 | 9.1 | −151.9 dB @ 93 Hz |
| 220 | **−124.2** | −138.0 | 13.7 | −140.6 dB @ 2218 Hz |
| 330 | **−96.5** | −134.2 | 37.6 | −110.0 dB @ 2275 Hz |
| 660 | **−72.6** | −137.1 | 64.5 | −76.1 dB @ 34 Hz |
| 1000 | **−70.2** | −141.0 | 70.9 | −79.4 dB @ 3012 Hz |
| 1320 | **−65.1** | −143.4 | 78.2 | −72.5 dB @ 2041 Hz |
| 2000 | **−55.4** | −145.8 | 90.4 | −61.4 dB @ 1994 Hz |
| 3100 | **−51.4** | −148.2 | 96.8 | −56.1 dB @ 2902 Hz |
| 5000 | **−42.6** | −149.0 | 106.4 | −46.5 dB @ 3002 Hz |
| 7000 | **−37.5** | −149.7 | 112.2 | −39.3 dB @ 3002 Hz |

Input level is −1 dBFS, which is far hotter than a guitar delivers, and the
drive pot is at maximum. This is the worst case within the stage's own range.

## 4. What the stage actually sees

Milestone 6 recorded that every milestone 5 number was taken with sweeps, noise
and silence, and that all of them were optimistic. That lesson applies here:
sine tones are the correct and necessary tool for *classifying* alias energy,
but they say nothing about which rows of the table the plugin ever reaches.

So the operating range was taken from the same real DI take milestone 6 used,
`01-260802_1350-01.wav`, 30.8 s of actual playing:

| | frequency |
|---|---:|
| peak energy | 326 Hz |
| 50% of energy below | 490 Hz |
| 90% below | 1160 Hz |
| 99% below | 1856 Hz |
| 99.9% below | 2517 Hz |

Cross-referencing that against the table, real playing puts the clipper between
the −134 dB and −55 dB rows. **The 5 kHz and 7 kHz rows are not operating
conditions.**

Two structural reasons they cannot be reached from inside the plugin:

- **The clipper is first.** At `wavelab.c:1144`, inside the oversampled region,
  `ts_step` runs *before* `pre_step`. The TS-808 sees the raw input, never the
  triode's harmonics, so nothing downstream can feed it back a bright signal.
- **A guitar has no 5 kHz fundamental.** Open low E is 82 Hz; the 24th fret
  high E is about 1319 Hz.

## 5. Why the worst image is always near 2–3 kHz

In almost every row the loudest single alias lands between 2 and 3 kHz
regardless of the input frequency, which looks like a fixed spur and is not
one. Alias energy is generated broadband in the clipper and then **shaped by
the tone stack behind it**. Measured with a small signal, so the clipper stays
linear, the post-clipper network peaks at **1952 Hz** — so the loudest survivor
sits at the stack's peak rather than at the frequency that produced it.

Worth writing down because it looked like a bug on first inspection.

## 6. Limits of this measurement

**3000 Hz cannot be measured this way and is excluded deliberately.**
48000/3000 = 16 exactly, so every folded image lands precisely on a harmonic
bin and the two are indistinguishable. The first run reported `−inf` there
before the degeneracy was spotted. Any f₀ that divides fs exactly has the same
problem; 3100 Hz is in the table for that reason.

**The plugin's input is whatever the host sends.** These figures assume a
guitar. Placed after another distortion plugin, the clipper can be handed
genuine 5 kHz content, where it measures −43 dB. That is a chain decision, not
a plugin defect, but it is the one way to reach the bottom rows in practice.

**Aliasing only.** This says nothing about the solver's accuracy, the voicing,
or the other two nonlinear stages, each of which puts its own aliasing into the
output when engaged — which is exactly why they are bypassed here.

## 7. The triode table, for comparison

From the region B comment in `wavelab.c`, measured on a *drive* axis with the
triode alone, where this document measures the clipper on a *frequency* axis at
fixed full drive. The two are complementary, not overlapping:

| drive | 4x | 2x |
|---:|---:|---:|
| 1.0 | −154.4 | −154.0 |
| 2.0 | −131.8 | −79.3 |
| 4.0 | −89.8 | −60.6 |
| 8.0 | −67.0 | −44.2 |

That table is why the oversampling ratio is a switch rather than a constant:
−44.2 dB at 2x is audible hash, close to the −39.8 dB that 1x produced, so 2x
is not unconditionally safe at the drives that stage reaches. The clipper has
no such switch and, on the evidence above, does not need one.

## 8. Reproducing

```sh
cd WaveLab.0.1
make                                        # builds WaveLab_v1.so
cc -O2 otr-offline.c -o otr-offline -ldl -lm
python3 aliastest.py
```

Needs numpy and scipy. Loads one core for roughly two minutes — offline, no
host and no deadline, but do not run it during a take.
