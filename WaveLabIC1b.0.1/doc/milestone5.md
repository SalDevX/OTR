# Milestone 5 — Wave Lab 0.1: the three things that make it a Deluxe

**`urn:saldev:otrwavelab_v1`, 58 ports, 10.1% of a core at 48 kHz for the
full amp chain.** Wave Lab 0.0 is untouched and still installed alongside it.

0.0 is a Champ: one 6V6 into a gapped transformer, a passive tone stack and a
volume control that is a multiply. This milestone adds the three things that
separate that from a blackface Deluxe, and measures each one rather than
asserting it:

1. **A push-pull 6V6 pair** in place of the single-ended stage — even
   harmonics cancel because the circuit cancels them.
2. **A 12AX7 preamp triode** (V1a), the gain stage 0.0 never had.
3. **A real volume pot with a bright cap**, in the network, loading the tone
   stack — which is the only way a bright cap can exist at all.

Plus the blackface tone stack (fixed mid leg instead of a mid pot).

---

## 1. The push-pull power stage

`amp.h` from milestone 3 had never received the milestone-4 solver work, so
every push-pull cost figure in milestone 3 was measured with the slow solver.
`amp_pp.h` is that file with the milestone-4 changes ported, plus the
saturation clamp and validated-parameter box that only `amp3.h` had.

### 1.1 The gate was fixed in advance and initially missed

milestone5-plan fixed the gate at **residual ≤ −140 dB** against the
milestone-3 solver. `amp3.h`'s inner flux tolerance of 1e-6 measured −143.7 dB
on three ports. **It did not transfer.** Five ports accumulate more:

| inner flux tol | cycles/sample @ +34 dB | worst residual over +6/+20/+34 |
|---|---|---|
| 1e-6  |  9 453 | −137.0 dB — **misses the gate** |
| **1e-7** | **10 012** | **−160.3 dB** — taken |
| 1e-8  | 10 637 | −180.2 dB |
| 1e-10 | 11 151 | −203.8 dB (warm start alone) |
| milestone 3 | 12 915 | reference |

The tolerance was moved rather than the gate. 1e-7 costs 5.9% more than 1e-6
and buys 23 dB.

Decomposing the two changes was worth doing: **the extrapolated warm start is
nearly free and nearly exact** (−184 to −204 dB, and most of the speed-up).
The flux tolerance is the one that trades accuracy for time, so it is set
where the trade is still obviously worth it.

### 1.2 Gate results

| drive | milestone 3 | milestone 5 | | residual | nonconv |
|---|---|---|---|---|---|
| +6 dB  |  7 592 | 5 808 | −23.5% | −163.2 dB | 0 / 0 |
| +20 dB |  8 568 | 6 806 | −20.6% | −161.5 dB | 0 / 0 |
| +34 dB | 12 979 | 10 413 | −19.8% | −160.3 dB | 0 / 0 |

Silence → full-scale step: peak **252.855491 V on both**, residual −157.2 dB.

### 1.3 What push-pull actually buys — measured

220 Hz sine through the power stage at +42 dB drive, dB relative to the
fundamental:

| | H2 | H3 | H4 | H5 | THD |
|---|---|---|---|---|---|
| **0.1 push-pull, balance 1.00** | **−141.9** | −48.7 | −150.5 | −62.7 | 0.38% |
| 0.1 push-pull, balance 1.05 | −58.8 | −48.7 | −110.4 | −62.6 | 0.39% |
| 0.1 push-pull, balance 1.15 | −49.2 | −48.5 | −99.2 | −62.4 | 0.52% |
| 0.1 push-pull, balance 1.40 | −40.5 | −47.7 | −84.3 | −62.1 | 1.04% |
| **0.0 single-ended** | **−32.6** | −32.0 | −34.8 | −38.3 | 4.15% |

At a matched pair the even harmonics are gone to numerical noise — 109 dB
below the single-ended stage's H2. Nothing enforces that; it falls out of the
circuit, because both plates sit at the same voltage and the flux port sees
zero at idle.

**PI BALANCE is the knob that puts them back.** A 5% mismatch is worth 83 dB
of H2. That is a real amp's asymmetry, and it is now a control rather than an
accident.

The air gap control is gone. A push-pull primary is not gapped: the DC
magnetomotive force cancels because it physically does, so there is nothing
to keep out of saturation. Port index 35 now carries PI BALANCE — a 0.0
preset moved to 0.1 will land on a different meaning at that index.

---

## 2. The 12AX7 preamp stage (`pre.h`)

Common-cathode, Deluxe Reverb V1a values, two genuine nonlinear ports
(grid, plate) so d(Ip)/d(Vgk) is the transconductance and not a diagonal
approximation. Same DK/Newton structure as the power stage, with the same
extrapolated warm start.

### 2.1 Validated against ngspice

The device is given to ngspice as B-sources carrying the same
Dempwolf-Zoelzer equations, so any difference is solver error and not a
different curve fit — the separation milestone 1 made for the tone stack.

| | ngspice | pre.h |
|---|---|---|
| plate | 167.749 V | 167.749 V |
| cathode | 1.23376 V | 1.2338 V |
| Ip | 0.822509 mA | 0.8225 mA |

Identical to every digit ngspice prints. Transient at 192 kHz, compared on
ngspice's own adaptive grid: peaks agree to five significant figures
(+26.7732 / −28.6035 V against +26.771 / −28.602 V) and the residual is
**−74.8 dB** at both 0.05 V and 0.5 V drive.

That −74.8 dB was chased rather than accepted. It is **not** the fast pow
(libm `pow` gives the same figure), **not** the fixed step (768 kHz gives the
same figure), and **not** a sub-sample misalignment (shifting makes it worse).
It is the genuine difference between two nonlinear solves, at 0.018% RMS.

ngspice will not converge on this netlist above about 1.5 V of drive — its
timestep collapses at the onset of grid conduction. `pre.h` converges there
with zero non-convergences, so the hard-clipping region is validated by the
operating point and the sub-clipping agreement, not directly.

### 2.2 What it does

| in, V peak | out + | out − | gain | asymmetry |
|---|---|---|---|---|
| 0.01 | +0.562 | −0.563 | 56.22 (35.0 dB) | −0.001 |
| 0.16 | +8.893 | −9.070 | 56.13 | −0.010 |
| 0.64 | +33.47 | −36.58 | 54.72 | −0.044 |
| 2.56 | +49.47 | −82.86 | 25.85 | −0.252 |
| 10.24 | +42.27 | −103.13 | 7.10 | −0.419 |

Small-signal gain 56.2× is the textbook loaded figure for a 12AX7 with a 100k
plate load and a bypassed cathode. Past about 0.6 V the stage compresses
asymmetrically — the grid starts conducting, the coupling cap charges and the
bias shifts. That is blocking, and it is a real amp behaviour, not a fault.

Cost: **1 804 cycles/sample**, 2.71% of a core on its own.

The output load `Co` into `Rl` is a **lumped stand-in** for what the plate
drives, not a coupled solve with the tone stack. `Rl` is a control port for
exactly that reason. Everything inside the stage is fully coupled.

---

## 3. The volume pot and the bright cap

0.0's volume was `pow(10, level/20)` — a scalar. There was no pot in any
network, therefore no bright cap could exist, therefore no chime.

0.1 puts a real pot in the tone-stack solve: top half, bottom half, the cap
across the top half, and the following stage's grid leak on the wiper. The
plugin's output is now the wiper node.

**Measured lift from the cap, dB relative to the same setting with the cap
out:**

| volume | 80 Hz | 400 Hz | 1600 Hz | 3200 Hz | 5000 Hz |
|---|---|---|---|---|---|
| 0.15 | −0.00 | +0.23 | +2.73 | +6.18 | **+8.88** |
| 0.35 | −0.00 | +0.12 | +1.63 | +4.09 | +6.08 |
| 0.65 | −0.00 | +0.02 | +0.40 | +1.34 | +2.40 |
| 1.00 | +0.00 | −0.00 | −0.00 | −0.00 | **−0.00** |

That last row is the whole point. At full volume the top half of the pot is
shorted, so the cap has nothing across it and does **exactly** nothing — the
amp gets darker as it gets louder. A gain multiply cannot produce that at any
value, which is why it had to go into the network.

The pot also loads the tone stack now, which 0.0's unloaded network never did.

---

## 4. The blackface tone stack

The treble, bass, slope and cap values this plugin has always shipped
(250k / 250k / 100k, 250 pF / 0.1 µF / 0.047 µF) **are** the blackface ones.
The entire difference is the mid leg: a fixed resistor instead of a pot.

With everything centred, switching to blackface fills the mid scoop:

| Hz | FMV (mid pot at 0.5) | blackface (6.8k fixed) | diff |
|---|---|---|---|
| 200 | −19.09 | −18.64 | +0.45 dB |
| **400** | −24.61 | −22.98 | **+1.63 dB** |
| 800 | −18.96 | −18.29 | +0.67 dB |
| 3000 | −9.28 | −9.07 | +0.21 dB |

Small in dB, and that is honest: the real change is that the Mid control stops
existing, which is what a blackface normal channel is.

**Still to confirm against the schematic** — flagged, not estimated: the
120 pF bright cap value, whether the AB763 normal channel has one at all, and
the exact number of triodes in the normal-channel path. All are control ports
so none of them needs a rebuild to correct.

---

## 5. Cost

48 kHz, 256-sample blocks, pinned to core 3, minimum of three independent runs
of five reps each. The deadline is 5.33 ms per block; the budget is 66 667
cycles/sample.

| | cycles/sample | % of a core | worst block |
|---|---|---|---|
| 0.0 single-ended, no pedal | 3 083 | 4.62% | 0.35 ms |
| 0.0 single-ended + TS-808 | 11 230 | 16.84% | 1.43 ms |
| 0.1 push-pull, no preamp | 5 055 | 7.58% | 0.87 ms |
| 0.1 push-pull + V1a triode | 6 844 | 10.26% | 0.92 ms |
| **0.1 push-pull + V1a + blackface stack** | **6 754** | **10.13%** | 0.79 ms |
| 0.1 everything, TS-808 at 4× | 15 365 | 23.04% | 2.10 ms |

**The full amp chain costs 10.1% of a core — less than 0.0 costs with its
pedal switched on.** Milestone 3 priced two tubes plus a core at 9 876
cycles/sample and called the chain unaffordable; the real figure with the
milestone-4 solver is 6 754 for two tubes, a core, a preamp triode, a loaded
tone stack and a modelled pot.

**One measurement caution, again.** A first pass of this table reported the
V1a row at 37.85% and 3.655 ms — 3.7× the row that differs from it only by a
tone-stack switch. It was contamination on the measuring core. The harness
also originally reported block times from the *last* rep rather than the best
one, which produced a fake 6.013 ms deadline overrun. Both were caught by the
numbers not being self-consistent, not by anything flagging them.

---

## 6. A bug found on the way, inherited from 0.0

Milestone 4 baked the IC1 rail at 0.5 V so that REAL IC does something
audible. That was done in the DSP defaults and in the GUI — **but not in the
`.ttl`, which still says 3.5.** A host that applies `.ttl` defaults on load
silently restores the value at which the diodes always clamp first and the
op-amp is never reached.

Fixed in 0.1. **It is still present in 0.0**, which is untouched by
instruction — worth a one-line fix there when 0.0 is next opened.

---

## 7. What this does not claim

- **The phase inverter is not modelled.** `amp_pp.h` drives the second grid
  with `−balance · u` from the same source. A real long-tailed pair has its
  own tube, its own frequency-dependent balance and its own clipping. This is
  an idealised inverter with a balance control, stated rather than implied.
- **The interstage load is lumped.** V1a's plate drives `Rl`, not the tone
  stack's actual input impedance; the tone stack's wiper drives `Rleak`, not
  the power stage's actual grid circuit. Each block is fully coupled inside
  itself. Joining them into one solve is a real piece of work, not a tweak.
- **The preamp runs at base rate.** Milestone 4 established the transformer
  needs no oversampling; that result does **not** transfer to triodes, and
  the alias measurement for a triode gain stage (milestone5-plan phase 3) has
  not been done. This is the next honest question, not a settled one.
- **The tube count is not from the schematic.** One preamp triode is what is
  built. Whether the AB763 normal channel has one, two or three in its path
  is still phase 0 of the plan and is still not estimated here.

---

## 8. Ports added

| index | symbol | what |
|---|---|---|
| 35 | `amp_balance` | phase inverter balance (was `amp_gap`) |
| 43 | `pre_on` | V1a triode in/out |
| 44–45 | `pre_drive`, `pre_trim` | level into the grid, out of the plate |
| 46–50 | `pre_rp` … `pre_rl` | plate load, cathode R, bypass, B+, load |
| 51–52 | `stack_type`, `mid_fix` | FMV or blackface, and the fixed mid resistor |
| 53–54 | `volume`, `vol_pot` | wiper position and pot value |
| 55–56 | `bright`, `bright_pf` | bright cap in/out and its value |
| 57 | `grid_leak` | what the wiper drives |

Ports 0–34 and 36–42 keep their 0.0 meaning, so a 0.0 preset maps unchanged
apart from index 35.
