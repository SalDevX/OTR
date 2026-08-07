/* OnTheRoad 3 — the triode as two 1-D tables.
 *
 * Milestone 7. The Dempwolf-Zoelzer model looks like a two-port and is
 * usually treated as one, but reading it as written:
 *
 *     zg = tcg*vgk           sg = softplus(zg)      ig = tgg * sg^xi
 *     u  = vgk + vpk/mu      sk = softplus(tc*u)    ik = tg  * sk^gamma
 *
 * grid current is a function of vgk ALONE, and cathode current is a
 * function of u = vgk + vpk/mu ALONE. That is just the classical triode
 * result -- the plate only ever acts through the effective grid voltage --
 * and it means the device is SEPARABLE. It is not a 2-D table. It is two
 * 1-D tables, and the derivatives are 1-D in the same two variables, so
 * they ride along in the same arrays.
 *
 * Measured against the exact evaluation, at the operating points the amp
 * actually visits over the real DI take:
 *
 *                          Ip error   Ig error   size
 *   6V6    2048 x 2048     -140.5 dB   -60.8 dB   32 kB
 *   12AX7  2048 x 2048     -125.3 dB   -81.0 dB   32 kB
 *
 * against 256 kB for -106.6 dB when the same device was tabulated as a
 * 2-D grid. Eight times smaller and twenty-odd dB better, because the
 * separation removes a whole axis rather than approximating it.
 *
 * WHY THIS IS FREE OF THE REFACTOR PROBLEM. The tube parameters are
 * compile-time constants, not control ports -- wavelab.c sets only
 * balance/area/turns/rk/vpp/jc. So these tables are built once and are
 * never rebuilt when a knob moves, which is the constraint that makes
 * stage-level tables hard and device-level tables easy.
 *
 * Outside the tabulated range the exact function is called, exactly as the
 * nullor clipper table does. The miss counter is kept so the range can be
 * checked against real playing rather than assumed.
 */

#ifndef OTR_TUBE_TBL_H
#define OTR_TUBE_TBL_H

#include <math.h>

#define TUBE_TBL_N 2048     /* the knee: 4096 measured WORSE for the 6V6,
                               which is the float error floor, so there is
                               nothing to buy past this */

typedef struct {
    float  ta[TUBE_TBL_N][2];   /* ig(vgk), d(ig)/d(vgk)   */
    float  tb[TUBE_TBL_N][2];   /* ik(u),   d(ik)/d(u)     */
    double alo, ainv;
    double blo, binv;
    double ahi, bhi;
    double mu_inv;
    int    ok;
    long   miss;                /* operating points outside the range */
} TubeTbl;

/* Build from whatever exact evaluator the caller passes, so the same code
   serves the 6V6 in the power stage and the 12AX7 in the preamp without
   either file having to know about the other. `eval` must fill ig, ik, and
   the two derivatives for a given (vgk, u) with vpk chosen so u == vgk. */
typedef void (*TubeEval)(const void* q, double vgk, double vpk,
                         double* ig, double* ip, double d[2][2]);

static void tube_tbl_build(TubeTbl* t, const void* q, TubeEval eval,
                           double mu, double alo, double ahi,
                           double blo, double bhi)
{
    t->alo = alo; t->ahi = ahi;
    t->blo = blo; t->bhi = bhi;
    t->mu_inv = 1.0 / mu;
    const double astep = (ahi - alo) / (TUBE_TBL_N - 1);
    const double bstep = (bhi - blo) / (TUBE_TBL_N - 1);
    t->ainv = 1.0 / astep;
    t->binv = 1.0 / bstep;
    t->miss = 0;

    for (int i = 0; i < TUBE_TBL_N; i++) {
        double ig, ip, d[2][2];
        /* grid axis: vpk = 0 so only the vgk-dependent half is exercised */
        eval(q, alo + i * astep, 0.0, &ig, &ip, d);
        t->ta[i][0] = (float)ig;
        t->ta[i][1] = (float)d[0][0];              /* dg */
        /* u axis: drive u through vgk with vpk = 0, so u == vgk exactly */
        eval(q, blo + i * bstep, 0.0, &ig, &ip, d);
        t->tb[i][0] = (float)(ip + ig);            /* ik = ip + ig */
        t->tb[i][1] = (float)(d[1][0] + d[0][0]);  /* dk = (dk-dg) + dg */
    }
    t->ok = 1;
}

/* Two lerps and three multiplies, no transcendentals. Returns 0 and leaves
   the outputs untouched when the point is outside the table, so the caller
   falls back to the exact evaluation. */
static inline int tube_tbl_eval(TubeTbl* t, double vgk, double vpk,
                                double* ig, double* ip, double d[2][2])
{
    if (!t->ok) return 0;
    const double x = (vgk - t->alo) * t->ainv;
    if (!(x >= 0.0 && x < (double)(TUBE_TBL_N - 1))) { t->miss++; return 0; }
    const double u = vgk + vpk * t->mu_inv;
    const double y = (u - t->blo) * t->binv;
    if (!(y >= 0.0 && y < (double)(TUBE_TBL_N - 1))) { t->miss++; return 0; }

    const int a = (int)x, b = (int)y;
    const double fa = x - (double)a, fb = y - (double)b;

    const double g  = (double)t->ta[a][0]
                    + fa * ((double)t->ta[a+1][0] - (double)t->ta[a][0]);
    const double dg = (double)t->ta[a][1]
                    + fa * ((double)t->ta[a+1][1] - (double)t->ta[a][1]);
    const double k  = (double)t->tb[b][0]
                    + fb * ((double)t->tb[b+1][0] - (double)t->tb[b][0]);
    const double dk = (double)t->tb[b][1]
                    + fb * ((double)t->tb[b+1][1] - (double)t->tb[b][1]);

    *ig = g;
    *ip = k - g;
    d[0][0] = dg;      d[0][1] = 0.0;
    d[1][0] = dk - dg; d[1][1] = dk * t->mu_inv;
    return 1;
}

#endif /* OTR_TUBE_TBL_H */
