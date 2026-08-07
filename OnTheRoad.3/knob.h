/* knob.h -- procedural photoreal knob widget for the Xlib+cairo panel.
 *
 * Rendered, never blitted from an asset: it scales, rotates, and each
 * instance is individually worn from its own seed.
 *
 * ---- the layer split, which is the whole design ----------------------
 *
 * BODY (rotates). The faceted crown, the dished centre, the cream
 * indicator, and the seeded kn_scratches, kn_dents and kn_wear. All of it is
 * painted or machined onto the metal, so it turns with the metal.
 * Ambient shading only -- no directional light -- because a light baked in
 * here would spin with the part, which is exactly the artefact this split
 * exists to avoid. Cached per instance; rebuilt only on size or seed
 * change, never per repaint.
 *
 * ENVIRONMENT (does not rotate). The skirt is a surface of revolution, so
 * what it mirrors depends only on SCREEN azimuth and not at all on how far
 * the knob has been turned. That makes it a static per-pixel image, cached
 * once and shared by every knob of the same size. It is painted through
 * apertures that DO rotate -- the skirt region and the bevel ring -- so the
 * room stays put while the metal turns underneath it.
 *
 * Per-pixel rather than a fan of cairo wedges: the fan banded visibly and
 * threw a starburst from its apex.
 *
 * PER FRAME. Only the crown is not a surface of revolution, so only the
 * crown needs live lighting: KN_LOBES glints, positioned by the rotation
 * and lit by a FIXED light, plus two gradients in the dish. Each lobe
 * flares as it swings through the reflection angle and goes dark as it
 * leaves. The glints sweep; they do not spin.
 *
 * Nothing here touches the audio thread, allocates per frame, or repaints
 * on a timer.
 */
#ifndef OTR_KNOB_H
#define OTR_KNOB_H

#include <cairo/cairo.h>
#include <math.h>
#include <stdint.h>
#include <stddef.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Light directions, fixed in SCREEN space. Angle convention throughout:
   0 is up, positive clockwise -- the same convention kn_crown_path uses. */
#define KEY_A  (-0.80)      /* key, upper left  */
#define FIL_A  ( 2.35)      /* fill, lower right */

/* Mechanical sweep. 270 degrees, matching the skirt ticks the panel
   already draws at -135..+135. */
#define KN_SWEEP_DEG 270.0

/* ---- deterministic per-instance noise ------------------------------
 * xorshift32. The imperfections must be identical frame to frame or they
 * shimmer, so every draw re-seeds from the instance seed rather than
 * carrying state. */
typedef struct { uint32_t s; } KnRng;
static void  kn_rng_seed(KnRng* r, uint32_t s) { r->s = s ? s : 0x9E3779B9u; }
static uint32_t kn_rng_u32(KnRng* r)
{ r->s ^= r->s << 13; r->s ^= r->s >> 17; r->s ^= r->s << 5; return r->s; }
static double kn_rng_d(KnRng* r) { return (kn_rng_u32(r) >> 8) * (1.0 / 16777216.0); }
static double kn_rng_r(KnRng* r, double a, double b) { return a + (b - a) * kn_rng_d(r); }

/* ---- the faceted crown --------------------------------------------
 * r(t) = rm + ra*cos(N t).  ra is the LOBE DEPTH and it is the whole reason
 * the shape reads as turning: at ra/rm below about 0.12 the crown is close
 * enough to a circle that it looks identical at every angle, and the knob
 * appears not to rotate at all even though it is. Enlarging rm without
 * raising ra flattens it exactly that way -- do not do it.
 *
 * Six lobes with rounded tips and valleys that
 * cut inward, which is the shape in the reference. Sampled rather than
 * fitted with curves: at the supersampled size the polygon is already
 * below a pixel.
 *
 * `phase` is not optional. The BODY is drawn upright and turned by the blit,
 * so it passes 0. The LIGHT layer is never rotated as a whole, so its
 * apertures have to be built AT the current angle -- and because the visible
 * crown edge is the boundary of the light layer's star-shaped hole, not the
 * dark bevel underneath it, omitting this pins the star while the indicator
 * still turns. That shipped twice before it was measured. */
#define KN_LOBES 6
static void kn_crown_path(cairo_t* cr, double cx, double cy,
                       double rm, double ra, int lobes, double phase)
{
    /* Step count follows the size. 512 was chosen for the 1200 px review
       render; at panel size it is far below a pixel, and cairo_clip() cost
       scales with path complexity -- four clips per knob per frame at 512
       segments was most of a 2.3 ms repaint. */
    int STEPS = (int)(rm * 0.9);
    if (STEPS < 48) STEPS = 48; else if (STEPS > 512) STEPS = 512;
    for (int i = 0; i <= STEPS; i++) {
        const double t = 2.0 * M_PI * i / STEPS;
        const double rr = rm + ra * cos(lobes * (t - phase));
        const double x = cx + rr * sin(t), y = cy - rr * cos(t);
        if (i == 0) cairo_move_to(cr, x, y); else cairo_line_to(cr, x, y);
    }
    cairo_close_path(cr);
}
/* ---- imperfections, all seeded, all part of the metal ---------------- */

/* Thin, mostly-tangential polish kn_scratches on the skirt. Drawn as short
   arcs rather than straight lines because a scratch on a turned part
   follows the lathe, not the screen. */
static void kn_scratches(cairo_t* cr, KnRng* rg, double cx, double cy,
                      double r_in, double r_out, int n, double S)
{
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    for (int i = 0; i < n; i++) {
        const double rr  = kn_rng_r(rg, r_in, r_out);
        const double a0  = kn_rng_r(rg, 0, 2 * M_PI);
        const double len = kn_rng_r(rg, 0.10, 0.80);          /* radians */
        const double w   = kn_rng_r(rg, 0.0016, 0.0055) * S;
        const int    dark = kn_rng_d(rg) < 0.42;
        /* a scratch is a groove: bright on one lip, dark in the trough */
        cairo_set_line_width(cr, w);
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, rr, a0, a0 + len);
        if (dark) cairo_set_source_rgba(cr, 0.02, 0.03, 0.04, kn_rng_r(rg, 0.18, 0.46));
        else      cairo_set_source_rgba(cr, 1.00, 0.99, 0.95, kn_rng_r(rg, 0.16, 0.46));
        cairo_stroke(cr);
        if (!dark) {                                   /* the shadow lip */
            cairo_set_line_width(cr, w * 0.8);
            cairo_new_path(cr);
            cairo_arc(cr, cx, cy, rr + w * 0.9, a0, a0 + len);
            cairo_set_source_rgba(cr, 0, 0, 0, 0.14);
            cairo_stroke(cr);
        }
    }
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
}

/* Micro-kn_dents: each is a shadow crescent with a bright lip opposite, so it
   reads as a dimple rather than a dot. */
static void kn_dents(cairo_t* cr, KnRng* rg, double cx, double cy,
                  double r_in, double r_out, int n, double S)
{
    for (int i = 0; i < n; i++) {
        const double rr = kn_rng_r(rg, r_in, r_out);
        const double a  = kn_rng_r(rg, 0, 2 * M_PI);
        const double d  = kn_rng_r(rg, 0.006, 0.020) * S;
        const double x  = cx + rr * sin(a), y = cy - rr * cos(a);
        cairo_pattern_t* g =
            cairo_pattern_create_radial(x - d * 0.3, y - d * 0.3, 0, x, y, d);
        cairo_pattern_add_color_stop_rgba(g, 0.0, 0, 0, 0, kn_rng_r(rg, 0.18, 0.40));
        cairo_pattern_add_color_stop_rgba(g, 1.0, 0, 0, 0, 0.0);
        cairo_arc(cr, x, y, d, 0, 2 * M_PI);
        cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);

        cairo_arc(cr, x + d * 0.35, y + d * 0.35, d * 0.34, 0, 2 * M_PI);
        cairo_set_source_rgba(cr, 1, 1, 0.97, kn_rng_r(rg, 0.12, 0.30));
        cairo_fill(cr);
    }
}

/* Worn patches where the mirror finish has gone matte. Concentrated where a
   thumb rides, i.e. on the skirt, not in the dish. */
static void kn_wear(cairo_t* cr, KnRng* rg, double cx, double cy,
                 double r_in, double r_out, int n)
{
    for (int i = 0; i < n; i++) {
        const double rr = kn_rng_r(rg, r_in, r_out);
        const double a  = kn_rng_r(rg, 0, 2 * M_PI);
        const double d  = kn_rng_r(rg, 0.10, 0.26) * (r_out - r_in) * 4.0;
        const double x  = cx + rr * sin(a), y = cy - rr * cos(a);
        cairo_pattern_t* g = cairo_pattern_create_radial(x, y, 0, x, y, d);
        cairo_pattern_add_color_stop_rgba(g, 0.0, 0.62, 0.63, 0.60, kn_rng_r(rg, 0.05, 0.13));
        cairo_pattern_add_color_stop_rgba(g, 1.0, 0.62, 0.63, 0.60, 0.0);
        cairo_arc(cr, x, y, d, 0, 2 * M_PI);
        cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
    }
}

/* ---- the body ------------------------------------------------------
 * Drawn into a square surface of side S, centred, pointing UP. The caller
 * rotates it. Nothing directional-from-a-fixed-light belongs here except
 * the form shading that is genuinely part of the part's geometry. */
static void kn_body_paint(cairo_t* cr, double S, uint32_t seed)
{
    const double c = S / 2.0, R = S / 2.0 - S * 0.012;
    KnRng rg; kn_rng_seed(&rg, seed);

    /* --- skirt ------------------------------------------------------ */
    cairo_pattern_t* g = cairo_pattern_create_radial(c, c, R * 0.30, c, c, R);
    cairo_pattern_add_color_stop_rgb(g, 0.00, 0.072, 0.074, 0.078);
    cairo_pattern_add_color_stop_rgb(g, 0.72, 0.062, 0.064, 0.068);
    cairo_pattern_add_color_stop_rgb(g, 0.93, 0.045, 0.047, 0.050);
    cairo_pattern_add_color_stop_rgb(g, 1.00, 0.028, 0.029, 0.032);
    cairo_arc(cr, c, c, R, 0, 2 * M_PI);
    cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);

    /* turned finish: very faint concentric rings from the lathe */
    cairo_save(cr);
    cairo_arc(cr, c, c, R, 0, 2 * M_PI); cairo_clip(cr);
    for (double rr = R * 0.20; rr < R; rr += S * 0.013) {
        cairo_set_line_width(cr, S * 0.0022);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.020);
        cairo_arc(cr, c, c, rr, 0, 2 * M_PI); cairo_stroke(cr);
    }
    cairo_restore(cr);

    /* --- seeded imperfections on the skirt -------------------------- */
    cairo_save(cr);
    cairo_arc(cr, c, c, R * 0.995, 0, 2 * M_PI); cairo_clip(cr);
    kn_wear     (cr, &rg, c, c, R * 0.58, R * 0.95, 4);
    kn_scratches(cr, &rg, c, c, R * 0.52, R * 0.97, 22, S);
    kn_dents    (cr, &rg, c, c, R * 0.58, R * 0.94, 9,  S);
    cairo_restore(cr);

    /* --- outer edge: the rolled lip of the pressing ------------------ */
    cairo_set_line_width(cr, S * 0.013);
    cairo_set_source_rgba(cr, 1, 1, 0.98, 0.16);
    cairo_arc(cr, c, c, R - S * 0.010, 0, 2 * M_PI); cairo_stroke(cr);
    cairo_set_line_width(cr, S * 0.008);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
    cairo_arc(cr, c, c, R - S * 0.001, 0, 2 * M_PI); cairo_stroke(cr);

    /* --- the faceted crown ------------------------------------------ */
    const double rm = R * 0.655, ra = R * 0.115, bw = S * 0.013;

    /* bevel ridge: a slightly larger crown filled bright, then the dish
       drawn back over it, leaving a band that catches light all round */
    g = cairo_pattern_create_radial(c, c, rm * 0.55, c, c, rm + bw);
    cairo_pattern_add_color_stop_rgb(g, 0.00, 0.105, 0.108, 0.112);
    cairo_pattern_add_color_stop_rgb(g, 0.80, 0.120, 0.123, 0.128);
    cairo_pattern_add_color_stop_rgb(g, 1.00, 0.062, 0.064, 0.068);
    kn_crown_path(cr, c, c, rm + bw, ra, KN_LOBES, 0.0);
    cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);

    /* contact shadow the crown casts onto the skirt -- ambient occlusion,
       so it is part of the part and turns with it */
    cairo_set_line_width(cr, S * 0.030);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.30);
    kn_crown_path(cr, c, c, rm + bw + S * 0.016, ra, KN_LOBES, 0.0); cairo_stroke(cr);

    /* a dark seam right at the foot of the ridge, as in the reference */
    cairo_set_line_width(cr, S * 0.007);
    cairo_set_source_rgba(cr, 0.02, 0.06, 0.06, 0.55);
    kn_crown_path(cr, c, c, rm + bw, ra, KN_LOBES, 0.0); cairo_stroke(cr);

    /* --- dished centre ---------------------------------------------- */
    kn_crown_path(cr, c, c, rm - bw, ra, KN_LOBES, 0.0);
    cairo_save(cr);
    cairo_clip_preserve(cr);
    g = cairo_pattern_create_radial(c - rm * 0.25, c - rm * 0.35, rm * 0.05,
                                    c, c, rm * 1.15);
    cairo_pattern_add_color_stop_rgb(g, 0.00, 0.15, 0.15, 0.16);
    cairo_pattern_add_color_stop_rgb(g, 0.45, 0.055, 0.058, 0.062);
    cairo_pattern_add_color_stop_rgb(g, 1.00, 0.015, 0.020, 0.022);
    cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);

    /* the dish is a mirror, so it carries colour bounced off the room --
       kept as slow, low-contrast blobs; the sharp reflection is stage 2 */
    for (int i = 0; i < 5; i++) {
        const double a = kn_rng_r(&rg, 0, 2 * M_PI), rr = kn_rng_r(&rg, 0, rm * 0.7);
        const double x = c + rr * sin(a), y = c - rr * cos(a);
        const double d = kn_rng_r(&rg, 0.25, 0.55) * rm;
        static const double tint[5][3] = {
            {0.42,0.30,0.18},{0.16,0.26,0.22},{0.30,0.26,0.22},
            {0.10,0.20,0.20},{0.36,0.28,0.20} };
        cairo_pattern_t* b = cairo_pattern_create_radial(x, y, 0, x, y, d);
        cairo_pattern_add_color_stop_rgba(b, 0.0, tint[i][0], tint[i][1], tint[i][2],
                                          kn_rng_r(&rg, 0.30, 0.55));
        cairo_pattern_add_color_stop_rgba(b, 1.0, tint[i][0], tint[i][1], tint[i][2], 0.0);
        cairo_arc(cr, x, y, d, 0, 2 * M_PI);
        cairo_set_source(cr, b); cairo_fill(cr); cairo_pattern_destroy(b);
    }
    /* a few kn_scratches live in the dish too, but finer */
    kn_scratches(cr, &rg, c, c, rm * 0.2, rm * 0.85, 5, S * 0.6);
    cairo_restore(cr);

    /* inner shadow where the dish meets the ridge */
    cairo_set_line_width(cr, S * 0.020);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.40);
    kn_crown_path(cr, c, c, rm - bw, ra, KN_LOBES, 0.0); cairo_stroke(cr);

    /* --- indicator ---------------------------------------------------
     * Two cream marks, as on the reference: the long one inside the dish
     * and a short witness mark out on the skirt, both on the same radius. */
    const double iw = S * 0.038;
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(cr, iw);

    cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
    cairo_move_to(cr, c + iw * 0.10, c - rm * 0.66 + iw * 0.10);
    cairo_line_to(cr, c + iw * 0.10, c - rm * 0.06 + iw * 0.10);
    cairo_stroke(cr);
    cairo_set_source_rgb(cr, 0.955, 0.945, 0.885);
    cairo_move_to(cr, c, c - rm * 0.66);
    cairo_line_to(cr, c, c - rm * 0.06);
    cairo_stroke(cr);

    cairo_set_line_width(cr, iw * 0.85);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.40);
    cairo_move_to(cr, c + iw * 0.08, c - R * 0.905 + iw * 0.08);
    cairo_line_to(cr, c + iw * 0.08, c - R * 0.775 + iw * 0.08);
    cairo_stroke(cr);
    cairo_set_source_rgb(cr, 0.945, 0.935, 0.875);
    cairo_move_to(cr, c, c - R * 0.905);
    cairo_line_to(cr, c, c - R * 0.775);
    cairo_stroke(cr);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
}


/* ---- screen-anchored specular ---------------------------------------
 *
 * This layer does NOT rotate. The lights live at fixed screen positions and
 * the metal turns underneath them, which is what real polished facets do:
 * a lobe flares as it swings through the reflection angle and goes dark as
 * it leaves. Rotating the highlights with the body is the mistake this
 * whole split exists to avoid.
 *
 * Angles use kn_crown_path's convention: t = 0 is up, +t clockwise.
 * `rot` is the body's current rotation, and it enters ONLY through the
 * facet positions -- never through the light directions.
 */
#define KEY_A  (-0.80)      /* key light, upper left  */

static double kn_wrap_pi(double a)
{ while (a >  M_PI) a -= 2 * M_PI; while (a < -M_PI) a += 2 * M_PI; return a; }


/* Brightness of the room reflected at screen azimuth phi (0 = up,
   +clockwise). Two bright sources with a hard horizon between them: that
   step is what makes chrome read as a mirror rather than as grey plastic. */
static double kn_env(double phi)
{
    const double d = kn_wrap_pi(phi - KEY_A);
    /* A black knob. Dark polished metal is DARK almost everywhere and only
       flares where it happens to mirror a source -- so the lights are
       narrow arcs on a near-black field, not a wash over the whole disc.
       Widening these is what made the first attempt read as grey plastic. */
    double v = 0.008;
    v += 0.90 * pow(fmax(0.0, cos(d)), 7.0);                      /* key window */
    v += 0.16 * pow(fmax(0.0, cos(kn_wrap_pi(d - 3.00))), 9.0);   /* far wall   */
    v += 0.55 * pow(fmax(0.0, cos(kn_wrap_pi(d - 1.30))), 22.0);  /* ceiling    */
    v += 0.22 * pow(fmax(0.0, cos(kn_wrap_pi(d + 1.15))), 26.0);  /* a second edge */
    /* The horizon. A mirror does not fade from sky to ground, it CUTS, and
       that hard step is most of what separates chrome from grey plastic --
       so the sigmoid is deliberately steep and the floor genuinely dark. */
    const double h = 1.0 / (1.0 + exp(-(fabs(d) - 1.85) * 18.0));
    v *= 1.0 - 0.96 * h;
    v += 0.045 * pow(fmax(0.0, cos(kn_wrap_pi(d - M_PI))), 3.0);  /* faint bounce */
    return v > 1.0 ? 1.0 : v;
}

/* The skirt is a surface of revolution, so what it mirrors depends only on
 * screen azimuth -- NOT on how far the knob has been turned. That makes the
 * whole annulus outside the crown's maximum reach a static image, rendered
 * per-pixel once and cached. Per-pixel because a fan of cairo wedges bands
 * badly and throws a starburst from the apex.
 *
 * Only the crown is not a surface of revolution, so only the crown needs
 * per-frame lighting: seven glints, positioned by the rotation and lit by a
 * fixed light. That is the whole per-repaint cost. */
static cairo_surface_t* kn_env_surface(int S)
{
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, S, S);
    cairo_surface_flush(s);
    unsigned char* data = cairo_image_surface_get_data(s);
    const int stride = cairo_image_surface_get_stride(s);
    const double c = S / 2.0, R = S / 2.0 - S * 0.012;
    /* the crown radii are not needed here: the environment is sampled by
       screen azimuth alone, which is exactly why it can be cached */

    for (int y = 0; y < S; y++) {
        uint32_t* row = (uint32_t*)(data + (size_t)y * stride);
        for (int x = 0; x < S; x++) {
            const double dx = x + 0.5 - c, dy = y + 0.5 - c;
            const double r = sqrt(dx * dx + dy * dy);
            if (r > R) { row[x] = 0; continue; }
            const double phi = atan2(dx, -dy);          /* 0 = up, +clockwise */
            const double e = kn_env(phi);
            const double u = r / R;
            /* grazing angles at the rim mirror more, and the rolled lip
               throws a bright line just inside the edge */
            double v = e * (0.22 + 0.85 * u);
            v += 0.50 * exp(-pow((u - 0.955) / 0.030, 2.0)) * e;

            if (v <= 0.0) { row[x] = 0; continue; }
            if (v > 1.0) v = 1.0;
            const double aa = (r > R - 1.2) ? (R - r) / 1.2 : 1.0;
            const uint32_t A = (uint32_t)(255.0 * v * (aa < 0 ? 0 : aa) + 0.5);
            const uint32_t Rc = (uint32_t)(255 * 1.00 + 0.5) * A / 255;
            const uint32_t Gc = (uint32_t)(255 * 0.99 + 0.5) * A / 255;
            const uint32_t Bc = (uint32_t)(255 * 0.96 + 0.5) * A / 255;
            row[x] = (A << 24) | (Rc << 16) | (Gc << 8) | Bc;   /* premultiplied */
        }
    }
    cairo_surface_mark_dirty(s);
    return s;
}

static void kn_light_paint(cairo_t* cr, double S, double rot,
                            cairo_surface_t* skirt)
{
    const double c = S / 2.0, R = S / 2.0 - S * 0.012;
    const double rm = R * 0.655, ra = R * 0.115, bw = S * 0.013;
    cairo_pattern_t* g;

    cairo_save(cr);

    /* The environment is cached once; what changes with rotation is only
       the APERTURE it is seen through. So the same fixed image is painted
       twice, clipped to the skirt and then to the bevel ring -- no fan of
       wedges, and therefore no banding or starburst. */
    cairo_save(cr);
    cairo_arc(cr, c, c, R, 0, 2 * M_PI);
    kn_crown_path(cr, c, c, rm + bw, ra, KN_LOBES, rot);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_clip(cr);
    cairo_set_source_surface(cr, skirt, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);

    /* --- the dish: a mirror, so its content is screen-anchored, but the
       aperture it is seen through turns with the metal ----------------- */
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SCREEN);
    kn_crown_path(cr, c, c, rm - bw, ra, KN_LOBES, rot);
    cairo_clip(cr);
    const double sx = c + rm * 0.50 * sin(KEY_A), sy = c - rm * 0.50 * cos(KEY_A);
    g = cairo_pattern_create_radial(sx, sy, 0, sx, sy, rm * 1.05);
    cairo_pattern_add_color_stop_rgba(g, 0.00, 0.92, 0.94, 0.90, 0.62);
    cairo_pattern_add_color_stop_rgba(g, 0.35, 0.40, 0.44, 0.42, 0.20);
    cairo_pattern_add_color_stop_rgba(g, 1.00, 0, 0, 0, 0.0);
    cairo_set_source(cr, g); cairo_paint(cr); cairo_pattern_destroy(g);

    cairo_restore(cr);

    /* --- the bevel ring, lit through the same fixed environment ------- */
    cairo_save(cr);
    kn_crown_path(cr, c, c, rm + bw, ra, KN_LOBES, rot);
    kn_crown_path(cr, c, c, rm - bw, ra, KN_LOBES, rot);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_clip(cr);
    /* Same environment, same strength as the skirt: the ridge is bright
       ONLY where it faces the light and dark everywhere else, so the bright
       arc stays put and the lobes travel through it. */
    cairo_set_source_surface(cr, skirt, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);

    /* --- per-facet glints: the ONLY part that depends on rotation -----
     * Lobe tips of rm + ra*cos(N(t-rot)) sit at t = rot + 2pi k/N. Their
     * brightness is alignment with a FIXED light, so a glint stays where
     * the light is and each lobe flares as it swings through. */
    cairo_set_operator(cr, CAIRO_OPERATOR_SCREEN);
    for (int k = 0; k < KN_LOBES; k++) {
        const double t = rot + 2.0 * M_PI * k / KN_LOBES;
        for (int L = 0; L < 2; L++) {
            const double la = L ? FIL_A : KEY_A;
            const double al = cos(kn_wrap_pi(t - la));
            if (al <= 0.0) continue;
            const double e = pow(al, 22.0) * (L ? 0.40 : 1.00);
            if (e < 0.02) continue;
            const double x = c + (rm + ra * 0.6) * sin(t);
            const double y = c - (rm + ra * 0.6) * cos(t);
            const double d = (ra + bw) * 2.0;
            cairo_pattern_t* b = cairo_pattern_create_radial(x, y, 0, x, y, d);
            cairo_pattern_add_color_stop_rgba(b, 0.0, 1, 1, 0.97, 0.98 * e);
            cairo_pattern_add_color_stop_rgba(b, 0.35, 1, 1, 0.95, 0.40 * e);
            cairo_pattern_add_color_stop_rgba(b, 1.0, 1, 1, 0.93, 0.0);
            cairo_arc(cr, x, y, d, 0, 2 * M_PI);
            cairo_set_source(cr, b); cairo_fill(cr); cairo_pattern_destroy(b);
        }
    }
    cairo_restore(cr);
}

/* ---- public entry points -------------------------------------------
 *
 * kn_body_surface  build the rotating layer for one instance. EXPENSIVE
 *                  (the seeded imperfections live here) -- call on size or
 *                  seed change only, never per repaint.
 * kn_env_surface   build the shared, rotation-independent environment.
 *                  One per size, shared by every instance.
 * kn_draw          per repaint: one rotated blit plus the live crown
 *                  lighting. No allocation beyond cairo's own.
 */
#define KN_SS 2            /* supersample factor for the cached body */

/* Angle buckets for the cached light layer. 96 over a 270 degree sweep is
   2.8 degrees a step, which is below what the eye follows on a dragged
   knob, and it turns the per-frame lighting into a single blit. */
#define KN_BUCKETS 96

static cairo_surface_t* kn_body_surface(int px, uint32_t seed)
{
    const int S = px * KN_SS;
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, S, S);
    cairo_t* cr = cairo_create(s);
    kn_body_paint(cr, (double)S, seed);
    cairo_destroy(cr);
    return s;
}

/* Deterministic per-instance seed, from the control's own index, so a knob
   looks the same in every session and no two share a wear pattern. */
static uint32_t kn_seed_for(int idx)
{
    uint32_t h = (uint32_t)idx * 2654435761u ^ 0x9E3779B9u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12;
    return h ? h : 1u;
}

/* value in [0,1] -> body rotation. detents == 0 is continuous; otherwise
   travel is quantised to that many positions, the "motion step" feel.
   Selectable per instance. */
static double kn_angle(double t, int detents)
{
    if (t < 0.0) t = 0.0; else if (t > 1.0) t = 1.0;
    if (detents > 1) t = floor(t * (detents - 1) + 0.5) / (detents - 1);
    return (-KN_SWEEP_DEG / 2.0 + KN_SWEEP_DEG * t) * M_PI / 180.0;
}

static int kn_bucket(double t, int detents)
{
    if (t < 0.0) t = 0.0; else if (t > 1.0) t = 1.0;
    if (detents > 1) t = floor(t * (detents - 1) + 0.5) / (detents - 1);
    int b = (int)(t * (KN_BUCKETS - 1) + 0.5);
    return b < 0 ? 0 : (b >= KN_BUCKETS ? KN_BUCKETS - 1 : b);
}

/* ---- the light layer ------------------------------------------------
 *
 * THE thing that makes this affordable. Drawing the lighting as vectors per
 * knob per frame measured 2.4 ms EACH -- 40 ms for a panel of seventeen,
 * which is precisely the repaint storm the brief forbids. It is fill rate,
 * not path complexity: reducing the crown polygon from 512 segments to 48
 * changed nothing, and enlarging the star made it worse.
 *
 * But the light layer depends only on the ANGLE -- never on the seed -- so
 * one set of buckets serves every knob on the panel. Built lazily, at final
 * size (no supersampling: it is all smooth gradients), and the per-frame
 * cost collapses to one blit.
 */
static cairo_surface_t* kn_light_surface(int px, int bucket)
{
    const double t = (double)bucket / (KN_BUCKETS - 1);
    const double rot = kn_angle(t, 0);
    cairo_surface_t* env = kn_env_surface(px);
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
    cairo_t* cr = cairo_create(s);
    kn_light_paint(cr, (double)px, rot, env);
    cairo_destroy(cr);
    cairo_surface_destroy(env);
    return s;
}

/* Per repaint: one rotated blit of the instance's body, one blit of the
   shared light bucket. No allocation, no path building, no clipping. */
static void kn_draw(cairo_t* cr, cairo_surface_t* body, cairo_surface_t* light,
                    int body_px, double x, double y, double px,
                    double t, int detents)
{
    const double sc = px / (double)body_px;

    cairo_save(cr);
    cairo_translate(cr, x + px / 2.0, y + px / 2.0);
    cairo_rotate(cr, kn_angle(t, detents));
    cairo_scale(cr, sc, sc);
    cairo_translate(cr, -body_px / 2.0, -body_px / 2.0);
    cairo_set_source_surface(cr, body, 0, 0);
    /* BILINEAR, not GOOD: GOOD's downscale filter measured 0.54 ms a knob
       and the body is already supersampled, so the extra taps buy nothing. */
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_restore(cr);

    if (light) {
        cairo_save(cr);
        cairo_translate(cr, x, y);
        cairo_set_source_surface(cr, light, 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);
    }
}

#endif /* OTR_KNOB_H */
