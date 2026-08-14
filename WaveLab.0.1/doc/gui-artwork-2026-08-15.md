# The panel became artwork — 2026-08-15

**The cabinet is now a photograph the user authored, the amp facing with it,
and both change together as a finish.** Window 1720×774. DSP untouched
throughout: 143872 samples, 0 differing, at every step.

---

## 1. The number that mattered

Everything hinged on one choice, and getting it wrong cost most of the night:

```
scale = OUR PANEL WIDTH / THEIR PANEL WIDTH = 1588 / 1071 = 1.48273
```

Fit the frame by its **opening height** instead and it stretches: the side
margins come out wider than the top and bottom, which is the opposite of the
artwork and instantly visible to whoever drew it. Fitting by width lands every
margin within a pixel:

```
              artwork   built    delta
left            44       44.5    +0.5
right           45       45.2    +0.2
top             48       47.9    -0.1
bottom          48       47.9    -0.1
gap             69       69.5    +0.5
amp panel  131 x 1071   130.8 x 1070.3
cab panel  226 x 1072   225.9 x 1071.0
```

Fitting by width **forces** `GP_H 196 → 194` and `CB_H 350 → 335`, with the
gap `96 → 103`. Those were the changes I spent hours avoiding — trying to keep
our heights and move the frame instead — and every workaround broke something
else. The reference had said so from the first file.

## 2. The geometry, for whoever changes it next

```
FRM 66   sides        (44 × 1.48273 = 65.2)
FRY 71   top/bottom   (48 × 1.48273 = 71.2)
CDY = FRY - 42        shift applied to the ten absolute y roots
```

Horizontal was free: `CDX = FRM - 26` and `WIN_W = 1640 + 2·CDX` already
existed, so `FRM 66` gave 1720 and every control repositioned itself.
**Vertical was not** — ten constants were absolute and had to be shifted
together: `GP_Y KNOB_Y MODE_Y TAB_Y CP_Y ROW_Y0 SC_CTL_Y SC_Y CB_Y MET_Y`.
Everything inside the plates derives from `CB_Y`, `KNOB_Y` or `GP_Y`, so those
follow on their own.

Two placements were absolute and were missed the first time:

- `badge()` at a literal `y=252`, which sat 14px clear when the panel ended at
  238 and landed **on** it once the panel moved down.
- `hint_x = 58.0`, 16px inside a 42px margin, which put the hint out on the
  cabinet frame once the margin grew.

Both are tied to `GP_X`/`GP_Y` now. `KNOB_Y 68` being absolute rather than
derived from `GP_Y 42` is what made the knob labels vanish on the first
attempt — the knobs ended up above the panel top.

## 3. What the artwork owns now

`skin/cabinet.png` (+ `_black`, `_blue`) carries the covering, the wrapped
corners and the shading around both openings. Consequences:

- `enclosure_frame()` and the procedural covering are bypassed entirely.
- **Both plates stopped drawing their own drop shadow.** `rrect(x+2, y+3, …)`
  at α0.30 was correct against flat covering; against artwork that already
  shades each opening it landed as a hard 2px/3px line down the right edge and
  along the bottom, and the plates read as pasted on rather than seated in.

`skin/panel_{green,red,blue,purple}.png` are the amp facing, authored at
exactly `GP_W × GP_H` (1588×194, 3176×388 at 2×) so they land 1:1 and are
never resampled at 100%.

A **finish is a cabinet and a facing together** — black goes with red, cobalt
with blue, cream with the TS-808 green. Choosing them separately would only
offer combinations nobody drew. The jewel cycles the finish.

Everything falls back to what shipped before when an asset is missing.

## 4. Colour that follows the finish

Four tables, each tuned for **where it is drawn** rather than sharing one value:

| | |
|---|---|
| `cab_ink()` | text on the CABINET. Fixed dark grey was right on cream and invisible on black |
| `THEME_ACCENT` | selected voicing button. Sampled from the artwork but brought to a common weight — the red facing is `rgb(227,5,5)` at its centre and a button that bright reads as a warning light |
| `THEME_SEG` | selected CAB/MIC segment, brighter: it sits on the dark cab plate |
| `THEME_TRACE` | the response curve, brighter still: one pixel wide on that same plate |
| `THEME_CAB_GROUND` | the cab plate, tinted but close to neutral — it carries the room, the curve and nine controls |

`theme_of()` takes the index, not the `UI*`: the tables are defined with the
skin enum, well before the struct exists.

## 5. Layout

The OnTheRoad plate is gone — the cabinet artwork carries the name on the
finishes that want it, and our chrome plate was sitting directly on the
printed lettering. `badge()` is kept and marked unused: it is the only
chrome-bezel-with-inset-panel in the file.

VOICING moved hard left into the freed space; PRESETS to the right, held 90px
off the edge. The printed brand ends up centred between them.

The right-hand knob column had been **flush with the cab panel's edge, 0px
clear**, since long before this work. `CB_RMARGIN 32` restores the 2.99% the
reference leaves.

## 6. How this went wrong, three times

Worth reading before trusting any check written here.

**I substituted a measurement for looking, and the measurement flattered me.**

1. Compositing the panel into the red guide boxes, I counted "red pixels" as
   `r>180 && g<70 && b<70` — saturated red. What was actually there was red
   bleeding through the plates' antialiased edges at about `(156,85,78)`. The
   check reported **2**; the real count was **~9,400**, and the user saw the
   line immediately in a screenshot.
2. The fix — painting the guides out with tolex — sampled its patch at
   `(300,4)` with a height of 60, reaching y=64 when container 1 starts at
   y=48. It tiled red-contaminated tolex over the containers and **doubled**
   the artefact. Found by finally cropping the edge and looking.
3. Painting the guides out at all destroyed the gradients: measured, the ramp
   into each opening went from **211 contrast to 20.7**. The whole reason the
   artwork existed. The user reported it as "your gradients are flat" in
   seconds.

The geometry measurements were sound and did real work — the scale, the
offsets, the margins are all right. They were being used as a **substitute**
for inspection rather than a supplement to it. Every visual fault this session
was caught by the user's eye, never by my checks.

The one check that did work was the user's: painting the containers bright red
so any misalignment showed as a colour that could not belong. A test somebody
else can verify beats a number only I can see.

## 7. Working with the artwork

- Read the **SVG**, not a raster export. The rects carry exact geometry;
  measuring pixels adds antialiasing and the guide-vs-panel confusion that
  produced three different numbers for the same panel (1073×132, 1070.75×129.61,
  1071×131).
- Resolve the transform chain — Inkscape nests `translate`/`matrix`/`skewY`.
- Ask for the artwork **without** the guide rects. They sit on top of the
  gradients in the layer stack and cannot be removed from a flattened PNG
  without destroying what is underneath.
- Watch for **non-breaking spaces** in filenames (U+00A0). Several arrived that
  way and were invisible to every tool while plainly listed by `ls`.
- Files arrived misnamed: `panel_black_*` was red; two files with the same stem
  and size were green and cobalt, told apart only by mean colour. Pair by
  sampling, not by name.

## 8. Still open

1. `panel_purple` is installed but unreachable — no purple cabinet to pair it
   with. A fourth finish is a two-line change.
2. Button design and placement for voicing and banks is the user's next pass.
3. macOS has not been rebuilt against any of this; `build-au.sh` needs
   `cabinet*.png` and `panel_*.png` in the bundle's skin copy.
4. `skin/` now holds ~45MB of working files that were committed with the
   assets — two leopard JPEGs, `tolex_turtle.svg` (17MB), `tolex_velvet.svg`
   (8MB), `amp-design-artwork.svg` (17MB). Probably should not be in git.
