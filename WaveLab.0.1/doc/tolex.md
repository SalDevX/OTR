# Tolex coverings

Three photographic coverings ship in `skin/`. The pilot lamp cycles them.

| file | source swatch | scale | look |
|---|---|---|---|
| `skin/tolex_cream.png` | `tokex_cream.webp` (500×500) | 0.5 | cream basketweave |
| `skin/tolex_white.png` | `tolex_white.webp` (500×469) | 0.5 | white crackle |
| `skin/tolex_blue.png`  | `tolex_purple-blue.webp` (250×250) | 1.0 | purple-blue leather |

Regenerate with `./mktolex.py <dir-with-swatches> skin/`. The seed is fixed, so
the output is reproducible — rerunning does not reshuffle the grain.

**Scale** is applied to the swatch before stamping, so it sets how large the
grain reads against the knobs. Cream and white were photographed closer than
the blue one and came out about twice the size they should be, so both are
halved; blue is used as shot. Change the number in `SRC` and rerun — it is the
one knob here worth having.

## Why they are wallpapers and not tiles

Each is generated at **exactly the window size, 1672×726**, and painted 1:1.
Nothing repeats inside the window at all. `CAIRO_EXTEND_REPEAT` is left on the
pattern only as an honest fallback if the window is ever taller than the
wallpaper.

## How the repetition is broken

The eye finds a tiled texture by two different tells, and they need different
cures. Doing only one of them is why a straight tile still reads as tiled.

**1. The swatch's own lighting.** Every photographed swatch is lit slightly
unevenly. Tiling lays that gradient down on a grid, and *the grid is what you
see* — long before any grain repeats. This was visible in `tokex_cream.webp`,
which falls off noticeably toward one corner.

Cure: divide the swatch by a heavy Gaussian blur of itself. The blur radius is
a quarter of the tile — big enough to be "lighting", small enough to leave the
weave alone. What survives is grain; what is thrown away is lighting we did not
want.

**2. Distinctive features recurring at a fixed pitch.** A blob or a scratch
landing every N pixels.

Cure: stamp the flattened swatch at overlapping positions (62% step, so every
pixel is covered several times), each jittered by up to a sixth of the step and
each under a random one of the **8 square symmetries**, blended with a cosine
feather so no stamp has an edge to line up with another's.

Then a fresh low-frequency field — a handful of broad Gaussian blobs, ±5.5% —
is multiplied over the whole wallpaper, so the covering still looks *lit*
rather than flat. Lit once, across the full width, with nothing to repeat.

Overlap-averaging softens contrast, so the last step rescales the spread back
toward the flattened source's own standard deviation.

## Costs

The three PNGs total about 5.9 MB, which dominates the bundle. That is inherent:
photographic grain does not compress, and 1672×726 RGB is 3.6 MB raw before
compression. They are decoded **once** at instantiate into image surfaces and
composited into the cached background, so nothing here is on the per-frame path.
