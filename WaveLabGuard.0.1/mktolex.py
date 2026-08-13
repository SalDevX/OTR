#!/usr/bin/env python3
"""Build non-repeating tolex wallpapers from small source swatches.

The eye finds a tiled texture by two tells, and they need different cures:

  1. The SOURCE'S OWN large-scale shading. Every photographed swatch is lit
     slightly unevenly, so tiling it lays that gradient down on a grid and the
     grid is what you see -- long before you notice any grain repeating.
     Cure: divide the source by a heavy blur of itself. That leaves the grain
     and throws away the lighting, which we did not want anyway.

  2. Distinctive FEATURES recurring at a fixed pitch.
     Cure: stamp the flattened swatch at overlapping, jittered positions, each
     under a random one of the 8 square symmetries, blended with a cosine
     feather so no stamp has an edge.

Then a fresh low-frequency field is multiplied back over the whole wallpaper,
so the covering still looks lit rather than flat -- but lit ONCE, across the
full width, with nothing to repeat.

Output is exactly WIN_W x WIN_H_ONLY, so the GUI paints it 1:1 and no tiling
happens at run time at all.
"""
import numpy as np
from PIL import Image, ImageFilter
import sys, pathlib

WIN_W, WIN_H = 1672, 726
SEED = 0x7A1E5            # fixed: the wallpaper must be reproducible

# (source, output, scale). Scale is applied to the SWATCH before stamping, so
# it sets how large the grain reads on the panel: 0.5 halves the feature size.
# The cream and white swatches were photographed closer than the blue one and
# their weave came out about twice the size it should be against the knobs.
SRC = [
    ("tokex_cream.webp",       "tolex_cream.png", 0.5),
    ("tolex_white.webp",       "tolex_white.png", 0.5),
    ("tolex_purple-blue.webp", "tolex_blue.png",  1.0),
]


def flatten(img):
    """Divide out the swatch's own lighting, keeping the grain."""
    a = np.asarray(img.convert("RGB"), dtype=np.float64)
    # blur radius ~ a quarter of the tile: big enough to be 'lighting',
    # small enough to leave the weave alone
    r = max(img.size) / 4.0
    lo = np.asarray(img.convert("RGB").filter(ImageFilter.GaussianBlur(r)),
                    dtype=np.float64)
    mean = a.reshape(-1, 3).mean(axis=0)
    flat = a / np.maximum(lo, 1.0) * mean
    return np.clip(flat, 0, 255)


def feather(h, w, fx, fy):
    """Cosine ramp in from all four edges, 1.0 in the middle."""
    wx = np.ones(w)
    if fx > 0:
        r = 0.5 - 0.5 * np.cos(np.linspace(0, np.pi, fx))
        wx[:fx] = r
        wx[-fx:] = r[::-1]
    wy = np.ones(h)
    if fy > 0:
        r = 0.5 - 0.5 * np.cos(np.linspace(0, np.pi, fy))
        wy[:fy] = r
        wy[-fy:] = r[::-1]
    return np.outer(wy, wx)[:, :, None]


def symmetry(t, k):
    """One of the 8 square symmetries."""
    if k & 4:
        t = t[:, ::-1]
    return np.rot90(t, k & 3)


def lowfreq(rng, h, w, blobs=14, amp=0.055):
    """A smooth field around 1.0 -- new lighting for the whole wall."""
    f = np.zeros((h, w))
    yy, xx = np.mgrid[0:h, 0:w]
    for _ in range(blobs):
        cx, cy = rng.uniform(-0.1, 1.1) * w, rng.uniform(-0.1, 1.1) * h
        s = rng.uniform(0.25, 0.7) * max(h, w)
        f += rng.uniform(-1, 1) * np.exp(-(((xx - cx) ** 2 + (yy - cy) ** 2) /
                                           (2 * s * s)))
    f /= max(np.abs(f).max(), 1e-9)
    return (1.0 + amp * f)[:, :, None]


def build(src_path, out_path, rng, scale=1.0):
    im = Image.open(src_path).convert("RGB")
    if scale != 1.0:
        # LANCZOS: the grain is the whole point, so the resample has to keep
        # its edges rather than average them into mush
        im = im.resize((max(8, round(im.width * scale)),
                        max(8, round(im.height * scale))), Image.LANCZOS)
    tile = flatten(im)
    th, tw = tile.shape[:2]

    # overlap by a third, so every point is covered by several stamps and no
    # stamp boundary can line up with another
    step_x, step_y = int(tw * 0.62), int(th * 0.62)
    fx, fy = int(tw * 0.30), int(th * 0.30)

    acc = np.zeros((WIN_H + th * 2, WIN_W + tw * 2, 3))
    wsum = np.zeros((WIN_H + th * 2, WIN_W + tw * 2, 1))
    msk = feather(th, tw, fx, fy)

    y = 0
    while y < WIN_H + th:
        x = 0
        while x < WIN_W + tw:
            t = symmetry(tile, rng.integers(0, 8))
            # square symmetries of a non-square tile change its shape
            hh, ww = t.shape[:2]
            m = feather(hh, ww, min(fx, ww // 3), min(fy, hh // 3))
            jx = x + int(rng.integers(-step_x // 6, step_x // 6 + 1))
            jy = y + int(rng.integers(-step_y // 6, step_y // 6 + 1))
            jx = max(0, min(jx, acc.shape[1] - ww))
            jy = max(0, min(jy, acc.shape[0] - hh))
            acc[jy:jy + hh, jx:jx + ww] += t * m
            wsum[jy:jy + hh, jx:jx + ww] += m
            x += step_x
        y += step_y

    out = acc / np.maximum(wsum, 1e-6)
    out = out[th:th + WIN_H, tw:tw + WIN_W]

    out = out * lowfreq(rng, WIN_H, WIN_W)

    # the stamping averages several samples per pixel, which softens contrast;
    # push it back toward the source's own spread
    src_std = tile.std()
    cur_std = out.std()
    if cur_std > 1e-6:
        mean = out.reshape(-1, 3).mean(axis=0)
        out = mean + (out - mean) * (src_std / cur_std) * 0.92

    out = np.clip(out, 0, 255).astype(np.uint8)
    Image.fromarray(out).save(out_path)
    return out


if __name__ == "__main__":
    base = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else ".")
    dst = pathlib.Path(sys.argv[2] if len(sys.argv) > 2 else ".")
    rng = np.random.default_rng(SEED)
    for s, o, sc in SRC:
        a = build(base / s, dst / o, rng, sc)
        print(f"{o:20} {a.shape[1]}x{a.shape[0]}  scale {sc:g}  "
              f"mean {a.reshape(-1,3).mean(axis=0).round(1)}  std {a.std():.1f}")
