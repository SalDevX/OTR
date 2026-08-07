# The knob widget — `knob.h`

Procedural, never blitted from an asset. Shipped 2026-08-06 in both
`WaveLab.0.1` and `OnTheRoad.3`; the two copies are byte-identical.

## The layer split

Three layers, and which one a thing belongs to is decided by one question:
*does it turn with the metal?*

**Body — rotates. Cached per instance.**
The faceted crown, the dished centre, the cream indicator, and the seeded
scratches, dents and wear. All of it is painted or machined onto the part.
**Ambient shading only** — no directional light. A light baked in here would
spin with the knob, which is the artefact the whole split exists to prevent.
Rebuilt only on size or seed change; the seeded imperfection generation is
the expensive step and never runs per repaint.

**Environment — does not rotate. Cached once per size, shared.**
The skirt is a surface of revolution, so what it mirrors depends only on
*screen* azimuth and not at all on how far the knob has been turned. That
makes it a static per-pixel image. It is painted through apertures that DO
rotate — the skirt region and the bevel ring — so the room stays put while
the metal turns underneath it.

Per-pixel rather than a fan of cairo wedges: the fan banded visibly and
threw a starburst from its apex.

**Crown lighting — depends on angle only. Cached per angle bucket, shared.**
Only the crown is not a surface of revolution, so only the crown needs live
lighting: `KN_LOBES` glints positioned by the rotation and lit by a **fixed**
light, plus one soft reflection in the dish. Each lobe flares as it swings
through the reflection angle and goes dark as it leaves. **The glints sweep;
they do not spin.**

### Getting that wrong, twice

The first shipped version *looked* like the glare rotated, and it did — for
two reasons, both of which defeat the split even though the code was
structurally correct:

1. **The bevel ring was painted at full strength all the way round** (the
   environment, then a SCREEN pass on top). A ring that is bright
   everywhere has no anchored highlight; all you can see is its lobes
   turning. Fixed by painting the bevel with the *same* environment at the
   *same* strength as the skirt, so it is bright only where it faces the
   light.
2. **The glints were too broad.** `cos^5` is roughly 50° wide against a 60°
   lobe spacing, so several lobes lit at once and the whole set travelled
   together. Narrower than the spacing — `cos^22` — means one lobe is lit at
   a time and it is always the one nearest the light, so the bright spot
   stays put.

**The lesson: an anchored specular is not achieved by the layer split alone.
The highlight also has to be narrow relative to the facet spacing, and the
lit region has to be a minority of the ring.** Otherwise a correct
architecture still renders as a spinning glare.

The horizontal band across the dish (a modelled horizon reflection) was
removed on request.

### The actual bug: the aperture never turned

Reported twice as "the star is not turning". It was not, and it was not a
perception problem — `kn_crown_path` took no phase.

The body was rotating correctly all along, indicator and all. But **the
visible crown edge is not the body's dark bevel — it is the boundary of the
star-shaped hole in the light layer**, and the light layer is never rotated
as a whole, so its aperture has to be *built* at the current angle. It
wasn't. Result: a star pinned at one orientation with an indicator sweeping
across it.

`kn_crown_path` now takes `phase`. The body passes `0.0` (it is drawn
upright and turned by the blit); `kn_light_paint` passes `rot`.

Proved by A/B rather than by eye, because eyeballing had already passed it
twice: render the same knob at two values **30° apart — half a lobe period,
so lobes land where valleys were** — and diff the crown. Before the fix the
star is pixel-identical across that step and only the indicator moves; after,
the lobes visibly turn.

A phase measurement was tried first and was too weak to settle it: the
expected step is only −6° per 0.2 of travel (270° of sweep against a 60°
symmetry), which sat inside the detector's noise on a knob that is dark at
most azimuths. **When the expected signal is smaller than the measurement
noise, pick a different measurement** — half a period is unmissable.

### And a third way to look wrong: too shallow to read

Reported as "the star is not turning at all". It was turning; there was
nothing to see. Making the crown "slightly bigger" had raised the mean
radius `rm` without raising the lobe depth `ra`, flattening the swing from
**±17.5% to ±9.4%** of the mean. Below roughly ±12% a six-lobe crown is
close enough to a circle that it looks identical at every angle.

`ra` is now `0.115 R` against `rm = 0.655 R` — **±17.6%**. The rule is in a
comment above `kn_crown_path`: *enlarging rm without raising ra flattens the
star exactly this way.*

### Hover

The knob has **no hover state**. Its own travel is the feedback, and the
wash added nothing. Because it now renders identically hovered or not,
`hover_shows()` also suppresses the partial repaint that used to be
scheduled for every knob the pointer crossed — a row of eleven knobs no
longer costs eleven repaints to sweep past. Toggles, bat switches and number
boxes keep their hover feedback.

## Value → angle

`kn_angle(t, detents)` maps `t` in [0,1] onto ±135°, a **270° sweep**,
matching the skirt ticks the panel already draws. `detents == 0` is
continuous; `detents > 1` quantises travel to that many positions for a
stepped feel. Selectable per instance via the `KN_DETENT` table in
`wavelab_gui.c`, keyed by port. Nothing asks for detents yet.

Host automation and dragging both go through the same port value, so the
knob follows automation exactly as it follows the mouse. Double-click
numeric entry is untouched.

## Seed → imperfections

`kn_seed_for(idx)` hashes the control's own index, so a knob looks identical
in every session, no two share a wear pattern, and the same control looks
the same in both plugins. From that seed: tangential polish scratches (each
a bright lip and a dark trough), micro-dents (shadow crescent plus an
opposite highlight), and dulled matte patches where a thumb would ride.
They live in the **body**, so they turn with the metal; only their lighting
changes as they pass the light, which falls out of the split for free.

## Size

`KNOB_D` went 52 → **84**. Below about 80 px the crown and the wear are not
legible — at 52 the knob collapsed to a dark blob and the imperfection work
bought nothing. Everything below the knob row moved down to suit; the window
is now 1640 × 746.

## Cost — and the trap that was walked into first

The first working version drew the lighting as vectors, per knob, per frame:
**2.4 ms each, ~40 ms for a panel of seventeen.** That is precisely the
repaint storm this project has been bitten by before.

It was **fill rate, not path complexity**. Cutting the crown polygon from
512 segments to 48 changed nothing measurable, and enlarging the star made
it worse. The fix was to notice that the light layer depends only on the
angle — never on the seed — so one set of 96 buckets serves every knob.

| | |
|---|---|
| per repaint, 17 knobs at 84 px | **2.55 ms** (was 35.3) |
| per knob | 0.152 ms — cheaper than the old 52 px knob's 0.229 |
| one-off body build, 17 instances | ~170 ms, lazy, on first paint |
| light buckets | 96 × 84² × 4 = 2.7 MB, built lazily |

Measured minimum-of-N; the machine runs REAPER, so single readings are
noisy by a factor of four.

**Idle repaint count is zero.** With the window settled and no events, 240
`ui_idle` calls produce `idle 0 | full 0 | blit 0`. There is no timer, no
continuous animation, and no idle repaint; the hover glint fires on
enter/leave. The widget is UI-thread only and reads nothing but the port
value the panel already holds.
