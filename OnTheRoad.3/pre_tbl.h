/* OnTheRoad 3 — the V1a triode STAGE as a 2-D table.
 *
 * Milestone 7. The device tables in tube_tbl.h make each Newton iteration
 * cheaper. This removes the iteration.
 *
 * The stage's whole per-sample job is
 *
 *     v = p + K i(v)          two unknowns, K fixed until a knob moves
 *
 * so the currents are a function of p alone, and p is two-dimensional. Tabulate
 * p -> (Ig, Ip) and the solve becomes a bilinear interpolation.
 *
 * WHY THIS IS ONLY 64 kB. It was first dismissed at "36 MB", by sizing both
 * axes at the nullor table's proven 3.9 mV. That is the wrong criterion:
 * interpolation error follows CURVATURE, not extent. Measured at the p values
 * the stage actually visits, over three drive settings:
 *
 *     grid x plate     Ip error     Ig error     size
 *        64 x  64      -91.10 dB    -50.11 dB    32 kB
 *       128 x  64     -101.63 dB    -62.82 dB    64 kB     <- chosen
 *       256 x  64     -108.87 dB    -75.01 dB   128 kB
 *       256 x 128     -113.87 dB    -75.01 dB   256 kB
 *
 * Refining the GRID axis buys ~7 dB a doubling. Refining the PLATE axis buys
 * ~5 dB once and then nothing at all -- look at the Ig column, which does not
 * move between 64 and 128 plate points, because grid current does not depend
 * on plate voltage. The response is steep in grid voltage and smooth in plate
 * voltage, so the two axes need wildly different resolution and a square grid
 * wastes almost all of its memory.
 *
 * THE REBUILD. Unlike a device table, this depends on rp/rk/ck/vpp/rl, which
 * ARE control ports. The build is ~8k fixed points, far too slow to do every
 * block, so wavelab.c coalesces it the same way it coalesces the cabinet: mark
 * dirty, rebuild at most every 20 ms, and keep using the exact Newton path in
 * between. Those are component-plate values, not performance controls, so a
 * few milliseconds of latency on a change nobody makes mid-solo is free.
 *
 * Outside the tabulated range the exact solver runs, as the nullor table does.
 * The miss counter exists so the range can be checked against real playing
 * rather than assumed.
 */

#ifndef OTR_PRE_TBL_H
#define OTR_PRE_TBL_H

#include <math.h>

#define PRE_TBL_NA 256      /* grid axis  -- steep, needs the resolution */
#define PRE_TBL_NB  64      /* plate axis -- smooth, needs almost none   */

typedef struct {
    float  t[PRE_TBL_NA][PRE_TBL_NB][2];   /* -> (Ig, Ip) */
    double alo, ainv, ahi;
    double blo, binv, bhi;
    int    ok;
    int    row;      /* next row to build; PRE_TBL_NA when complete */
    long   miss;
} PreTbl;

/* How many cells at each edge are blended with the exact solve. Crossing
   the table boundary steps the output by whatever the local interpolation
   error is, and a step is a click: measured at extreme settings the error
   had a CREST FACTOR of 48.4 dB -- peaks 260x its own rms -- which is what
   made the tabulated build sound harder than the exact one even though its
   rms residual was -85.8 dB. Blending over a band makes the error
   continuous, so there is nothing left to click. */
#define PRE_TBL_FADE_A 12
#define PRE_TBL_FADE_B  6

/* Catmull-Rom through four points, p1 at t=0 and p2 at t=1. Chosen over
   bilinear because its first derivative is continuous across cell edges --
   bilinear is only C0, so every cell boundary is a slope discontinuity, and
   at 4x oversampling the solver crosses thousands of them a second. */
static inline double pre_cr(double p0, double p1, double p2, double p3, double t)
{
    const double a = -0.5*p0 + 1.5*p1 - 1.5*p2 + 0.5*p3;
    const double b =       p0 - 2.5*p1 + 2.0*p2 - 0.5*p3;
    const double c = -0.5*p0            + 0.5*p2;
    return ((a * t + b) * t + c) * t + p1;
}

/* Returns 0 outside the table, 1 fully inside, 2 in the blend band -- in
   which case *w is how much of the table result to keep and the caller must
   also solve exactly. */
static inline int pre_tbl_eval(PreTbl* T, const double p[2], double i[2],
                               double* w)
{
    if (!T->ok) return 0;
    const double x = (p[0] - T->alo) * T->ainv;
    const double y = (p[1] - T->blo) * T->binv;
    /* cubic needs one cell of margin either side */
    if (!(x >= 1.0 && x < (double)(PRE_TBL_NA - 2))) { T->miss++; return 0; }
    if (!(y >= 1.0 && y < (double)(PRE_TBL_NB - 2))) { T->miss++; return 0; }

    const int a = (int)x, b = (int)y;
    const double fa = x - (double)a, fb = y - (double)b;

    for (int k = 0; k < 2; k++) {
        double row[4];
        for (int r = 0; r < 4; r++)
            row[r] = pre_cr((double)T->t[a-1+r][b-1][k], (double)T->t[a-1+r][b][k],
                            (double)T->t[a-1+r][b+1][k], (double)T->t[a-1+r][b+2][k],
                            fb);
        i[k] = pre_cr(row[0], row[1], row[2], row[3], fa);
    }

    /* distance to the nearest edge, in cells, on each axis */
    double da = x - 1.0;              if ((double)(PRE_TBL_NA - 2) - x < da) da = (double)(PRE_TBL_NA - 2) - x;
    double db = y - 1.0;              if ((double)(PRE_TBL_NB - 2) - y < db) db = (double)(PRE_TBL_NB - 2) - y;
    double wa = da / PRE_TBL_FADE_A;  if (wa > 1.0) wa = 1.0;
    double wb = db / PRE_TBL_FADE_B;  if (wb > 1.0) wb = 1.0;
    const double ww = wa < wb ? wa : wb;
    if (ww >= 1.0) return 1;
    /* smoothstep, so the blend has no slope discontinuity at either end */
    *w = ww * ww * (3.0 - 2.0 * ww);
    return 2;
}

#endif /* OTR_PRE_TBL_H */
