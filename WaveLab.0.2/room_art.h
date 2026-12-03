/* room_art.h -- the cab room's cabinet, microphones, stands and cables.
 *
 * Included by wavelab_gui.c just before cb_room_static(); it uses that
 * file's geometry (ROOM_*, BAFFLE_Y, FLOOR_BOT, cb_ppm, cb_spk, cb_tn, cb_sc) and
 * helpers (rrect, Skin, THEME_CAB). Nothing here decides where a microphone
 * IS -- cb_mx/cb_my do, from the same parameters the DSP runs -- this only
 * draws what stands there.
 *
 * All vector, all original: generic studio objects, no maker's design or
 * name. The badge says OTR.
 *
 * THE MICROPHONES are solids of revolution drawn as stacked rings: every
 * ring of the profile is an ellipse (a circle seen at an angle), painted
 * from the far end to the near one with cylindrical shading across it.
 * With rings about a pixel apart that is a smooth shaded body, and it works
 * for any direction the mic points, which a flat side-view drawing cannot.
 * The camera looks down at RM_ELEV, the angle the floor's perspective
 * already implies.
 */
#ifndef OTR_ROOM_ART_H
#define OTR_ROOM_ART_H

#define RM_ELEV   0.50          /* camera elevation, radians (~29 deg)     */
#define RM_OBJ_K  0.80          /* object scale against the lateral scale  */

/* floor y at depth d (metres from the baffle), the same mapping the
   floorboards and the depth rules use */
static double rm_floor_y(double d)
{
    return BAFFLE_Y + (FLOOR_BOT - BAFFLE_Y) * cb_tn(d);
}
/* pixels per metre for an object standing at depth d */
static double rm_ppm(double base, double d) { return base * cb_sc(d) * RM_OBJ_K; }

typedef struct { double x, y, z; } V3;     /* x right, y up, z toward viewer */

/* orthographic screen offset of a world direction, per metre */
static void rm_proj(V3 w, double* sx, double* sy)
{
    *sx = w.x;
    *sy = -w.y * cos(RM_ELEV) + w.z * sin(RM_ELEV);
}
/* component along the view direction: >0 = pointing away from the camera */
/* The camera looks along (0, -sin e, -cos e). */
static double rm_away(V3 w) { return -w.y * sin(RM_ELEV) - w.z * cos(RM_ELEV); }

/* ---- materials ---------------------------------------------------------- */
typedef struct { double r, g, b, spec; } Mat;
static const Mat M_BLACK   = { 0.075, 0.075, 0.080, 0.30 };  /* satin black  */
static const Mat M_STEEL   = { 0.58,  0.59,  0.61,  0.55 };  /* grille steel */
static const Mat M_NICKEL  = { 0.70,  0.68,  0.62,  0.60 };  /* satin nickel */
static const Mat M_MESH    = { 0.66,  0.66,  0.64,  0.45 };
static const Mat M_GUN     = { 0.20,  0.21,  0.23,  0.45 };  /* gunmetal     */
static const Mat M_DMESH   = { 0.12,  0.12,  0.13,  0.30 };  /* dark mesh    */
static const Mat M_PLUG    = { 0.30,  0.30,  0.32,  0.50 };  /* XLR shell    */

/* Shading across a ring: dark limb, a highlight a third of the way in from
   the lit side, falling off to the shadowed limb. Built per material once
   per mic, in unit coordinates, and re-set under each ring's transform. */
static cairo_pattern_t* rm_shade(const Mat* m, double k)
{
    cairo_pattern_t* p = cairo_pattern_create_linear(0, -1, 0, 1);
    const double r = m->r * k, g = m->g * k, b = m->b * k, s = m->spec;
    cairo_pattern_add_color_stop_rgb(p, 0.00, r * 0.45, g * 0.45, b * 0.45);
    cairo_pattern_add_color_stop_rgb(p, 0.22, fmin(1, r + s * 0.55),
                                              fmin(1, g + s * 0.55),
                                              fmin(1, b + s * 0.55));
    cairo_pattern_add_color_stop_rgb(p, 0.40, r * 1.05, g * 1.05, b * 1.05);
    cairo_pattern_add_color_stop_rgb(p, 0.78, r * 0.55, g * 0.55, b * 0.55);
    cairo_pattern_add_color_stop_rgb(p, 1.00, r * 0.25, g * 0.25, b * 0.25);
    return p;
}

/* ---- a solid of revolution --------------------------------------------- */
typedef struct {
    double t, r;          /* position along the axis 0..1, radius in metres */
    const Mat* m;         /* material from here to the next point           */
    int ribs;             /* 1 = knurled / ribbed band                      */
    int mesh;             /* 1 = gets the mesh overlay                      */
} Prof;

typedef struct {
    const Prof* p; int n;
    double len;           /* metres */
} Lathe;

static double lathe_r(const Lathe* L, double t, int* seg)
{
    int i = 0;
    while (i < L->n - 2 && t > L->p[i + 1].t) i++;
    const double t0 = L->p[i].t, t1 = L->p[i + 1].t;
    const double f = (t1 > t0) ? (t - t0) / (t1 - t0) : 0.0;
    if (seg) *seg = i;
    return L->p[i].r + (L->p[i + 1].r - L->p[i].r) * (f < 0 ? 0 : f > 1 ? 1 : f);
}

/* One ring at screen centre (cx,cy) with radius r px; the axis projects to
   angle th on screen and the ring's foreshortening is fs (0..1). */
static void rm_ring_path(cairo_t* cr, double cx, double cy, double th,
                         double r, double fs)
{
    cairo_save(cr);
    cairo_translate(cr, cx, cy);
    cairo_rotate(cr, th);
    cairo_scale(cr, fmax(r * fs, 0.25), fmax(r, 0.25));
    cairo_new_sub_path(cr);
    cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI);
    cairo_restore(cr);
}

/* The mesh of a grille: a staggered grid of dark holes, as one repeating
   tile over the current clip. Drawn hole by hole it was thousands of tiny
   rectangles per microphone per frame, and the single most expensive thing
   in the room (2026-12-04). */
static void rm_mesh_fill(cairo_t* cr, double ppm)
{
    const double pitch = fmax(1.6, 0.0016 * ppm);
    static cairo_surface_t* tile;               /* one 8x8 tile, made once */
    if (!tile) {
        tile = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8);
        cairo_t* t = cairo_create(tile);
        cairo_set_source_rgba(t, 0, 0, 0, 0.32);
        cairo_rectangle(t, 0, 0, 3.4, 3.4);
        cairo_rectangle(t, 4, 4, 3.4, 3.4);
        cairo_fill(t);
        cairo_destroy(t);
    }
    cairo_pattern_t* p = cairo_pattern_create_for_surface(tile);
    cairo_pattern_set_extend(p, CAIRO_EXTEND_REPEAT);
    cairo_matrix_t m; cairo_matrix_init_scale(&m, 8.0 / (2 * pitch), 8.0 / (2 * pitch));
    cairo_pattern_set_matrix(p, &m);
    cairo_set_source(cr, p);
    cairo_paint(cr);
    cairo_pattern_destroy(p);
}

/* Draw the lathe with its t = anchor point at screen (ax,ay). `a` is the
   unit axis (tail -> head), ppm the scale.

   Each profile SEGMENT is one fill: its outline (the two limbs, offset from
   the projected axis by the radius, plus the rings at both ends, which are
   what round the silhouette off) shaded once across. Segments go far to
   near, so a nearer one covers a farther one. This replaced painting every
   ring separately -- up to 220 shaded ellipses per microphone, 3 to 5 ms
   each, against about 0.5 ms now, for the same picture. */
static void rm_lathe(cairo_t* cr, const Lathe* L, V3 a, double anchor,
                     double ax, double ay, double ppm)
{
    double px, py; rm_proj(a, &px, &py);
    const double plen = hypot(px, py);
    const double th = (plen > 1e-6) ? atan2(py, px) : 0.0;
    const double fs = fmax(fabs(rm_away(a)), 0.04);         /* ring squash */
    const double nx = -sin(th), ny = cos(th);               /* across, on screen */
    const int lit_neg = (nx * -0.55 + ny * -0.83) > 0;      /* +n faces the light */
    const int away = rm_away(a) > 0;                        /* head is farther */

    for (int k = 0; k < L->n - 1; k++) {
        const int i = away ? L->n - 2 - k : k;
        const Prof* P = &L->p[i];
        const double t0 = P->t, t1 = L->p[i + 1].t;
        if (t1 <= t0) continue;
        const int m = (fabs(L->p[i + 1].r - P->r) > 0.002) ? 10 : 2;

        cairo_new_path(cr);
        double rmax = 0, cxm = 0, cym = 0;
        for (int j = 0; j <= m; j++) {                       /* one limb */
            const double t = t0 + (t1 - t0) * j / m;
            const double r = lathe_r(L, t, NULL) * ppm;
            const double d = (t - anchor) * L->len * ppm;
            const double cx = ax + px * d, cy = ay + py * d;
            if (r > rmax) rmax = r;
            if (j == m / 2) { cxm = cx; cym = cy; }
            if (j == 0) cairo_move_to(cr, cx + nx * r, cy + ny * r);
            else        cairo_line_to(cr, cx + nx * r, cy + ny * r);
        }
        for (int j = m; j >= 0; j--) {                       /* the other */
            const double t = t0 + (t1 - t0) * j / m;
            const double r = lathe_r(L, t, NULL) * ppm;
            const double d = (t - anchor) * L->len * ppm;
            cairo_line_to(cr, ax + px * d - nx * r, ay + py * d - ny * r);
        }
        cairo_close_path(cr);
        for (int e = 0; e < 2; e++) {                        /* both end rings */
            const double t = e ? t1 : t0;
            const double r = lathe_r(L, t, NULL) * ppm;
            const double d = (t - anchor) * L->len * ppm;
            rm_ring_path(cr, ax + px * d, ay + py * d, th, r, fs);
        }
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);

        cairo_pattern_t* sh = rm_shade(P->m, 1.0);
        const double R = fmax(rmax, 0.5);
        cairo_matrix_t mt;                 /* unit gradient -> across this segment */
        cairo_matrix_init(&mt, ny, -nx, nx, ny, 0, 0);       /* rotate */
        cairo_matrix_t sc; cairo_matrix_init_scale(&sc, 1.0 / R, (lit_neg ? -1.0 : 1.0) / R);
        cairo_matrix_t tr; cairo_matrix_init_translate(&tr, -cxm, -cym);
        cairo_matrix_t full;
        cairo_matrix_multiply(&full, &tr, &mt);
        cairo_matrix_multiply(&full, &full, &sc);
        cairo_pattern_set_matrix(sh, &full);
        cairo_set_source(cr, sh);
        if (P->mesh) {
            cairo_save(cr);
            cairo_fill_preserve(cr);
            cairo_clip(cr);
            rm_mesh_fill(cr, ppm);
            cairo_restore(cr);
        } else cairo_fill(cr);
        cairo_pattern_destroy(sh);

        /* knurling / ribs: the near half of a ring every 3.5 mm */
        if (P->ribs) {
            cairo_set_line_width(cr, fmax(0.5, 0.0009 * ppm));
            cairo_set_source_rgba(cr, 0, 0, 0, 0.32);
            const double step = 0.0035 / L->len;
            for (double t = t0 + step * 0.5; t < t1; t += step) {
                const double r = lathe_r(L, t, NULL) * ppm;
                const double d = (t - anchor) * L->len * ppm;
                cairo_save(cr);
                cairo_translate(cr, ax + px * d, ay + py * d);
                cairo_rotate(cr, th);
                cairo_scale(cr, fmax(r * fs, 0.25), fmax(r, 0.25));
                /* the half nearer the camera */
                if (away) cairo_arc_negative(cr, 0, 0, 1, M_PI / 2, -M_PI / 2);
                else      cairo_arc(cr, 0, 0, 1, -M_PI / 2, M_PI / 2);
                cairo_restore(cr);
                cairo_stroke(cr);
            }
        }
    }
}

/* screen point of the axis at t */
static void rm_lathe_at(const Lathe* L, V3 a, double anchor, double ax, double ay,
                        double ppm, double t, double* x, double* y)
{
    double px, py; rm_proj(a, &px, &py);
    const double d = (t - anchor) * L->len * ppm;
    *x = ax + px * d; *y = ay + py * d;
}

/* ---- the three microphones ---------------------------------------------- */

/* End-address dynamic: XLR plug, black body, a collar, a ribbed steel
   grille with a rounded nose. 0.21 m including the plug. */
static const Prof P_DYN[] = {
    { 0.000, 0.0085, &M_PLUG,  0, 0 },
    { 0.020, 0.0095, &M_PLUG,  1, 0 },
    { 0.110, 0.0095, &M_PLUG,  0, 0 },
    { 0.125, 0.0100, &M_BLACK, 0, 0 },
    { 0.600, 0.0112, &M_BLACK, 0, 0 },
    { 0.640, 0.0128, &M_STEEL, 1, 0 },
    { 0.690, 0.0150, &M_STEEL, 1, 1 },
    { 0.740, 0.0158, &M_STEEL, 1, 1 },
    { 0.955, 0.0158, &M_STEEL, 1, 1 },
    { 1.000, 0.0110, &M_STEEL, 0, 1 },
};
/* Large-diaphragm condenser, side address, upright: plug at the bottom,
   satin body, a trim ring, and a mesh head with a domed top. */
static const Prof P_LDC[] = {
    { 0.000, 0.0080, &M_PLUG,   0, 0 },
    { 0.060, 0.0090, &M_PLUG,   0, 0 },
    { 0.075, 0.0190, &M_NICKEL, 0, 0 },
    { 0.100, 0.0240, &M_NICKEL, 0, 0 },
    { 0.600, 0.0250, &M_NICKEL, 0, 0 },
    { 0.615, 0.0272, &M_NICKEL, 1, 0 },
    { 0.640, 0.0272, &M_MESH,   0, 1 },
    { 0.780, 0.0275, &M_MESH,   0, 1 },
    { 0.880, 0.0240, &M_MESH,   0, 1 },
    { 0.950, 0.0170, &M_MESH,   0, 1 },
    { 1.000, 0.0040, &M_MESH,   0, 1 },
};
/* Ribbon, side address: a stem below a tall rounded capsule of dark mesh,
   trimmed in gunmetal at both ends. */
static const Prof P_RIB[] = {
    { 0.000, 0.0080, &M_PLUG,  0, 0 },
    { 0.080, 0.0085, &M_PLUG,  0, 0 },
    { 0.090, 0.0100, &M_GUN,   0, 0 },
    { 0.200, 0.0100, &M_GUN,   0, 0 },
    { 0.215, 0.0210, &M_GUN,   1, 0 },
    { 0.250, 0.0270, &M_GUN,   0, 0 },
    { 0.270, 0.0285, &M_DMESH, 0, 1 },
    { 0.880, 0.0285, &M_DMESH, 0, 1 },
    { 0.905, 0.0270, &M_GUN,   0, 0 },
    { 0.960, 0.0210, &M_GUN,   0, 0 },
    { 1.000, 0.0080, &M_GUN,   0, 0 },
};
static const Lathe L_DYN = { P_DYN, (int)(sizeof P_DYN / sizeof P_DYN[0]), 0.21 };
static const Lathe L_LDC = { P_LDC, (int)(sizeof P_LDC / sizeof P_LDC[0]), 0.23 };
static const Lathe L_RIB = { P_RIB, (int)(sizeof P_RIB / sizeof P_RIB[0]), 0.20 };

/* a tube between two screen points, shaded across */
static void rm_tube(cairo_t* cr, double x0, double y0, double x1, double y1,
                    double w, const Mat* m)
{
    const double dx = x1 - x0, dy = y1 - y0, l = hypot(dx, dy);
    if (l < 0.5) return;
    cairo_save(cr);
    cairo_translate(cr, x0, y0);
    cairo_rotate(cr, atan2(dy, dx));
    const int flip = (-sin(atan2(dy, dx)) * -0.55 + cos(atan2(dy, dx)) * -0.83) < 0;
    cairo_pattern_t* p = rm_shade(m, 1.0);
    cairo_matrix_t mx; cairo_matrix_init_scale(&mx, 1.0, 2.0 / w * (flip ? -1 : 1));
    cairo_pattern_set_matrix(p, &mx);
    cairo_rectangle(cr, 0, -w / 2, l, w);
    cairo_set_source(cr, p); cairo_fill(cr);
    cairo_pattern_destroy(p);
    cairo_restore(cr);
}

/* a knob / clutch: a short fat cylinder seen side on */
static void rm_knob(cairo_t* cr, double x, double y, double r, const Mat* m)
{
    cairo_pattern_t* p = cairo_pattern_create_radial(x - r * 0.35, y - r * 0.4, r * 0.1,
                                                     x, y, r);
    cairo_pattern_add_color_stop_rgb(p, 0.0, fmin(1, m->r + 0.45), fmin(1, m->g + 0.45), fmin(1, m->b + 0.45));
    cairo_pattern_add_color_stop_rgb(p, 0.5, m->r, m->g, m->b);
    cairo_pattern_add_color_stop_rgb(p, 1.0, m->r * 0.35, m->g * 0.35, m->b * 0.35);
    cairo_arc(cr, x, y, r, 0, 2 * M_PI);
    cairo_set_source(cr, p); cairo_fill(cr);
    cairo_pattern_destroy(p);
}

/* A collar on a vertical tube: a short, wider cylinder with a rim -- what
   a stand's clutch and hub actually are. (x,y) is its centre. */
static void rm_collar(cairo_t* cr, double x, double y, double w, double h)
{
    rm_tube(cr, x, y - h / 2, x, y + h / 2, w, &M_BLACK);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.18);
    cairo_rectangle(cr, x - w / 2, y - h / 2, w, fmax(0.6, h * 0.12));
    cairo_fill(cr);
}

/* The cable: from the plug, a slack drop to the floor beside the stand,
   then along the floor and out of the bottom of the picture. */
static void rm_cable(cairo_t* cr, double kx, double ky, double fx, double fy,
                     double ex, double ey, double w)
{
    cairo_save(cr);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    const double drop = fy - ky;
    cairo_move_to(cr, kx, ky);
    cairo_curve_to(cr, kx, ky + drop * 0.55,
                       fx + (kx - fx) * 0.15, fy - drop * 0.10,
                       fx, fy);
    cairo_curve_to(cr, fx + (fx - kx) * 0.10, fy + (ey - fy) * 0.25,
                       ex + (fx - ex) * 0.55, ey - (ey - fy) * 0.20,
                       ex, ey);
    /* contact shadow on the floor run, then the cable, then its sheen */
    cairo_path_t* path = cairo_copy_path(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
    cairo_set_line_width(cr, w * 2.2);
    cairo_save(cr); cairo_translate(cr, w * 0.3, w * 0.8); cairo_stroke(cr); cairo_restore(cr);
    cairo_new_path(cr); cairo_append_path(cr, path);
    cairo_set_source_rgb(cr, 0.035, 0.035, 0.040);
    cairo_set_line_width(cr, w);
    cairo_stroke(cr);
    cairo_new_path(cr); cairo_append_path(cr, path);
    cairo_translate(cr, -w * 0.18, -w * 0.22);
    cairo_set_source_rgba(cr, 0.75, 0.78, 0.85, 0.22);
    cairo_set_line_width(cr, w * 0.28);
    cairo_stroke(cr);
    cairo_path_destroy(path);
    cairo_restore(cr);
}

/* A whole microphone setup. (mx,my) is the CAPSULE -- the point the DSP
   measures from, and the point that is dragged. d is its depth, side +1
   puts the stand to the right, -1 to the left. yaw is the off-axis angle in
   radians (end-address mics only show it). */
static void rm_mic_setup(cairo_t* cr, double base, int model, double mx, double my, double d,
                         int side, double yaw, const char* tag, int dragging)
{
    const double s  = rm_ppm(base, d);                      /* the mic and its mount */
    const double db = d + 0.17;                       /* stand base depth      */
    const double sb = rm_ppm(base, db);
    const double bx = mx + side * 0.30 * sb;          /* stand hub, on the floor */
    const double by = rm_floor_y(db);

    /* ---- where the boom meets the mount, and where the cable leaves ---- */
    V3 axis; const Lathe* L; double anchor;
    if (model == 0) {                         /* end address: points at the cab */
        axis = (V3){ -side * sin(yaw), 0.0, -cos(yaw) };
        L = &L_DYN; anchor = 1.0;             /* capsule at the nose */
    } else {
        axis = (V3){ 0.0, 1.0, 0.0 };         /* upright, address side to the cab */
        L = (model == 2) ? &L_LDC : &L_RIB;
        anchor = (model == 2) ? 0.80 : 0.58;  /* capsule at the centre of the head */
    }
    double mtx, mty;                          /* mount point, screen */
    double kx, ky;                            /* plug end, screen */
    rm_lathe_at(L, axis, anchor, mx, my, s, 0.0, &kx, &ky);
    if (model == 0) {
        rm_lathe_at(L, axis, anchor, mx, my, s, 0.36, &mtx, &mty);
        mty += 0.016 * s;                     /* the clip is under the body */
    } else if (model == 2) {
        rm_lathe_at(L, axis, anchor, mx, my, s, 0.30, &mtx, &mty);
        mtx += side * 0.050 * s;              /* side of the shock mount */
    } else {
        rm_lathe_at(L, axis, anchor, mx, my, s, 0.10, &mtx, &mty);
        mty += 0.035 * s;                     /* bottom of the yoke */
    }

    /* boom: from the pole top to the mount, counterweight past the clamp */
    const double ptx = bx, pty = fmin(mty - 0.02 * s, by - 0.25 * sb);
    const double cwx = ptx + (ptx - mtx) * 0.30, cwy = pty + (pty - mty) * 0.30;

    /* ---- cable first: it hangs behind the stand and the mic ----------- */
    {
        const double fx = bx - side * 0.07 * sb, fy = rm_floor_y(db + 0.03);
        const double ex = bx - side * 0.55 * sb, ey = FLOOR_BOT + 0.6 * sb;
        rm_cable(cr, kx, ky, fx, fy, ex, ey, fmax(1.4, 0.0065 * s));
    }

    /* ---- the stand --------------------------------------------------- */
    {
        /* floor shadow under the tripod */
        cairo_save(cr);
        cairo_translate(cr, bx, by);
        cairo_scale(cr, 1.0, 0.28);
        cairo_pattern_t* sh = cairo_pattern_create_radial(0, 0, 0, 0, 0, 0.34 * sb);
        cairo_pattern_add_color_stop_rgba(sh, 0, 0, 0, 0, 0.50);
        cairo_pattern_add_color_stop_rgba(sh, 1, 0, 0, 0, 0.0);
        cairo_arc(cr, 0, 0, 0.34 * sb, 0, 2 * M_PI);
        cairo_set_source(cr, sh); cairo_fill(cr); cairo_pattern_destroy(sh);
        cairo_restore(cr);

        /* three legs from a hub 10 cm up, out 30 cm along the floor */
        const double hy = by - 0.10 * sb * cos(RM_ELEV);
        const double ang[3] = { M_PI / 2, M_PI * 7 / 6, M_PI * 11 / 6 };
        for (int i = 0; i < 3; i++) {
            const double dx = cos(ang[i]) * 0.22, dz = sin(ang[i]) * 0.22;
            const double lx = bx + dx * rm_ppm(base, db + dz);
            const double ly = rm_floor_y(db + dz);
            rm_tube(cr, bx, hy, lx, ly, fmax(1.5, 0.011 * sb), &M_BLACK);
            rm_knob(cr, lx, ly, fmax(1.2, 0.008 * sb), &M_BLACK);   /* foot */
        }
        /* pole: a thick lower tube to the clutch, a thinner one above */
        const double cy = hy + (pty - hy) * 0.45;
        rm_tube(cr, bx, hy, bx, cy, fmax(2.0, 0.020 * sb), &M_BLACK);
        rm_tube(cr, bx, cy, bx, pty, fmax(1.6, 0.014 * sb), &M_GUN);
        rm_collar(cr, bx, cy, fmax(3.0, 0.028 * sb), fmax(3.0, 0.035 * sb));   /* clutch */
        /* its wing screw, sticking out to the side */
        rm_tube(cr, bx, cy, bx + side * fmax(3.0, 0.030 * sb), cy, fmax(1.2, 0.007 * sb), &M_BLACK);
        rm_knob(cr, bx + side * fmax(3.5, 0.034 * sb), cy, fmax(1.4, 0.010 * sb), &M_BLACK);
        rm_collar(cr, bx, hy, fmax(3.4, 0.034 * sb), fmax(3.5, 0.045 * sb));   /* hub */

        /* studio tape on the pole, with the mic's letter */
        if (tag && tag[0]) {
            const double ty = hy + (cy - hy) * 0.45;
            const double tw = fmax(10, 0.050 * sb), th = fmax(8, 0.030 * sb);
            cairo_save(cr);
            cairo_translate(cr, bx, ty);
            cairo_rotate(cr, side * -0.05);
            cairo_rectangle(cr, -tw / 2, -th / 2, tw, th);
            cairo_set_source_rgba(cr, 0.93, 0.91, 0.84, 0.95);
            cairo_fill(cr);
            cairo_set_source_rgba(cr, 0, 0, 0, 0.20);
            cairo_rectangle(cr, -tw / 2, th / 2 - 1, tw, 1); cairo_fill(cr);
            cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, th * 0.82);
            cairo_text_extents_t te; cairo_text_extents(cr, tag, &te);
            cairo_set_source_rgb(cr, 0.10, 0.10, 0.12);
            cairo_move_to(cr, -te.width / 2 - te.x_bearing, te.height / 2);
            cairo_show_text(cr, tag);
            cairo_restore(cr);
        }

        /* boom with its counterweight and clamp */
        rm_tube(cr, cwx, cwy, mtx, mty, fmax(1.4, 0.011 * s), &M_GUN);
        {
            const double dx = mtx - cwx, dy = mty - cwy, l = hypot(dx, dy);
            const double ux = dx / (l > 0 ? l : 1), uy = dy / (l > 0 ? l : 1);
            rm_tube(cr, cwx - ux * 0.02 * sb, cwy - uy * 0.02 * sb,
                        cwx + ux * 0.035 * sb, cwy + uy * 0.035 * sb,
                        fmax(3.0, 0.030 * sb), &M_BLACK);            /* weight */
            rm_knob(cr, cwx - ux * 0.02 * sb, cwy - uy * 0.02 * sb,
                    fmax(1.5, 0.015 * sb), &M_BLACK);
        }
        /* boom clutch: a collar on the pole top with a disc on the boom */
        rm_collar(cr, ptx, pty, fmax(3.0, 0.026 * sb), fmax(3.0, 0.030 * sb));
        rm_knob(cr, ptx, pty, fmax(2.0, 0.017 * sb), &M_GUN);
    }

    /* ---- the mount and the microphone -------------------------------- */
    if (model == 0) {
        /* the clip: a short black block under the body, on the boom's end */
        double c0x, c0y, c1x, c1y;
        rm_lathe_at(L, axis, anchor, mx, my, s, 0.30, &c0x, &c0y);
        rm_lathe_at(L, axis, anchor, mx, my, s, 0.44, &c1x, &c1y);
        rm_tube(cr, c0x, c0y + 0.010 * s, c1x, c1y + 0.010 * s,
                fmax(3.0, 0.024 * s), &M_BLACK);
        rm_lathe(cr, L, axis, anchor, mx, my, s);
        /* the plug end, when it faces us, shows its socket */
        if (rm_away(axis) > 0.2) {
            const double r = 0.0060 * s;
            cairo_set_source_rgba(cr, 0.02, 0.02, 0.02, 0.9);
            for (int i = 0; i < 3; i++) {
                const double a = -M_PI / 2 + i * 2 * M_PI / 3;
                cairo_arc(cr, kx + cos(a) * r * 0.55, ky + sin(a) * r * 0.55 * fabs(rm_away(axis)),
                          fmax(0.5, 0.0012 * s), 0, 2 * M_PI);
                cairo_fill(cr);
            }
        }
    } else if (model == 2) {
        /* shock mount: two horizontal rings round the body, posts between,
           elastic cords to the mic. Rear halves first, mic, then fronts. */
        const double R = 0.048 * s, sq = sin(RM_ELEV);
        double r0x, r0y, r1x, r1y;
        rm_lathe_at(L, axis, anchor, mx, my, s, 0.18, &r0x, &r0y);
        rm_lathe_at(L, axis, anchor, mx, my, s, 0.52, &r1x, &r1y);
        cairo_set_line_width(cr, fmax(1.4, 0.006 * s));
        for (int half = 0; half < 2; half++) {
            for (int k = 0; k < 2; k++) {
                const double cx = k ? r1x : r0x, cy = k ? r1y : r0y;
                cairo_save(cr);
                cairo_translate(cr, cx, cy); cairo_scale(cr, R, R * sq);
                if (half == 0) cairo_arc_negative(cr, 0, 0, 1, 0, M_PI);   /* rear */
                else           cairo_arc(cr, 0, 0, 1, 0, M_PI);            /* front */
                cairo_restore(cr);
                cairo_set_source_rgb(cr, 0.10, 0.10, 0.11);
                cairo_stroke(cr);
            }
            if (half == 0) {
                /* the posts and cords, behind the body */
                for (int sd = -1; sd <= 1; sd += 2) {
                    rm_tube(cr, r0x + sd * R, r0y, r1x + sd * R, r1y,
                            fmax(1.4, 0.007 * s), &M_BLACK);
                    cairo_set_source_rgba(cr, 0.12, 0.12, 0.13, 0.9);
                    cairo_set_line_width(cr, fmax(0.8, 0.0025 * s));
                    cairo_move_to(cr, r0x + sd * R, r0y); cairo_line_to(cr, r1x - sd * 0.024 * s, r1y);
                    cairo_move_to(cr, r1x + sd * R, r1y); cairo_line_to(cr, r0x - sd * 0.024 * s, r0y);
                    cairo_stroke(cr);
                }
                rm_lathe(cr, L, axis, anchor, mx, my, s);
                cairo_set_line_width(cr, fmax(1.4, 0.006 * s));
            }
        }
    } else {
        /* yoke: a U-bracket from below, pivots at the capsule's sides */
        double hx, hy2; rm_lathe_at(L, axis, anchor, mx, my, s, 0.58, &hx, &hy2);
        double bx2, by2; rm_lathe_at(L, axis, anchor, mx, my, s, 0.10, &bx2, &by2);
        const double W = 0.040 * s, yb = by2 + 0.035 * s;
        const double tw = fmax(1.6, 0.007 * s);
        rm_tube(cr, hx - W, hy2, hx - W, yb, tw, &M_GUN);
        rm_tube(cr, hx + W, hy2, hx + W, yb, tw, &M_GUN);
        rm_lathe(cr, L, axis, anchor, mx, my, s);
        rm_tube(cr, hx - W, yb, hx + W, yb, tw, &M_GUN);
        rm_knob(cr, hx - W, hy2, fmax(1.6, 0.008 * s), &M_GUN);
        rm_knob(cr, hx + W, hy2, fmax(1.6, 0.008 * s), &M_GUN);
    }

    if (dragging) {
        cairo_set_line_width(cr, 1.6);
        cairo_set_source_rgba(cr, 0.55, 0.90, 0.62, 0.75);
        cairo_arc(cr, mx, my, fmax(10, 0.030 * s), 0, 2 * M_PI);
        cairo_stroke(cr);
    }
}

/* ---- the cabinet ------------------------------------------------------- */

/* A strip of the amp's own covering, for the cabinet in the room: the band
   of plain covering between the two panels, mirrored to fill. NULL if the
   finish's artwork is missing. */
static cairo_pattern_t* rm_covering(const Skin* sk, int theme, double scale)
{
    const int id = THEME_CAB[theme_of(theme)];
    if (!sk || !sk->s[id]) return NULL;
    cairo_surface_t* img = sk->s[id];
    const double fw = cairo_image_surface_get_width(img);
    const double k = fw / WIN_W;                 /* image px per window px */
    cairo_surface_t* band = cairo_surface_create_for_rectangle(
        img, 140 * k, 278 * k, 1440 * k, 70 * k);
    cairo_pattern_t* p = cairo_pattern_create_for_surface(band);
    cairo_surface_destroy(band);
    cairo_pattern_set_extend(p, CAIRO_EXTEND_REFLECT);
    cairo_pattern_set_filter(p, CAIRO_FILTER_GOOD);
    cairo_matrix_t m; cairo_matrix_init_scale(&m, k / scale, k / scale);
    cairo_pattern_set_matrix(p, &m);
    return p;
}

static void rm_cabinet(cairo_t* cr, int cab, double x0, double y0, double cw,
                       double ch, double cone_r, const Skin* sk, int theme)
{
    const double foot = 4.0;
    const double bh = ch - foot;                 /* body height, on its feet */

    /* soft contact shadow */
    cairo_save(cr);
    cairo_translate(cr, x0 + cw / 2, y0 + ch + 1);
    cairo_scale(cr, 1.0, 0.13);
    cairo_pattern_t* sh = cairo_pattern_create_radial(0, 0, cw * 0.30, 0, 0, cw * 0.68);
    cairo_pattern_add_color_stop_rgba(sh, 0, 0, 0, 0, 0.60);
    cairo_pattern_add_color_stop_rgba(sh, 1, 0, 0, 0, 0.0);
    cairo_arc(cr, 0, 0, cw * 0.68, 0, 2 * M_PI);
    cairo_set_source(cr, sh); cairo_fill(cr); cairo_pattern_destroy(sh);
    cairo_restore(cr);

    /* rubber feet */
    for (int i = 0; i < 2; i++) {
        const double fx = i ? x0 + cw * 0.88 : x0 + cw * 0.06;
        const double fw = cw * 0.06;
        cairo_pattern_t* pf = cairo_pattern_create_linear(0, y0 + bh - 1, 0, y0 + ch + 1);
        cairo_pattern_add_color_stop_rgb(pf, 0, 0.16, 0.16, 0.17);
        cairo_pattern_add_color_stop_rgb(pf, 1, 0.03, 0.03, 0.03);
        rrect(cr, fx, y0 + bh - 2, fw, foot + 3, 1.5);
        cairo_set_source(cr, pf); cairo_fill(cr); cairo_pattern_destroy(pf);
    }

    /* the carrying handle on top of the smaller cabinets */
    if (cab != 2) {
        const double hx0 = x0 + cw * 0.38, hx1 = x0 + cw * 0.62, hy = y0 + 1;
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_move_to(cr, hx0 + 4, hy);
        cairo_curve_to(cr, hx0 + 10, hy - 8, hx1 - 10, hy - 8, hx1 - 4, hy);
        cairo_set_line_width(cr, 4.2);
        cairo_set_source_rgb(cr, 0.05, 0.045, 0.04);
        cairo_stroke_preserve(cr);
        cairo_set_line_width(cr, 1.0);
        cairo_set_source_rgba(cr, 0.55, 0.50, 0.45, 0.35);
        cairo_stroke(cr);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
        for (int i = 0; i < 2; i++) {
            const double ex = i ? hx1 - 9 : hx0;
            cairo_pattern_t* pm = cairo_pattern_create_linear(0, hy - 3, 0, hy + 2);
            cairo_pattern_add_color_stop_rgb(pm, 0, 0.85, 0.85, 0.83);
            cairo_pattern_add_color_stop_rgb(pm, 1, 0.35, 0.35, 0.36);
            rrect(cr, ex, hy - 3, 9, 4, 1.2);
            cairo_set_source(cr, pm); cairo_fill(cr); cairo_pattern_destroy(pm);
        }
    }

    /* body in the amp's covering, lit from above */
    rrect(cr, x0, y0, cw, bh, 6);
    cairo_pattern_t* cov = rm_covering(sk, theme, 0.55);
    if (cov) {
        cairo_matrix_t m; cairo_pattern_get_matrix(cov, &m);
        cairo_matrix_translate(&m, -x0, -y0);
        cairo_pattern_set_matrix(cov, &m);
        cairo_set_source(cr, cov);
    } else cairo_set_source_rgb(cr, 0.80, 0.77, 0.68);
    cairo_fill_preserve(cr);
    if (cov) cairo_pattern_destroy(cov);
    {
        cairo_pattern_t* lv = cairo_pattern_create_linear(0, y0, 0, y0 + bh);
        cairo_pattern_add_color_stop_rgba(lv, 0.0, 1, 1, 1, 0.10);
        cairo_pattern_add_color_stop_rgba(lv, 0.5, 0, 0, 0, 0.05);
        cairo_pattern_add_color_stop_rgba(lv, 1.0, 0, 0, 0, 0.32);
        cairo_set_source(cr, lv); cairo_fill_preserve(cr); cairo_pattern_destroy(lv);
        cairo_pattern_t* lh = cairo_pattern_create_linear(x0, 0, x0 + cw, 0);
        cairo_pattern_add_color_stop_rgba(lh, 0.00, 0, 0, 0, 0.30);
        cairo_pattern_add_color_stop_rgba(lh, 0.05, 0, 0, 0, 0.0);
        cairo_pattern_add_color_stop_rgba(lh, 0.95, 0, 0, 0, 0.0);
        cairo_pattern_add_color_stop_rgba(lh, 1.00, 0, 0, 0, 0.40);
        cairo_set_source(cr, lh); cairo_fill(cr); cairo_pattern_destroy(lh);
    }
    /* rounded edges: a lit top edge, a dark outline */
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
    rrect(cr, x0 + 0.5, y0 + 0.5, cw - 1, bh - 1, 6); cairo_stroke(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.30);
    cairo_move_to(cr, x0 + 6, y0 + 1.5); cairo_line_to(cr, x0 + cw - 6, y0 + 1.5);
    cairo_stroke(cr);

    /* the baffle opening */
    const double b = fmax(7.0, cw * 0.05);
    const double gx = x0 + b, gy = y0 + b, gw = cw - 2 * b, gh = bh - 2 * b;
    cairo_set_source_rgb(cr, 0.10, 0.09, 0.08);
    cairo_rectangle(cr, gx, gy, gw, gh); cairo_fill(cr);

    /* grille cloth: the photographed weave at a fine pitch, or a woven
       salt-and-pepper tile drawn here */
    cairo_save(cr);
    cairo_rectangle(cr, gx, gy, gw, gh); cairo_clip(cr);
    if (sk && sk->s[SKIN_GRILLE]) {
        cairo_pattern_t* wp = cairo_pattern_create_for_surface(sk->s[SKIN_GRILLE]);
        cairo_pattern_set_extend(wp, CAIRO_EXTEND_REPEAT);
        cairo_matrix_t m; cairo_matrix_init_scale(&m, 2.0, 2.0);
        cairo_matrix_translate(&m, -gx, -gy);
        cairo_pattern_set_matrix(wp, &m);
        cairo_set_source(cr, wp); cairo_paint(cr); cairo_pattern_destroy(wp);
    } else {
        cairo_surface_t* t = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 4, 4);
        cairo_t* w = cairo_create(t);
        cairo_set_source_rgb(w, 0.42, 0.40, 0.35); cairo_paint(w);
        cairo_set_source_rgb(w, 0.80, 0.77, 0.66);
        cairo_rectangle(w, 0, 0, 2, 2); cairo_rectangle(w, 2, 2, 2, 2); cairo_fill(w);
        cairo_destroy(w);
        cairo_pattern_t* wp = cairo_pattern_create_for_surface(t);
        cairo_pattern_set_extend(wp, CAIRO_EXTEND_REPEAT);
        cairo_set_source(cr, wp); cairo_paint(cr);
        cairo_pattern_destroy(wp); cairo_surface_destroy(t);
    }
    /* the speakers, darkening the cloth from behind -- at the same centres
       the microphone is placed against (cb_spk) */
    {
        const int n = cb_spk(cab, 0, &(double){0}, &(double){0});
        for (int i = 0; i < n; i++) {
            double cx, cy; cb_spk(cab, i, &cx, &cy);
            const double R = cone_r;
            cairo_pattern_t* sp = cairo_pattern_create_radial(cx, cy, 0, cx, cy, R);
            cairo_pattern_add_color_stop_rgba(sp, 0.00, 0, 0, 0, 0.34);
            cairo_pattern_add_color_stop_rgba(sp, 0.20, 0, 0, 0, 0.18);
            cairo_pattern_add_color_stop_rgba(sp, 0.30, 0, 0, 0, 0.30);
            cairo_pattern_add_color_stop_rgba(sp, 0.86, 0, 0, 0, 0.36);
            cairo_pattern_add_color_stop_rgba(sp, 0.94, 0, 0, 0, 0.48);
            cairo_pattern_add_color_stop_rgba(sp, 1.00, 0, 0, 0, 0.0);
            cairo_arc(cr, cx, cy, R, 0, 2 * M_PI);
            cairo_set_source(cr, sp); cairo_fill(cr); cairo_pattern_destroy(sp);
        }
    }
    /* light falls from above; the opening's edges shade the cloth */
    {
        cairo_pattern_t* lv = cairo_pattern_create_linear(0, gy, 0, gy + gh);
        cairo_pattern_add_color_stop_rgba(lv, 0.0, 0, 0, 0, 0.42);
        cairo_pattern_add_color_stop_rgba(lv, 0.06, 0, 0, 0, 0.08);
        cairo_pattern_add_color_stop_rgba(lv, 0.75, 0, 0, 0, 0.10);
        cairo_pattern_add_color_stop_rgba(lv, 1.0, 0, 0, 0, 0.35);
        cairo_set_source(cr, lv); cairo_paint(cr); cairo_pattern_destroy(lv);
        cairo_pattern_t* lh = cairo_pattern_create_linear(gx, 0, gx + gw, 0);
        cairo_pattern_add_color_stop_rgba(lh, 0.0, 0, 0, 0, 0.30);
        cairo_pattern_add_color_stop_rgba(lh, 0.04, 0, 0, 0, 0.0);
        cairo_pattern_add_color_stop_rgba(lh, 0.96, 0, 0, 0, 0.0);
        cairo_pattern_add_color_stop_rgba(lh, 1.0, 0, 0, 0, 0.30);
        cairo_set_source(cr, lh); cairo_paint(cr); cairo_pattern_destroy(lh);
    }
    cairo_restore(cr);

    /* gold piping round the opening */
    {
        cairo_pattern_t* pg = cairo_pattern_create_linear(gx, gy, gx + gw, gy + gh);
        cairo_pattern_add_color_stop_rgb(pg, 0.0, 0.92, 0.80, 0.48);
        cairo_pattern_add_color_stop_rgb(pg, 0.5, 0.70, 0.55, 0.25);
        cairo_pattern_add_color_stop_rgb(pg, 1.0, 0.48, 0.36, 0.15);
        cairo_set_line_width(cr, 1.8);
        cairo_rectangle(cr, gx - 0.4, gy - 0.4, gw + 0.8, gh + 0.8);
        cairo_set_source(cr, pg); cairo_stroke(cr); cairo_pattern_destroy(pg);
        cairo_set_line_width(cr, 0.6);
        cairo_set_source_rgba(cr, 1, 0.95, 0.80, 0.45);
        cairo_move_to(cr, gx - 0.6, gy - 0.9); cairo_line_to(cr, gx + gw, gy - 0.9);
        cairo_stroke(cr);
    }

    /* the badge, a brass plate stamped OTR, in the clear cloth between the
       speakers: upper left of a 1x12, top centre of a 2x12, the middle of
       a 4x12 */
    {
        const double w = fmax(20.0, fmin(26.0, cw * 0.13)), h = w * 0.36;
        double bx, by;
        if (cab == 0)      { bx = gx + 6;             by = gy + 5; }
        else if (cab == 1) { bx = gx + (gw - w) / 2;  by = gy + 5; }
        else               { bx = gx + (gw - w) / 2;  by = gy + (gh - h) / 2; }
        cairo_set_source_rgba(cr, 0, 0, 0, 0.40);
        rrect(cr, bx + 0.8, by + 1.0, w, h, 1.2); cairo_fill(cr);
        cairo_pattern_t* pb = cairo_pattern_create_linear(bx, by, bx, by + h);
        cairo_pattern_add_color_stop_rgb(pb, 0.0, 0.96, 0.85, 0.52);
        cairo_pattern_add_color_stop_rgb(pb, 0.5, 0.78, 0.62, 0.28);
        cairo_pattern_add_color_stop_rgb(pb, 1.0, 0.58, 0.44, 0.17);
        rrect(cr, bx, by, w, h, 1.2);
        cairo_set_source(cr, pb); cairo_fill(cr); cairo_pattern_destroy(pb);
        cairo_select_font_face(cr, "serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, h * 0.80);
        cairo_text_extents_t te; cairo_text_extents(cr, "OTR", &te);
        const double tx = bx + (w - te.width) / 2 - te.x_bearing;
        const double ty = by + (h + te.height) / 2 - 0.3;
        cairo_set_source_rgba(cr, 1, 0.95, 0.78, 0.55);
        cairo_move_to(cr, tx + 0.4, ty + 0.5); cairo_show_text(cr, "OTR");
        cairo_set_source_rgb(cr, 0.22, 0.14, 0.04);
        cairo_move_to(cr, tx, ty); cairo_show_text(cr, "OTR");
    }

    /* the 4x12's corner protectors */
    if (cab == 2) {
        const double c = fmax(10.0, cw * 0.06);
        for (int i = 0; i < 4; i++) {
            const int rx = i & 1, ry = i >> 1;
            const double px = rx ? x0 + cw : x0, py = ry ? y0 + bh : y0;
            const double sx = rx ? -1 : 1, sy = ry ? -1 : 1;
            cairo_move_to(cr, px, py + sy * 4);
            cairo_arc(cr, px + sx * 4, py + sy * 4, 4,
                      rx ? (ry ? 0 : -M_PI / 2) : (ry ? M_PI / 2 : M_PI),
                      rx ? (ry ? M_PI / 2 : 0) : (ry ? M_PI : 3 * M_PI / 2));
            cairo_new_path(cr);
            cairo_move_to(cr, px, py);
            cairo_line_to(cr, px + sx * c, py);
            cairo_curve_to(cr, px + sx * c * 0.75, py + sy * c * 0.35,
                               px + sx * c * 0.35, py + sy * c * 0.75,
                               px, py + sy * c);
            cairo_close_path(cr);
            cairo_pattern_t* pc = cairo_pattern_create_linear(px, py, px + sx * c, py + sy * c);
            cairo_pattern_add_color_stop_rgb(pc, 0.0, 0.92, 0.92, 0.90);
            cairo_pattern_add_color_stop_rgb(pc, 0.6, 0.55, 0.55, 0.56);
            cairo_pattern_add_color_stop_rgb(pc, 1.0, 0.30, 0.30, 0.31);
            cairo_set_source(cr, pc); cairo_fill(cr); cairo_pattern_destroy(pc);
        }
    }
}

#endif
