# OnTheRoad — Milestone 3 proposal: preamp, phase inverter, power stage, output transformer

**Status: proposal for review. No implementation code written yet.**

Read first: `doc/milestone1.md`, `doc/milestone2.md`, `proto/dknl.py`, `ts.h`,
and Yeh 2009, *Digital Implementation of Musical Distortion Circuits by
Analysis and Simulation* (§4.3, §5.4, §6.2.5).

---

## 1. What the existing formulation can and cannot absorb

Milestone 2 solves

```
v = p + K·i(v)      p = Nv·A⁻¹·b       K = −Nv·A⁻¹·Nc'
```

with Newton on the port voltages. Two properties of the current code are load
bearing, and the new devices break one each.

### 1.1 The Jacobian is assumed diagonal — a triode breaks this

`ts.h` comments it explicitly: *"Each device's current depends only on its own
controlling voltage, so the Jacobian block is diagonal."* The code builds

```c
J[r][c] = (r == c ? 1.0 : 0.0) - s->K[r][c] * di[c];
```

which is only correct when `∂iₘ/∂vₖ = 0` for `m ≠ k`.

A triode is a **two-port** device (Yeh §5.4.1, Fig. 5.12): controlled by
`(Vgk, Vpk)`, producing `(Ig, Ip)`, and `∂Ip/∂Vgk ≠ 0` — that partial *is* the
transconductance, the entire point of the device.

**Proposed change**, small and backward compatible: replace the scalar
`di[N]` with a full device Jacobian `di[N][N] = ∂iₘ/∂vₖ`, and build

```
J = I − K·(∂i/∂v)
```

Existing devices (diode pair, gm stage, rail clamp) simply fill the diagonal
and leave the rest zero, so the TS-808 stage must come out **bit-identical**
after the change. That null test is the first thing I will run, and it is a
hard gate before anything else lands.

Cost: the inner product goes from `K[r][c]·di[c]` to a 3-term sum per entry.
At the current 3 ports that is negligible; at ~14 ports it is an n³ term I
will measure rather than assume.

### 1.2 The formulation requires memoryless devices — hysteresis breaks this

This is not an oversight in my code, it is a stated limitation of the method.
Yeh §4.3.1:

> "Nonlinearities with DC hysteresis such as remanence flux in magnetic cores
> of ferrite core inductors and transformers, however, cannot be represented
> as static."

and §6.2.5, in his own future work:

> "Some circuit nonlinearities such as the DC hysteresis in a magnetic core do
> have memory and further work is still to be done to implement these in an
> efficient way."

So the primary deliverable of this milestone is a **formulation extension**,
not an application of the existing one. I want that on the record before any
code, because it is the part most likely to need a second attempt.

---

## 2. Proposed device 1 — triode

### 2.1 Model choice

| candidate | verdict |
|---|---|
| Child–Langmuir (Yeh's own proof of concept) | **No.** Yeh calls it "admittedly a poor model", and it lets Vpk go negative while Ip stays positive — unphysical in exactly the region guitar distortion lives in. His Fig. 5.13 shows the resulting unrealistically sharp cutoff. |
| Koren (1996) | The SPICE standard, and what Yeh recommends porting. But it is assembled from `pow()` and branch-selected regions; the derivative is not continuous everywhere. |
| **Dempwolf & Zölzer (2011)** | **Proposed.** C¹ continuous by construction, includes grid conduction, published 12AX7 parameter fits. |

The deciding argument is Yeh's own conclusion (§6.2.5):

> "currently available vacuum-tube models... tend to result in unreliable
> simulations due to discontinuities in the model or poorly behaved regions in
> the curve fits. Vacuum-tube device models need to be improved before
> nonlinear computer simulation of vacuum-tube circuits can become realistic."

A Newton solver with analytic Jacobian is precisely the consumer that punishes
a discontinuous derivative. Milestone 2 already showed this from the other
side: the fix that worked there was backtracking, i.e. making the *iteration*
robust — but no amount of damping repairs a Jacobian that is wrong because the
model has a kink. Choosing a C¹ model is the cheaper half of that problem.

Grid conduction is not optional. It is what produces blocking distortion when
the grid is driven positive and the coupling cap charges through the grid — the
"splat" and recovery of a cranked amp. It also loads the previous plate, which
is directly on the user's interstage-loading requirement.

### 2.2 Port structure

Per triode, 2 ports:

```
Nv rows (controlling):  v₀ = Vgk = V(g) − V(k)      v₁ = Vpk = V(p) − V(k)
Nc cols (injection):    i₀ = Ig  into g, out of k   i₁ = Ip  into p, out of k
```

Jacobian block is full 2×2. This is the same Nv/Nc split already in `ts.h`
for the transconductance device, so the machinery exists.

### 2.3 Validation

1. **Static curves vs datasheet.** Ip over a grid of (Vgk, Vpk) against
   published 12AX7 plate curves. Report max and RMS % error per curve, and
   state the region of validity (the datasheet does not cover positive grid,
   so grid conduction is validated separately).
2. **ngspice cross-check**, matching milestone 2 §2b: the common-cathode stage
   of Yeh Fig. 5.11 with a Koren 12AX7, `.tran`, `method=trap`. Report peak and
   RMS error in dB re signal, and Newton iteration mean/max. I expect a
   *larger* residual here than the diode stage's −46.4 dB, because the two
   models are different fits, not the same equation — I will report the
   model-vs-model difference separately from the solver error, and not conflate
   them the way a single error number would.
3. **Operating point.** DC bias solution vs hand calculation from the load
   line. This is the cheapest sanity check and catches sign errors instantly.

---

## 3. Proposed device 2 — output transformer with hysteresis

### 3.1 What is being modelled

Not a lowpass, not a soft clipper. The magnetising branch of the OT primary
as a **nonlinear inductor with memory**:

```
Faraday        v = N·A·dB/dt
Ampère         H = N·i_m / lₑ
constitutive   B = μ₀(H + M)          M from Jiles–Atherton
```

Jiles–Atherton state equation, with `Hₑ = H + αM`:

```
M_an(Hₑ) = M_s·[coth(Hₑ/a) − a/Hₑ]                    anhysteretic (Langevin)
dM_irr/dH = (M_an − M_irr) / (δ·k − α(M_an − M_irr))   δ = sign(dH/dt)
M = c·M_an + (1 − c)·M_irr
```

Parameters `M_s, a, k, c, α` plus core geometry `A, lₑ` and turns `N_p, N_s`.

This gives, in one device: frequency-dependent bass compression as the core
approaches saturation, asymmetric breakup depending on where in the hysteresis
loop the transient arrives, remanence between notes, and loop-area energy loss
that varies with drive. None of that survives a memoryless approximation,
which is why the user ruled that out and why I agree.

### 3.2 The formulation extension

The port equation `v = p + K·i(v)` assumes `i` is a function of `v` alone.
Here `i_m` depends on `v` *and* on `M`. Two ways to close it:

**Option A — lagged state (operator splitting).** Hold `M[n−1]` fixed during
the Newton solve, then update `M` from the resolved `H[n]`.
*Pro:* zero change to the Newton system size; trivially stable.
*Con:* the state update is first-order accurate, O(T), against the O(T²)
trapezoidal rule used everywhere else — it silently degrades the whole
simulation's order of accuracy, and I would rather not do that quietly.

**Option B — augmented Newton (proposed).** Add `M` to the unknown vector and
solve the trapezoidal J–A residual simultaneously with the port equations:

```
F_ports(v, M) = v − p − K·i(v, M)                    = 0
F_state(v, M) = M − M[n−1] − (T/2)(Ṁ[n] + Ṁ[n−1])   = 0
```

The Jacobian gains one row and one column: `∂i/∂M` and `∂Ṁ/∂v`, both available
in closed form from the J–A equations. System grows from n to n+1.

*Pro:* keeps second-order accuracy, consistent with the rest of the solver.
*Con:* one more unknown, and J–A's `dM/dH` is famously ill-behaved at turning
points — it can go negative, which would put a wrong-signed entry in the
Jacobian.

**Proposal: implement B, keep A behind a compile flag, and report both.** The
difference between them at a given oversampling ratio is itself the measurement
that tells us whether the extra unknown is buying anything. If A and B agree to
better than the alias floor, A wins on cost and I will say so.

For the turning-point pathology I will use the standard modified J–A
formulation that clamps `dM_irr/dH` to zero when `δ·(M_an − M_irr) < 0`
(Lederer et al.), and I will show the unmodified and modified loops side by
side rather than just asserting the fix works.

### 3.3 Validation — no closed form exists, so:

1. **Convergence to a reference integration.** RK4 on the J–A ODE at a step
   1000× smaller than the audio step is the reference. Report error vs step
   size and confirm the observed order matches the claimed order (2 for B,
   1 for A). This is the honest substitute for a closed form, and it is
   falsifiable: if B does not show second-order convergence, B is wrong.
2. **Loop invariants against published J–A behaviour.** For a chosen parameter
   set, measure coercivity `H_c`, remanence `B_r`, saturation `B_s`, and loop
   area, and compare against the values implied by the parameters. Confirm the
   loop closes on repeated symmetric drive and is symmetric about the origin.
3. **Energy.** Loop area per cycle is hysteresis loss. Cross-check the
   numerically integrated `∮H dB` against the power dissipated in the
   simulation. Two independent routes to the same number.
4. **Degenerate limits.** With `k → 0` the loop must collapse onto the
   anhysteretic curve; with `M_s → ∞` the core must become linear. Both are
   exact limits, so both are pass/fail, not judgement calls.

---

## 4. Topology and interstage loading

Proposed chain, solved as **one network**, not cascaded blocks:

```
[existing TS-808 stage] → V1a → V1b → [existing FMV stack] → LTP → power stage → OT → out
                          12AX7 12AX7                        12AX7  2× 6V6      hysteretic
```

### 4.1 Phase inverter: long-tailed pair

| | cathodyne | **long-tailed pair** |
|---|---|---|
| triodes | 1 (2 ports) | 2 (4 ports) |
| gain | ~1 | ~30 |
| overdrive character | clips symmetrically, little of its own | asymmetric, compresses, recovers slowly — a large part of blackface/Marshall crunch |
| output impedance | badly asymmetric (plate vs cathode), interacts with following coupling caps | balanced by design, imbalance is a deliberate resistor ratio |

**Proposed: LTP.** The circuit that milestone 1's blackface FMV stack belongs
to uses one, it contributes audible distortion of its own rather than being a
passive splitter, and its imbalance is a *component value* — which fits the
component-level control convention exactly. The cathodyne's asymmetric output
impedance would have to be modelled properly anyway to be worth anything, so
its apparent simplicity is partly illusory.

Cost: 2 extra ports. I will note the cathodyne as a candidate switchable
topology later, not now.

### 4.2 Loading — solved, and where it will not be

Because all stages live in one MNA system, plate-to-grid loading, the tone
stack's source and load impedances, and the OT primary impedance as seen by
the power tubes all fall out of the solve. That is the point of doing it this
way and it is what the user asked for.

Simplifications I currently intend to make, each to be quantified rather than
waved through:

| simplification | why | error to quantify |
|---|---|---|
| Screen current as a fixed fraction of plate current, screen node otherwise in the linear network | a full 3-port pentode model triples the power-stage port count | compare against a 3-port screen model at a few drive levels; report dB difference |
| Cathode bypass caps as ideal | ESR is small at these impedances | measure with and without a plausible ESR |
| OT leakage inductance and winding capacitance as lumped linear elements | they are linear; only the magnetising branch needs the nonlinear treatment | none expected — but state it |
| Power supply B+ as a node with series R and reservoir C (sag), not a full rectifier model | rectifier conduction angle is a second-order effect on sag envelope | compare sag envelope against a diode-bridge model on a step |

Anything I cannot quantify, I will say so plainly rather than describe as
"negligible".

---

## 5. The thing most likely to sink this: CPU

Honest port budget:

| stage | nonlinear ports |
|---|---|
| V1a, V1b | 4 |
| LTP | 4 |
| power tubes (2, screen simplified) | 4 |
| OT magnetising + J–A state | 2 |
| **amp total** | **14** |
| existing TS-808 stage | 3 |

The TS-808 stage costs **5873 cycles/sample** today at 3 ports and 4×
oversampling. Newton is O(n³) per iteration and the per-sample `A⁻¹·rhs` is
O(N²) in MNA size, which will be ~25 nodes rather than 8.

A back-of-envelope says 30–60k cycles/sample, i.e. 1.5–2.9 GHz at 48 kHz —
somewhere between "heavy" and "does not fit". **I am not going to pretend I
know which until it is measured.** Plan:

1. Build the Python prototype first and count operations exactly.
2. Write a C micro-benchmark of the inner solve at the real port count before
   building the plugin around it.
3. Only then choose the oversampling ratio, because that multiplies everything.

If it does not fit, the honest options in order of preference are: exploit the
block structure of the port coupling (stages couple weakly through coupling
caps — a Schur complement or block Gauss–Seidel may converge in one or two
sweeps), reduce the oversampling ratio if the measured alias floor permits, or
split the amp into two solves at a documented, measured cost. I would rather
present a measured tradeoff than quietly cascade unity-buffered blocks, which
is the thing the user explicitly ruled out.

---

## 6. Oversampling — measured fresh, not inherited

Milestone 2's 4× was chosen for a diode clipper. Yeh §1.2 argues 8× is
generally sufficient, from a worst-case comparator argument. Neither is
evidence about *this* stage: a pentode near cutoff plus a saturating core is
stiffer than a diode pair, and the transformer adds a state whose update rate
matters independently of bandwidth.

I will measure the alias floor at **1×, 2×, 4×, 8×, 16×** with the bin-centred,
unwindowed, unpadded method already established in milestone 2 (the one that
caught the two measurement bugs there), and report a table in the same format
as Black Bird's README oversampling section. The ratio gets justified from that
table, including the cost per ratio, not chosen first.

---

## 7. Component-level control and baking

Every new part becomes a control port in schematic units, per milestone 2's
"Component-level tuning": plate resistors (kΩ), cathode resistors (kΩ),
cathode bypass caps (µF), coupling caps (nF), grid stoppers (kΩ), B+ (V),
supply series R (kΩ) and reservoir C (µF), LTP tail resistor (kΩ) and
imbalance ratio, OT turns ratio, primary impedance (kΩ), and the J–A set
(`M_s`, `a`, `k`, `c`, `α`, core area cm², path length cm).

That is roughly **35–45 new ports** on top of the current 32. Consequences to
decide (see §10): the UI needs pages or a scrolling plate, and `bake.py` and
`mkpresets.py` both need extending. Both must keep their existing guarantees —
the bit-identical round-trip test and the chains-vs-UI consistency check.

Every new port gets the same treatment as the existing 19: clamped in C rather
than trusting the host, live-and-safe fuzz across the full range, and included
in the bake round-trip.

---

## 8. Parameter drift — stretch, off by default

Slow thermal-style drift on bias points and a couple of device parameters,
`drift_on` defaulting to 0 and `drift_depth` in %.

Non-negotiable properties, because milestone 2's guarantees depend on them:

- With `drift_on = 0` the path is **bit-identical** to the non-drift build.
  Same null test as the Jacobian change.
- Drift is driven by a seeded PRNG stored in plugin state, so a render is
  reproducible. A drift that makes two renders of the same project differ is
  a bug, not character.
- Drift never touches anything `bake.py` reads.

---

## 9. What I will not touch

- **Black Bird's convolver — not modified, not re-derived.** The chain ends by
  feeding it. See §10 for the one open question this raises.
- Milestone 1's `dk.py` linear core and the FMV stack topology.
- Milestone 2's TS-808 stage — with the single exception of §1.1's Jacobian
  generalisation, which is required for the triode and which I will prove is
  bit-neutral before building on it.

---

## 10. Open questions for you before I start

1. **How does the cab actually get connected?** "Feed into Black Bird's IR
   convolver, unmodified" can mean (a) chain OnTheRoad → Black Bird in REAPER
   and I ship an `.RfxChain` that wires it with Black Bird's drive bypassed, or
   (b) copy the convolver source into OnTheRoad. (a) leaves Black Bird
   genuinely untouched and is what I would pick; (b) is one plugin but is a
   copy of code you told me not to touch. **I propose (a)** unless you want one
   plugin.

2. **Amp inside OnTheRoad, or a second plugin?** Adding ~40 ports takes
   OnTheRoad to ~75. It works, but the UI becomes a multi-page instrument and
   every existing preset needs migrating. A separate `OnTheRoad_Amp` sharing
   `ts.h`/`dk` code would keep the pedal stage stable. **I lean toward one
   plugin** since you framed it as extending OnTheRoad — but say if you would
   rather I not disturb what is working.

3. **Which amp, specifically?** The FMV stack and LTP point at a blackface
   (Deluxe Reverb: 12AX7 preamp, 12AX7 LTP, 2× 6V6, ~22 W). Marshall-style
   would be 2× EL34 and a different tone stack position. **I propose the
   Deluxe Reverb topology** because it is continuous with milestone 1 and its
   values are well documented. Say if you want the Marshall arrangement.

4. **Real-time or not, if it comes to that?** If §5's measurement says the full
   loaded network does not fit in real time at any acceptable oversampling
   ratio, do you want the measured-tradeoff partition, or an offline/render
   quality mode?

---

## 11. Order of work, once approved

1. Jacobian generalisation + TS-808 bit-identical null test. *Gate.*
2. `proto/triode.py` — Dempwolf–Zölzer, datasheet and ngspice validation.
3. Single common-cathode stage in the DK framework, ngspice cross-check.
4. Two cascaded stages + FMV stack, loading verified against ngspice.
5. `proto/transformer.py` — J–A, convergence order study, loop invariants.
6. LTP and power stage; screen simplification quantified.
7. Full-chain operation counts, C micro-benchmark, oversampling table.
8. Port to C, component ports, bake round-trip, UI.
9. `doc/milestone3.md` in milestone1/2 format: validation tables, control
   behaviour tables, known limitations, next.

Steps 1–5 are where this either works or does not. I would rather show you
step 5's convergence table before committing to steps 6–9.
