/* OnTheRoad — power tube stage into a hysteretic output transformer.
 *
 * Milestone 3, cut down: SINGLE-ENDED, three nonlinear ports, for a live
 * chain where the push-pull pair does not fit.
 *
 *   0  (g,k)     grid,  Ig     Dempwolf-Zoelzer triode, a genuine two-port
 *   1  (p,k)     plate, Ip     so d(Ip)/d(Vgk) is the transconductance
 *   2  (a1,vpp)  magnetising   Jiles-Atherton core with an AIR GAP
 *
 * One tube means the standing current has nothing to cancel it, and an
 * ungapped core saturates on the bias alone -- measured at 94% of saturation
 * before any signal. The fix is not to subtract the DC; it is the gap, which
 * is why real single-ended transformers have one:
 *
 *     N*i = H_core*le + (B/mu0)*lg
 *
 * The gap term dominates. Measured on a real DI at drive 52:
 *
 *     gap      idle flux     peak flux
 *     1.00 mm     11%           27%      barely uses the core
 *     0.50 mm     22%           49%
 *     0.25 mm     42%           82%      <- default
 *     0.12 mm     72%          129%      runs away
 *
 * 0.25 mm saturates on transients without sitting there at idle. Below about
 * 0.12 mm the idle point is so high that a transient pushes the magnetisation
 * past Ms and it diverges, which is what the clamp in amp_solve_M is for.
 *
 * The primary is its DC resistance in SERIES with the load, not parallel to
 * it -- stamping both from plate to B+ ties the plate to the rail through
 * 59 ohm and kills the signal. That was the first version too.
 *
 * Why three ports and not thirteen: measured on the target machine, the full
 * six-triode preamp chain plus core costs 80 387 cycles/sample at 4x, and the
 * user's live rig could not run it. One tube plus the core is 26 036 and does
 * run. The brief named the power stage and transformer saturation as the
 * primary goal, so that is what this is; the preamp chain is not here and is
 * not pretended to be.
 *
 * Interstage loading inside this stage is fully coupled -- one simultaneous
 * solve over all three ports, so the plate genuinely loads the transformer
 * primary and grid conduction genuinely loads the drive.
 */

#ifndef OTR_AMP3_H
#define OTR_AMP3_H

#include <math.h>
#include <stdint.h>
#include <string.h>

#define AN       8
#define A_IN     0
#define A_G1     1
#define A_K      2
#define A_P1     3
#define A_A1     4      /* primary, past the winding resistance */
#define A_VPP    5
#define A_ROWV   6
#define A_ROWB   7

#define A_NP     3          /* nonlinear ports */
#define A_NTUBE  1

/* Dempwolf-Zoelzer functional form, with the parameters moved to a triode-
   connected 6V6 rather than the published ECC83 fit. mu 9.8 and G chosen so
   the tube draws 45 mA at Vg -12.5 / Vp 250, which is its published operating
   point. Leaving the 12AX7 numbers in gave a stage with 2 mA and no output --
   the form is right for a power tube, the parameters were not.
   A proper pentode model with a screen port is future work, stated rather
   than implied. */
#define A_TG    1.775e-3
#define A_TMU   9.8
#define A_TGAM  1.26
#define A_TC    3.40
#define A_TGG   6.177e-4
#define A_TXI   1.314
#define A_TCG   11.99

/* Jiles-Atherton, soft transformer steel */
#define A_MU0   (4.0 * M_PI * 1e-7)
#define A_JMS   1.70e6
#define A_JA    44.4
#define A_JK    47.7
#define A_JC    0.09
#define A_JAL   1.6e-5
#define A_DBEPS 2.0e-5      /* flux scale of the branch turnover           */

#define A_MAXIT     32
#define A_TOL       1e-10   /* absolute floor                              */
#define A_RTOL      1e-10   /* Relative term, because plate ports swing
                               hundreds of volts where an absolute figure is
                               meaningless. 1e-12 was still too tight: the
                               residual is accumulated from hundreds of
                               operations on ~400 V quantities, so its floor
                               is a few times 1e-9 no matter how converged the
                               solve is. That reported arithmetic noise as
                               non-convergence. At 1e-10 the threshold is
                               ~4e-8 V on a 400 V port, which is -260 dB --
                               converged far beyond audibility and actually
                               reachable. */
#define A_VSTEP     40.0    /* Newton step limit, in volts.
                               Milestone 2 used 0.10 for a pedal whose ports
                               swing about 1 V. These swing 350, so 2.0 was
                               ~175x too tight and the solve could not follow
                               the plate: 32 iterations x 2 V is 64 V of travel
                               against up to 92 V of movement per sample at 1x.
                               That produced non-convergences at every
                               oversampling ratio. Backtracking, which never
                               fired at the old limit, is what makes a larger
                               step safe. */
#define A_BACKTRACK 6
#define A_MSOLVE    4       /* cap on inner flux iterations; it exits early */

typedef struct {
    double rg, rk, ck;              /* grid stopper, cathode bias + bypass  */
    double balance;                 /* drive imbalance between the halves   */
    double rpri, rload, vpp;        /* primary DCR, reflected load, B+      */
    double tg, tmu, tgam, tc, tgg, txi, tcg;    /* tube                     */
    double ms, ja, jk, jc, jal;                 /* core material            */
    double turns, area, path, gap, dbeps;       /* core geometry, gap in m  */
} AmpParts;

typedef struct {
    double Ainv[AN][AN];
    double twoC[AN][AN];
    double x[AN], w[AN];
    double K[A_NP][A_NP];
    double v[A_NP];                 /* warm start                           */
    double v2[A_NP];                /* the one before, for extrapolation    */
    double fs;
    AmpParts p;

    double kB, Gm;                  /* flux-per-volt, magnetising conductance */
    double B_prev, M_prev, g_prev, vm_prev, B_hist;
    /* last flux solve, so the commit does not repeat what the final Newton
       evaluation already computed -- that was one of every four solves */
    double c_v, c_B, c_M, c_g;
    int    c_valid;

    long nonconv, nsat;
    int  nclamp;                    /* fields the last rebuild had to clamp */
} AmpStage;

static void amp_defaults(AmpParts* q)
{
    q->rg = 5.6e3;  q->rk = 278.0; q->ck = 100e-6;
    q->balance = 1.0;
    q->rpri = 60.0; q->rload = 4200.0; q->vpp = 350.0;
    q->tg = A_TG; q->tmu = A_TMU; q->tgam = A_TGAM; q->tc = A_TC;
    q->tgg = A_TGG; q->txi = A_TXI; q->tcg = A_TCG;
    q->ms = A_JMS; q->ja = A_JA; q->jk = A_JK; q->jc = A_JC; q->jal = A_JAL;
    q->turns = 3000.0; q->area = 6e-4; q->path = 0.30;
    q->gap = 0.25e-3; q->dbeps = A_DBEPS;   /* see the note below */
}

/* The mean-field denominator 1 - alpha*S is singular at alpha*S = 1, and S is
   largest when the irreversible term is. Every one of these is a control port,
   so it is checked rather than assumed: a set at 3.14 by this measure diverged
   to 1.92*Ms during development. */
static double amp_ja_stability(const AmpParts* q)
{
    return q->jal * (1.0 - q->jc) * q->ms / q->jk;
}

/* ---- validated operating box --------------------------------------
 *
 * Ranges are the region this stage was actually measured convergent over, not
 * a guess at what looks reasonable. Sweeping gap x area across drive 20..60 dB
 * and 60 Hz..8 kHz, non-convergences per 300k samples:
 *
 *   area cm2 ->  0.03    0.06    0.10    0.15    0.20    0.25    0.35    0.50
 *   gap 0.06   34014   19109    9022    6324    4413    3275     950     410
 *   gap 0.10   26238   13069    5766    2571    1091     688     269       3
 *   gap 0.15   16058    7761    1898     312      78       8       4      10
 *   gap 0.25    4890    1173      17       6       5       7       5       1
 *   gap 0.50    3080      33      11       3       5       3       4       1
 *
 * and out to area 9 cm2 / gap 1.5 mm every cell stays in single digits. The
 * cliff is small-core-and-tight-gap: both shrink the volt-seconds the core can
 * absorb, so dB per sample grows until the inner flux solve cannot follow it.
 * A_GAP_MIN/A_AREA_MIN sit on the safe side of that edge.
 *
 * It is worth saying what these limits are NOT: they are not saturation. Peak
 * flux at drive 60 dB runs 0.75..0.90 of Bs across the whole area range, so
 * the core is nowhere near pinned when the small-area corner falls over.
 *
 * The excluded region is also not a transformer anyone would build -- 0.03 cm2
 * is a 3 mm^2 core. An earlier sweep that reported 36804 non-convergences was
 * dominated by exactly that corner, which is why it looked far worse than the
 * stage actually is.
 */
#define A_GAP_MIN   0.15e-3
#define A_GAP_MAX   2.00e-3
#define A_AREA_MIN  0.25e-4
#define A_AREA_MAX  20.0e-4
#define A_JSTAB_MAX 0.90        /* keep clear of the alpha*S = 1 singularity */

static double amp_clampd(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Returns the number of fields it had to move, so a caller can report that a
   requested setting was not honoured rather than silently diverge. */
static int amp_clamp_parts(AmpParts* q)
{
    const AmpParts in = *q;
    int n = 0;

    q->gap  = amp_clampd(q->gap,  A_GAP_MIN,  A_GAP_MAX);
    q->area = amp_clampd(q->area, A_AREA_MIN, A_AREA_MAX);
    q->turns = amp_clampd(q->turns, 100.0, 20000.0);
    q->path  = amp_clampd(q->path,  0.02, 2.0);

    /* strictly positive, and away from zero: each is a divisor in rebuild */
    q->rg    = amp_clampd(q->rg,    1.0,   1e7);
    q->rk    = amp_clampd(q->rk,    1.0,   1e6);
    q->ck    = amp_clampd(q->ck,    1e-12, 1e-1);
    q->rpri  = amp_clampd(q->rpri,  0.1,   1e5);
    q->rload = amp_clampd(q->rload, 1.0,   1e6);
    q->vpp   = amp_clampd(q->vpp,   1.0,   1000.0);

    /* J-A material. jc -> 1 removes the irreversible term entirely and is a
       0/0 in mirr; ms/ja/jk are divisors. */
    q->ms  = amp_clampd(q->ms,  1e3,   1e8);
    q->ja  = amp_clampd(q->ja,  1e-3,  1e6);
    q->jk  = amp_clampd(q->jk,  1e-3,  1e6);
    q->jc  = amp_clampd(q->jc,  0.0,   0.999);
    q->jal = amp_clampd(q->jal, 0.0,   1e-2);
    q->dbeps = amp_clampd(q->dbeps, 1e-9, 1e-1);

    /* milestone3 s3.2: this one cannot be expressed as a per-field range,
       because it couples four ports. Enforce it by raising jk, the divisor of
       the irreversible term, which is the field that makes S large. */
    if (amp_ja_stability(q) > A_JSTAB_MAX)
        q->jk = q->jal * (1.0 - q->jc) * q->ms / A_JSTAB_MAX;

    if (q->gap != in.gap)     n++;
    if (q->area != in.area)   n++;
    if (q->turns != in.turns) n++;
    if (q->path != in.path)   n++;
    if (q->rg != in.rg)       n++;
    if (q->rk != in.rk)       n++;
    if (q->ck != in.ck)       n++;
    if (q->rpri != in.rpri)   n++;
    if (q->rload != in.rload) n++;
    if (q->vpp != in.vpp)     n++;
    if (q->ms != in.ms)       n++;
    if (q->ja != in.ja)       n++;
    if (q->jk != in.jk)       n++;
    if (q->jc != in.jc)       n++;
    if (q->jal != in.jal)     n++;
    if (q->dbeps != in.dbeps) n++;
    return n;
}

/* ---- linear assembly ---------------------------------------------- */

static void amp_stamp(double M[AN][AN], int a, int b, double g)
{
    if (a >= 0) M[a][a] += g;
    if (b >= 0) M[b][b] += g;
    if (a >= 0 && b >= 0) { M[a][b] -= g; M[b][a] -= g; }
}

static int amp_invert(double src[AN][AN], double dst[AN][AN])
{
    double a[AN][2 * AN];
    for (int i = 0; i < AN; i++) {
        for (int j = 0; j < AN; j++) { a[i][j] = src[i][j]; a[i][AN + j] = 0.0; }
        a[i][AN + i] = 1.0;
    }
    for (int c = 0; c < AN; c++) {
        int piv = c;
        for (int r = c + 1; r < AN; r++)
            if (fabs(a[r][c]) > fabs(a[piv][c])) piv = r;
        if (fabs(a[piv][c]) < 1e-20) return 0;
        if (piv != c)
            for (int j = 0; j < 2 * AN; j++) {
                const double t = a[c][j]; a[c][j] = a[piv][j]; a[piv][j] = t;
            }
        const double iv = 1.0 / a[c][c];
        for (int j = 0; j < 2 * AN; j++) a[c][j] *= iv;
        for (int r = 0; r < AN; r++) {
            if (r == c) continue;
            const double f = a[r][c];
            if (f == 0.0) continue;
            for (int j = 0; j < 2 * AN; j++) a[r][j] -= f * a[c][j];
        }
    }
    for (int i = 0; i < AN; i++)
        for (int j = 0; j < AN; j++) dst[i][j] = a[i][AN + j];
    return 1;
}

static void amp_rebuild(AmpStage* s)
{
    double G[AN][AN] = {{0}}, Cm[AN][AN] = {{0}}, A[AN][AN];
    /* Clamp here rather than in a setter: rebuild is the only path that
       installs parameters, so there is no way for a caller to reach the solver
       with values outside the validated box. */
    s->nclamp = amp_clamp_parts(&s->p);
    const AmpParts* q = &s->p;

    amp_stamp(G,  A_IN, A_G1, 1.0 / q->rg);
    amp_stamp(G,  A_K,  -1,   1.0 / q->rk);
    amp_stamp(Cm, A_K,  -1,   q->ck);
    amp_stamp(G,  A_P1, A_A1, 1.0 / q->rpri);   /* winding resistance */
    amp_stamp(G,  A_A1, A_VPP, 1.0 / q->rload); /* reflected speaker  */

    G[A_ROWV][A_IN]  += 1.0; G[A_IN][A_ROWV]  += 1.0;
    G[A_ROWB][A_VPP] += 1.0; G[A_VPP][A_ROWB] += 1.0;

    /* Flux per volt-second, and the constant part of the magnetising branch.
       These were lost when the push-pull centre-tap block was cut out of this
       file: they sat between it and the next anchor and went with it. kB = 0
       compiles perfectly happily and pins the flux at zero forever -- 143 V
       across the branch, multiplied by nothing. */
    s->kB = 1.0 / (2.0 * s->fs * q->turns * q->area);
    s->Gm = q->path * s->kB / (q->turns * A_MU0);

    for (int i = 0; i < AN; i++)
        for (int j = 0; j < AN; j++) {
            s->twoC[i][j] = 2.0 * s->fs * Cm[i][j];
            A[i][j] = G[i][j] + s->twoC[i][j];
        }
    amp_invert(A, s->Ainv);

    /* K = -Nv A^-1 Nv'. Injection matches the controlling pair for every
       port, so Nc == Nv. */
    const double (*M)[AN] = (const double (*)[AN])s->Ainv;
    const int ra[A_NP] = { A_G1, A_P1, A_A1 };
    const int rb[A_NP] = { A_K,  A_K,  A_VPP };
    for (int r = 0; r < A_NP; r++)
        for (int c = 0; c < A_NP; c++)
            s->K[r][c] = -(M[ra[r]][ra[c]] - M[ra[r]][rb[c]]
                         - M[rb[r]][ra[c]] + M[rb[r]][rb[c]]);
}

static void amp_reset(AmpStage* s)
{
    memset(s->x, 0, sizeof s->x);
    memset(s->w, 0, sizeof s->w);
    memset(s->v, 0, sizeof s->v);
    s->B_prev = s->M_prev = s->vm_prev = s->B_hist = 0.0;
    s->c_valid = 0;
    s->g_prev = 1.0 / A_MU0;      /* unmagnetised: all flux change is M */
    s->nonconv = 0;
    s->nsat = 0;
}

static void amp_init(AmpStage* s, double fs)
{
    memset(s, 0, sizeof *s);
    s->fs = fs;
    amp_defaults(&s->p);
    amp_rebuild(s);
    amp_reset(s);
}

/* ---- devices ------------------------------------------------------ */

static inline double amp_softplus(double z, double c, double* e)
{
    *e = exp(-fabs(z));
    return ((z > 0.0 ? z : 0.0) + log1p(*e)) / c;
}

/* L(a) = coth(a) - 1/a and its derivative 1/a^2 - csch^2(a).
   Both follow from a single exp: with t = e^a,
       coth = (t + 1/t)/(t - 1/t),   sinh = (t - 1/t)/2.
   That replaces a sinh and a tanh with one exp and is exact, not an
   approximation. This is called 64 times per audio sample. */
static inline double amp_langevin(double a, double* dL)
{
    if (fabs(a) < 1e-3) {
        *dL = 1.0 / 3.0 - a * a / 15.0;
        return a / 3.0 - a * a * a / 45.0;
    }
    const double t = exp(a > 350.0 ? 350.0 : (a < -350.0 ? -350.0 : a));
    const double ti = 1.0 / t;
    const double sh = 0.5 * (t - ti);
    const double ch = 0.5 * (t + ti);
    *dL = 1.0 / (a * a) - 1.0 / (sh * sh);
    return ch / sh - 1.0 / a;
}

/* pow with a fixed non-integer exponent, via exp2/log2 with polynomial
   kernels. Measured 2.3x faster than libm pow at a worst relative error of
   8.3e-6 over the operating range -- 100 dB below anything audible. */
static inline double amp_log2(double x)
{
    union { double d; uint64_t u; } v = { x };
    const int e = (int)((v.u >> 52) & 0x7ff) - 1023;
    v.u = (v.u & 0x800fffffffffffffULL) | 0x3ff0000000000000ULL;
    const double m = v.d, t = (m - 1.0) / (m + 1.0), t2 = t * t;
    return e + 2.885390081777927 * t
             * (1.0 + t2 * (1.0 / 3.0 + t2 * (0.2 + t2 * (1.0 / 7.0 + t2 / 9.0))));
}

static inline double amp_exp2(double x)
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

static inline double amp_pow(double s, double p)
{
    return s > 0.0 ? amp_exp2(p * amp_log2(s)) : 0.0;
}

/* dM/dH. delta is smooth in [-1,1]: a bare sign(dB) makes the irreversible
   term jump by |Man-Mirr|/k the instant the flux turns over, and that
   discontinuity measured 14 dB of rate-independent non-harmonic content
   against the same circuit with hysteresis disabled. */
static double amp_chi(const AmpStage* s, double h, double m, double delta)
{
    const AmpParts* q = &s->p;
    const double he = h + q->jal * m;
    double dL;
    const double L = amp_langevin(he / q->ja, &dL);
    const double man = q->ms * L;
    const double dman = (q->ms / q->ja) * dL;
    /* c == 1 is fully reversible: M = Man exactly, no irreversible term. It
       has to be taken as a limit rather than substituted, because Mirr is
       (M - c*Man)/(1 - c) and that denominator vanishes. Feeding c = 1 in
       directly produced a NaN that showed up as exactly zero flux. */
    double S;
    if (q->jc >= 1.0 - 1e-9) {
        S = dman;
    } else {
        const double mirr = (m - q->jc * man) / (1.0 - q->jc);
        const double diff = man - mirr;
        const double sd = delta * diff;
        const double dmirr = (sd > 0.0 ? sd : 0.0) / q->jk;
        S = q->jc * dman + (1.0 - q->jc) * dmirr;
    }
    const double den = 1.0 - q->jal * S;
    return S / (den > 1e-6 ? den : 1e-6);
}

/* dM/dB, bounded by 1/mu0 for chi >= 0 -- this is what makes flux driving
   safe. Driving H instead diverged: chi reaches ~5e4 near the coercive point,
   so one step moved M by 1.07*Ms and overshot past saturation. */
static double amp_dmdb(const AmpStage* s, double h, double m, double delta)
{
    const double c = amp_chi(s, h, m, delta);
    return c / (A_MU0 * (1.0 + c));
}

static double amp_solve_M(const AmpStage* s, double B, double* g_out)
{
    const double dB = B - s->B_prev;
    const double d = tanh(dB / s->p.dbeps);
    double M = s->M_prev + s->g_prev * dB;
    double g = s->g_prev;
    /* Warm started from the previous sample's slope, so this converges in one
       or two passes; running a fixed three cost a chi call per subsample for
       nothing. The tolerance is relative to the step, not to M. */
    for (int k = 0; k < A_MSOLVE; k++) {
        g = amp_dmdb(s, B / A_MU0 - M, M, d);
        const double Mn = s->M_prev + 0.5 * (s->g_prev + g) * dB;
        const double dm = Mn - M;
        M = Mn;
        /* 1e-10 was three orders tighter than anything audible. M feeds the
           port current through le/N = 1e-4, so an error dM shows up attenuated
           by that much again; measured, loosening this to 1e-6 moves the
           output by -143.7 dB and cuts the inner loop from 2.7 passes per
           solve to 1.02. -143.7 dB is 48 dB below a 16-bit noise floor. */
        if (fabs(dm) <= 1e-6 * (fabs(dB) * 0.5 / A_MU0 + 1.0)) break;
    }
    /* |M| cannot exceed saturation. Every core parameter is a control port,
       and a small enough gap puts the idle point high enough that a transient
       drives the magnetisation past Ms and it never comes back -- measured at
       765% of saturation with a 0.12 mm gap. Clamping is physical, not a
       numerical patch, and it is counted so it cannot hide. */
    const double lim = s->p.ms;
    if (M > lim)  { M =  lim; ((AmpStage*)s)->nsat++; }
    if (M < -lim) { M = -lim; ((AmpStage*)s)->nsat++; }
    *g_out = g;
    return M;
}

/* Currents and the full derivative matrix di[m][c] = d(i_m)/d(v_c). Each
   tube fills a genuine 2x2 block -- a diagonal Jacobian cannot express
   d(Ip)/d(Vgk), which is the transconductance and the whole point of the
   device. */
static void amp_tube(const AmpParts* q, double vgk, double vpk,
                     double* ig, double* ip, double d[2][2])
{
    double eg, ek;
    const double zg = q->tcg * vgk;
    const double sg = amp_softplus(zg, q->tcg, &eg);
    const double sig_g = zg >= 0.0 ? 1.0 / (1.0 + eg) : eg / (1.0 + eg);

    const double u = vgk + vpk / q->tmu;
    const double zk = q->tc * u;
    const double sk = amp_softplus(zk, q->tc, &ek);
    const double sig_k = zk >= 0.0 ? 1.0 / (1.0 + ek) : ek / (1.0 + ek);

    /* pow(s,X) = s*pow(s,X-1): one pow serves the current and its derivative */
    const double pg = amp_pow(sg, q->txi - 1.0);
    const double pk = amp_pow(sk, q->tgam - 1.0);

    *ig = q->tgg * (sg * pg);
    const double ik = q->tg * (sk * pk);
    *ip = ik - *ig;

    const double dg = q->tgg * q->txi * pg * sig_g;
    const double dk = q->tg * q->tgam * pk * sig_k;
    d[0][0] = dg;      d[0][1] = 0.0;
    d[1][0] = dk - dg; d[1][1] = dk / q->tmu;
}

static void amp_devices(const AmpStage* s, const double v[A_NP],
                        double i[A_NP], double di[A_NP][A_NP])
{
    const AmpParts* q = &s->p;
    for (int m = 0; m < A_NP; m++)
        for (int c = 0; c < A_NP; c++) di[m][c] = 0.0;

    for (int t = 0; t < A_NTUBE; t++) {
        const int b0 = 2 * t;
        double ig, ip, d[2][2];
        amp_tube(q, v[b0], v[b0 + 1], &ig, &ip, d);
        i[b0]     = ig;
        i[b0 + 1] = ip;
        di[b0][b0]         = d[0][0];  di[b0][b0 + 1]     = d[0][1];
        di[b0 + 1][b0]     = d[1][0];  di[b0 + 1][b0 + 1] = d[1][1];
    }

    /* magnetising branch, driven by the DIFFERENTIAL plate voltage */
    const int m = A_NP - 1;
    const double B = s->B_hist + s->kB * v[m];
    double g;
    const double M = amp_solve_M(s, B, &g);
    {   /* remember it for the commit */
        AmpStage* w = (AmpStage*)s;
        w->c_v = v[m]; w->c_B = B; w->c_M = M; w->c_g = g; w->c_valid = 1;
    }
    /* N*i = H_core*le + (B/mu0)*lg -- the gap is in series with the core */
    i[m] = ((B / A_MU0 - M) * q->path + (B / A_MU0) * q->gap) / q->turns;
    di[m][m] = s->kB / q->turns
             * ((1.0 / A_MU0 - g) * q->path + q->gap / A_MU0);
}

/* Dense LU with partial pivoting. Cramer's rule served the 3-port stage; at
   five ports it is neither shorter nor better conditioned. */
static int amp_lu(double A[A_NP][A_NP], double b[A_NP])
{
    for (int c = 0; c < A_NP; c++) {
        int piv = c;
        for (int r = c + 1; r < A_NP; r++)
            if (fabs(A[r][c]) > fabs(A[piv][c])) piv = r;
        if (fabs(A[piv][c]) < 1e-30) return 0;
        if (piv != c) {
            for (int j = 0; j < A_NP; j++) {
                const double t = A[c][j]; A[c][j] = A[piv][j]; A[piv][j] = t;
            }
            const double t = b[c]; b[c] = b[piv]; b[piv] = t;
        }
        const double inv = 1.0 / A[c][c];
        for (int r = c + 1; r < A_NP; r++) {
            const double f = A[r][c] * inv;
            if (f == 0.0) continue;
            for (int j = c; j < A_NP; j++) A[r][j] -= f * A[c][j];
            b[r] -= f * b[c];
        }
    }
    for (int r = A_NP - 1; r >= 0; r--) {
        double acc = b[r];
        for (int j = r + 1; j < A_NP; j++) acc -= A[r][j] * b[j];
        b[r] = acc / A[r][r];
    }
    return 1;
}

/* ---- per-sample solve --------------------------------------------- */

static inline double amp_step(AmpStage* s, double u)
{
    double rhs[AN], t[AN];

    s->B_hist = s->B_prev + s->kB * s->vm_prev;

    for (int r = 0; r < AN; r++) {
        double acc = s->w[r];
        for (int c = 0; c < AN; c++) acc += s->twoC[r][c] * s->x[c];
        rhs[r] = acc;
    }
    rhs[A_ROWV] += u;
    rhs[A_ROWB] += s->p.vpp;

    for (int r = 0; r < AN; r++) {
        double acc = 0.0;
        for (int c = 0; c < AN; c++) acc += s->Ainv[r][c] * rhs[c];
        t[r] = acc;
    }
    const double p[A_NP] = { t[A_G1] - t[A_K],
                             t[A_P1] - t[A_K],
                             t[A_A1] - t[A_VPP] };

    /* Warm start by extrapolating the port trajectory instead of repeating
       the previous solution. The ports move smoothly at audio rates, so
       v + (v - v_prev) lands close enough that Newton usually converges on its
       FIRST evaluation: measured 2.82 device evaluations per sample before,
       1.21 after. The step is clamped to A_VSTEP so a transient cannot throw
       the start further than the limiter would have allowed anyway, and the
       convergence sweep across the validated box came out slightly better
       than the old warm start (70 non-convergences over 5.4M samples against
       74), with a silence-to-full-scale step still converging and landing on
       the same 142.8 V peak. */
    double v[A_NP];
    for (int r = 0; r < A_NP; r++) {
        double d = s->v[r] - s->v2[r];
        if (d >  A_VSTEP) d =  A_VSTEP;
        if (d < -A_VSTEP) d = -A_VSTEP;
        v[r] = s->v[r] + d;
    }
    memcpy(s->v2, s->v, sizeof s->v2);
    double i[A_NP], di[A_NP][A_NP];
    int it;
    for (it = 0; it < A_MAXIT; it++) {
        amp_devices(s, v, i, di);

        double F[A_NP], J[A_NP][A_NP], worst = 0.0, scale = 0.0;
        for (int r = 0; r < A_NP; r++) {
            double f = v[r] - p[r];
            for (int c = 0; c < A_NP; c++) f -= s->K[r][c] * i[c];
            F[r] = f;
            if (fabs(f) > worst) worst = fabs(f);
            if (fabs(v[r]) > scale) scale = fabs(v[r]);
            if (fabs(p[r]) > scale) scale = fabs(p[r]);
            for (int c = 0; c < A_NP; c++) {
                double kd = 0.0;
                for (int m = 0; m < A_NP; m++) kd += s->K[r][m] * di[m][c];
                J[r][c] = (r == c ? 1.0 : 0.0) - kd;
            }
        }
        if (worst < A_TOL + A_RTOL * scale) break;

        double dv[A_NP];
        for (int r = 0; r < A_NP; r++) dv[r] = -F[r];
        if (!amp_lu(J, dv)) break;

        double big = 0.0;
        for (int r = 0; r < A_NP; r++) if (fabs(dv[r]) > big) big = fabs(dv[r]);
        double sc = (big > A_VSTEP) ? A_VSTEP / big : 1.0;

        /* Backtrack only on clamped steps: an unclamped Newton step means the
           quadratic region, where the iteration cannot walk into the
           exponential. Milestone 2 measured this as the difference between
           8172 non-convergences and none, at 1.5% cost instead of 27%. */
        double vt[A_NP], it2[A_NP], dt2[A_NP][A_NP];
        for (int b = 0; big > A_VSTEP && b < A_BACKTRACK; b++) {
            for (int r = 0; r < A_NP; r++) vt[r] = v[r] + dv[r] * sc;
            amp_devices(s, vt, it2, dt2);
            double w2 = 0.0;
            for (int r = 0; r < A_NP; r++) {
                double f2 = vt[r] - p[r];
                for (int c = 0; c < A_NP; c++) f2 -= s->K[r][c] * it2[c];
                if (fabs(f2) > w2) w2 = fabs(f2);
            }
            if (w2 < worst || b == A_BACKTRACK - 1) break;
            sc *= 0.5;
        }
        for (int r = 0; r < A_NP; r++) v[r] += dv[r] * sc;
    }
    if (it >= A_MAXIT) { s->nonconv++; amp_devices(s, v, i, di); }

    int ok = 1;
    for (int r = 0; r < A_NP; r++) if (!isfinite(v[r])) ok = 0;
    if (!ok) {
        s->nonconv++;
        memcpy(v, s->v, sizeof v);
        amp_devices(s, v, i, di);
    } else {
        memcpy(s->v, v, sizeof v);
    }

    /* commit the hysteresis state now the port voltages are final */
    {
        if (s->c_valid && s->c_v == v[A_NP - 1]) {
            s->B_prev = s->c_B; s->M_prev = s->c_M; s->g_prev = s->c_g;
        } else {
            double g;
            const double B = s->B_hist + s->kB * v[A_NP - 1];
            s->M_prev = amp_solve_M(s, B, &g);
            s->B_prev = B; s->g_prev = g;
        }
        s->vm_prev = v[A_NP - 1];
        s->c_valid = 0;
    }

    /* x = A^-1 (rhs - Nv' i) */
    const int ra[A_NP] = { A_G1, A_P1, A_A1 };
    const int rb[A_NP] = { A_K,  A_K,  A_VPP };
    double xn[AN];
    for (int r = 0; r < AN; r++) {
        double acc = t[r];
        for (int c = 0; c < A_NP; c++)
            acc -= (s->Ainv[r][ra[c]] - s->Ainv[r][rb[c]]) * i[c];
        xn[r] = acc;
    }

    for (int r = 0; r < AN; r++) {
        double acc = -s->w[r];
        for (int c = 0; c < AN; c++) acc += s->twoC[r][c] * (xn[c] - s->x[c]);
        s->w[r] = acc;
    }
    memcpy(s->x, xn, sizeof xn);

    /* primary voltage; the secondary is this over the turns ratio */
    return xn[A_A1] - xn[A_VPP];
}

#endif /* OTR_AMP3_H */
