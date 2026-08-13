# Milestone 7 — Tabulation: stop solving the circuit at run time

*(Numbered 7 because `milestone5.md`, `milestone5-plan.md` and `milestone6.md`
are taken. This is the "milestone 5 prompt" as briefed — the tabulation pass.)*

---

## 0. Premise

Four milestones built a circuit-accurate oracle: MNA assembly, trapezoidal
discretisation, Newton with analytic Jacobians, validated against ngspice to
0.072 dB and against published device data. That work is not in question and
nothing here re-opens it.

What is in question is **running it 192,000 times a second.** The nodal DK
method is the right tool for *deriving* the model. It is the wrong thing to
*evaluate* per sample. Every stage's per-sample job is to answer one question —

```
    v = p + K i(v)          given p, find v
```

— and `K` changes only when a knob moves. The answer is a function of `p`
alone. Functions of a few variables are tables.

**This is already proven in this codebase, at one stage, in one dimension.**
The nullor clipper (`ts.h`) does not iterate: it is 4096 entries, one linear
interpolation, and **zero `exp()` calls**, measured at −111.9 dB against the
exact solve. Milestone 7 is that move, generalised.

### 0.1 The measurement that motivates the pivot

Before this was drafted, the obvious alternative was tried and rejected on
evidence: make the *runtime solve conditional* — detect when the JRC4558
macromodel's two extra ports are in their linear region, eliminate them
algebraically, and fall through to the existing scalar table.

The algebra works and is exact:

```
    D     = 1 - K11·gm            v1 = (p1 + K10·i0)/D
    cA    = K01·gm / D            p_eff = p0 + cA·p1
    K_eff = K00 + cA·K10          v0 = p_eff + K_eff·i0(v0)
```

It was implemented and then reverted, because of `OP_VRAIL = 0.5`. That rail
is *deliberately starved* — the header records that at the textbook 3.5 V the
REAL IC switch was inaudible at −32.6 dB, and 0.5 V was chosen by ear so the
op-amp clips **before** the diodes. The stage is therefore designed to sit in
its nonlinear region. With `OP_VCLAMP = 0.15` the guard band
`vrail − 8·VCLAMP` is *negative*: the fast path can never fire.

**That is the whole argument in one number.** Making the solve skippable does
not help when the skip condition is designed not to hold. Tabulation does not
care what region the device is in — it costs the same everywhere. Measured
cost of the thing this was meant to fix, clipper alone over the real DI take:

| | instructions/sample |
|---|---|
| REAL IC off (nullor, tabulated) | **7,308** |
| REAL IC on (macromodel, Newton) | **13,075** |

---

## 1. What tabulates, and at what dimension

The honest dimension of each stage, read off the source. **These are the
naive numbers before any symmetry reduction** — §2 is about reducing them.

| stage | file | ports | state carried into the solve | naive table dim |
|---|---|---|---|---|
| TS clipper, nullor | `ts.h` | 1 | none (state is in `p`) | **1** ✅ done |
| TS clipper, macromodel | `ts.h` | 3 | none (state is in `p`) | **3** |
| V1a triode | `pre.h` | 2 | none (state is in `p`) | **2** |
| Push-pull + transformer | `amp_pp.h` | 5 | JA hysteresis state | **8** ⚠ |

The first three are **memoryless given `p`**. All the reactive state of the
network is already folded into `p = Nv A⁻¹ b`. That is the key structural
fact and it is what makes them tabulable at all: the table *is* the stage.

The fourth is not memoryless, and it is the one that matters for a Deluxe.

### 1.1 A free win, already banked

Note what this means for the reactive speaker load added in milestone 6: it
added two nodes and two inductors to `amp_pp.h`, but **all of it is linear**,
so it enters only through `p`. In a tabulated world it costs *nothing at run
time* — the table dimension is unchanged. The same is true of the tone stack,
the volume pot, the bright cap, and the whole IC1b tone section.

**Only nonlinear ports cost table dimensions.** Everything linear is free.

---

## 2. The hard part: the power stage

The brief proposed the transformer as "(drive, M_prev, direction) →
(flux, M_next)", a 2-D or 3-D map. That is right for **the core in
isolation**. It is not what this stage is, and the difference must be stated
before a grid is chosen, or weeks get spent on a table that cannot reproduce
the amp.

`amp_pp.h` solves the two tubes **and** the core simultaneously — that is the
stated design intent: *"Interstage loading inside this stage is fully coupled
— one simultaneous solve over all three ports, so the plate genuinely loads
the transformer primary and grid conduction genuinely loads the drive."*

Reading the actual carried state:

- `p[0..4]` — five port excitations
- `B_prev`, `M_prev`, `g_prev`, `vm_prev` — the JA state

Two reductions fall out immediately from the code:

- `B_hist = B_prev + kB·vm_prev` and `B = B_hist + kB·v[4]`, so
  `dB = kB·(vm_prev + v[4])`. **`B_prev` cancels** — it never enters
  independently.
- `g_prev` is `dM/dB` at the previous point, so it is a *function* of
  `(M_prev, B_prev, direction)`. It is carried for speed, not because it is
  independent information.

That leaves **`p[0..4]` + `(vm_prev, M_prev)` + a direction bit ≈ 7-D + 1 bit.**
Still far too big for a dense grid.

### 2.1 The task that de-risks everything: measure the effective rank

`p` does not fill R⁵. It is `Nv A⁻¹ b`, and `b` carries only the drive `u`,
the B+ rail, and a handful of reactive history terms (cathode bypass, the
speaker's `Ces`, two inductor currents). Push-pull symmetry couples
`p[0]`/`p[2]` and `p[1]`/`p[3]` through `±balance·u` and the shared cathode.

**So `p` lives on a low-dimensional manifold inside R⁵, and the first job of
this milestone is to find out how low.**

Concretely, and before any table is built:

1. Instrument `amp_step` to dump `(p[0..4], vm_prev, M_prev, sign(dB))` for
   every sample of the real DI take, at several drive settings and with the
   speaker load both on and off.
2. Run an SVD on the centred `p` matrix. Report the singular values.
   **If the spectrum drops off a cliff after 3, the grid is 3-D + state.**
3. Report the *range actually visited* per retained dimension — the nullor
   table's ±8 V bound was chosen exactly this way (measured span −1.86 to
   +2.68 V, then a 3× margin).

This is cheap, it is a day's work, and it decides whether the power stage is
a 4-D table (feasible, a few MB) or a 6-D one (not feasible densely, and the
answer becomes a different structure — see §2.2).

### 2.2 If the rank does not collapse

Fall-backs, in preference order, to be chosen on the §2.1 evidence:

- **Split the map.** Tabulate the *core* alone as `(dB, M_prev, dir) →
  (M_next, g_next)` — genuinely 3-D, exactly the brief's proposal — and keep
  a small Newton solve for the four tube ports against a tabulated core. The
  flux solve is the inner loop (`amp_solve_M`, capped at `A_MSOLVE 4`
  iterations); removing it removes the nesting even if the outer solve stays.
- **Tabulate the tubes, keep the core.** The mirror image: a 2-D table per
  triode (`pre.h` shape) and the JA solve left alone.
- **Reduce the model, not the solve.** A single-ended stage is 3 ports, not
  5. Milestone 3's notes already record this trade.

Any of these is a real win. The full 8-D table is not the only prize.

---

## 2.1-RESULT — measured 2026-08-05

Done. `amp_pp.h` gained a compile-gated dump (`-DOTR_DUMP_P`, shipping build
untouched), five configurations over the real DI take, 427,224 sampled rows
for the SVD with min/max tracked over all 2.28M.

### The rank collapses to 3

Centred SVD of `p[0..4]`, joint over clean / mid / hot drive, speaker on:

| retained rank | residual |
|---|---|
| 1 | −28.94 dB |
| 2 | −35.29 dB |
| **3** | **−124.24 dB** |
| 4 | −128.46 dB |

Singular values 4 and 5 are `4.9e-03` and `3.9e-03` against a leading
`1.02e+04` — six orders down, i.e. arithmetic noise. **`p` lives on a
3-dimensional affine subspace of R⁵.**

### The subspace does not rotate with drive

Principal angles between the rank-3 bases at clean, mid and hot:
**below 2×10⁻⁵ degrees** in every pairing. One fixed basis covers the whole
operating range, so the table axes can be baked at build time and never
recomputed.

### The three axes are exactly the physics

| axis | sv | composition | what it is |
|---|---|---|---|
| e0 | 1.02e+04 | −0.41·p1 +0.41·p3 −0.82·p4 | differential plate swing + flux — the transformer drive |
| e1 | 3.20e+02 | +0.71·p0 −0.71·p2 | differential grid drive |
| e2 | 1.76e+02 | +0.5·(p0+p1+p2+p3), flux exactly 0 | common mode — the shared cathode |

That is the textbook decomposition of a push-pull stage with a shared
cathode and a reactive load, recovered from the data without being told.
Strong evidence the reduction is structural, not a numerical accident.

### Ranges, and the grid they imply

| coord | visited range | span | rel. to c0 |
|---|---|---|---|
| c0 | −107.18 .. 122.63 | 229.81 | 1.0 |
| c1 | −4.48 .. 5.26 | 9.74 | 0.042 |
| c2 | −0.01 .. 34.18 | 34.19 | 0.149 |

At equal resolution per volt, if c0 gets 256 points then **c1 needs 11 and
c2 needs 38**.

### The state is not redundant

Linear regression of each state variable on the rank-3 `p` coordinates:

- `vm_prev` — **−15.5 dB** residual. Mostly determined by `p`, but ~17% of
  its deviation is independent. Not safe to drop.
- `M_prev` — **−0.01 dB** residual. **Completely independent of `p`**, which
  is exactly right: it is the genuine hysteresis memory. It must be an axis.

### Verdict: the full power-stage map is NOT densely tabulable

Inputs are 3 (`p`) + `M_prev` + `vm_prev` + a direction bit ≈ **5-D**. Even
at the modest resolutions above — 256 × 11 × 38 × 64 × 32 — that is 2.2×10⁹
entries. A coarser 4-D cut dropping `vm_prev` is 75 MB at 128×12×24×64,
still far beyond any cache, and §3 already warns that a table which misses
cache can be slower than the Newton solve it replaced.

**So §2.2's first fall-back is the plan, and the profile says where it pays.**
Power stage alone, hot drive, speaker on (`-O2 -fno-omit-frame-pointer`):

| | share |
|---|---|
| `amp_step` (Newton loop, Jacobian, 5×5 LU, 16×16 matvec) | 41.4% |
| `amp_devices` | 18.1% |
| `amp_solve_M` (the nested flux solve) | 12.0% |
| `exp` + `tanh` | 3.5% |

Device-level tabulation attacks the bottom three — about **34%** of the
stage:

- **Core:** `(B_prev, dB, M_prev) → (M_next, g_next, i4)`, genuinely 3-D.
  Absolute `B` is needed, not just `dB`, because the JA field is
  `H = B/µ0 − M`. Removes `amp_solve_M` entirely, including its nested
  iteration (`A_MSOLVE 4`).
- **Triode:** `(vgk, vpk) → (Ig, Ip)`, 2-D, and **one table serves both
  tubes** since they are identical. Removes most of `amp_devices` and the
  transcendentals.

`amp_step`'s 41% stays. That is the honest ceiling for the power stage
without a full state map, and the full state map is off the table.

### Correction to §1.1

§1.1 claimed "only nonlinear ports cost table dimensions; everything linear
is free." That is right about *ports* and wrong about *dimensions*, and this
measurement shows how: with `spk_on=0` the flux port's linear excitation
`p4` has a span of **5.4×10⁻⁸** — dead — and the rank of `p` drops to **2**.
The milestone-6 speaker load is entirely linear, adds no nonlinear port, and
still **added the third dimension**, because its inductor history currents
inject at A1/A2 and bring the flux port to life.

Linear elements are free per *lookup*. They are not free in *rank* when they
excite a direction that was previously dead.

### Next measurement

Run the identical analysis on the two stages that *are* tabulable, before
sizing their grids:

- `ts.h` macromodel `p[0..2]` — if this is rank 2 rather than 3, the clipper
  table is 256×64 = 64 kB and sits in L2 instead of 4 MB and thrashing.
- `pre.h` `p[0..1]` — expected rank 2, but confirm the visited ranges.

---

## 2.1-RESULT-B — the two "easy" stages, measured

Same method, via a shared `trajdump.h` (`-DOTR_TRAJ`), three drive settings,
850k sampled rows each. **Neither reduces.**

### TS clipper, macromodel — full rank 3

| rank | residual |
|---|---|
| 1 | −20.19 dB |
| 2 | −24.68 dB |
| 3 | **−300 dB (exact)** |

Singular values 397 / 31.3 / 23.3. The 2nd and 3rd directions are 7.9% and
5.9% of the first — small, but *real*, not noise. The hoped-for rank-2
collapse does not happen. Correlations confirm it: `corr(p0,p2) = +0.988`
but `corr(p0,p1) = +0.792`, so `p1` carries genuinely independent content.

Coordinate spans: c0 2.012, c1 0.414 (20.6%), c2 1.312 (65.2%).

### V1a triode — full rank 2, but strongly anisotropic

| rank | residual |
|---|---|
| 1 | −10.96 dB |
| 2 | **−300 dB (exact)** |

The basis is almost the raw ports: `e0 ≈ +0.999·p1` (plate), `e1 ≈ +0.999·p0`
(grid). Spans: c0 53.10, c1 1.285 — **c1 is 2.4% of c0.** Full rank, but the
aspect ratio is 40:1, which is very favourable for gridding.

### What this costs, honestly

Sizing a *uniform* grid at the nullor table's proven resolution
(4096 points over ±8 V = 3.9 mV/point):

| stage | points implied | entries | at 3 outputs × 4 B |
|---|---|---|---|
| clipper (3-D) | 515 × 106 × 336 | 18.3 M | **220 MB** |
| triode (2-D) | 13600 × 330 | 4.5 M | 36 MB |

Both are far beyond cache, and §3 already warns that a table which misses
cache can be slower than the solve it replaced.

**But span is the wrong sizing criterion.** Interpolation error scales as
`h²·f''`, so resolution should follow *curvature*, not extent. The diode
exponential is steep in `v0`; a triode's `Ip` against plate voltage is a
gentle power law that needs nothing like 3.9 mV. The nullor table's own
figures were obtained by *sweeping N and measuring* (−99.8 / −111.9 /
−123.9 dB at 2048 / 4096 / 8192), not by reasoning from span, and that is
the method to repeat per axis.

**Action:** before building anything, sweep grid size per axis independently
and measure the residual, exactly as the nullor table did. Only then is
feasibility known.

## 2.1-CONCLUSION — device tables, not stage tables

Three measurements, one consistent picture:

| stage | effective input | stage-level table |
|---|---|---|
| clipper macromodel | 3-D, full rank | 3-D, ~220 MB at proven resolution |
| V1a triode | 2-D, full rank, 40:1 aspect | 2-D, ~36 MB |
| push-pull + core | 3-D `p` + 2 independent state | **5-D — infeasible** |

Stage-level tabulation is bigger than the brief assumed in every case. But
the same data points at a better target: **tabulate the DEVICES, not the
stages.**

A device table is a function of the device's own terminal voltages only —
`(vgk, vpk) → (Ig, Ip)` for a triode, `v → i` for a diode pair,
`(B_prev, dB, M_prev) → (M, g, i)` for the JA core. That changes everything
about feasibility:

- **Independent of the network, the pots and the sample rate.** So it is
  built ONCE — at compile time or instantiate — and *never rebuilt when a
  knob moves*. That removes §3.1's refactor problem completely, which was
  the constraint most likely to sink stage-level tables.
- **Shared.** One triode table serves `pre.h`'s V1a *and* both tubes in
  `amp_pp.h`.
- **Small.** 2-D over a device's operating range, not over a network's.

The cost is honest: device tables remove the transcendentals but **not the
Newton iteration**. From the power-stage profile that is `amp_devices` 18.1%
+ `amp_solve_M` 12.0% + `exp`/`tanh` 3.5% ≈ **34%**, with `amp_step`'s 41.4%
untouched.

So the revised plan is:

1. **Device tables everywhere** — triode 2-D (shared), JA core 3-D, diode
   pair 1-D. Built once, never rebuilt, cache-resident. ~34% off the power
   stage and a comparable share of the clipper, at low risk.
2. **Stage-level tables only where the axis sweep says they fit** — the
   nullor clipper already does (1-D, 16 kB, −111.9 dB). Whether the
   macromodel clipper joins it depends on the per-axis error sweep above.
3. **The full power-stage state map is off the table** and should not be
   attempted; §2.1-RESULT settled that.

---

## 2.1-RESULT-C — the triode is SEPARABLE. Two 1-D tables, 32 kB, −140 dB.

The grid sweep was run against the points the amp actually visits (71,204
converged operating points from the real DI take at hot drive), not
uniformly over the box. The first pass treated the triode as a 2-D device:

| 2-D grid (vgk × vpk) | Ip error | size |
|---|---|---|
| 128 × 64 | −94.5 dB | 64 kB |
| 256 × 128 | −106.6 dB | 256 kB |
| 512 × 128 | −109.7 dB | 512 kB |

Respectable, but 256 kB for −106 dB is a poor trade. Then re-reading
`amp_tube`:

```c
const double zg = q->tcg * vgk;                 /* ig depends on vgk ALONE  */
*ig = q->tgg * (sg * pg);

const double u  = vgk + vpk / q->tmu;           /* ik depends on u  ALONE   */
const double ik = q->tg * (sk * pk);
```

**The Dempwolf–Zoelzer model is separable by construction.** It is not a 2-D
device. Grid current is a function of grid voltage; cathode current is a
function of the effective grid voltage `u = vgk + vpk/µ` — which is just the
classical triode result, sitting in the code the whole time. The derivatives
are 1-D in the same two variables, so they ride along in the same tables.

Measured, two 1-D tables with linear interpolation:

**6V6 power triode** (vgk −33.46..1.52, u 9.06..36.40, µ = 9.8)

| NA × NB | Ip error | Ig error | size |
|---|---|---|---|
| 512 × 512 | −129.07 dB | −25.03 dB | 8 kB |
| 1024 × 1024 | −133.13 dB | −33.11 dB | 16 kB |
| **2048 × 2048** | **−140.47 dB** | **−60.75 dB** | **32 kB** |
| 4096 × 4096 | −138.77 dB | −63.89 dB | 64 kB |

**12AX7 preamp triode** (vgk −4.92..0.32, u −2.61..1.09, µ = 103.2)

| NA × NB | Ip error | Ig error | size |
|---|---|---|---|
| 1024 × 1024 | −113.25 dB | −68.93 dB | 16 kB |
| **2048 × 2048** | **−125.34 dB** | **−81.03 dB** | **32 kB** |
| 4096 × 4096 | −137.39 dB | −93.04 dB | 64 kB |

**32 kB each at −125 to −140 dB**, against 256 kB for −106 dB from the 2-D
form: 8× smaller and 20–34 dB better. Both sit in L1. The 4096 row for the
6V6 is *worse* than 2048 — that is the float error floor, so 2048 is the
knee and there is no reason to go past it.

The 6V6's grid current is the weakest number (−60.8 dB at 2048) because its
vgk span is 35 V, so even 2048 points is 17 mV and the grid-conduction knee
turns on over a few hundred mV. If blocking distortion needs more, the fix
is a non-uniform axis concentrated near the knee, not a bigger table — the
12AX7, whose span is 5.2 V, already reaches −81 dB at the same size.

### Why this settles the design

- **Built once.** The tube parameters (`A_TG`, `A_TMU`, …) are compile-time
  constants, not control ports — `wavelab.c` sets only `balance/area/turns/
  rk/vpp/jc`. So these tables never rebuild when a knob moves. §3.1's
  refactor problem does not exist for device tables.
- **Removes every transcendental in the tube path** — `amp_softplus`,
  `amp_pow`, `exp` — for two lerps.
- **The same trick applies to the core.** `amp_langevin` is `coth(a) − 1/a`,
  a function of one variable, and the anhysteretic magnetisation depends on
  `(h + α·m)/a` — again one combined variable. So the Langevin evaluation
  inside `amp_solve_M` is a 1-D table too.

### Revised expectation

Device tabulation now looks *better* than the §2.1-CONCLUSION estimate: it
removes `amp_devices` (18.1%), the transcendentals (3.5%) and the Langevin
work inside `amp_solve_M` (part of 12.0%) — call it **30–34% of the power
stage** — at ~64 kB total and with no refactor cost, no cache risk, and
accuracy that beats the nullor table already shipping.

`amp_step`'s 41.4% (Newton loop, Jacobian, 5×5 LU, 16×16 matvec) is
untouched and remains the ceiling.

---

## 3. Grid design and interpolation

Follow the method the nullor table already established, because it worked:

- **Uniform grid in the natural variable**, so the index is one multiply and
  a truncate — no search. `xf = (p − LO)·step_inv`.
- **Multilinear interpolation.** Sweep the grid size and *measure*, exactly as
  `ts.h` documents: `N=2048 → −99.8 dB, N=4096 → −111.9 dB, N=8192 → −123.9 dB`,
  and pick the knee.
- **Store as `float`.** The nullor table's reasoning holds generally: 16 kB
  sits in half of this Haswell's 32 kB L1, and float's 1.2e-7 relative
  precision is well under the interpolation error it carries.
- **Cache budget is a hard constraint, not an afterthought.** A 3-D table at
  128³ × 4 B = 8 MB will not fit in any cache and every lookup becomes a DRAM
  round trip — which can be *slower than the Newton solve it replaced*.
  Measure instructions **and** cache misses (`perf stat -e
  LLC-load-misses`). Prefer a coarser grid with cubic interpolation over a
  fine grid that thrashes.

### 3.1 Refactor cost — the constraint that will bite

The nullor table is rebuilt on every parameter refactor, and that is fine at
4096 entries. **It is not fine in 3-D.** A 128×64×64 table is 524,288 entries
at ~2 Newton solves each — order 0.1 s. On the audio thread, during a knob
drag, that is catastrophic; milestone 6 already hit exactly this with
`cab_rebuild` at 2.3 ms.

Two ways out, decide early:

- **Make the swept parameter a table dimension.** Drive becomes an axis, the
  table is built once at instantiate, and knobs interpolate instead of
  rebuilding. Costs a dimension, removes the problem entirely.
- **Build off the audio thread** via the LV2 worker extension, with the old
  table live until the new one is ready.

The first is cleaner and is probably right for `drive`. Component ports
(`rf_k`, `c3_nf`, …) are not performance controls and can afford a worker
rebuild.

---

## 4. ADAA, and where it does and does not apply

Antiderivative anti-aliasing attacks the 4× multiplier directly, and for a
*tabulated* nonlinearity it is nearly free: tabulate `F₁(x) = ∫f` alongside
`f` and evaluate

```
    y[n] = (F₁(x[n]) − F₁(x[n−1])) / (x[n] − x[n−1])
```

Honest scope:

- **Applies to** the memoryless tabulated maps — clipper and triode. The
  composed map `p → v` is a static function, which is what ADAA needs.
- **Does not apply to** the transformer. It has memory; the state table of §2
  is its answer, not ADAA.
- **Needs the standard guard.** When `x[n] ≈ x[n−1]` the difference quotient
  is `0/0`; fall back to direct evaluation below a threshold. This is not
  optional — it is the classic ADAA failure mode.
- **Costs a half-sample delay.** Fine in a chain, but it must be *matched*
  across parallel paths or it becomes a comb filter.
- **Realistic target: ADAA1 at 2× ≈ current 4× rejection.** Do not expect 1×
  to be enough; the existing measurements show diode clipping throws off far
  more HF than a triode (`2× aliases at −37 dB`). Claim only what is measured.

---

## 5. Null test protocol — acceptance criteria

Nothing ships on "it sounds the same". Every table is tested against the
Newton path it replaces, on the same binary and the same audio.

**Per-stage, memoryless (clipper, triode):**

1. Render the real DI take through both paths, stage isolated.
2. **Residual ≤ −100 dB rms** relative to the reference. The nullor table set
   the bar at −111.9 dB; do not accept worse than −100 without a reason.
3. **Zero non-finite samples**, both paths.
4. Alias measurement by the project's existing method — bin-centred
   unwindowed FFT, probe 3000.73 Hz — at drive 1.0, 2.0, 4.0, 8.0. Alias
   energy must not be worse than the path being replaced.
5. Sweep the *edges*: values outside the tabulated range must fall back to
   the exact solve, and the fallback must be exercised by the test (the
   nullor path already counts these as `tbl_miss`; keep that counter).

**The transformer state table — additional, and this is the one that can fail:**

6. **Long-horizon drift.** This is criterion 4, the thing that killed the
   neural attempt, and it must not be waved away. A table is *not* free of
   this risk just because it stores the map rather than approximating the
   physics: `M_next` feeds back as `M_prev`, so interpolation error enters a
   feedback loop and can accumulate.

   The difference from the neural net is real but it is a difference of
   *degree and structure*: table error is bounded, local, and — if the grid
   is built to preserve it — monotone. A net's error was none of those. That
   makes drift far less likely, **not impossible**, and it is cheap to test:

   - Run **10 minutes** of continuous audio through table and reference.
   - Track `M(t)` in both. Plot and report `max |M_table − M_exact| / Ms`.
   - **Accept only if the divergence is bounded and non-growing.** A slow
     upward trend over ten minutes is a failure even if it is inaudible at
     one minute — that is exactly what was seen before.
   - Repeat from several initial states, including a hard transient into
     near-saturation and then silence, which is the worst case for a
     hysteresis loop finding its way back.

7. **Idle stability.** With zero input, the tabulated stage must sit still.
   Report drift in `B` and `M` over 60 s of silence.

8. **Energy sanity.** Peak flux as a fraction of saturation must track the
   reference within 1% across the drive range; the `amp_flux` port already
   reports this.

**Cost, for every stage:**

9. Instructions per sample (`perf stat -e instructions:u`) — *not* wall
   clock. Wall clock on this machine swings 2.5× run to run and has already
   produced one wrong conclusion.
10. Cache misses, per §3. A table that wins on instructions and loses on
    memory has not won.

---

## 6. Order of work

Sequenced so the risky thing is proved or disproved early and cheaply.

1. **Rank measurement (§2.1).** One day. Decides the whole shape of the power
   stage work. Do this *first* — everything downstream depends on the answer.
2. **Macromodel clipper, 3-D table.** The immediate cost win already
   quantified (13,075 → target ~7,500 instructions/sample), and a
   low-risk rehearsal of 3-D gridding, edge fallback and the null test
   harness on a stage that is memoryless.
3. **V1a triode, 2-D table.** Easiest of all; validates the two-port shape
   (`d(Ip)/d(Vgk)` off-diagonal) that the power stage also has.
4. **Core state map (§2.2 first fall-back).** `(dB, M_prev, dir) → (M_next,
   g_next)`. Removes the nested flux solve even if the outer Newton stays.
   Run the full §5 drift protocol here — this is the go/no-go.
5. **Full power-stage map**, only if §2.1 said the rank collapses.
6. **ADAA on the tabulated memoryless stages**, then re-measure whether 4×
   can drop to 2×.

Steps 2–4 are independently shippable. If step 5 never happens, the plugin is
still dramatically cheaper and the Deluxe is still reachable.

---

## 7. Risks, stated up front

- **The power stage may not collapse.** §2.1 is designed to find this out in
  a day rather than a month. §2.2 lists what to do if it doesn't.
- **Memory bandwidth can eat the win.** §3 — measure misses, not just
  instructions.
- **Refactor cost in N dimensions.** §3.1 — decide the axis-vs-worker
  question before building anything 3-D.
- **Drift in the state table.** §5.6 — the one failure mode that is not
  visible in a short render, and the one that has already cost this project
  once. Test at ten minutes, not ten seconds.
- **Interpolation is not free of physics.** A table samples the solver; it
  does not inherit its conservation properties. Where the exact solver
  guaranteed something structurally (the push-pull DC cancellation in the
  core, for instance), check that the table still does.

---

## 8. What this is not

It is not a compromise on the physics, and it is not a model change. Every
number in every table is produced **by the validated solver in this
repository**, offline, with no deadline — which means the tables can be
generated at *higher* accuracy than the real-time path ever achieved: tighter
tolerance, more iterations, higher internal oversampling.

The runtime gets more accurate and cheaper at the same time. That is the
whole point, and it is why this is the right last step rather than a
concession.
