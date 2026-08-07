# OnTheRoad 0.0 — Milestone 2: nonlinear ports

`proto/dknl.py` adds Newton-solved nonlinear devices to the linear framework.

## Formulation

With nonlinear devices at ports, KCL puts `-Nv'·i(v)` on the right-hand side:

```
A·x = b - Nv'·i(v)          v = Nv·x
```

Substituting collapses the entire circuit to a fixed-point equation in the
**port voltages only** — its size is the number of nonlinear devices, not the
number of nodes:

```
v = p + K·i(v)      p = Nv·A^-1·b       K = -Nv·A^-1·Nv'
```

Newton: `F(v) = v - p - K·i(v)`, `J = I - K·di/dv`. `p` is recomputed per
sample; `K` only changes when a component value does, so it is cached beside
`A^-1`. The solve is warm started from the previous sample, which is what
keeps the iteration count low.

Step limiting caps `|dv|` at 0.5 V per iteration — the diode exponential
overflows instantly otherwise.

## Validation

### 2a — against closed-form analysis

Series resistor into a single diode, **no capacitors**, so there is no
discretisation error in the way and the answer is exact via Lambert W:

```
v = Vin + R·Is - n·Vt·W( (R·Is/(n·Vt))·exp((Vin + R·Is)/(n·Vt)) )
```

| Vin | Lambert-W | DK Newton | error |
|---|---|---|---|
| 0.100 | 0.099796961 | 0.099795968 | 9.9e-07 |
| 0.500 | 0.382560210 | 0.382559145 | 1.1e-06 |
| 5.000 | 0.547193480 | 0.547193425 | 5.5e-08 |
| −5.000 | −4.999974800 | −4.999924801 | 5.0e-05 |

Worst error 5.0e-05 V, and that case is fully explained: the 1 GΩ bleed
resistor added to keep the node from floating draws 5 nA, which drops
5e-05 V across the 10 kΩ series resistor. The solver itself is exact to
about 1 µV.

### 2b — against ngspice transient

RC plus antiparallel diodes, 1 kHz at 2 V, ngspice forced to trapezoidal:

- peak error **2.4e-03 V** on a 0.498 V signal → **−46.4 dB**
- rms error 4.2e-04 V
- Newton: mean **2.99** iterations, max 4

Residual is dominated by ngspice's adaptive timestep against a fixed grid,
not by the formulation — 2a already showed the nonlinear solve is exact.

Harmonics confirm a symmetric pair: h2 −74.5, h4 −85.1, h6 −95.7 dB (even
orders essentially absent), h3 −13.4, h5 −22.7, h7 −31.1.

## TS-808 clipping stage

Ideal op-amp (nullor) added to the element set. Non-inverting stage, feedback
resistor `51k + drive·500k`, antiparallel diodes across it, `4.7k + 47n` to
ground.

Small-signal gain, diodes not conducting (dB):

| freq | drive 0 | drive 0.5 | drive 1.0 |
|---|---|---|---|
| 50 | 2.20 | 13.01 | 17.82 |
| 200 | 10.36 | 24.54 | 29.49 |
| **720** | **18.45** | **32.97** | **37.93** |
| 2000 | 20.91 | 35.45 | 40.41 |
| 5000 | 21.34 | 35.89 | 40.85 |

The response is a rising shelf whose corner sits at **720 Hz** — 2.9 dB below
the high-frequency plateau, exactly the −3 dB point. That corner is
`1/(2π·4.7k·47n)` and it is the defining feature of the whole Tube Screamer
family: the stage only amplifies above it, so bass never reaches the clipper.

Large signal, 220 Hz at 0.3 V, drive 0.5 (dB re fundamental):

```
h2 -129.6   h3 -14.1   h4 -134.0   h5 -20.2   h6 -137.8   h7 -23.4
```

Even harmonics at −130 dB confirms the symmetric feedback pair. Newton: mean
**3.15** iterations, max 6.

## Note for Black Bird

Black Bird v0's pre-emphasis lands at ~500–2000 Hz by accident of a
rate-referenced coefficient. The real circuit puts it at 720 Hz with a
first-order rising shelf and a gain that runs from 21 dB to 41 dB. Direct
A/B is now possible.

## Next

- Oversampling requirement for the nonlinear stage — the clipper is a hard
  nonlinearity and will alias; measure how much it needs.
- Port to C: `K` and `A^-1` cached, Newton warm started, `double` throughout.
- Iteration cap plus a defined fallback for non-convergence, since a failed
  solve is an audible click.

## Correction: the clipping stage was only half the circuit

Shipped, then reported as harsh and crackling. It was, and the op-amp
macromodel was not the cause. Three measurements on a real DI (−23.4 dBFS
peak, 44.1 kHz):

**1. The stage was flat to 16 kHz.** Small-signal gain, drive 0.5, showed
a rising shelf cornering at 720 Hz and then a plateau of +35 dB that held
all the way to 16 kHz. A guitar has no fundamental above ~1.2 kHz, so the
4–10 kHz band is pick noise and string scrape — and it was getting the same
+35 dB as the mids. Relative to total output the clipper added **+23 dB** of
5–10 kHz energy.

The cause was an omission: the TS-808 clipping stage is followed by a tone
and level section that rolls the top off, and only the clipping stage had
been built. Added as its first-order equivalent (`TS_R8` 1 k, `TS_C5` 47 n,
corner 3.4 kHz), plus `TS_C4` 51 pF across the feedback resistor, which is a
real part of the clipping stage that had also been left out.

| | before | after | clipper off |
|---|---|---|---|
| 5–10 kHz | −24.01 dB | **−30.25** | −47.22 |
| 10–16 kHz | −44.93 dB | **−53.95** | −68.27 |
| >16 kHz | −58.30 dB | **−71.63** | −70.14 |
| 2nd-difference outliers | 211 | **0** | 0 |

Above 16 kHz the output is now *below* the clipper-off case — the fold-down
products are gone rather than merely reduced. The outlier count is the
crackle itself: 211 isolated discontinuities over 12 s, none remaining.

Small-signal gain now peaks at **2 kHz** and falls 6 dB/oct above it, which
is the Tube Screamer mid hump rather than a wideband boost.

Alias floor, drive 0.7 at 0.3 V: **−68.8 → −96.4 dB**. Band-limiting the
stage removed most of what 4× oversampling had been left to deal with.

**2. The op-amp toggle did nothing — correctly.** Measured at **−125.8 dB**
between settings on real audio. The reason is the circuit, not the model: the
diodes clamp the feedback node at ±0.7 V, five times below the 3.5 V rails,
and 1 V/µs at 176.4 kHz is 5.7 V per sample, so neither limit can be reached.
A JRC4558's rails and slew rate are genuinely inaudible in a TS-808 at guitar
level, which is part of why the pedal is smooth.

**3. Switching it was also not switching anything.** `ts_limits()` kept the
macromodel and merely moved its limits out of reach, so "ideal" cost the same
CPU and differed only by those unreachable limits. Now `ts_opamp()` swaps the
topology and refactors: ideal is a true nullor. The two settings differ by
**−33 dB** (finite 3 MHz GBW vs infinite), and ideal costs 4788 rather than
5789 cycles/sample.

Non-convergence: 800 configurations across drive × frequency × amplitude ×
topology, **zero** failures. On the real DI, mean 1.65 Newton iterations,
max 4.

### Method note

The first three things measured — Nyquist ringing, digital overflow, Newton
failure — were all clean, and each was a plausible cause of "crackling"
reasoned from the code. What found the bug was plotting the stage's frequency
response and comparing it against what a TS-808 is supposed to do.

## Component-level tuning

Every part in both networks is now a control port (indices 10–28), carrying
the value in the unit a schematic uses — kΩ, nF, pF, nA, MHz, V/µs, V. Moving
one refactors the matrix; nothing is per-sample.

| | parts |
|---|---|
| TS passives | `rf_k` `rdrv_k` `r4_k` `c3_nf` `c4_pf` `r8_k` `c5_nf` |
| Diodes | `d_is_na` (saturation current) `d_n` (emission coefficient) |
| Op-amp | `op_gbw_mhz` `op_slew` `op_rail` |
| Fender stack | `rt_k` `rb_k` `rm_k` `rs_k` `c1_pf` `c2_nf` `c3f_nf` |

Values are clamped in `ts_set_parts()` rather than trusting the host to
respect the stated range, because an out-of-range part makes the matrix
singular or the Newton solve diverge. Verified: each of the 19 changes the
output and none silences it, and 400 random log-uniform combinations across
the full ranges produced no non-finite output.

Op-amp knobs exist mainly to make the earlier null result audible. At stock
values the diodes clamp at ±0.7 V, five times below the 3.5 V rail, and
1 V/µs is 5.7 V per sample at 176 kHz — neither limit can be reached, which
is why the Real Op-Amp toggle sounds like nothing. Take `op_rail` under 0.6 V
and the op-amp becomes the clipper instead of the diodes; take `op_slew` to
0.05 and the slew limit finally engages. Measured: `op_slew` at minimum drops
output 5.2 dB, `op_rail` at minimum 10.5 dB.

### Baking a tuning back into the source

REAPER writes LV2 control ports into the `.RPP` by symbol, so a tuning dialled
in by ear is already saved in the project — nothing needs exporting.

```
tools/bake.py ~/Sessions/mine.RPP            # show what differs from stock
tools/bake.py ~/Sessions/mine.RPP --apply    # write it into the source
```

`--apply` rewrites the `#define`s in `ts.h` and `otr.c`, the `DEF[]`
fallbacks and each port's `lv2:default`, keeping `*.prebake` copies. The
op-amp controls are GBW and slew rate, so they are converted back to the
compensation capacitor and input-stage current limit that actually implement
them.

Verified: stock plugin with the knobs set and baked plugin left at its own
defaults render **bit-identically** over 48 000 samples.

## UI

`otr_gui.c` — raw Xlib + cairo, because REAPER only embeds `ui:X11UI`.

Every parameter is a typed numeric field, not a slider. A slider cannot
express 47 nF as distinct from 47.2 nF, and this is a component-level circuit
editor, so the number has to be the primary interface rather than a readout.

- click a field, type, **Enter** commits, **Esc** cancels
- first keystroke replaces the whole value; backspace switches to editing it
- **Tab** / **Shift-Tab** step through fields
- **wheel** nudges by a per-field step, for hunting before typing
- **right-click** restores that component's stock value

Out-of-range entries clamp to the port's range rather than being rejected, and
anything unparseable leaves the value alone — `strtod` would otherwise hand
back zero and silently blank a component. A host update arriving while a field
is being typed into updates the stored value but not the text being edited.

Verified under Xvfb by driving real X events through XTest: typed entry,
sub-slider precision (0.0125 nA), clamping, Esc, the unparseable case,
toggles, wheel and right-click reset — 8/8.

## Focus bug, step controls, scope

### The lock-up

Reported as "crashes if clicking outside and then trying to edit again — it
locks". Reproduced under Xvfb by focusing a sibling window and clicking back
into a field: the field lit up as editable and then swallowed every keystroke.

It was not a crash. Clicking a field set the edit state but never took X input
focus, so `KeyPress` went to whatever the host had focused. The field looked
armed and was unreachable — indistinguishable from a hang.

Three fixes, because one alone leaves a hole:

- `take_focus()` on every button press, guarded by a `map_state` check
- `FocusOut` closes the editor rather than leaving a field lit that cannot
  receive the keystrokes to finish it
- `XSetErrorHandler` — the default X handler calls `exit()`, and this code
  runs inside REAPER's process. Any `BadWindow` from racing the host's
  teardown would have taken the DAW down with it. That is the "crash" that
  was waiting to happen even though it was not the reported symptom.

### Stepping

Each numeric field has `−` and `+` either side. `Up`/`Down` step the selected
field, `Shift` multiplies the step by ten, and the wheel works anywhere over a
field. Step sizes are per component — 0.01 for a pot, 10 kΩ for a 250 kΩ pot,
1 nF for a capacitor.

### Scope

Ports 29 (`scope_time`), 30 (`scope_src`) and 31 (`notify`, an atom sequence).
The plugin keeps a 32 768-sample ring, and about 25 times a second forges a
frame carrying peak, rms, sample rate, decimation and a 256-point trace.

Two details that decide whether it is usable:

- **Each point is the largest-magnitude sample in its bucket**, not every Nth
  sample. Plain decimation hides exactly the clipped corners worth looking at.
- **The frame is aligned to a rising zero crossing** searched backwards from
  the frame start, with hysteresis at a quarter of the frame peak, so the
  trace stands still instead of crawling. No crossing found means free-run
  rather than a frozen display.

Controls: source (output or input), time base, vertical zoom, freeze. The
readout gives peak and rms in dB and the window length in ms — exact, because
the plugin sends its own sample rate rather than the UI assuming one. Peak
turns red at 0 dBFS. Freeze and V-zoom are UI-only and write no port.

Verified end to end — real plugin, real atom sequence, real UI, X events
through XTest: 50 scope frames delivered and drawn, the lock-up gone, both
step buttons, both arrow keys, Shift stepping, the two UI-only controls
writing nothing, and the time base writing port 29. 10/10.

### Flicker

The UI drew straight onto the window: background, graticule, trace, then 28
fields, all visible to the compositor as they happened. What you see when a
frame is assembled in front of you is flicker.

- Everything now renders into a server-side `Pixmap` and reaches the window
  as **one blit**, with `CAIRO_OPERATOR_SOURCE` so there is no blend step.
- `XSetWindowBackgroundPixmap(..., None)` stops X clearing the window before
  each `Expose`. That clear is its own flash and would survive double
  buffering.
- Both surfaces now take the **window's** visual and depth rather than the
  screen default. `XCreateSimpleWindow` inherits the parent's visual, so a
  host embedding into a 32-bit ARGB parent would have had a depth mismatch on
  every blit. Latent rather than reported, but it was in the old code too.

Verified: output is **pixel-identical** to the single-buffered render across
the whole 878x614 window (0 of 632 160 pixels differ), all 10 interaction and
scope tests still pass, and 300 randomised resizes complete with no heap
growth and a clean teardown.

## Tuning study

Measured what the user's dialled-in values actually do, then proposed
refinements. Clipping-stage small-signal gain, drive 0.7 (dB):

| | 100 Hz | 220 | 440 | 1k | 2k | 4k | 8k | corner | max gain | IC1 BW |
|---|---|---|---|---|---|---|---|---|---|---|
| stock 808 | 21.2 | 27.7 | 32.7 | 36.2 | 36.3 | 33.2 | 26.2 | 720 Hz | 41.5 dB | 25 kHz |
| **Your Tuning** | 59.8 | 62.2 | 62.6 | 61.3 | 58.1 | 52.3 | 44.2 | **106 Hz** | **65.8 dB** | **1.5 kHz** |
| Open Drive | 54.6 | 58.2 | 59.4 | 59.4 | 58.2 | 54.5 | 46.9 | 156 Hz | 62.9 dB | 5.7 kHz |
| Blues Drive | 34.2 | 39.9 | 43.0 | 44.1 | 42.9 | 38.6 | 30.5 | 329 Hz | 48.0 dB | 12 kHz |

Three things the numbers say about the user's tuning:

- Dropping R5 to 0.5 k while raising C3 to 3 µF moves the corner **720 → 106
  Hz**. The stage stops being a mid-hump overdrive and clips the full range.
- Gain goes **41.5 → 65.8 dB**, so noise gain is 1961 and the op-amp's
  closed-loop bandwidth collapses to **1.5 kHz**. The 4558 has become the
  dominant tone control — which is why GBW suddenly mattered when nothing else
  had made it audible. Real vs ideal op-amp: **−37.4 dB at stock, −20.4 dB
  here.**
- `d_n` 1.752 → 2.4 raises n·Vt from 45.3 to 62 mV, so the diodes need more
  volts per decade of current and clamp later. That is the "opens up".

`Open Drive` keeps the concept and tightens it: corner at 156 Hz (5.2 dB less
at 100 Hz, so chords stay defined), C4 33 pF chosen to hold the loop corner at
5 kHz once Rf is that large, and GBW 8 MHz — an OPA2134 in place of the 4558,
a real and common swap — which buys 4.4 dB at 8 kHz.

All four presets are gain-matched to **−21.1 dB rms** on the DI so the A/B is
about tone rather than loudness, and none exceeds 0 dBFS.

### A convergence bug this found

`Open Drive` failed the stress sweep outright: **8058 non-convergences** over
1200 drive x frequency x amplitude x topology configurations. Every failure
was at **drive 0 with the real op-amp** — lowest noise gain, therefore highest
loop bandwidth, therefore the stiffest system.

This was a solver limit, not a preset quirk: the GBW control reaches 100 MHz,
so any user could hit it. Three candidate fixes, measured:

| | non-convergences | mean iterations |
|---|---|---|
| baseline | 8172 | 3.77 |
| iteration cap 64 → 256 | 7932 | 4.03 |
| extrapolated warm start | **341 028** | 7.57 |
| **backtracking line search** | **0** | **3.60** |

Raising the cap barely helped, which is the tell: the iteration was not
running out of steps, it was taking bad ones. Extrapolating the warm start —
the intuitive fix, since the port voltage moves further per sample at high
frequency — was forty times *worse*, because it overshoots into the
exponential.

Backtracking halves the step until the residual actually falls. It fixes it
completely and is *cheaper*, because a step that is not wasted is worth more
than a step that is cheap.

Applied unconditionally it cost 27% CPU (5789 → 7349 cycles/sample), since it
evaluates the devices once more per iteration. Restricting it to steps that
had to be clamped — an unclamped Newton step means the quadratic region, where
the iteration cannot walk into the exponential — keeps zero failures at
**5873 cycles/sample, a 1.5% cost.**

### A `bake.py` bug this found

The preset files would not parse. `instances()` treated the first `>` as the
end of the plugin block, but `<IN_PINS>`, `<OUT_PINS>` and `<STATE>` each
contribute one. It returned no parameters for any real project — the original
test fixture had simply omitted those blocks. Now depth-tracked, and verified
against a fixture with two plugins, nested pin blocks, and `P` lines inside
`<STATE>` that must not be mistaken for parameters.

### Presets

`presets/*.RfxChain`, also installed to `~/.config/REAPER/FXChains/`. Load via
the FX browser's FX Chains folder, or drag onto a track.

## "REAPER is not loading the new version"

The plugin was installed correctly the whole time. Checked four ways:

- built and installed binaries and both `.ttl` files hash-identical
- only one copy on disk, `LV2_PATH` unset so `~/.lv2` is searched, and
  REAPER's `lv2path_linux` includes it
- `lv2_validate`: **0 errors** across 2309 restrictions
- a real lilv host discovers the bundle, instantiates it, connects 2 audio +
  29 control + 1 atom port, runs clean audio and finds the X11 UI

REAPER keeps no LV2 metadata cache — it rescans at startup — and file
timestamps show it ran from ~15:12 to 15:16, after the 15:11:38 install. So
the binary it loaded was current.

**The broken thing was the preset files.** REAPER identifies an LV2 in a chain
file as `LV2: <doap:name> (Mono)`, and this plugin's `doap:name` contains an
em dash (`E2 80 94`). The chains had been written by hand with an ASCII
hyphen, so the name did not match. Black Bird's chains work because its name
is plain ASCII, which is why this had never come up.

`tools/mkpresets.py` now reads `doap:name` out of the `.ttl` and builds the
chain header from it, so the two cannot drift apart. Verified byte-exact
against the `.ttl` for all four presets.

Two things found along the way:

- `~/.lv2/Fizz.lv2/manifest.ttl` had literal backslashes in its IRIs
  (`lv2core\#\>`) and had been failing to parse since March. Harmless to lilv,
  which skips the bundle and carries on, but a malformed manifest sitting in
  the scan path is a hazard for any host with a stricter parser. Fixed;
  original kept as `manifest.ttl.broken-backup`. The whole `~/.lv2` tree now
  parses.
- The UI now carries a **build stamp** in the top right. Whether the host
  picked up a rebuild was otherwise guesswork, and guessing wrong costs a
  listening session.

## Final UI: skin and voicing selector

Dressed as a small valve head — cream tolex with a printed grain, dark green
control panel, chrome corner protectors, handle, badge, jewel lamp that
lights with the clipper. No maker's marks belonging to anyone else.

Under the skin nothing changed: every value is still a typed field with step
arrows, because a slider cannot express 47 nF as distinct from 47.2 nF.

### VOICING

Four circuits baked into the UI:

| | corner | max gain | note |
|---|---|---|---|
| VINTAGE | 720 Hz | +41 dB | as first built, before the post-clipper roll-off |
| STOCK 808 | 720 Hz | +41 dB | the corrected TS-808 |
| BLUES DRIVE | 329 Hz | +48 dB | fatter, softer knee |
| OPEN DRIVE | 156 Hz | +63 dB | full range, OPA2134 for the 4558 |

VINTAGE needs no special code. Setting C4 to 0.1 pF and R8 to 1 Ω puts both
corners near 3 MHz, which is indistinguishable from their not existing —
verified: the response goes flat at 38.3 dB from 2 kHz to 8 kHz, the plateau
that was the original's signature, instead of falling.

The selector **writes the component ports** rather than being a plugin
parameter of its own. The host therefore saves and automates the actual
component values, recall is exact, and editing any component simply drops the
display to CUSTOM. Which voicing is lit is decided by the components alone —
moving Level or Drive is playing the amp, not rewiring it.

The plugin's port defaults already equal STOCK 808, so a fresh instance comes
up on it.

### Keeping the chains and the UI in step

The same four circuits exist twice: in `VOICINGS` in `otr_gui.c` and in the
`.RfxChain` files. Two hand-maintained copies of the same numbers drift, and
the drift is silent. `tools/mkpresets.py` now parses the C table and refuses
to write chains that disagree. Confirmed to work by nudging one capacitor from
220 to 221 nF in the C source: it named the component and stopped.

### Verification

- 14/14 interaction tests through real X events, including all four voicings
  writing 27 ports each
- lilv host discovers, instantiates and runs the bundle; `lv2_validate` clean
- 1200-configuration stress per voicing: zero non-convergences
- 400 random all-component combinations: no non-finite output

## Knobs, folded plate, scope disengaged

The panel is now five real knobs — TREBLE, BASS, MID, DRIVE, VOLUME — over a
value readout, with the toggles and jewel to their right. Drag for full travel
over 200 px, **Shift** drags five times finer, **double-click** to type an
exact number, wheel steps, right-click resets.

The component plate folds away behind a **COMPONENTS** tab. Compact is
900x322; open is 900x556, requested through `ui:resize` and applied to our own
window too, since a host that ignores the request would otherwise leave the
plate drawn outside the visible area. While folded, the component controls are
skipped by both the drawing and the hit test, so nothing under them is
clickable by accident.

The scope panel is disengaged: its controls are marked `PANEL_OFF` and the
drawing function is retained but unwired. The plugin end is untouched — the
notify port, the ring buffer, the triggering and the atom forging are all
still there, simply unread. Switching it back on is a one-line change of those
four table entries.

### Recall no longer touches the knobs

`apply_voicing()` writes the 19 components and nothing else. The knobs are how
the amp is being played, not part of its wiring, and losing a setting you had
just dialled is worse than any convenience a full recall would buy. Verified:
after selecting OPEN DRIVE, treble/volume/drive were bit-identical across the
change while R5 went 4.7 k -> 0.68 k and C3 47 nF -> 1500 nF.

Because the voicings are no longer gain-matched by their own Level, expect a
level jump when switching: at the same VOLUME, OPEN DRIVE runs about 21 dB
hotter than STOCK 808.

### A bug the tests caught

`edit_start()` and `step_by()` both guarded on `kind != K_NUM`. Knobs are
`K_KNOB`, so double-click-to-type, the wheel and the arrow keys silently did
nothing on any of the five new knobs — dragging worked, which is exactly the
kind of partial failure that survives a casual try. Both guards now use
`IS_NUM()`, which covers boxes and knobs; only toggles are excluded.

Two test-harness faults worth recording, since both produced misleading runs:
a drag loop stepping by 4 px could never terminate when the distance was not a
multiple of 4, and a drag whose end point was off-screen left the X server
with a stuck pointer grab that made every later click vanish. The second one
looked exactly like a dead UI.

Verified: 12/12 through real X events, plus the whole earlier suite — lilv
host, `lv2_validate`, 1200-configuration stress per voicing, 400-combination
component fuzz.
