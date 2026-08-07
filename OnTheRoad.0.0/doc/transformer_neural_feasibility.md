# OnTheRoad 0.0 — feasibility gate: can a small LSTM reproduce the J–A core?

One question only. Can a small neural model reproduce the Jiles–Atherton
transformer's **history-dependent** behaviour — DC-bias accumulation and
asymmetric saturation — that milestone3 §3 was built to capture? If yes, the
render-to-neural pipeline is worth building. If no, we stop having spent a day.

**Verdict: NO-GO.** Criteria 1–3 pass at 7241 parameters — including the DC-bias
asymmetry the brief called decisive. Criterion 4
fails. The cause is *not* the memory horizon the brief expected, and that
distinction is the actionable part — see §6.

Nothing here touches the plugin path. `proto/` and PyTorch, offline.

---

## 1. Two reframings the measurements forced

Both were settled before any model was trained, and both changed the design.

### 1.1 The target has to be H, not M

The obvious framing is B → M. It is unusable for arithmetic reasons.
Measured on the four §3.3 loops:

| Bmax T | max\|H\| / max\|M\| |
|---|---|
| 0.4 | 1.84 × 10⁻⁴ |
| 0.8 | 1.45 × 10⁻⁴ |
| 1.4 | 1.50 × 10⁻⁴ |
| 1.9 | 2.83 × 10⁻⁴ |

`H = B/µ0 − M` is a difference of two quantities agreeing to four decimal
places. Hc is ~40 A/m against Ms = 1.7 × 10⁶ A/m, so recovering Hc to 10% via M
needs M predicted to **2.4 × 10⁻⁶ relative**. No LSTM regresses to 2 × 10⁻⁶.
A model could hit M to 10⁻⁴ — which reads as an excellent fit — and produce an
H that is pure noise, leaving loop area and coercivity meaningless.

Every pass criterion is defined on H, so the model predicts `asinh(H/H0)`,
H0 = 50 A/m, directly. asinh is smooth, odd, invertible, and handles the range
(|H| ~40 A/m at the coercive point, ~10⁵ past saturation); near Hc
`dH/dy = H0·cosh(y) ≈ 64`, so 0.01 in the target is 0.64 A/m, 1.6% of Hc.

B needs no learning — it is the exact linear discrete integral of the drive
voltage (`transformer.py`). Feeding B rather than v removes only that
invertible linear part, so **this is the favourable framing**: a model failing
here fails a fortiori end to end.

### 1.2 The memory horizon is 35 ms, not seconds

The brief expected a seconds-long horizon and warned that a short-window test
would pass then miss slow bias accumulation. Measured instead of assumed: join
two opposite saturation histories to an identical suffix, watch the difference
in H decay.

| probe B | settles <5% | | probe B | settles <5% |
|---|---|---|---|---|
| 0.02 T | 35 ms | | 0.35 T | 4 ms |
| 0.05 T | 21 ms | | 0.80 T | 1 ms |
| 0.10 T | 10 ms | | 1.50 T | 0 ms |

Identically zero by 1.5 s in every case. This is what J–A says it should be: it
is a **first-order ODE in B whose entire state is the scalar M**, and the
irreversible term pulls M toward the anhysteretic curve over a field scale of
k = 47.7 A/m, so any excursion comparable to k re-anchors the state.

**The seconds-long drift in milestone3 §3 is a property of the circuit around
the core — the DC path and bypass time constants — not of the constitutive law
being modelled here.** That is a correction to the premise of the brief, and it
is load-bearing: it means truncation is not the binding constraint, so a
failure has to be blamed on something else (§6).

---

## 2. What was built

| | |
|---|---|
| `proto/neural_data.py` | stimulus + ground truth, scalar J–A integrator, horizon measurement |
| `proto/neural_train.py` | LSTM, stateful truncated BPTT, progress bar |
| `proto/neural_eval.py` | the pass table, fixed before the first run |
| `proto/trainmon.py` | progress/ETA watcher, reads the log so it costs the job nothing |

**Data generator.** The simulator is the data source. 56 training clips, 59 s of
audio at 44.1 kHz: symmetric loops (5 amplitudes × 6 frequencies), offset drive
(5 offsets × 3 frequencies), envelopes, log sweeps from 22 Hz, slow bias drift,
gated bursts, lowpassed noise. Held-out set is genuinely disjoint — different
frequencies, offsets and envelopes, not a random split.

The scalar integrator is validated against the milestone2-validated
`ja.integrate_b`, not assumed equivalent: **max |ΔM|/Ms = 6.9 × 10⁻¹⁷ to
1.9 × 10⁻¹⁵**. Ground truth reproduces §3.3's invariants exactly (28.41 / 35.97
/ 39.71 / 40.08 A/m; 38.84 / 105.31 / 223.24 / 327.30 J/m³), by evaluating at
43.07 Hz = 1024 points/cycle, the resolution §3.3 used.

**Model.** LSTM hidden 40 → linear, **7241 parameters**. Inputs are
`[B/Bs, dB scaled, tanh(dB/DB_EPS)]`. The third is the same smooth sign(dH) the
solver uses; it is instantaneous and gives away no history — the memory lives in
M, not the branch selector — but it saves the net resolving a sign flip at a
2 × 10⁻⁵ T scale, which is a discretisation detail rather than the hysteresis
under test.

**Window.** TBPTT 2048 samples = **46.4 ms**, longer than the 35 ms worst-case
horizon, so gradients span the full memory of the system. Segments 8192 samples
with the first 2048 masked from the loss: after 46.4 ms the state is
input-determined regardless of initialisation, so the supervised part trains
against correct state rather than a warmup transient. The short horizon is what
makes segments this size legitimate.

60 epochs, batch 64, Adam with cosine anneal, best val MSE **1.459 × 10⁻²**.

---

## 3. Two defects found by measurement

### 3.1 The stimulus stepped the flux — would have invalidated the gate

Caught by a signature, not a hunch: ESR ≈ 1.0 on *exactly* the three offset
clips and nowhere else, plus a 16130 A/m first-second error on `slow_drift`.
Undertraining fails uniformly; this failed selectively on clips sharing a
construction pattern.

Clips built as `offset + amplitude·sin(...)` start at B = offset with M = 0 — an
unmagnetised core already carrying flux, which the circuit cannot reach, since
flux is the integral of a voltage and cannot step.

| clip | B[0] | H[0] A/m | asinh target |
|---|---|---|---|
| offset +0.60 | +0.600 T | 477465 | 9.86 |
| drift −0.70 | −0.700 T | −557042 | 10.01 |
| sym 1.9 (control) | 0.000 T | 0 | 2.84 |

H[0] is ~1100× the working range of ±430 A/m, against a typical target of 1.92.
Trained on that, MSE spends its capacity fitting an impossible opening
transient. **Any NO-GO from that run would have been an artefact** — reporting
"hysteresis isn't learnable" when the truth was "I fed it an impossible signal."

Fixed with a 100 ms raised-cosine `soft_start`. After: H[0] = 0, peak |H| back
to 188–428 A/m, targets 2.0–2.8. The asymmetry is unchanged (+0.2941 / +0.6023
/ −0.4447), confirming the asymmetry *measurement* was never contaminated —
only the training data.

### 3.2 Thread count was costing 2×

Not a bug, a measurement worth recording. Batch 64 × hidden 40 is small:

| threads | sample-steps/s |
|---|---|
| 1 | 67451 |
| 2 | 75440 |
| 4 (default) | 33204 |

Throughput is flat in batch size, so this is compute-bound, not
dispatch-bound — an earlier claim of mine to the contrary was wrong.
`set_num_threads(2)` took the run from 91 to 56 s/epoch.

---

## 4. Pass table — held-out clips, LSTM hidden 40

Thresholds fixed in `neural_eval.py` before the first training run and not
moved.

### Criteria 1 & 2 — loop area 10%, Hc 10% — **PASS**

| Bmax | Hc truth | Hc net | err | area truth | area net | err |
|---|---|---|---|---|---|---|
| 0.4 | 28.41 | 27.93 | 1.7% | 38.84 | 37.91 | 2.4% |
| 0.8 | 35.97 | 33.09 | 8.0% | 105.31 | 101.54 | 3.6% |
| 1.4 | 39.71 | 36.48 | 8.1% | 223.24 | 219.27 | 1.8% |
| 1.9 | 40.08 | 38.26 | 4.6% | 327.30 | 336.24 | 2.7% |

Loop area is comfortable (1.8–3.6%); Hc is tighter against its bound (up to
8.1%).

### Criterion 3 — DC-bias asymmetry 15% — **PASS**

| offset | asym truth | asym net | err | H2 truth | H2 net |
|---|---|---|---|---|---|
| +0.30 | 0.2941 | 0.3077 | 4.6% | 0.0922 | 0.1019 |
| +0.60 | 0.6023 | 0.5525 | 8.3% | 0.2349 | 0.1914 |
| −0.45 | −0.4447 | −0.4722 | 6.2% | 0.1511 | 0.1668 |

**The model did not symmetrise.** This is the criterion the brief called
decisive, and it is not passed for free — see §5.

### Criterion 4 — slow-drift tracking — **FAIL**

Stated on M, but the model predicts H and M is recovered as `B/µ0 − H` with B
exact, so `|M_model − M_truth| ≡ |H_model − H_truth|` and the 5%-of-Ms
threshold is 8.5 × 10⁴ A/m against an H never leaving ±430 A/m. **As written it
is passed by a model outputting constant zero.** That is what the
parameterisation forces, not a loophole to lean on, so the non-degenerate form
was fixed at the same 5% before running, and the verdict taken on it.

| clip | 4a M/Ms (as written) | 4b H rel | 4c per-second RMS H err (A/m) |
|---|---|---|---|
| slow_sweep | 2.92 × 10⁻⁵ | **23.0%** | 8.5 5.2 4.3 6.5 8.6 |
| slow_env | 2.79 × 10⁻⁵ | **16.9%** | 6.0 5.3 6.2 5.4 6.1 |
| slow_drift | 6.23 × 10⁻⁵ | **29.3%** | 10.1 6.8 18.5 6.8 11.0 |

4a passes by ~3 orders of magnitude and means nothing. 4b fails at 5%.

---

## 5. ESR — reported as context, and why it decides nothing

| clip | ESR | dB |
|---|---|---|
| loop 0.4 / 0.8 / 1.4 / 1.9 | 3.55e-2 / 1.70e-2 / 2.95e-3 / 4.63e-2 | −14.5 / −17.7 / −25.3 / −13.3 |
| asym +0.30 / +0.60 / −0.45 | 3.66e-3 / 1.27e-2 / 3.25e-3 | −24.4 / −19.0 / −24.9 |
| slow_sweep / env / drift | 3.46e-3 / 5.18e-3 / 1.17e-2 | −24.6 / −22.9 / −19.3 |
| **AGGREGATE** | **8.10e-3** | **−20.9** |

The brief's warning, made quantitative. Take the k → 0 limit — the same
constitutive shape with **zero** history dependence, the flattened-loop failure
mode, validated as a limit in §3.3:

| Bmax | Hc truth | Hc flat | area truth | area flat |
|---|---|---|---|---|
| 0.4 | 28.41 | 0.31 (99% off) | 38.84 | 0.35 (99% off) |
| 0.8 | 35.97 | 1.03 (97% off) | 105.31 | 1.47 (99% off) |
| 1.4 | 39.71 | 0.47 (99% off) | 223.24 | 5.34 (98% off) |
| 1.9 | 40.08 | 2.25 (94% off) | 327.30 | 17.07 (95% off) |

**That model — which has thrown the hysteresis away entirely — still posts
ESR 1.454 × 10⁻¹, −8.4 dB.** A number that reads as a decent fit in any
NAM-style report. Deciding on aggregate ESR would have called this a win while
telling us nothing about whether the loop survived.

It also shows criterion 3 is not free: the flattened baseline misses the
asymmetry by 29.8–44.7%. Note *why* it isn't free — an offset drive produces
asymmetric H even with no hysteresis, because the anhysteretic curve is itself
nonlinear. The flattened model gets the direction right and **overstates** the
magnitude (+0.4255 vs +0.2941 truth). Passing requires reproducing the specific
degree of asymmetry hysteresis produces, not merely showing some.

---

## 6. Why criterion 4 failed — not the horizon

The brief anticipated that a 4-failure means "the memory horizon is the problem
… with the LSTM state/window as the suspect." The measurements rule that out.

| candidate cause | evidence | verdict |
|---|---|---|
| TBPTT window too short | horizon 35 ms (§1.2), window 46.4 ms | ruled out |
| horizon too long for the architecture | history identically forgotten by 1.5 s | ruled out |
| accumulated state drift | 4c per-second RMS is **flat, not growing** | ruled out |
| warm-up artefact | excluding 46.4 ms: 23.0→22.6, 16.9→16.9, 29.3→29.3 | ruled out |

What remains is where the error actually sits. At the worst sample of each clip:

| clip | \|B\| percentile | \|dB\| percentile | err |
|---|---|---|---|
| slow_sweep | 96th | 1st | 49.6 A/m |
| slow_env | 100th | 19th | 47.4 A/m |
| slow_drift | 100th | 3rd | 106.0 A/m |

High flux, low slew — **the reversal at peak flux**. And it is not a slew-rate
problem; error is *lower* on fast samples:

| \|dB\| bucket | mean err | max err |
|---|---|---|
| slowest 50% | 5.55 | 49.62 |
| 50–90% | 3.23 | 32.10 |
| 90–99% | 2.64 | 11.40 |
| fastest 1% | 3.23 | 9.34 |

That is the stiffest feature of the law: δ crossing zero, the Lederer clamp
engaging, at deep saturation.

**But that localisation does not explain the failure, and it would be wrong to
present it as the cause.** Perturbing ground truth by a *smooth random*
residual — not concentrated anywhere — reproduces the observed 4b closely:

| rms in target space | implied MSE | 4b sweep / env / drift |
|---|---|---|
| 0.2000 | 4.00e-2 | 87.4% / 72.6% / 48.0% |
| 0.1000 | 1.00e-2 | 33.3% / 34.5% / 37.0% |
| **0.0587 ← hidden-40 achieved** | 3.45e-3 | **21.1% / 20.0% / 20.0%** (measured: 23.0 / 16.9 / 29.3) |
| 0.0300 | 9.00e-4 | 10.4% / 7.6% / 6.7% |
| **0.0150** | **2.25e-4** | **4.9% / 3.7% / 3.6% ← passes** |
| 0.0080 | 6.40e-5 | 3.0% / 1.6% / 1.5% |

So **4b is a proxy for overall accuracy**, not a distinct probe of memory or of
turning-point stiffness: at this error level it would fail wherever the error
sat. The error does peak at reversals, but that is a description of the
residual, not the reason the criterion fails.

**Criterion 4b is failing as a waveform-accuracy metric.** The constitutive
shape and the history dependence are both learned — criteria 1–3 say so. The
gap is quantified: **4b < 5% needs MSE ≈ 2.25 × 10⁻⁴, a 65× reduction.**

Remaining suspect: **capacity**.

### 6.1 Capacity probe — refuted

First attempt was confounded: hidden 96 for 35 epochs against hidden 40 for 60,
which came out worse everywhere (val MSE 2.181e-2 vs 1.459e-2) and would have
supported the wrong conclusion. It was undertrained, not capacity-limited — the
matched run reached 1.509e-2 by epoch 35 alone. Rerun matched: same data, same
60 epochs, same lr, only `hidden` changed.

| | hidden 40 | hidden 96 | |
|---|---|---|---|
| parameters | 7241 | 38881 | 5.37× |
| val MSE | 1.459e-2 | **1.266e-2** | −13.2% |
| Hc err | 1.7–8.1% | 4.5–9.6% | both pass |
| area err | 1.8–3.6% | 0.1–2.5% | both pass |
| asymmetry err | 4.6–8.3% | 1.0–14.8% | both pass |
| **4b** | **23.0 / 16.9 / 29.3%** | **25.4 / 10.7 / 24.5%** | **both fail** |
| ESR aggregate | −20.9 dB | **−22.7 dB** | *better* |

**5.37× the parameters bought a 13.2% MSE reduction**, i.e. MSE ∝ params^−0.084.
Closing the 65× gap at that measured return would need ~10²⁵ parameters. Even
under a wildly generous MSE ∝ 1/params it would need ~470k parameters — an
LSTM of hidden ≈ 340, about 4.7 × 10⁵ MAC/sample, **20.6 GMAC/s at 44.1 kHz**.
That is not real-time on the target machine, which defeats the entire purpose
of the exercise.

Capacity is not the lever. Criterion 4b is not reachable by making this
architecture bigger.

Note the ESR column: hidden 96 is **1.8 dB better** on aggregate ESR while
still failing 4b on all three clips. A second, independent demonstration that
ESR does not track the thing being tested — this time between two models rather
than against the flattened baseline.

---

## 7. Cost, for context

| | hidden 40 | hidden 96 |
|---|---|---|
| parameters | 7241 | 38881 |
| MAC/sample | 6920 | 38112 |
| at 44.1 kHz | 305 MMAC/s | 1681 MMAC/s |
| transcendental/sample | 200 | 480 |

Estimates, not measured plugin figures. For comparison the 3-port DSP block
measured 9.8% of a core. **Neither of these justifies the pipeline** — both fail
criterion 4b, and the extrapolated model that might pass it costs 20.6 GMAC/s
(§6.1), which does not run in real time here. See §9.

---

## 8. Known integration item, not in scope here

The LSTM hidden state is **not** the circuit's physical state. On a transport
jump, loop, or bypass the net resumes from whatever state it held, where the
simulator would be at a defined operating point — audible as a click. The DSP
version has no such problem because its state is B and M, which have physical
reset values. Any real pipeline needs a state-reset policy; the 35 ms horizon
(§1.2) at least bounds how long a wrong state persists.

---

## 9. What this means for scope

A GO would have meant the **full 13-port push-pull chain** — measured correct in
milestone3 but unable to run in real time — becomes shippable at flat cost.
That is the only thing that justifies the work. Making the 3-port block cheaper
is not a reason; it already runs at 9.8%.

**The gate is NO-GO, and the recommendation is to stop.** Not because the
hysteresis is unlearnable — criteria 1–3 show it demonstrably is, at 7241
parameters, including the DC-bias asymmetry the brief called decisive. The
blocker is that criterion 4b needs a 65× MSE reduction, and the measured
capacity return (MSE ∝ params^−0.084) does not deliver it at any size that
runs in real time.

Read plainly: **a small LSTM captures the *shape* of the hysteresis but not the
*precision*.** For a device whose entire audible contribution measured −19.8 dB
in the milestone3 render, a ~20% waveform error on the residual is not a
detail — it is most of the effect the milestone was built to model.

What would change the answer, in rough order of promise, none of it attempted
here:

1. **A different target.** Predicting the *increment* dM/dB, or a residual
   against the anhysteretic curve, removes the large predictable component and
   may put the hard part on a scale where MSE resolves it. The h→asinh(H/H0)
   choice was forced by §1.1, but it is not the only conditioning available.
2. **Loss weighted to reversals**, since that is where the residual peaks —
   cheap to try, though §6 suggests it addresses a symptom.
3. **A structural hybrid**: keep the J–A ODE and learn only a correction term.
   That is no longer "neural modelling" so much as a learned closure, and it
   keeps the physical state (which also fixes §8).

Absent one of those, DSP was already the answer. The 3-port block runs at 9.8%
of a core with the hysteresis exact, and the milestone3 physics stands on its
own. The honest cost of this gate was one day, which is what it was scoped for.
