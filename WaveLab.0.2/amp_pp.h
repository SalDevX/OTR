/* OnTheRoad — power tube stage into a hysteretic output transformer.
 *
 * Milestone 3. A push-pull PAIR into the transformer. Five nonlinear ports:
 *
 *   0  (g1,k)   grid 1, Ig1    Dempwolf-Zoelzer triode, a genuine two-port
 *   1  (p1,k)   plate 1, Ip1   so d(Ip)/d(Vgk) is the transconductance
 *   2  (g2,k)   grid 2, Ig2
 *   3  (p2,k)   plate 2, Ip2
 *   4  (p1,p2)  magnetising    Jiles-Atherton core, flux driven
 *
 *                     B+ (centre tap)
 *                       |
 *              +--------+--------+
 *           Rpri/2            Rpri/2
 *              |                 |
 *             p1                p2
 *              |                 |
 *           Rpri/2            Rpri/2      winding resistance, in each leg
 *              |                 |
 *             a1 ---[ Lmag ]--- a2       magnetising branch and reflected
 *                  [ Rload ]             load across the FULL primary,
 *                                        with the centre tap tied to a1/a2
 *                                        by an MNA constraint row
 *            tube1             tube2
 *              |                 |
 *              +--------+--------+
 *                       |
 *                     Rk || Ck
 *
 * The pair is not decoration. A single tube's 45 mA of standing current
 * magnetises the core with nothing opposing it: the first version measured
 * -2.02 T at idle against a 2.14 T saturation, 94% saturated before any
 * signal arrived, and every drive level then pinned peak flux at ~2.0 T. In
 * push-pull both tubes sit at the same plate voltage, so the flux port sees
 * zero volts at idle and the DC cancels because it physically does. Only the
 * differential swing magnetises the core.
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

#ifndef OTR_AMPPP_H
#define OTR_AMPPP_H

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "spk.h"
#include "trajdump.h"

#ifdef OTR_DUMP_P
/* Milestone 7 §2.1: dump the actual (p, state) trajectory so its effective
   rank can be measured before a table grid is chosen. Compile-gated -- the
   shipping build never sees it. OTR_DUMP_P_FILE names the output, and
   OTR_DUMP_P_EVERY subsamples for the SVD while min/max still track every
   sample. */
#include <stdio.h>
#include <stdlib.h>
static FILE*  amp_dump_f = NULL;
static long   amp_dump_n = 0, amp_dump_every = 16;
static double amp_dump_lo[8], amp_dump_hi[8];
static int    amp_dump_init = 0;
static const char* AMP_DUMP_NAME[8] = {
    "p0 (g1,k)", "p1 (p1,k)", "p2 (g2,k)", "p3 (p2,k)", "p4 (flux)",
    "vm_prev", "M_prev", "dir"
};
static void amp_dump_close(void)
{
    if (amp_dump_f) { fclose(amp_dump_f); amp_dump_f = NULL; }
    fprintf(stderr, "  trajectory: %ld samples, range actually visited\n",
            amp_dump_n);
    for (int i = 0; i < 8; i++)
        fprintf(stderr, "    %-10s %14.6g .. %14.6g   (span %.6g)\n",
                AMP_DUMP_NAME[i], amp_dump_lo[i], amp_dump_hi[i],
                amp_dump_hi[i] - amp_dump_lo[i]);
}
static void amp_dump_row(const double* r)
{
    if (!amp_dump_init) {
        const char* path = getenv("OTR_DUMP_P_FILE");
        const char* ev   = getenv("OTR_DUMP_P_EVERY");
        if (ev) amp_dump_every = atol(ev);
        if (amp_dump_every < 1) amp_dump_every = 1;
        if (path) amp_dump_f = fopen(path, "wb");
        for (int i = 0; i < 8; i++) { amp_dump_lo[i] = 1e300; amp_dump_hi[i] = -1e300; }
        amp_dump_init = 1;
        atexit(amp_dump_close);
    }
    for (int i = 0; i < 8; i++) {
        if (r[i] < amp_dump_lo[i]) amp_dump_lo[i] = r[i];
        if (r[i] > amp_dump_hi[i]) amp_dump_hi[i] = r[i];
    }
    if (amp_dump_f && (amp_dump_n % amp_dump_every) == 0) {
        float f[8];
        for (int i = 0; i < 8; i++) f[i] = (float)r[i];
        fwrite(f, sizeof f, 1, amp_dump_f);
    }
    amp_dump_n++;
}
#endif

#define AN       20
#define A_IN     0      /* drive, positive phase                         */
#define A_INN    1      /* drive, inverted phase (from a phase inverter) */
#define A_G1     2
#define A_G2     3
#define A_K      4      /* shared cathode                                */
#define A_P1     5
#define A_P2     6
#define A_A1     7      /* primary, past the winding resistance          */
#define A_A2     8
#define A_VPP    9      /* centre tap                                    */
#define A_ROWV   10
#define A_ROWVN  11
#define A_ROWB   12
#define A_ROWT   13     /* transformer common-mode current               */
#define A_S1     14     /* speaker: past the voice coil resistance       */
#define A_S2     15     /* speaker: past the voice coil inductance       */
#define A_L1     19     /* OT secondary side, past the leakage inductance.
                          The load hangs here rather than straight off the
                          primary, so the leakage is IN SERIES with it.   */
#define A_PRS    18     /* the feedback divider's tap. Presence shunts it to
                          ground through a cap, so the loop weakens with
                          frequency and the top comes back.              */
#define A_HT     17     /* the RAW supply, before the rectifier's own
                          resistance. B+ (A_VPP) is downstream of it now and
                          is free to sag, which is the whole of phase 2. */
#define A_SCR    16     /* screen supply: B+ through the dropper, with its
                          own decoupling cap. Both screens sit on it, as
                          they do in the amp, so the two tubes share the
                          sag they cause each other.                    */

/* 7: grid 1, screen and plate for each tube, plus the core. Was 5 when the
   tubes were triode-connected and had no screen of their own. */
#define A_NP     7          /* nonlinear ports */
#define A_NTUBE  2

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

/* Feedback divider. Only the impedance these present to the presence cap
   matters -- their ratio is normalised out of the loop gain. */
#define A_PRS_RF 820.0
#define A_PRS_RG 100.0

/* Beam-pentode parameters, fitted to all three Class A1 columns of the GE
   6V6-GT sheet ET-T914; rms 3.5% over 12 published numbers. The device
   function and the reasoning are further down, at amp_pentode(). See
   doc/phase0-6v6-reference.md and doc/fit-6v6-pentode.py. */
#define A_PG     1.14698e-3    /* fitted: rms 3.1% over 12 datasheet numbers   */
#define A_PC     33.44          /* plus four knee ratios off the page-4 graph   */
#define A_PMU_S  9.072          /* grid 1 -> screen mu                          */
#define A_PMU_P  1353.6         /* grid 1 -> plate mu; 149x weaker, and that
                                   ratio IS the pentode                         */
#define A_PGAM   1.381
/* Screen INTERCEPTION: what the screen takes above the knee. BOUNDED at low
   x rather than a power law -- see the note at amp_pentode. */
#define A_PGA    0.15533
#define A_PXC    1.163
#define A_PQ     2.343
/* Plate ACCEPTANCE: the knee. n is large because the real knee is nearly a
   corner -- 87% of plateau by Vp = 25 V at Vg2 = 250. */
#define A_PKR    0.082114
#define A_PN     5.349

/* Jiles-Atherton, soft transformer steel */
#define A_MU0   (4.0 * M_PI * 1e-7)
#define A_JMS   1.70e6
#define A_JA    44.4
#define A_JK    47.7
#define A_JC    0.09
#define A_JAL   1.6e-5
#define A_DBEPS 2.0e-5      /* flux scale of the branch turnover           */

#ifndef A_MAXIT
/* 128, not 32. At 32 this stage failed to converge 416 times in 3 M samples
   at the TOP OF ITS OWN KNOBS (amp_drive 40, pre_drive 30 -- both the port
   maxima, not out-of-range values), bailing out with a 73.5 V residual
   against a 6.4e-8 tolerance. That is not "nearly converged", it is the
   iteration being cut off mid-descent.

   The iteration histogram is a smooth converging tail -- 32:143 33:96 34:79
   35:52 36:18 37:7 ... 57:1 -- so everything past the old cap was ordinary
   work, not divergence. Raising the cap catches it:

       nonconv          416 -> 13
       instructions     +0.07% at normal settings, +0.05% at max drive
       output           BIT-IDENTICAL at normal settings

   Free, because mean iterations are 3.45 either way: only a vanishing
   fraction of samples ever exceed 32, so the typical solve is untouched.

   Four other fixes were measured and rejected, all of which made it WORSE
   because they spent iterations out of a budget that was itself the defect:
   A_BACKTRACK 20 (416->566), backtracking on every step (416->1052, and
   +9% cost for output that is bit-identical here), A_VSTEP 15 (416->60713),
   and dropping the extrapolated warm start (416->266 but worse everywhere
   else). See doc/adr/.

   NOT applied to the triode. P_MAXIT 128 leaves pre.h at exactly 35
   non-convergences -- its histogram is bimodal (converges in <=7 or never),
   so those 35 are stuck rather than slow and more budget only wastes
   iterations on them. Different failure, different fix, still open. */
#define A_MAXIT     128
#endif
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
#ifndef A_VSTEP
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
#endif
#ifndef A_BACKTRACK
#define A_BACKTRACK 6
#endif
#define A_MSOLVE    4       /* cap on inner flux iterations; it exits early */

/* Inner flux-solve tolerance, left overridable so the two milestone-4 changes
   can be measured apart rather than as a bundle. See amp_solve_M.
 *
 * amp3.h uses 1e-6 and measured -143.7 dB. That did NOT transfer: five ports
 * accumulate more, and at 1e-6 the push-pull residual is -137.0 dB at drive
 * +34, which misses the -140 dB gate milestone5-plan fixed in advance.
 * Measured across the tolerance instead of relaxing the gate --
 * cycles/sample at drive +34, residual worst case over +6/+20/+34:
 *
 *     1e-6    9453   -137.0 dB     misses the gate
 *     1e-7   10012   -160.3 dB     <- taken
 *     1e-8   10637   -180.2 dB
 *     1e-10  11151   -203.8 dB     warm start alone
 *     m3     12915        ref
 *
 * 1e-7 costs 5.9% more than 1e-6 and buys 23 dB. The warm start is the change
 * that is nearly free and nearly exact; the flux tolerance is the one that
 * trades, so it is set where the trade is still obviously worth it. */
#ifndef A_MTOL
#define A_MTOL      1e-7
#endif

typedef struct {
    double rg, rk, ck;              /* grid stopper, cathode bias + bypass  */
    double balance;                 /* drive imbalance between the halves   */
    double rpri, rload, vpp;        /* primary DCR, reflected load, RAW rail */
    double rht, cht;                /* rectifier resistance, reservoir cap  */
    int    tri;                     /* 1 = screens strapped to the plates   */
    double nfb;                     /* global negative feedback, 0 = none   */
    double prs;                     /* presence: the shunt cap, farads      */
    double tg, tmu, tgam, tc, tgg, txi, tcg;    /* tube                     */
    double pg, pc, pmu_s, pmu_p, pgam;          /* pentode                  */
    double pga, pxc, pq;                        /* screen interception      */
    double pkr, pn;                             /* plate knee               */
    double rg2, cg2;                            /* screen dropper and its cap */
    double ms, ja, jk, jc, jal;                 /* core material            */
    double turns, area, path, dbeps;            /* core geometry            */
    /* Output transformer bandwidth. Without these the OT is primary DCR
       plus the core plus the reflected load, which has no upper limit at
       all -- the model's response peaked at 20 kHz and was still climbing.
       A real guitar OT is deliberately narrow and is a large part of why a
       cranked amp is not fizzy. lleak = 0 restores the old topology exactly,
       so the A/B stays honest the way spk_on's does. */
    double lleak;                   /* leakage inductance, H, plate-to-plate */
    double cw;                      /* effective shunt C across the primary  */
    SpkParts spk;                   /* reactive load; see spk.h             */
    int      spk_on;                /* 0 = the old fixed rload resistor     */
} AmpParts;

/* twoC is 2*fs*C. This network has exactly ONE capacitor -- the cathode
   bypass -- so two of the 196 entries are non-zero and the per-sample loops
   were doing 392 multiplies by zero. Skipping a zero is bit-identical for
   finite state (x + 0.0*v == x), and the non-zeros are visited in the same
   row-major order, so the accumulation order is unchanged too. */
typedef struct {
    double Ainv[AN][AN];
    double twoC[AN][AN];
    struct { int r, c; double v; } cnz[AN * AN];
    int    ncnz;
    /* Inductors. Trapezoidal companion, same derivation as the capacitors
       above but the history current LEAVES node a rather than entering it:
           i(n+1) = GL v(n+1) + [ i(n) + GL v(n) ]      GL = 1/(2 fs L)
       so the bracket is subtracted at a and added at b. There are at most
       three: the voice coil and the motional tank in the speaker, and the
       OT leakage when lleak > 0. The list is empty when the load is the old
       resistor and lleak is 0. Size every inductor array by A_NL: lnz[] sits
       right before nlnz, so a third entry written into a [2] array lands on
       the count itself and the per-sample loops then index x[] with garbage. */
#define A_NL 3
    struct { int a, b; double gl; } lnz[A_NL];
    int    nlnz;
    double iL[A_NL];
    double x[AN], w[AN];

    /* ---- structural sparsity of the per-sample linear algebra ----------
     * The 16x16 `Ainv.rhs` this replaces was multiplying guaranteed zeros:
     * rhs can only be nonzero where a capacitor history, an inductor branch
     * or one of the three source rows stamps it -- 7 of 16 rows with the
     * speaker in, 4 without. And of the 16 node voltages it produced, only
     * the 5 the history reads back are ever used.
     *
     * This is NOT the rank-3 collapse measured in doc §2.1-RESULT-D. That
     * one is a property of the DATA and is exact only while `balance == 1`
     * (see the note in amp_build); this one is a property of the STAMP
     * PATTERN and is exact for every input. */
    int    nrz, rz[AN];             /* rhs rows that can be nonzero        */
    int    nxr, xr[AN];             /* node rows the history reads back    */
    int    onode;                   /* load side of the leakage: A_L1 or A_A1 */
    int    leak_was;                /* so lleak crossing 0 resets like spk_on */
    double Rp[A_NP][AN];            /* Nv.Ainv, packed to the rz columns   */
    double Tx[AN][AN];              /* Ainv rows for xr, packed likewise   */
    double Bx[AN][A_NP];            /* Ainv[r][ra]-Ainv[r][rb] for xr      */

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

    int  spk_was;                   /* topology of the last build, -1 = none */
    long nonconv, nsat;
    int  nclamp;                    /* fields the last rebuild had to clamp */
#ifdef OTR_ITERSTATS
    /* Diagnostic only, compiled out of the shipping build. The question these
       answer is WHICH KIND of failure a non-convergence is: a residual that
       stalls just above an unreachable tolerance is a tolerance problem, one
       that is orders out is the iteration actually diverging. They want
       opposite fixes, and the bare nonconv count cannot tell them apart. */
    long   it_calls, it_total, it_hist[A_MAXIT + 2];
    long   it_clamped;              /* iterations where the step hit A_VSTEP */
    double nc_resid_max;            /* worst residual at bail-out            */
    double nc_resid_tol;            /* the tolerance it was tested against   */
    double nc_ratio_max;            /* worst residual / its own tolerance    */
#endif
} AmpStage;

static void amp_defaults(AmpParts* q)
{
    q->rg = 5.6e3;  q->rk = 330.0; q->ck = 100e-6;
    /* 139 was right for the triode-connected tube. A pentode's current is set
       by the SCREEN, not the plate, so the same resistor idled the pair at
       125 mA and 18.9 W of plate dissipation against a 12 W maximum. 330
       (a standard value) puts it at 69 mA, which is the GE sheet's own AB1
       idle of 70 mA, with 10.3 W plate and 0.97 W screen. */
    q->balance = 1.0;
    q->rpri = 60.0; q->rload = 4200.0; q->vpp = 359.0;
    /* Supply. vpp is the RAW rail now, not B+: the rectifier drops
       rht*I on the way, so 359 raw leaves B+ at the 350 the bias was
       set against. 130 ohm is the GZ34 itself, derived from the
       Philips sheet's choke-input table -- ideal Vdc is 0.9*Vrms with
       Rt = 0, so the shortfall is the tube, and six operating points
       give 120-156 ohm. Add the power transformer's own resistance to
       taste; it is amp-specific and in no datasheet. 16uF is the
       AB763 first filter node. */
    q->rht = 130.0; q->cht = 16e-6;
    q->tri = 0; q->nfb = 0.0; q->prs = 0.0;
    q->tg = A_TG; q->tmu = A_TMU; q->tgam = A_TGAM; q->tc = A_TC;
    q->tgg = A_TGG; q->txi = A_TXI; q->tcg = A_TCG;
    q->pg = A_PG; q->pc = A_PC; q->pmu_s = A_PMU_S; q->pmu_p = A_PMU_P;
    q->pgam = A_PGAM;
    q->pga = A_PGA; q->pxc = A_PXC; q->pq = A_PQ;
    q->pkr = A_PKR; q->pn = A_PN;
    q->rg2 = 1.0e3; q->cg2 = 16e-6;   /* AB763: 1k dropper, 16uF filter */
    q->ms = A_JMS; q->ja = A_JA; q->jk = A_JK; q->jc = A_JC; q->jal = A_JAL;
    q->turns = 3000.0; q->area = 6e-4; q->path = 0.30; q->dbeps = A_DBEPS;
    q->lleak = 0.020; q->cw = 100e-12;
    spk_defaults(&q->spk); q->spk_on = 1;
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
 * The same guard amp3.h carries, minus the gap: a push-pull primary is not
 * gapped, because the two halves' DC magnetomotive force cancels and there is
 * nothing to keep out of saturation. Every other field is still a control
 * port, so rebuild is the only path that installs parameters and it clamps
 * on the way through. The count is reported rather than the clamp being
 * silent -- a setting that was not honoured should be visible.
 */
#define A_AREA_MIN  0.25e-4
#define A_AREA_MAX  20.0e-4
#define A_JSTAB_MAX 0.90        /* keep clear of the alpha*S = 1 singularity */

static double amp_clampd(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static int amp_clamp_parts(AmpParts* q)
{
    const AmpParts in = *q;
    int n = 0;

    q->area  = amp_clampd(q->area,  A_AREA_MIN, A_AREA_MAX);
    q->turns = amp_clampd(q->turns, 100.0, 20000.0);
    q->path  = amp_clampd(q->path,  0.02, 2.0);

    /* strictly positive, and away from zero: each is a divisor in rebuild */
    q->rg    = amp_clampd(q->rg,    1.0,   1e7);
    q->rk    = amp_clampd(q->rk,    1.0,   1e6);
    q->ck    = amp_clampd(q->ck,    1e-12, 1e-1);
    q->rpri  = amp_clampd(q->rpri,  0.1,   1e5);
    q->rload = amp_clampd(q->rload, 1.0,   1e6);
    q->lleak = amp_clampd(q->lleak, 0.0,   1.0);
    q->cw    = amp_clampd(q->cw,    0.0,   1e-6);
    q->vpp   = amp_clampd(q->vpp,   1.0,   1000.0);
    q->rht   = amp_clampd(q->rht,   1.0,   1e5);
    q->cht   = amp_clampd(q->cht,   1e-9,  1e-2);

    /* the phase inverter's balance: 0 would leave one half undriven, and a
       negative value would drive both halves in phase, which is a common-mode
       excitation the centre tap carries and the core cannot see */
    q->balance = amp_clampd(q->balance, 0.05, 20.0);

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

    if (q->area != in.area)   n++;
    if (q->turns != in.turns) n++;
    if (q->path != in.path)   n++;
    if (q->rg != in.rg)       n++;
    if (q->rk != in.rk)       n++;
    if (q->ck != in.ck)       n++;
    if (q->rpri != in.rpri)   n++;
    if (q->lleak != in.lleak) n++;
    if (q->cw != in.cw)       n++;
    if (q->rload != in.rload) n++;
    if (q->vpp != in.vpp)     n++;
    if (q->rht != in.rht)     n++;
    if (q->cht != in.cht)     n++;
    if (q->tri != in.tri)     n++;
    if (q->nfb != in.nfb)     n++;
    if (q->prs != in.prs)     n++;
    if (q->balance != in.balance) n++;
    if (q->ms != in.ms)       n++;
    if (q->ja != in.ja)       n++;
    if (q->jk != in.jk)       n++;
    if (q->jc != in.jc)       n++;
    if (q->jal != in.jal)     n++;
    if (q->dbeps != in.dbeps) n++;
    n += spk_clamp_parts(&q->spk);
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

    amp_stamp(G,  A_IN,  A_G1, 1.0 / q->rg);
    amp_stamp(G,  A_INN, A_G2, 1.0 / q->rg);
    amp_stamp(G,  A_K,  -1,    1.0 / q->rk);
    /* screen supply: B+ -[Rg2]- SCR -[Cg2]- gnd. The dropper is what turns
       screen current into screen VOLTAGE loss, so the compression is a
       consequence of the circuit rather than something imposed. */
    /* the rectifier and its reservoir: RAW -[rht]- B+ -[cht]- gnd.
       No new nonlinear port -- a tube rectifier is a diode drop plus a
       dynamic resistance, and at these currents the resistance is the
       part that matters. */
    amp_stamp(G,  A_HT, A_VPP, 1.0 / q->rht);
    amp_stamp(Cm, A_VPP, -1,   q->cht);
    amp_stamp(G,  A_VPP, A_SCR, 1.0 / q->rg2);
    amp_stamp(Cm, A_SCR, -1,    q->cg2);
    amp_stamp(Cm, A_K,  -1,    q->ck);
    /* winding resistance in each leg */
    amp_stamp(G,  A_P1, A_A1, 2.0 / q->rpri);
    amp_stamp(G,  A_P2, A_A2, 2.0 / q->rpri);
    /* ---- reflected speaker across the full primary --------------------
     *
     * OFF is the original single resistor, kept bit-exact so the pre-speaker
     * voice is always one switch away and A/B is honest. ON is the lumped
     * driver from spk.h, which is linear and therefore costs no Newton port:
     *
     *   A1 -[Re]- S1 -[Le||Rle]- S2 -[Res || Les || Ces]- A2
     *
     * The two inductors are the only ones in this network; they go on the
     * lnz list with their trapezoidal conductance and are given their
     * history in amp_step. Nodes S1/S2 are dangling when the speaker is off,
     * which would make A singular, so they are tied down with a large
     * conductance in that branch -- cheaper than assembling a smaller matrix
     * and it never touches the signal, since nothing else connects to them.
     */
    s->nlnz = 0;
    /* ---- output transformer bandwidth --------------------------------
     *
     * The load hangs off A_L1 rather than A_A1, with the leakage inductance
     * between the two, so it is in SERIES with whatever the load is -- which
     * is what makes it a low-pass working against the reflected impedance.
     * The core (the magnetising branch, nonlinear port A_NP-1) stays across
     * A_A1..A_A2, i.e. on the primary side of the leakage, which is where a
     * transformer's magnetising branch belongs.
     *
     * Cw is the winding's effective shunt capacitance, across the primary.
     * With Lleak it forms the resonance every real OT has; here it mostly
     * just steepens the roll-off, the resonance being above the audio band.
     *
     * lleak = 0 hands the load straight back to A_A1 and the topology is bit
     * for bit what it was before this existed. */
    const int leak = (q->lleak > 0.0);
    const int oa   = leak ? A_L1 : A_A1;      /* the node the load hangs off */
    s->onode = oa;
    if (leak) {
        const double gll = 1.0 / (2.0 * s->fs * q->lleak);
        amp_stamp(G, A_A1, A_L1, gll);
        s->lnz[s->nlnz].a = A_A1; s->lnz[s->nlnz].b = A_L1;
        s->lnz[s->nlnz].gl = gll; s->nlnz++;
    } else {
        amp_stamp(G, A_L1, -1, 1.0);          /* park it, as S1/S2 are      */
    }
    if (q->cw > 0.0) amp_stamp(Cm, A_A1, A_A2, q->cw);
    if (q->spk_on) {
        SpkElem e;
        spk_elements(&q->spk, SPK_REFLECT(q->rload), &e);

        amp_stamp(G, oa, A_S1, 1.0 / e.re);         /* voice coil DCR       */
        amp_stamp(G, A_S1, A_S2, 1.0 / e.rle);      /* shunt across Le      */
        amp_stamp(G, A_S2, A_A2, 1.0 / e.res);      /* motional losses      */
        amp_stamp(Cm, A_S2, A_A2, e.ces);           /* moving mass          */

        /* Le between S1 and S2, Les between S2 and A2. */
        const double gle  = 1.0 / (2.0 * s->fs * e.le);
        const double gles = 1.0 / (2.0 * s->fs * e.les);
        amp_stamp(G, A_S1, A_S2, gle);
        amp_stamp(G, A_S2, A_A2, gles);
        s->lnz[s->nlnz].a = A_S1; s->lnz[s->nlnz].b = A_S2;
        s->lnz[s->nlnz].gl = gle;  s->nlnz++;
        s->lnz[s->nlnz].a = A_S2; s->lnz[s->nlnz].b = A_A2;
        s->lnz[s->nlnz].gl = gles; s->nlnz++;
    } else {
        amp_stamp(G,  oa, A_A2, 1.0 / q->rload);
        amp_stamp(G,  A_S1, -1, 1.0);               /* park the dead nodes  */
        amp_stamp(G,  A_S2, -1, 1.0);
    }

    G[A_ROWV][A_IN]   += 1.0; G[A_IN][A_ROWV]   += 1.0;
    G[A_ROWVN][A_INN] += 1.0; G[A_INN][A_ROWVN] += 1.0;
    /* ---- global negative feedback ---------------------------------
     *
     * A blackface takes a divider off the output transformer's secondary
     * back to the phase inverter, so the loop encloses the tubes AND the
     * transformer AND whatever the speaker is doing. That last part is the
     * point: with a REACTIVE load the loop gain varies with the speaker's
     * impedance, so damping ends up frequency dependent -- tight everywhere
     * except around the driver resonance, where the impedance rises, the
     * feedback weakens and the amp lets the cone move. That interaction is
     * most of why an amp feels alive, and it is free here only because
     * spk.h is already in the network.
     *
     * The source rows are voltage constraints, so the loop is stamped
     * straight into them and solved exactly -- no unit delay in the loop,
     * no extra nonlinear port:
     *
     *     V(IN)  = u - nfb*(V(A1) - V(A2))
     *     V(INN) = -balance * ( u - nfb*(V(A1) - V(A2)) )
     *
     * These are the only NON-RECIPROCAL entries in G. The transposes are
     * deliberately not stamped: feedback is a controlled source, not a
     * two-terminal element, and stamping it symmetrically would make it a
     * resistor from the output back to the input. */
    /* The feedback divider, given its own node so PRESENCE can be a real
     * component rather than a filter bolted onto the loop:
     *
     *     (A1-A2) --[Rf]-- PRS --[Rg]-- gnd
     *                       +----[Cp]-- gnd     <- presence
     *
     * Rf/Rg set the tap; the cap shunts it as frequency rises, so less
     * comes back and the top lifts. That is a Fender presence control, and
     * note an AB763 Deluxe Reverb does NOT have one -- it is a Twin and
     * Bassman fitting. Cp = 0 leaves the divider purely resistive and the
     * loop flat, which is how it ships.
     *
     * Rf and Rg are chosen, not sourced: their RATIO is absorbed into nfb
     * (the tap is normalised below), so only the impedance they present to
     * the cap matters, and that sets where presence acts. */
    if (q->nfb != 0.0) {
        amp_stamp(G, A_PRS, -1, 1.0 / A_PRS_RG);
        G[A_PRS][A_PRS] += 1.0 / A_PRS_RF;
        /* the tap is driven from the plates: a controlled source, so only
           these two entries and not their transposes */
        G[A_PRS][oa]    -= 1.0 / A_PRS_RF;
        G[A_PRS][A_A2]  += 1.0 / A_PRS_RF;
        if (q->prs > 0.0) amp_stamp(Cm, A_PRS, -1, q->prs);
    } else {
        G[A_PRS][A_PRS] += 1.0;      /* dangling otherwise, and A singular */
    }

    if (q->nfb != 0.0) {
        /* Sign: the stage INVERTS -- a grid going positive pulls its plate
           down -- so V(A1)-V(A2) is already the opposite phase to u, and the
           loop is closed by ADDING it. Getting this backwards is positive
           feedback, and it announces itself: gain rises instead of falling,
           +17.5 dB at 80 Hz where the loop gain is highest. */
        /* Normalised by the divider's DC ratio so `nfb` still means what it
           did before presence existed: at Cp = 0 this is identical to
           feeding back nfb*(A1-A2) directly. */
        const double kn = q->nfb * (A_PRS_RF + A_PRS_RG) / A_PRS_RG;
        G[A_ROWV][A_PRS]  -= kn;
        G[A_ROWVN][A_PRS] += q->balance * kn;
    }
    G[A_ROWB][A_HT]   += 1.0; G[A_HT][A_ROWB]   += 1.0;

    /* Centre-tapped primary: equal turns on one shared flux, so
           v(a1) + v(a2) - 2 v(ct) = 0
       with the associated current j leaving a1 and a2 and entering the tap.
       That is the common mode, whose MMFs cancel so the core does not oppose
       it -- which is how the bias current reaches the plates. The constraint
       is symmetric, so a differential swing satisfies it identically and j
       carries none of it. Stamping the winding as two resistors to B+ instead
       let 60 ohm shunt the signal straight to the rail: measured gain 0.136
       where the load line says 3.3, matching mu*R/(R+2rp) for R = 59 ohm to
       three figures. */
    G[A_ROWT][A_A1] += 1.0; G[A_A1][A_ROWT] += 1.0;
    G[A_ROWT][A_A2] += 1.0; G[A_A2][A_ROWT] += 1.0;
    G[A_ROWT][A_VPP] -= 2.0; G[A_VPP][A_ROWT] -= 2.0;

    /* The magnetising branch discretises to a constant conductance plus a
       history source: i = G_m*v + (le/N)(B_hist/mu0 - M). Only M is nonlinear,
       so G_m belongs in the linear stamp and the port carries the rest. */
    s->kB = 1.0 / (2.0 * s->fs * q->turns * q->area);
    s->Gm = q->path * s->kB / (q->turns * A_MU0);

    s->ncnz = 0;
    for (int i = 0; i < AN; i++)
        for (int j = 0; j < AN; j++) {
            s->twoC[i][j] = 2.0 * s->fs * Cm[i][j];
            A[i][j] = G[i][j] + s->twoC[i][j];
            if (s->twoC[i][j] != 0.0) {
                s->cnz[s->ncnz].r = i; s->cnz[s->ncnz].c = j;
                s->cnz[s->ncnz].v = s->twoC[i][j]; s->ncnz++;
            }
        }
    /* ---- stale state after a topology change --------------------------
     *
     * Switching the reactive load out and back in produced a 6.5x output
     * spike, big enough to trip a DAW's master limiter. Two causes, both
     * state that outlived the network it belonged to:
     *
     *  1. The inductor currents. With the speaker off nlnz is 0, so iL is
     *     never updated -- it FREEZES at whatever it held. Re-engaging
     *     injects that stale current as a history source into a network
     *     whose node voltages have moved on.
     *
     *  2. Capacitor history on rows whose capacitor has gone. The update is
     *     w[r] = -w[r] plus the cnz terms, so a row with no capacitor keeps
     *     its value at full magnitude and merely flips sign every sample --
     *     a Nyquist-rate current source injected forever into a node that
     *     should have none.
     *
     * Element VALUES changing is different: the inductor current is then
     * still physical and must be carried, exactly as pre_set_rate carries
     * state across a sample-rate change. So this resets on a change of
     * TOPOLOGY only.
     */
    /* lleak crossing zero moves the load onto a different node and brings a
       new inductor in, so it is a topology change in exactly the sense the
       comment above means -- and A_L1 must arrive at the same potential as
       the branch it joins, not at zero, for the same reason S1/S2 must. */
    if (s->spk_was != (q->spk_on ? 1 : 0) || s->leak_was != leak) {
        /* Bring the branch in carrying NO energy, which means every element
           in it at the same potential and no current anywhere -- not at
           zero volts. A1 and A2 idle at the B+ rail, so zeroing S1/S2 puts
           350 V across the voice coil resistance and is exactly the 6.5x
           spike this is meant to remove. */
        const double cm = 0.5 * (s->x[A_A1] + s->x[A_A2]);
        memset(s->iL, 0, sizeof s->iL);
        s->x[A_S1] = s->x[A_S2] = s->x[A_L1] = cm;
        s->w[A_S1] = s->w[A_S2] = s->w[A_L1] = 0.0;
        s->w[A_A2] = 0.0;           /* Ces history lived here too */
        s->spk_was = q->spk_on ? 1 : 0;
        s->leak_was = leak;
    }
    {   /* no capacitor on this row => no history current on it */
        int has_c[AN];
        for (int r = 0; r < AN; r++) has_c[r] = 0;
        for (int k = 0; k < s->ncnz; k++) has_c[s->cnz[k].r] = 1;
        for (int r = 0; r < AN; r++) if (!has_c[r]) s->w[r] = 0.0;
    }

    amp_invert(A, s->Ainv);

    /* K = -Nv A^-1 Nv'. Injection matches the controlling pair for every
       port, so Nc == Nv. */
    const double (*M)[AN] = (const double (*)[AN])s->Ainv;
    /* per tube: grid 1, screen, plate -- then the core. Both screens are the
       same node, so ports 1 and 4 share a controlling voltage; they are
       still separate ports because they carry separate currents. */
    const int ra[A_NP] = { A_G1, A_SCR, A_P1, A_G2, A_SCR, A_P2, A_A1 };
    const int rb[A_NP] = { A_K,  A_K,   A_K,  A_K,  A_K,   A_K,  A_A2 };
    for (int r = 0; r < A_NP; r++)
        for (int c = 0; c < A_NP; c++)
            s->K[r][c] = -(M[ra[r]][ra[c]] - M[ra[r]][rb[c]]
                         - M[rb[r]][ra[c]] + M[rb[r]][rb[c]]);

    /* ---- pack the per-sample matvecs to the rows that can matter -------
     *
     * `rhs` is built from the capacitor history w[], the cnz terms, the two
     * inductor branches, and the three source rows. Nothing else can ever
     * write it, so every other column of Ainv was multiplying a zero: 7 of
     * 16 rows survive with the speaker in, 4 with it out.
     *
     * A tempting alternative was the rank-3 collapse of `p` measured in doc
     * §2.1-RESULT-D, which promised p4 = p1-p3 and a second identity worth
     * more still. Both were checked against the assembled matrix and are
     * NOT matrix identities: R4-(R1-R3) peaks at 30 against |R| 6.6e+03,
     * and the second reduces to `-u + balance*u + 2*Vpp`, i.e. it holds
     * only while balance == 1.0. They are true of the DATA because the
     * columns carrying the discrepancy are exactly the rhs rows that are
     * structurally zero. Shipping them would have put a signal-dependent
     * error into every non-default phase-inverter balance. The sparsity
     * below gets more (5x7 = 35 FMA against a rank-3 route's 63) and is
     * exact for every input, so the identities are not used. */
    {   int nz[AN], need[AN];
        for (int r = 0; r < AN; r++) nz[r] = need[r] = 0;
        for (int k = 0; k < s->ncnz; k++) { nz[s->cnz[k].r] = 1; need[s->cnz[k].c] = 1; }
        for (int k = 0; k < s->nlnz; k++) {
            nz[s->lnz[k].a]   = nz[s->lnz[k].b]   = 1;
            need[s->lnz[k].a] = need[s->lnz[k].b] = 1;
        }
        nz[A_ROWV] = nz[A_ROWVN] = nz[A_ROWB] = 1;
        /* amp_step's topology-change reset reads these four directly */
        need[A_A1] = need[A_A2] = need[A_S1] = need[A_S2] = 1;
        need[A_L1] = 1;     /* the reset above reads it, and it is the output */

        s->nrz = s->nxr = 0;
        for (int r = 0; r < AN; r++) if (nz[r])   s->rz[s->nrz++] = r;
        for (int r = 0; r < AN; r++) if (need[r]) s->xr[s->nxr++] = r;

        for (int k = 0; k < A_NP; k++)
            for (int j = 0; j < s->nrz; j++)
                s->Rp[k][j] = M[ra[k]][s->rz[j]] - M[rb[k]][s->rz[j]];

        for (int i2 = 0; i2 < s->nxr; i2++) {
            const int r = s->xr[i2];
            for (int j = 0; j < s->nrz; j++) s->Tx[i2][j] = M[r][s->rz[j]];
            for (int c = 0; c < A_NP; c++)
                s->Bx[i2][c] = M[r][ra[c]] - M[r][rb[c]];
        }
    }
}

static void amp_reset(AmpStage* s)
{
    memset(s->x, 0, sizeof s->x);
    memset(s->w, 0, sizeof s->w);
    memset(s->v, 0, sizeof s->v);
    memset(s->v2, 0, sizeof s->v2);
    s->B_prev = s->M_prev = s->vm_prev = s->B_hist = 0.0;
    memset(s->iL, 0, sizeof s->iL);
    s->c_valid = 0;
    s->g_prev = 1.0 / A_MU0;      /* unmagnetised: all flux change is M */
    s->nonconv = 0;
    s->nsat = 0;
}

static void amp_init(AmpStage* s, double fs)
{
    memset(s, 0, sizeof *s);
    s->spk_was = -1;                /* force the reset path on the first build */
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
/* Langevin L(a) = coth(a) - 1/a, with its derivative.
 *
 * The series branch used to cut over at |a| < 1e-3, which meant 92.6% of
 * calls took the exp() path -- measured over 18M calls on a real DI take,
 * where `a` never left -0.059 .. +0.059. It is called from amp_chi, inside
 * amp_solve_M, inside amp_devices, i.e. inside the power stage's Newton
 * loop, so that exp() was being paid several times a sample for nothing.
 *
 * Two more terms and a cutoff at 0.5 covers the whole operating range with
 * room to spare. Relative error of this series against the exact form:
 *
 *      |a|=0.05  -228 dB      |a|=0.25  -160 dB
 *      |a|=0.11  -216 dB      |a|=0.50  -104 dB
 *
 * so at the levels this stage actually sees it is exact to nearly the
 * double-precision floor, and 0.5 is 8.5x beyond anything observed. Past
 * that the exact form still runs, so no drive setting can walk off the end
 * of the approximation. */
static inline double amp_langevin(double a, double* dL)
{
    if (fabs(a) < 0.5) {
        const double a2 = a * a;
        *dL = 1.0 / 3.0 + a2 * (-1.0 / 15.0 + a2 * (2.0 / 189.0 + a2 * (-1.0 / 675.0)));
        return a * (1.0 / 3.0 + a2 * (-1.0 / 45.0 + a2 * (2.0 / 945.0 + a2 * (-1.0 / 4725.0))));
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
           by that much again; measured on the single-ended stage, loosening
           this to 1e-6 moved the output by -143.7 dB and cut the inner loop
           from 2.7 passes per solve to 1.02. The push-pull residual is
           re-measured in doc/milestone5.md rather than assumed to transfer. */
        if (fabs(dm) <= A_MTOL * (fabs(dB) * 0.5 / A_MU0 + 1.0)) break;
    }
    /* |M| cannot exceed saturation. Every core parameter is a control port, and
       the single-ended stage measured 765% of saturation with a small enough
       gap. Push-pull has no gap and the DC cancels, so this should never fire
       here -- which is exactly why it is counted rather than trusted. */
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

/* ---- beam pentode, phase 1 ------------------------------------------
 *
 * The 6V6 is a BEAM PENTODE and 0.1 models it triode-connected, which its own
 * header says. Measured against the GE sheet ET-T914: rp 2.25 k where the
 * triode connection is 1960 ohm (so 0.1 is a good triode-connected 6V6) and
 * where the PENTODE is 50 k. A factor of 25.5, and it is the whole difference
 * between a tube whose current the plate controls and one whose it does not.
 *
 * Form, and every parameter fitted to all three Class A1 columns of that
 * sheet -- see doc/phase0-6v6-reference.md and doc/fit-6v6-pentode.py:
 *
 *     u   = vg1 + vg2/mu_s + vp/mu_p        mu_p >> mu_s
 *     ik  = G * softplus(C*u)^gamma         the DZ form the triode uses
 *     p   = (2/pi) * atan( vp / (kr*vg2) )  knee, SCALING WITH Vg2
 *     s   = a + (1-a)*(1-p)                 screen share of cathode current
 *     ig1 = Tgg * softplus(Tcg*vg1)^Txi     grid conduction, unchanged
 *     ig2 = (ik - ig1) * s
 *     ip  = (ik - ig1) * (1 - s)
 *
 * Two things that look reasonable and are wrong, both found by fitting:
 *
 *   - Deriving rp from the plate/screen split ties rp and the screen ratio to
 *     one parameter and the fit goes SINGULAR. A pentode's finite rp is the
 *     weak plate term in u, nothing to do with the split.
 *   - A knee at a fixed voltage misses screen current by +36% at the sheet's
 *     315 V column, where Vg2 is 225. The knee scales with Vg2.
 *
 * Three controlling voltages, so this is a 3x3 block and the tube costs three
 * nonlinear ports instead of two.
 */

/* i[0]=ig1 i[1]=ig2 i[2]=ip against v[0]=vg1k v[1]=vg2k v[2]=vpk */
static void amp_pentode(const AmpParts* q, double vg1, double vg2, double vp,
                        double i[3], double d[3][3])
{
    double eg;
    const double zg  = q->tcg * vg1;
    const double sg  = amp_softplus(zg, q->tcg, &eg);
    const double sig_g = zg >= 0.0 ? 1.0 / (1.0 + eg) : eg / (1.0 + eg);
    const double pg  = amp_pow(sg, q->txi - 1.0);
    const double ig1 = q->tgg * (sg * pg);
    const double dig1 = q->tgg * q->txi * pg * sig_g;

    double ek;
    const double u  = vg1 + vg2 / q->pmu_s + vp / q->pmu_p;
    const double zk = q->pc * u;
    const double sk = amp_softplus(zk, q->pc, &ek);
    const double sig_k = zk >= 0.0 ? 1.0 / (1.0 + ek) : ek / (1.0 + ek);
    const double pk = amp_pow(sk, q->pgam - 1.0);
    const double ik = q->pg * (sk * pk);
    const double dik = q->pg * q->pgam * pk * sig_k;      /* d(ik)/du */

    /* ---- two mechanisms, deliberately separate --------------------
     *
     * One function cannot do both jobs. It was tried: a single partition
     * that set the knee AND the screen's plate-voltage dependence could not
     * satisfy both, and the fit said so -- freeing its exponent made the fit
     * WORSE (rms 0.082 against 0.035) and drove the exponent the wrong way,
     * because a slow-tailed knee was the only way to fake interception.
     *
     *   x     = vp / vg2
     *   g(x)  = ga / (1 + (x/xc)^q)     what the screen INTERCEPTS
     *   knee  = 1 - exp(-(x/kr)^n)      what the plate can ACCEPT
     *   fp    = (1 - g) * knee          the plate's share of what gets past
     *                                   grid 1; the screen gets the rest, so
     *                                   current is conserved by construction
     *
     * g is BOUNDED at low x, not a power law, and that is the whole trick.
     * Matching the three datasheet columns needs interception falling like
     * x^-1.4, but a power law diverges as the plate collapses and would
     * cancel the plate current exactly where the graph says it is highest.
     * A saturating g does both: 0.155 at the bottom, ~x^-2.3 at the top.
     * With it, screen current lands within 1.3% at all three columns where
     * the shared form was out by -6/-11.5/+19.2, and rp within 5% where it
     * was +17/+8/-15.
     */
    const double vg2c = vg2 > 1.0 ? vg2 : 1.0;
    const double x    = (vp > 0.0 ? vp : 0.0) / vg2c;

    double g = 0.0, dg_dx = 0.0;
    if (x > 1e-9) {
        const double t1 = amp_pow(x / q->pxc, q->pq);
        const double d1 = 1.0 + t1;
        g     = q->pga / d1;
        dg_dx = -q->pga * q->pq * t1 / (x * d1 * d1);
    } else {
        g = q->pga;                       /* the bound, and its derivative is 0 */
    }

    double kn = 0.0, dkn_dx = 0.0;
    if (x > 1e-9) {
        const double t2 = amp_pow(x / q->pkr, q->pn);
        if (t2 > 60.0) { kn = 1.0; dkn_dx = 0.0; }   /* exp(-60) is 8.8e-27 */
        else {
            const double e2 = exp(-t2);
            kn     = 1.0 - e2;
            dkn_dx = e2 * q->pn * t2 / x;
        }
    }

    const double fp = (1.0 - g) * kn;
    const double dfp_dx = -dg_dx * kn + (1.0 - g) * dkn_dx;
    /* x = vp/vg2, so the screen moves it too -- and that term is what makes
       screen sag change the knee, which is the point of having the node. */
    const double dfp_dvp  =  dfp_dx / vg2c;
    const double dfp_dvg2 = (vg2 > 1.0) ? -dfp_dx * x / vg2c : 0.0;

    const double r = ik - ig1;                    /* what gets past grid 1    */
    i[0] = ig1;
    i[1] = r * (1.0 - fp);                        /* screen                   */
    i[2] = r * fp;                                /* plate                    */

    const double dr_dvg1 = dik - dig1;
    const double dr_dvg2 = dik / q->pmu_s;
    const double dr_dvp  = dik / q->pmu_p;

    d[0][0] = dig1;  d[0][1] = 0.0;  d[0][2] = 0.0;
    d[1][0] = dr_dvg1 * (1.0 - fp);
    d[1][1] = dr_dvg2 * (1.0 - fp) - r * dfp_dvg2;
    d[1][2] = dr_dvp  * (1.0 - fp) - r * dfp_dvp;
    d[2][0] = dr_dvg1 * fp;
    d[2][1] = dr_dvg2 * fp + r * dfp_dvg2;
    d[2][2] = dr_dvp  * fp + r * dfp_dvp;
}

static void amp_devices(const AmpStage* s, const double v[A_NP],
                        double i[A_NP], double di[A_NP][A_NP])
{
    const AmpParts* q = &s->p;
    for (int m = 0; m < A_NP; m++)
        for (int c = 0; c < A_NP; c++) di[m][c] = 0.0;

    for (int t = 0; t < A_NTUBE; t++) {
        const int b0 = 3 * t;                  /* g1, screen, plate */
        if (q->tri) {
            /* TRIODE-CONNECTED. Strapping g2 to the plate is what the switch
               does on a real amp, and the whole device then reduces to the
               6V6's triode curve -- which the GE sheet gives its own column
               for (mu 9.8, rp 1960 ohm, gm 5000 umho, Ip 49.5 mA at 250 V /
               -12.5 V), and which amp_tube reproduces. So this branch is not
               an approximation of the pentode; it is the OTHER validated
               device, and it is the voice 0.1 shipped.
               The screen port carries no current in this mode. Its row of the
               Jacobian is zero, which is not singular -- the Newton system is
               (I - K J), so the identity holds the diagonal. */
            double ig, ip, d2[2][2];
            amp_tube(q, v[b0], v[b0 + 2], &ig, &ip, d2);
            i[b0] = ig; i[b0 + 1] = 0.0; i[b0 + 2] = ip;
            di[b0][b0]         = d2[0][0];  di[b0][b0 + 2]     = d2[0][1];
            di[b0 + 2][b0]     = d2[1][0];  di[b0 + 2][b0 + 2] = d2[1][1];
        } else {
            double ii[3], d[3][3];
            amp_pentode(q, v[b0], v[b0 + 1], v[b0 + 2], ii, d);
            i[b0] = ii[0]; i[b0 + 1] = ii[1]; i[b0 + 2] = ii[2];
            for (int m2 = 0; m2 < 3; m2++)
                for (int c2 = 0; c2 < 3; c2++) di[b0 + m2][b0 + c2] = d[m2][c2];
        }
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
    i[m] = (B / A_MU0 - M) * q->path / q->turns;
    di[m][m] = q->path * s->kB / q->turns * (1.0 / A_MU0 - g);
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
    double rhs[AN];

    s->B_hist = s->B_prev + s->kB * s->vm_prev;

    for (int r = 0; r < AN; r++) rhs[r] = s->w[r];
    for (int k = 0; k < s->ncnz; k++)
        rhs[s->cnz[k].r] += s->cnz[k].v * s->x[s->cnz[k].c];
    /* inductor history: leaves a, enters b -- the opposite sign to the
       capacitors above, because i = GL v + hist rather than GL v - hist */
    double hL[A_NL];
    for (int k = 0; k < s->nlnz; k++) {
        const int a = s->lnz[k].a, b = s->lnz[k].b;
        hL[k] = s->iL[k] + s->lnz[k].gl * (s->x[a] - s->x[b]);
        rhs[a] -= hL[k];
        rhs[b] += hL[k];
    }
    rhs[A_ROWV]  += u;
    rhs[A_ROWVN] += -s->p.balance * u;      /* the other phase */
    rhs[A_ROWB]  += s->p.vpp;

    /* Gather rhs onto the rows that can be nonzero, once, then every matvec
       below works in that packed space. 7 columns instead of 16 with the
       speaker in; the rest were multiplying structural zeros. */
    double rr[AN];
    for (int j = 0; j < s->nrz; j++) rr[j] = rhs[s->rz[j]];

    double p[A_NP];
    for (int k = 0; k < A_NP; k++) {
        double acc = 0.0;
        for (int j = 0; j < s->nrz; j++) acc += s->Rp[k][j] * rr[j];
        p[k] = acc;
    }
#ifdef OTR_DUMP_P
    const double dump_vm = s->vm_prev, dump_M = s->M_prev;
#endif

    /* Warm start by extrapolating the port trajectory instead of repeating the
       previous solution. The ports move smoothly at audio rates, so
       v + (v - v_prev) lands close enough that Newton usually converges on its
       FIRST evaluation. The step is clamped to A_VSTEP so a transient cannot
       throw the start further than the limiter would have allowed anyway. */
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
#ifdef OTR_ITERSTATS
    double last_worst = 0.0, last_tol = 0.0;
#endif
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
#ifdef OTR_ITERSTATS
        last_worst = worst; last_tol = A_TOL + A_RTOL * scale;
#endif
        if (worst < A_TOL + A_RTOL * scale) break;

        double dv[A_NP];
        for (int r = 0; r < A_NP; r++) dv[r] = -F[r];
        if (!amp_lu(J, dv)) break;

        double big = 0.0;
        for (int r = 0; r < A_NP; r++) if (fabs(dv[r]) > big) big = fabs(dv[r]);
        double sc = (big > A_VSTEP) ? A_VSTEP / big : 1.0;
#ifdef OTR_ITERSTATS
        if (big > A_VSTEP) s->it_clamped++;
#endif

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
#ifdef OTR_ITERSTATS
    s->it_calls++; s->it_total += it;
    s->it_hist[it > A_MAXIT ? A_MAXIT + 1 : it]++;
    if (it >= A_MAXIT) {
        if (last_worst > s->nc_resid_max) {
            s->nc_resid_max = last_worst; s->nc_resid_tol = last_tol;
        }
        if (last_tol > 0.0 && last_worst / last_tol > s->nc_ratio_max)
            s->nc_ratio_max = last_worst / last_tol;
    }
#endif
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
#ifdef OTR_TRAJ
    /* Terminal voltages of the power triode, both halves into one channel:
       a device table must cover the union of what either tube visits. */
    { static TrajCh ch = { "tube6v6", 2, NULL, 0, {0}, {0}, 0 };
      const double a[2] = { v[0], v[1] }, b[2] = { v[2], v[3] };
      traj_row(&ch, a); traj_row(&ch, b); }
#endif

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
#ifdef OTR_DUMP_P
    {
        /* dB = kB (vm_prev + v[4]) -- B_prev cancels, so the direction bit
           is a function of the previous flux-port voltage and this one */
        const double dB = s->kB * (dump_vm + v[A_NP - 1]);
        const double row[8] = { p[0], p[1], p[2], p[3], p[4],
                                dump_vm, dump_M, dB >= 0.0 ? 1.0 : -1.0 };
        amp_dump_row(row);
    }
#endif

    /* x = A^-1 (rhs - Nv' i), evaluated only at the nodes the history reads
       back -- 5 of 16. The other 11 were computed and then overwritten
       unread on the next sample. s->x keeps its previous value there, which
       is why the loops below index through xr rather than memcpy'ing. */
    double xn[AN];
    for (int i2 = 0; i2 < s->nxr; i2++) {
        double acc = 0.0;
        for (int j = 0; j < s->nrz; j++) acc += s->Tx[i2][j] * rr[j];
        for (int c = 0; c < A_NP; c++) acc -= s->Bx[i2][c] * i[c];
        xn[s->xr[i2]] = acc;
    }

    for (int r = 0; r < AN; r++) s->w[r] = -s->w[r];
    for (int k = 0; k < s->ncnz; k++)
        s->w[s->cnz[k].r] += s->cnz[k].v * (xn[s->cnz[k].c] - s->x[s->cnz[k].c]);
    for (int k = 0; k < s->nlnz; k++)
        s->iL[k] = s->lnz[k].gl * (xn[s->lnz[k].a] - xn[s->lnz[k].b]) + hL[k];
    for (int i2 = 0; i2 < s->nxr; i2++) s->x[s->xr[i2]] = xn[s->xr[i2]];

    /* differential primary voltage; the secondary is this over the ratio */
    return xn[s->onode] - xn[A_A2];
}

#endif /* OTR_AMPPP_H */
