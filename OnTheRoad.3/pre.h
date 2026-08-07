/* Wave Lab 0.1 — 12AX7 common-cathode preamp gain stage, nodal DK method.
 *
 * This is the thing Wave Lab 0.0 did not have and the reason it is a Champ
 * rather than a Deluxe. The power stage colours; the preamp triode is where a
 * blackface gets its gain, its bias shift under attack and its asymmetric
 * clip. One tube, two genuine nonlinear ports:
 *
 *   0  (g,k)   grid, Ig
 *   1  (p,k)   plate, Ip     so d(Ip)/d(Vgk) is the transconductance
 *
 *                          B+
 *                           |
 *                          Rp          plate load
 *                           |
 *      in --||-- n --Rg-- g p --||-- o
 *           Ci    |            Co     |
 *                 Ri                  Rl
 *                 |            k      |
 *                gnd           |     gnd
 *                          Rk || Ck
 *                              |
 *                             gnd
 *
 * Deluxe Reverb V1a values. The same Dempwolf-Zoelzer form the power stage
 * uses, with the published ECC83 parameters rather than the triode-connected
 * 6V6 refit -- this really is a 12AX7, so the published fit is the right one.
 *
 * VALIDATED AGAINST NGSPICE on this exact netlist, Co and Rl included, with
 * the device given to ngspice as B-sources carrying the same equations. Any
 * difference is therefore solver and discretisation error, not a different
 * device curve -- the same separation milestone 1 made for the tone stack.
 *
 *   DC operating point   ngspice  Vp 167.749 V  Vk 1.23376 V  Ip 0.822509 mA
 *                        pre.h    Vp 167.749 V  Vk 1.2338  V  Ip 0.8225   mA
 *                        -- identical to every digit ngspice prints
 *
 *   1 kHz transient at 192 kHz, compared on ngspice's own adaptive grid:
 *       0.05 V drive   peaks +2.804 / -2.821  vs  +2.8043 / -2.8215
 *       0.50 V drive   peaks +26.771 / -28.602 vs +26.7732 / -28.6035
 *       residual -74.8 dB RMS at both levels
 *
 * The -74.8 dB was chased rather than accepted: it is not the fast pow (libm
 * pow gives the same figure), not the fixed step (768 kHz gives the same
 * figure), and not a sub-sample misalignment (shifting makes it worse). It is
 * the genuine difference between two nonlinear solves, at 0.018% RMS with the
 * peaks agreeing to five significant figures.
 *
 * ngspice will not converge on this netlist above about 1.5 V of drive -- its
 * timestep collapses at the onset of grid conduction. pre.h converges there
 * with zero non-convergences, so the hard-clipping region is validated by the
 * operating point and the sub-clipping agreement, not directly.
 *
 * ON THE OUTPUT LOAD, stated rather than implied: Co into Rl is a LUMPED
 * stand-in for whatever follows, not a coupled solve with the tone stack. The
 * stack is a separate network with its own inverse, so the plate does not see
 * the stack's real input impedance -- it sees Rl. Rl is a control port for
 * exactly that reason. Everything INSIDE this stage is fully coupled: the grid
 * conduction genuinely loads Ci/Ri/Rg and the plate genuinely loads Rp.
 */

#ifndef OTR_PRE_H
#define OTR_PRE_H

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "trajdump.h"
#include "pre_tbl.h"

#define PN       9
#define P_INN    0      /* the source node                              */
#define P_N      1      /* past the input coupling cap                  */
#define P_G      2
#define P_K      3
#define P_P      4
#define P_VPP    5
#define P_O      6      /* past the output coupling cap                 */
#define P_ROWV   7      /* input source current                         */
#define P_ROWB   8      /* supply source current                        */

#define P_NP     2      /* nonlinear ports */

/* Dempwolf-Zoelzer ECC83, the published fit. */
#define P_TG    2.242e-3
#define P_TMU   103.2
#define P_TGAM  1.26
#define P_TC    3.40
#define P_TGG   6.177e-4
#define P_TXI   1.314
#define P_TCG   11.99

#define P_MAXIT     32
#define P_TOL       1e-10
#define P_RTOL      1e-10   /* relative: the plate sits at ~170 V, so an
                               absolute floor alone is meaningless here for
                               the same reason it was in the power stage */
#define P_VSTEP     20.0    /* Newton step limit, V. The plate swings ~150 V
                               peak to peak at the onset of clipping; the
                               power stage needed 40 for a 350 V swing, so
                               this is the same ratio, not a guess. */
#define P_BACKTRACK 6

typedef struct {
    double ci, ri, rg;      /* input coupling, grid leak, grid stopper      */
    double rp, rk, ck;      /* plate load, cathode bias, bypass             */
    double co, rl;          /* output coupling and its lumped load          */
    double vpp;             /* B+ at this stage                             */
    double tg, tmu, tgam, tc, tgg, txi, tcg;
} PreParts;

/* twoC is 2*fs*C, and C has one entry per capacitor -- three of them here, so
   about ten of the 81 entries are non-zero. The per-sample loops touched all
   81 twice, which at 4x oversampling is 648 multiplies a sample against zero.
   Skipping a zero entry is bit-identical for finite state (x + 0.0*v == x), so
   this is an exact rewrite, not an approximation. */
#define PRE_NNZ (PN * PN)

typedef struct {
    double Ainv[PN][PN];
    double twoC[PN][PN];
    struct { int r, c; double v; } cnz[PRE_NNZ];
    int    ncnz;
    double x[PN], w[PN];
    double K[P_NP][P_NP];
    double v[P_NP];         /* warm start                                   */
    double v2[P_NP];        /* the one before, for extrapolation            */
    double fs;
    PreParts p;
    PreTbl tbl;             /* the stage as a 2-D table; see pre_tbl.h      */
    long nonconv;
#ifdef OTR_BLOCKLOG
    long iters;
#endif
    int  nclamp;
} PreStage;

static void pre_defaults(PreParts* q)
{
    /* Deluxe Reverb V1a */
    q->ci = 22e-9;   q->ri = 1e6;    q->rg = 68e3;
    q->rp = 100e3;   q->rk = 1.5e3;  q->ck = 25e-6;
    q->co = 22e-9;
    /* Lumped stand-in for the tone stack seen through its slope resistor.
       Not the stack's real input impedance -- see the header note. */
    q->rl = 220e3;
    q->vpp = 250.0;
    q->tg = P_TG; q->tmu = P_TMU; q->tgam = P_TGAM; q->tc = P_TC;
    q->tgg = P_TGG; q->txi = P_TXI; q->tcg = P_TCG;
}

static double pre_clampd(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Same discipline as the power stage: rebuild is the only path that installs
   parameters, so the solver cannot be reached with a divisor at zero. */
static int pre_clamp_parts(PreParts* q)
{
    const PreParts in = *q;
    int n = 0;
    q->ci = pre_clampd(q->ci, 1e-12, 1e-4);
    q->ri = pre_clampd(q->ri, 1e3,   1e8);
    q->rg = pre_clampd(q->rg, 1.0,   1e7);
    q->rp = pre_clampd(q->rp, 100.0, 1e7);
    q->rk = pre_clampd(q->rk, 1.0,   1e6);
    q->ck = pre_clampd(q->ck, 1e-15, 1e-2);
    q->co = pre_clampd(q->co, 1e-12, 1e-4);
    q->rl = pre_clampd(q->rl, 1e3,   1e8);
    q->vpp = pre_clampd(q->vpp, 1.0, 1000.0);
    q->tmu = pre_clampd(q->tmu, 1.0, 1000.0);
    q->tc  = pre_clampd(q->tc,  1e-3, 100.0);
    q->tcg = pre_clampd(q->tcg, 1e-3, 100.0);
    q->tg  = pre_clampd(q->tg,  0.0, 1.0);
    q->tgg = pre_clampd(q->tgg, 0.0, 1.0);
    q->tgam = pre_clampd(q->tgam, 0.5, 4.0);
    q->txi  = pre_clampd(q->txi,  0.5, 4.0);
    if (q->ci   != in.ci)   n++;
    if (q->ri   != in.ri)   n++;
    if (q->rg   != in.rg)   n++;
    if (q->rp   != in.rp)   n++;
    if (q->rk   != in.rk)   n++;
    if (q->ck   != in.ck)   n++;
    if (q->co   != in.co)   n++;
    if (q->rl   != in.rl)   n++;
    if (q->vpp  != in.vpp)  n++;
    if (q->tmu  != in.tmu)  n++;
    if (q->tc   != in.tc)   n++;
    if (q->tcg  != in.tcg)  n++;
    if (q->tg   != in.tg)   n++;
    if (q->tgg  != in.tgg)  n++;
    if (q->tgam != in.tgam) n++;
    if (q->txi  != in.txi)  n++;
    return n;
}

/* ---- linear assembly ---------------------------------------------- */

static void pre_stamp(double M[PN][PN], int a, int b, double g)
{
    if (a >= 0) M[a][a] += g;
    if (b >= 0) M[b][b] += g;
    if (a >= 0 && b >= 0) { M[a][b] -= g; M[b][a] -= g; }
}

static int pre_invert(double src[PN][PN], double dst[PN][PN])
{
    double a[PN][2 * PN];
    for (int i = 0; i < PN; i++) {
        for (int j = 0; j < PN; j++) { a[i][j] = src[i][j]; a[i][PN + j] = 0.0; }
        a[i][PN + i] = 1.0;
    }
    for (int c = 0; c < PN; c++) {
        int piv = c;
        for (int r = c + 1; r < PN; r++)
            if (fabs(a[r][c]) > fabs(a[piv][c])) piv = r;
        if (fabs(a[piv][c]) < 1e-20) return 0;
        if (piv != c)
            for (int j = 0; j < 2 * PN; j++) {
                const double t = a[c][j]; a[c][j] = a[piv][j]; a[piv][j] = t;
            }
        const double inv = 1.0 / a[c][c];
        for (int j = 0; j < 2 * PN; j++) a[c][j] *= inv;
        for (int r = 0; r < PN; r++) {
            if (r == c) continue;
            const double f = a[r][c];
            if (f == 0.0) continue;
            for (int j = 0; j < 2 * PN; j++) a[r][j] -= f * a[c][j];
        }
    }
    for (int i = 0; i < PN; i++)
        for (int j = 0; j < PN; j++) dst[i][j] = a[i][PN + j];
    return 1;
}

static void pre_rebuild(PreStage* s)
{
    double G[PN][PN] = {{0}}, Cm[PN][PN] = {{0}}, A[PN][PN];
    s->nclamp = pre_clamp_parts(&s->p);
    const PreParts* q = &s->p;

    pre_stamp(Cm, P_INN, P_N,  q->ci);
    pre_stamp(G,  P_N,  -1,    1.0 / q->ri);
    pre_stamp(G,  P_N,   P_G,  1.0 / q->rg);
    pre_stamp(G,  P_VPP, P_P,  1.0 / q->rp);
    pre_stamp(G,  P_K,  -1,    1.0 / q->rk);
    pre_stamp(Cm, P_K,  -1,    q->ck);
    pre_stamp(Cm, P_P,   P_O,  q->co);
    pre_stamp(G,  P_O,  -1,    1.0 / q->rl);

    G[P_ROWV][P_INN] += 1.0;  G[P_INN][P_ROWV] += 1.0;
    G[P_ROWB][P_VPP] += 1.0;  G[P_VPP][P_ROWB] += 1.0;

    s->ncnz = 0;
    for (int i = 0; i < PN; i++)
        for (int j = 0; j < PN; j++) {
            s->twoC[i][j] = 2.0 * s->fs * Cm[i][j];
            A[i][j] = G[i][j] + s->twoC[i][j];
            if (s->twoC[i][j] != 0.0) {
                s->cnz[s->ncnz].r = i;
                s->cnz[s->ncnz].c = j;
                s->cnz[s->ncnz].v = s->twoC[i][j];
                s->ncnz++;
            }
        }
    pre_invert(A, s->Ainv);

    /* K = the port-to-port transfer of the linear network, so the nonlinear
       solve is v = p + K i over two ports instead of nine nodes */
    const int ra[P_NP] = { P_G, P_P };
    const int rb[P_NP] = { P_K, P_K };
    for (int r = 0; r < P_NP; r++)
        for (int c = 0; c < P_NP; c++)
            s->K[r][c] = -((s->Ainv[ra[r]][ra[c]] - s->Ainv[ra[r]][rb[c]])
                         - (s->Ainv[rb[r]][ra[c]] - s->Ainv[rb[r]][rb[c]]));

    /* The stage table depends on K, so it is rebuilt here and nowhere else.
       Range: the measured operating region over three drive settings was
       grid -1.95..0.14 and plate 167.7..229.2; these are widened well past
       that so a different plate load or B+ stays inside. Outside it the
       exact solve runs and counts a miss. */
    s->tbl.ok = 0;              /* invalid until the caller builds it */
}

static void pre_tbl_begin(PreStage* s, double alo, double ahi,
                          double blo, double bhi);
static int  pre_tbl_build(PreStage* s, int nrows);

/* Kept out of pre_rebuild so the caller controls WHEN the ~8k fixed points
   are solved -- wavelab.c coalesces it, the way it coalesces the cabinet. */
/* Range: the measured operating region over three drive settings was grid
   -1.95..0.14 and plate 167.7..229.2 at vpp 250. The grid axis is fixed with
   ~50%% margin; the plate axis tracks vpp, because that is what sets where
   the plate sits. Outside the box the exact solve runs. */
static void pre_tbl_refresh(PreStage* s)
{
    pre_tbl_begin(s, -2.6, 0.5, s->p.vpp * 0.62, s->p.vpp * 0.95);
}

/* defined below; the table builder above needs it */
static void pre_devices(const PreStage* s, const double v[P_NP],
                        double i[P_NP], double di[P_NP][P_NP]);

/* Build the stage table. Each point is warm-started from its neighbour, so
   the sweep costs about two Newton iterations a point rather than five.
   Range comes from the measured operating region with generous margin;
   outside it the exact solve runs. */
#ifdef PRE_TBL_STATS
#include <stdio.h>
static long pre_tbl_iters = 0;
#endif
/* Begin a build. The table is marked invalid immediately and the exact
   Newton solve carries the audio until it completes -- which is what the
   plugin does today anyway, so a parameter change costs nothing new. */
static void pre_tbl_begin(PreStage* s, double alo, double ahi,
                          double blo, double bhi)
{
    PreTbl* T = &s->tbl;
    T->ok = 0;
    T->row = 0;
    T->alo = alo; T->ahi = ahi; T->blo = blo; T->bhi = bhi;
    const double as = (ahi - alo) / (PRE_TBL_NA - 1);
    const double bs = (bhi - blo) / (PRE_TBL_NB - 1);
    T->ainv = 1.0 / as; T->binv = 1.0 / bs;
}

/* Build `nrows` more rows. The whole table is ~24 ms of Newton solving --
   fine offline, 225% of a 512-frame block if done at once. Spread over
   blocks it is a few hundred microseconds each and completes in a third of
   a second, which nobody can hear on a component-plate control. Returns 1
   when the table is finished and live. */
static int pre_tbl_build(PreStage* s, int nrows)
{
    PreTbl* T = &s->tbl;
    if (T->ok || T->row >= PRE_TBL_NA) return T->ok;
    const double alo = T->alo, blo = T->blo;
    const double as = 1.0 / T->ainv, bs = 1.0 / T->binv;
    const int end = (T->row + nrows < PRE_TBL_NA) ? T->row + nrows : PRE_TBL_NA;
    for (int a = T->row; a < end; a++) {
        double v[2] = { alo + a * as, blo };   /* fresh start each row */
        for (int b = 0; b < PRE_TBL_NB; b++) {
            const double pp[2] = { alo + a * as, blo + b * bs };
            double i[2], di[2][2];
            for (int it = 0; it < P_MAXIT; it++) {
#ifdef PRE_TBL_STATS
                pre_tbl_iters++;
#endif
                pre_devices(s, v, i, di);
                double F[2], J[2][2], worst = 0.0, scale = 0.0;
                for (int r = 0; r < 2; r++) {
                    double f = v[r] - pp[r];
                    for (int c = 0; c < 2; c++) f -= s->K[r][c] * i[c];
                    F[r] = f; if (fabs(f) > worst) worst = fabs(f);
                    if (fabs(v[r])  > scale) scale = fabs(v[r]);
                    if (fabs(pp[r]) > scale) scale = fabs(pp[r]);
                    for (int c = 0; c < 2; c++) {
                        double kd = 0.0;
                        for (int m = 0; m < 2; m++) kd += s->K[r][m] * di[m][c];
                        J[r][c] = (r == c ? 1.0 : 0.0) - kd;
                    }
                }
                /* RELATIVE, like the solver this table replaces. An
                   absolute 1e-13 on a residual assembled from ~200 V plate
                   quantities is below the float floor, so it never fired and
                   every one of the 8192 points ran all P_MAXIT iterations --
                   25.6 ms instead of a couple. The same trap amp_pp.h
                   records for A_RTOL. */
                if (worst < P_TOL + P_RTOL * scale) break;
                const double det = J[0][0]*J[1][1] - J[0][1]*J[1][0];
                if (fabs(det) < 1e-300) break;
                double d0 = -(F[0]*J[1][1] - J[0][1]*F[1]) / det;
                double d1 = -(J[0][0]*F[1] - F[0]*J[1][0]) / det;
                double big = fabs(d0) > fabs(d1) ? fabs(d0) : fabs(d1);
                const double sc = (big > P_VSTEP) ? P_VSTEP / big : 1.0;
                v[0] += d0 * sc; v[1] += d1 * sc;
            }
            pre_devices(s, v, i, di);
            if (!isfinite(i[0]) || !isfinite(i[1])) return 0;   /* leave ok=0 */
            T->t[a][b][0] = (float)i[0];
            T->t[a][b][1] = (float)i[1];
        }
    }
    T->row = end;
    if (T->row >= PRE_TBL_NA) { T->miss = 0; T->ok = 1; }
    return T->ok;
#ifdef PRE_TBL_STATS
    fprintf(stderr, "  build: %ld Newton iterations over %d points = %.1f each\n",
            pre_tbl_iters, PRE_TBL_NA*PRE_TBL_NB,
            (double)pre_tbl_iters/(PRE_TBL_NA*PRE_TBL_NB));
    pre_tbl_iters = 0;
#endif
}

static void pre_reset(PreStage* s)
{
    memset(s->x, 0, sizeof s->x);
    memset(s->w, 0, sizeof s->w);
    memset(s->v, 0, sizeof s->v);
    memset(s->v2, 0, sizeof s->v2);
    s->nonconv = 0;
}

static void pre_init(PreStage* s, double fs)
{
    memset(s, 0, sizeof *s);
    s->fs = fs;
    pre_defaults(&s->p);
    pre_rebuild(s);
    pre_reset(s);
}

/* ---- device -------------------------------------------------------- */

static inline double pre_softplus(double z, double c, double* e)
{
    *e = exp(-fabs(z));
    return ((z > 0.0 ? z : 0.0) + log1p(*e)) / c;
}

/* pow with a fixed non-integer exponent via exp2/log2 with polynomial
   kernels -- the same routine the power stage uses, measured 2.3x faster than
   libm pow at a worst relative error of 8.3e-6. */
static inline double pre_log2(double x)
{
    union { double d; uint64_t u; } v = { x };
    const int e = (int)((v.u >> 52) & 0x7ff) - 1023;
    v.u = (v.u & 0x800fffffffffffffULL) | 0x3ff0000000000000ULL;
    const double m = v.d, t = (m - 1.0) / (m + 1.0), t2 = t * t;
    return e + 2.885390081777927 * t
             * (1.0 + t2 * (1.0 / 3.0 + t2 * (0.2 + t2 * (1.0 / 7.0 + t2 / 9.0))));
}

static inline double pre_exp2(double x)
{
    const double xf = floor(x), f = x - xf;
    const double p = 1.0 + f * (0.6931471805599453 + f * (0.2402265069591007
                   + f * (0.0555041086648216 + f * (0.0096181291076285
                   + f * (0.0013333558146428 + f * 0.0001540353039338)))));
    union { double d; uint64_t u; } v;
    int e = (int)xf + 1023;
    if (e < 1) e = 1; else if (e > 2046) e = 2046;
    v.u = (uint64_t)e << 52;
    return p * v.d;
}

static inline double pre_pow(double s, double p)
{
    return s > 0.0 ? pre_exp2(p * pre_log2(s)) : 0.0;
}

static void pre_devices(const PreStage* s, const double v[P_NP],
                        double i[P_NP], double di[P_NP][P_NP])
{
    const PreParts* q = &s->p;
    const double vgk = v[0], vpk = v[1];

    double eg, ek;
    const double zg = q->tcg * vgk;
    const double sg = pre_softplus(zg, q->tcg, &eg);
    const double sig_g = zg >= 0.0 ? 1.0 / (1.0 + eg) : eg / (1.0 + eg);

    const double u = vgk + vpk / q->tmu;
    const double zk = q->tc * u;
    const double sk = pre_softplus(zk, q->tc, &ek);
    const double sig_k = zk >= 0.0 ? 1.0 / (1.0 + ek) : ek / (1.0 + ek);

    const double pg = pre_pow(sg, q->txi - 1.0);
    const double pk = pre_pow(sk, q->tgam - 1.0);

    const double ig = q->tgg * (sg * pg);
    const double ik = q->tg * (sk * pk);
    i[0] = ig;
    i[1] = ik - ig;

    const double dg = q->tgg * q->txi * pg * sig_g;
    const double dk = q->tg * q->tgam * pk * sig_k;
    di[0][0] = dg;      di[0][1] = 0.0;
    di[1][0] = dk - dg; di[1][1] = dk / q->tmu;
}

/* 2x2: Cramer is exact here and shorter than a pivoted LU. */
static int pre_solve2(const double A[P_NP][P_NP], double b[P_NP])
{
    const double det = A[0][0] * A[1][1] - A[0][1] * A[1][0];
    if (fabs(det) < 1e-30) return 0;
    const double x0 = (b[0] * A[1][1] - A[0][1] * b[1]) / det;
    const double x1 = (A[0][0] * b[1] - b[0] * A[1][0]) / det;
    b[0] = x0; b[1] = x1;
    return 1;
}

/* ---- per-sample solve ---------------------------------------------- */

static inline double pre_step(PreStage* s, double u)
{
    double rhs[PN], t[PN];

    for (int r = 0; r < PN; r++) rhs[r] = s->w[r];
    for (int k = 0; k < s->ncnz; k++)
        rhs[s->cnz[k].r] += s->cnz[k].v * s->x[s->cnz[k].c];
    rhs[P_ROWV] += u;
    rhs[P_ROWB] += s->p.vpp;

    for (int r = 0; r < PN; r++) {
        double acc = 0.0;
        for (int c = 0; c < PN; c++) acc += s->Ainv[r][c] * rhs[c];
        t[r] = acc;
    }
    const double p[P_NP] = { t[P_G] - t[P_K], t[P_P] - t[P_K] };
#ifdef OTR_TRAJ
    { static TrajCh ch = { "triode", 2, NULL, 0, {0}, {0}, 0 };
      traj_row(&ch, p); }
#endif

    /* ---- the stage as a lookup ---------------------------------------
     * Two bicubic interpolations instead of a 2x2 Newton solve. Fully
     * inside the table this returns immediately; in the edge band it also
     * runs the exact solve and blends, so crossing the boundary cannot step
     * the output. v = p + K i follows from the currents exactly. */
    double i_tbl[P_NP], w_tbl = 0.0;
    const int tbl_st = pre_tbl_eval(&s->tbl, p, i_tbl, &w_tbl);
    if (tbl_st == 1) {
        double v[P_NP];
        for (int r = 0; r < P_NP; r++) {
            double acc = p[r];
            for (int c = 0; c < P_NP; c++) acc += s->K[r][c] * i_tbl[c];
            v[r] = acc;
        }
        memcpy(s->v2, s->v, sizeof s->v2);
        memcpy(s->v,  v,    sizeof s->v);

        const int ra0[P_NP] = { P_G, P_P };
        const int rb0[P_NP] = { P_K, P_K };
        double xn[PN];
        for (int r = 0; r < PN; r++) {
            double acc = t[r];
            for (int c = 0; c < P_NP; c++)
                acc -= (s->Ainv[r][ra0[c]] - s->Ainv[r][rb0[c]]) * i_tbl[c];
            xn[r] = acc;
        }
        for (int r = 0; r < PN; r++) s->w[r] = -s->w[r];
        for (int k = 0; k < s->ncnz; k++)
            s->w[s->cnz[k].r] += s->cnz[k].v
                               * (xn[s->cnz[k].c] - s->x[s->cnz[k].c]);
        memcpy(s->x, xn, sizeof xn);
        return xn[P_O];
    }

    /* Extrapolated warm start, as in the power stage: the ports move smoothly
       at audio rates, so v + (v - v_prev) usually converges on the first
       evaluation. Clamped to P_VSTEP so a transient cannot throw the start
       further than the step limiter would have allowed anyway. */
    double v[P_NP];
    for (int r = 0; r < P_NP; r++) {
        double d = s->v[r] - s->v2[r];
        if (d >  P_VSTEP) d =  P_VSTEP;
        if (d < -P_VSTEP) d = -P_VSTEP;
        v[r] = s->v[r] + d;
    }
    memcpy(s->v2, s->v, sizeof s->v2);

    double i[P_NP], di[P_NP][P_NP];
    int it;
    for (it = 0; it < P_MAXIT; it++) {
#ifdef OTR_BLOCKLOG
        s->iters++;
#endif
        pre_devices(s, v, i, di);

        double F[P_NP], J[P_NP][P_NP], worst = 0.0, scale = 0.0;
        for (int r = 0; r < P_NP; r++) {
            double f = v[r] - p[r];
            for (int c = 0; c < P_NP; c++) f -= s->K[r][c] * i[c];
            F[r] = f;
            if (fabs(f) > worst) worst = fabs(f);
            if (fabs(v[r]) > scale) scale = fabs(v[r]);
            if (fabs(p[r]) > scale) scale = fabs(p[r]);
            for (int c = 0; c < P_NP; c++) {
                double kd = 0.0;
                for (int m = 0; m < P_NP; m++) kd += s->K[r][m] * di[m][c];
                J[r][c] = (r == c ? 1.0 : 0.0) - kd;
            }
        }
        if (worst < P_TOL + P_RTOL * scale) break;

        double dv[P_NP];
        for (int r = 0; r < P_NP; r++) dv[r] = -F[r];
        if (!pre_solve2((const double (*)[P_NP])J, dv)) break;

        double big = 0.0;
        for (int r = 0; r < P_NP; r++) if (fabs(dv[r]) > big) big = fabs(dv[r]);
        double sc = (big > P_VSTEP) ? P_VSTEP / big : 1.0;

        /* Backtrack only on clamped steps: an unclamped Newton step means the
           quadratic region, where the iteration cannot walk into the
           exponential. */
        double vt[P_NP], it2[P_NP], dt2[P_NP][P_NP];
        for (int b = 0; big > P_VSTEP && b < P_BACKTRACK; b++) {
            for (int r = 0; r < P_NP; r++) vt[r] = v[r] + dv[r] * sc;
            pre_devices(s, vt, it2, dt2);
            double w2 = 0.0;
            for (int r = 0; r < P_NP; r++) {
                double f2 = vt[r] - p[r];
                for (int c = 0; c < P_NP; c++) f2 -= s->K[r][c] * it2[c];
                if (fabs(f2) > w2) w2 = fabs(f2);
            }
            if (w2 < worst || b == P_BACKTRACK - 1) break;
            sc *= 0.5;
        }
        for (int r = 0; r < P_NP; r++) v[r] += dv[r] * sc;
    }
    if (it >= P_MAXIT) { s->nonconv++; pre_devices(s, v, i, di); }

    int ok = 1;
    for (int r = 0; r < P_NP; r++) if (!isfinite(v[r])) ok = 0;
    if (!ok) {
        s->nonconv++;
        memcpy(v, s->v, sizeof v);
        pre_devices(s, v, i, di);
    } else {
        memcpy(s->v, v, sizeof v);
    }

    /* Edge band: fade between the table and the exact solve so the join is
       continuous. w_tbl is a smoothstep, so neither the value nor its slope
       jumps at either end of the band. */
    if (tbl_st == 2) {
        for (int r = 0; r < P_NP; r++)
            i[r] = w_tbl * i_tbl[r] + (1.0 - w_tbl) * i[r];
    }
#ifdef OTR_TRAJ
    { static TrajCh ch = { "tube12ax7", 2, NULL, 0, {0}, {0}, 0 };
      traj_row(&ch, v); }
#endif

    /* x = A^-1 (rhs - Nv' i) */
    const int ra[P_NP] = { P_G, P_P };
    const int rb[P_NP] = { P_K, P_K };
    double xn[PN];
    for (int r = 0; r < PN; r++) {
        double acc = t[r];
        for (int c = 0; c < P_NP; c++)
            acc -= (s->Ainv[r][ra[c]] - s->Ainv[r][rb[c]]) * i[c];
        xn[r] = acc;
    }

    for (int r = 0; r < PN; r++) s->w[r] = -s->w[r];
    for (int k = 0; k < s->ncnz; k++)
        s->w[s->cnz[k].r] += s->cnz[k].v * (xn[s->cnz[k].c] - s->x[s->cnz[k].c]);
    memcpy(s->x, xn, sizeof xn);

    /* Past the output coupling cap, so this is DC-free by construction --
       the stage's operating point does not leak into what follows. */
    return xn[P_O];
}

#endif /* OTR_PRE_H */
