# OnTheRoad 0.0 — Milestone 3: preamp, phase inverter, power stage, output transformer

**Status: in progress.** Steps 1–5 of the plan in `milestone3-proposal.md` are
done and validated. Steps 6–9 (LTP, power stage, C port, oversampling study,
UI, presets) are not built yet. Everything below is measured; nothing is
claimed that is not shown.

Decisions taken: chain into Black Bird for the cab (Black Bird untouched), one
plugin rather than two, Deluxe Reverb topology.

---

## 1. Formulation change: the Jacobian is no longer diagonal

Milestone 2's solver assumed each device's current depended only on its own
port voltage, and built `J[r][c] = δ − K[r][c]·di[c]`. A triode is a genuine
two-port — `∂Ip/∂Vgk` *is* the transconductance — so that form cannot express
it at all.

`di[N]` is now `di[N][N] = ∂iₘ/∂v_c`, and `J = I − K·(∂i/∂v)`.

### The gate

The existing devices only fill the diagonal, so the TS-808 stage must be
unchanged. Rendered the 12 s DI through all four voicings, before and after:

| voicing | samples | result |
|---|---|---|
| VINTAGE | 529 200 | **bit-identical** |
| STOCK 808 | 529 200 | **bit-identical** |
| BLUES DRIVE | 529 200 | **bit-identical** |
| OPEN DRIVE | 529 200 | **bit-identical** |

Convergence unchanged (mean iterations 3.60 / 3.29 / 3.55 / 3.15, zero
non-convergences over 1200 configurations each, alias floors identical). CPU
5873 → **6151 cycles/sample**, +4.7%, which is the n³ term becoming a 3-term
inner sum. At 14 ports it will cost more; that is measured in step 7, not
guessed.

---

## 2. Triode

`proto/triode.py`. Dempwolf–Zölzer (DAFx-11), ECC83 parameters.

Chosen over Child–Langmuir (which Yeh uses and calls "admittedly a poor
model", and which allows negative Vpk at positive Ip) and over Koren (branch
selected, derivative not continuous everywhere). The deciding argument is
Yeh's own §6.2.5: tube models "result in unreliable simulations due to
discontinuities in the model or poorly behaved regions in the curve fits". A
Newton solver consuming an analytic Jacobian is exactly what punishes that.

### 2.1 Jacobian

Analytic vs central differences over 40 operating points spanning
Vgk ∈ [−5, +2] V, Vpk ∈ [10, 400] V:

**worst relative error 7.5 × 10⁻⁸.**

Sign conditions required for a well-posed Newton solve, checked over a
60 × 60 grid: `∂Ip/∂Vgk ≥ 0`, `∂Ip/∂Vpk ≥ 0`, `Ip, Ig ≥ 0` — all hold
everywhere.

### 2.2 Against the datasheet

12AX7 published operating point, Va = 250 V, Vg = −2 V:

| | model | datasheet | error |
|---|---|---|---|
| Ip | 0.901 mA | 1.20 mA | **−25%** |
| gm | 1.891 mA/V | 1.60 mA/V | **+18%** |
| rp | 54.6 kΩ | 62.5 kΩ | −13% |
| µ | 103.2 | 100 | +3% |

This is a real discrepancy and it is not patched. The equation was
hand-evaluated at that point independently of the code (u = 0.4225,
softplus = 0.4852, Ik = 0.9014 mA) and matches, so the offset is the published
parameter fit, not the implementation. Scaling `G` by 1.332 fixes Ip exactly
and pushes gm to 2.52 mA/V — worse. The measured specimen differs from the
nominal tube in shape, not scale, and one parameter cannot reconcile both.

**What it costs in the circuit is much less than the device table suggests.**
The cathode resistor degenerates the stage, so the bias is insensitive to the
device spread:

| | Ip | Vk | plate |
|---|---|---|---|
| DZ as published | 0.823 mA | 1.234 V | 167.7 V |
| G × 1.332 | 0.864 mA | 1.296 V | 163.6 V |

A 33% change in `G` moves the plate by **4.1 V, or 2.5%**. All seven tube
parameters become control ports, so this is trimmable rather than baked in.

### 2.3 Common-cathode stage against ngspice

`proto/triode_stage.py`. Deluxe Reverb V1a values: Rp 100 k, Rk 1.5 k,
Ck 25 µF, Ri 1 M, Rg 68 k, Ci 22 n, B+ 250 V.

Both sides run the **same** DZ equations — ngspice gets them as B-sources, not
a Koren subcircuit — so the residual is solver and discretisation error only.
Conflating model difference with solver error would make a broken solve
indistinguishable from a different curve fit.

DC operating point from the DK solve: plate 167.75 V, cathode 1.234 V,
Ip 0.8225 mA. Load-line check `(B+ − Vp)/Rp = 0.8225 mA` — consistent to
seven digits.

Transient, 1 kHz at 0.05 V amplitude, 192 kHz, compared over 580–600 ms:

| | |
|---|---|
| ngspice plate swing | 6.560 V pk-pk |
| DK plate swing | 6.560 V pk-pk |
| DC offset difference | −0.0000 V |
| peak error | 1.098 × 10⁻³ V |
| rms error | 4.636 × 10⁻⁴ V |
| **peak error re signal** | **−69.5 dB** |
| Newton | mean 2.34, max 48 |

Better than milestone 2's diode stage (−46.4 dB), which is expected: same
equations on both sides, and a smoother nonlinearity. Stage gain 65.6× (36.3
dB), consistent with µ·Rp/(Rp + rp) for a bypassed cathode.

---

## 3. Output transformer core — Jiles–Atherton

`proto/ja.py`. This is the part the DK method cannot absorb as published. Yeh
§4.3.1: nonlinearities with DC hysteresis "cannot be represented as static",
and §6.2.5 leaves it as open work.

### 3.1 Flux is the independent variable, not field

The obvious formulation integrates dM/dH. It was tried first and diverged.
The trace, not a guess: χ reaches ~5 × 10⁴ near the coercive point, so a step
of 29 A/m moved M by **1.07 Ms in a single step** (M/Ms went 0.06 → 0.65),
overshooting past saturation into the region where a plane scan found
α·S = 7.5. There `1 − α·S` has changed sign, χ flips large and negative, and M
integrates *away* from saturation. Final state 5.65 Ms — physically impossible.

Driving flux is both the fix and what the circuit actually does, since the
magnetising branch sees v = N·A·dB/dt:

```
H     = B/µ0 − M                      explicit, no inversion
dM/dB = χ / (µ0 (1 + χ))              bounded by 1/µ0 for χ ≥ 0
```

A step can never move M by more than the flux change allows, so the overshoot
is not damped — it is unreachable.

It also settles the branch direction exactly. Since
`dH = dB/µ0 − dM = dB/(µ0(1+χ))`, with χ ≥ 0 **sign(dH) ≡ sign(dB)**. Taking
δ from dB is not an approximation, it is the same quantity without needing dH
before dM is known. Deriving it from a stale H instead left the trapezoidal
and RK4 integrators on different branches, which showed up as a convergence
error stuck at 0.138 regardless of step size.

### 3.2 Parameter stability is a precondition, not a detail

`dM/dH = S/(1 − αS)` is singular at α·S = 1, and S is largest when the
irreversible term is, so the model is self-consistent only while

```
α (1 − c) Ms / k  <  1
```

| set | α(1−c)Ms/k | |
|---|---|---|
| first attempt | **3.14** | singular — diverged to 1.92 Ms |
| Jiles soft steel (used) | **0.519** | ok |

The first set survived a spot check at H = 0 only because M lies on the
anhysteretic curve there — the one place |Man − Mirr| is small and the
criterion cannot be violated. Since all five J–A parameters become control
ports, this must be clamped in C, not assumed.

Used: Ms 1.70 × 10⁶ A/m, a 44.4, k 47.7, c 0.09, α 1.6 × 10⁻⁵
→ Bs = µ0·Ms = 2.136 T.

### 3.3 Validation

No closed form exists, so:

**Convergence against RK4** (50 substeps/interval), flux driven to 1.8 T:

| pts/cycle | max \|ΔM\|/Ms | observed order |
|---|---|---|
| 64 | 4.00 × 10⁻⁵ | |
| 128 | 7.34 × 10⁻⁶ | 2.45 |
| 256 | 1.95 × 10⁻⁶ | 1.91 |
| 512 | 4.95 × 10⁻⁷ | 1.98 |

Second order, as claimed. This is the falsifiable substitute for a closed
form: had it come out first order, the scheme would have been wrong.

**Loop invariants** from closed symmetric cycles:

| Bmax T | Hc A/m | Br T | area J/m³ |
|---|---|---|---|
| 0.40 | 28.41 | 0.2781 | 38.84 |
| 0.80 | 35.97 | 0.4939 | 105.31 |
| 1.40 | 39.71 | 0.6438 | 223.24 |
| 1.90 | 40.08 | 0.6608 | 327.30 |

Hc approaches k(1−c) = 43.4 A/m as the loop opens, which is what the
parameters imply.

**Closure, symmetry, saturation:** M(start) − M(end) = 5.17 × 10⁻³ of Ms;
worst |M(t) + M(t+T/2)|/Ms = 5.22 × 10⁻³; max |M|/Ms = 0.8424 (never exceeds
saturation); worst α·S reached 0.341 (never approaches the singularity).

**Energy, two independent routes:** |∮H dB| = 307.621 J/m³,
|∮B dH| = 307.840 J/m³, **relative difference 7.1 × 10⁻⁴**.

**Degenerate limits:**

- k → 0 must collapse onto the anhysteretic curve: Hc 40.08 → 1.83 A/m,
  loop area 307.4 → 12.7 J/m³. Residual |M − Man|/Ms = 2.3 × 10⁻² at
  1024 pts/cycle — which is **discretisation, not the law**: it halves exactly
  with the step (9.20e-2, 4.66e-2, 2.35e-2, 1.17e-2, 5.85e-3 at 256→4096,
  ratios 1.97, 1.99, 2.01, 2.00). The k → 0 limit is infinitely stiff, so
  first-order behaviour there is expected.
- Ms → ∞ must make B(H) linear: residual 6.9 × 10⁻⁹.

**The Lederer clamp, shown rather than asserted:** negative dM/dH occurs at
0 of 1023 points with the clamp, **120 of 1023 without**. A negative
susceptibility is unphysical and would put a wrong-signed entry in the Newton
Jacobian.

---

## 4. Transformer in the solver

`proto/transformer.py`, `MagCore`. Discretising the magnetising branch gives

```
B[n] = B_hist + kB*v[n],            kB = T/(2 N A)
i[n] = G_m v[n] + (le/N)(B_hist/mu0 - M[n]),   G_m = le kB/(N mu0)
```

so the port current is **affine in the port voltage** and every bit of the
nonlinearity sits in M. That yields a better implementation than the augmented
Newton proposed in §3.2 of the proposal: solve M to convergence in an inner
scalar loop inside `currents()`, making `i(v)` a genuine nonlinear function
whose derivative is

```
di/dv = (le kB / N) (1/mu0 - dM/dB)
```

This needs only `dM/dB`, which is already computed — **no second derivatives
of the Langevin function, and one port rather than two.**

### 4.1 Lagged versus implicit — the cheap option loses

Driven core, 82 Hz at 300 V through 2 kΩ, 176.4 kHz:

| coupling | Newton mean | Bmax T | Hc A/m | loop area J/m³ |
|---|---|---|---|---|
| implicit | 1.29 (max 4) | 0.6194 | 4.79 | 27.73 |
| lagged | 1.06 | 0.4169 | 9.74 | 14.57 |

The two differ by **−9.6 dB rms** on the terminal voltage. Peak flux is out by
33% and loop area by half. The lagged variant would have made the branch a
plain linear stamp costing no Newton unknown at all, which is why it was worth
measuring — but it is not an approximation, it is a different answer.
**Implicit coupling is required.**

### 4.2 A convergence bug this exposed

The first run never finished. Diagnosis, not guesswork: Newton mean was 5.0
but max was 100, the iteration cap, on many samples.

`NLSolver` used an **absolute** tolerance of 1e-12. Milestone 2's ports swing
about 1 V, where that is fine. A transformer primary swings hundreds of volts,
where 1e-12 absolute is ~1e-14 relative — below double precision, so the loop
could never satisfy it and silently ran the cap every sample.

The tolerance is now `tol + rtol*scale` with `scale = max(|v|, |p|)`. It has to
include `p`: at a zero crossing `|v|` is tiny while the open-circuit drive
behind it is still hundreds of volts, and the residual carries that magnitude.
With `|v|` alone the cap was still being hit near the crossings.

This applies to the C port too — `TS_TOL` is 1e-10 absolute, which is correct
for a 1 V pedal stage and will not be for a 300 V plate.

---

## 5. CPU: the fully loaded network does not fit

Measured with `perf` on retired cycles, not wall clock — the first wall-clock
attempt gave 66 µs and 55 µs for the same configuration, which is the mistake
the Black Bird oversampling work already made once.

Per oversampled subsample, at the real shape (25-node MNA, 13 ports = six
two-port tubes plus the core, 4 Newton iterations):

| component | cycles/call | calls | cycles | share |
|---|---|---|---|---|
| triode evaluation | 505 | 24 | 12 120 | 34% |
| LU solve 13×13 | 2552 | 4 | 10 206 | 29% |
| magnetic core | 1168 | 5 | 5 840 | 16% |
| Jacobian assembly | 1293 | 4 | 5 173 | 15% |
| MNA matvec 25×25 | 769 | 3 | 2 306 | 6% |
| **total** | | | **35 644** | |

On this machine (Intel i7-4750HQ, 2.0 GHz base, ~3.0 GHz boost), at 48 kHz:

| oversampling | cycles/sample | GHz required | % of one core |
|---|---|---|---|
| 1× | 35 644 | 1.71 | 86% |
| 2× | 71 289 | 3.42 | 171% |
| 4× | 142 578 | 6.84 | **342%** |
| 8× | 285 156 | 13.69 | 684% |

For scale, the entire TS-808 pedal stage today is **6151 cycles/sample**.

### 5.1 What the obvious optimisations recover — not enough

Two exact rewrites: `pow(s,X) = s·pow(s,X−1)` so one `pow` serves both the
current and its derivative, and sharing one `exp(−|z|)` between the softplus
and the sigmoid. Triode 507 → **332 cycles**, a 35% cut on the largest item.

Block-Jacobi in place of the dense LU — an *inexact Newton*, where the residual
still uses the full coupled K so the converged answer is unchanged and
interstage loading is preserved exactly: 2695 → **1011 cycles**, 2.7× faster.
Whether it pays depends on how many extra Newton iterations it costs, which
cannot be known without building it.

Best case with both, and assuming no extra iterations:

| oversampling | cycles/sample | % of one core |
|---|---|---|
| 1× | 24 040 | 58% |
| 2× | 48 080 | 115% |
| 4× | 96 160 | 231% |

**A 15–30% saving against a 3–6× gap.** The conclusion does not change.

### 5.2 Honest options

1. **Partition into two or three solves.** LU is O(n³): 13 ports cost 2612
   cycles, 7 cost 859, 5 cost 463. Three 5-port solves are ~5× cheaper than one
   13-port. This breaks the strict-loading requirement unless the loading is
   carried as a per-sample Thévenin equivalent, which preserves linear loading
   but not nonlinear back-coupling such as grid conduction loading the previous
   plate. The error is measurable and I would measure it.
2. **Fewer devices.** One equivalent push-pull device instead of two pentodes
   takes 13 ports to 11. Costs accuracy in crossover behaviour.
3. **Offline render-quality mode**, real-time at reduced settings.
4. **Newer hardware.** This is a 2013 mobile part. A current desktop core is
   roughly 3–4× faster per clock-adjusted core, which would put 4× at
   60–90% of a core — heavy but not impossible. Your machine is what matters,
   so this is context, not an answer.

No oversampling ratio has been chosen, because the alias measurement has not
been made and choosing one before the cost question is settled would be
backwards.

---

## 5b. What the target machine actually does

The micro-benchmark could not answer whether this fits, so the inner loop was
built as a real LV2 plugin (`loadtest/`) and measured in place on the target:
an RT-kernel live rig, dwm, no background load.

Reported by the user:

| configuration | result |
|---|---|
| 13 ports, 4 iters, simultaneous | unusable — only minimum settings survived |
| 13 ports, partitioned + block solver | **43% — unusable** |
| 3 ports, 1 iter, 4x, partitioned | **12%** |
| 3 ports, 4x, partitioned | **18% — usable** |

That is decisive, and it is worse than the micro-benchmark predicted. The
simultaneous 13-port solve is dead for live use on this hardware.

### Cost scales with tube count, not with the transformer

Partitioned, block solver, perf-measured cycles/sample (TS-808 stage = 6151):

| | 1x | 2x | 4x |
|---|---|---|---|
| 1 tube + core (3 ports) | 7 067 | 13 930 | 26 036 |
| 2 tubes + core (5 ports) | 9 876 | 16 469 | 30 543 |
| 3 tubes + core (7 ports) | 13 338 | 19 536 | 37 551 |
| 6 tubes + core (13 ports) | 21 214 | 40 830 | 80 387 |

**The hysteretic transformer is cheap; the six triodes are the cost.** Since
the brief names the power stage plus transformer saturation as the primary
goal and the preamp chain as requirement two, the affordable part is the part
that was asked for.

Iteration count at 4x, 3 ports (this is an accuracy parameter, not a
performance knob — milestone 2 measured mean 1.65 with adaptive stopping):

| iters | 1 | 2 | 3 | 4 |
|---|---|---|---|---|
| cycles/sample | 14 418 | 21 305 | 28 706 | 36 497 |
| % of a core at 3 GHz | 23% | 30% | 43% | 54% |

### A load-test bug that nearly produced a fake table

The first port sweep showed 3 ports costing the same as 13. In partitioned
mode `subsample_part` ran all five stages and ignored the port control
entirely — the sweep measured the same thing four times and looked like data.
Fixed; the corrected numbers are above. The tell was that the result did not
vary with the input.

**Decision: 3-5 nonlinear ports at 4x, roughly 2 Newton iterations.** That
buys the power tube stage and the hysteretic output transformer. It does not
buy the six-triode preamp chain, and cascading cheap approximations in its
place would not be circuit-accurate.

---

## 5c. Oversampling — two measurement bugs before a usable number

Milestone 2's 4x was chosen for a diode clipper and does not transfer, so this
was measured fresh. It took three attempts, and the first two were wrong in
ways worth recording.

**First attempt** decimated with `resample_poly`. 2x came out *worse* than 1x
(-28.9 vs -42.8 dB), which cannot happen — more oversampling cannot create
alias. The polyphase decimator's transition band was leaking and being counted
as alias, the same class of mistake as the Black Bird test measuring Hann
sidelobes. Replaced with exact frequency-domain decimation: an integer number
of periods is analysed, so the base-rate bins sit at exact indices of the
oversampled DFT and ideal decimation is simply reading them — a brickwall with
no transition band and nothing to leak.

**Second attempt** then read 1x and 2x as *identical* (-42.8 / -42.9), which
is also not physical. The cathode bypass was 100 uF against 470 ohm, a 47 ms
time constant, against a 43 ms analysis window — the operating point had not
settled, and the resulting DC drift smeared energy into every bin. A floor
that does not fall with oversampling is not an alias floor.

---

## 6. Known limitations

- **The DZ triode fit is 25% low on Ip and 18% high on gm** at the datasheet
  operating point. Quantified above; degeneration reduces the circuit-level
  effect to 2.5% on the plate. Not patched, because no single parameter fixes
  both.
- **Grid conduction is in the model but not yet exercised in a circuit.** The
  stage above never drives the grid positive. Blocking distortion is untested.
- **The transformer is validated standalone, not yet in the solver.** The
  augmented-Newton coupling (M as an extra unknown) proposed in
  `milestone3-proposal.md` §3.2 is not written. Everything in §3 above is the
  constitutive law and its integration, on their own.
- **Newton max 48 iterations** on the triode stage. Mean is 2.34, and it is
  almost certainly the cold start from zero state, but that has not been
  confirmed and the histogram has not been taken.
- **No oversampling study yet.** Milestone 2's 4× is for a diode clipper and
  does not transfer; the measurement is step 7.
- **No CPU measurement at realistic port count.** The proposal's estimate of
  30–60k cycles/sample is arithmetic, not data, and remains the largest risk
  to the whole milestone.

---

## 7. Next

**Blocked on a scope decision — see §5.2.** The measurement the plan called for
has been made and it says the fully loaded 13-port network does not run in real
time on this machine. Building the LTP, power stage and C port before choosing
between partitioning, fewer devices, or an offline mode would be building on a
known-bad assumption.

Once that is settled:

1. LTP phase inverter, then the push-pull power stage; quantify the screen
   current simplification.
2. Alias floor at 1/2/4/8/16× for the power stage plus core, and pick a ratio
   from the table together with its measured cost.
3. C port, component ports, bake round-trip, UI paging. Note `TS_TOL` needs the
   same scale-aware treatment as §4.2.
4. `.RfxChain` wiring OnTheRoad → Black Bird with Black Bird's drive bypassed.
