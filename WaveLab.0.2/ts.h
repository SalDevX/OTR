/* TS-808 clipping stage — nodal DK with Newton-solved nonlinear ports.
 *
 * Non-inverting op-amp; antiparallel diodes across the feedback resistor;
 * 4.7k + 47n to ground, putting the corner at 1/(2*pi*4.7k*47n) = 720 Hz.
 *
 * The op-amp is a JRC4558 macromodel rather than a nullor:
 *
 *   (in+,in-) --[ limited gm ]--> c --[ Rc || Cc ]-- gnd --[ x1 buffer ]--> out
 *
 *   - gm * Rc            open-loop DC gain       (100 dB)
 *   - gm / Cc            gain-bandwidth product  (3 MHz)
 *   - Ilim / Cc          slew rate               (1 V/us)
 *   - soft clamp on c    output swing            (+/-3.5 V on a 9 V supply)
 *
 * Slew limiting is not bolted on: it emerges because the input stage can only
 * deliver Ilim into the compensation capacitor, which is the actual physical
 * mechanism. The rails clamp the compensation node that the output buffer
 * follows, so rail clipping happens INSIDE the feedback loop and changes what
 * the feedback does, exactly as in the real part.
 *
 * Three nonlinear ports, so the DK fixed point is 3-D:
 *
 *     v = p + K i(v)      p = Nv A^-1 b      K = -Nv A^-1 Nc'
 *
 * Nv selects each device's *controlling* voltage, Nc where its current is
 * injected. They differ for the transconductance, which is precisely what
 * makes it a controlled source rather than a two-terminal element.
 *
 * Nodes:  0 in   1 n (inverting)   2 out   3 a (R4/C3)   4 c (compensation)
 * Rows:   5 input source           6 output buffer
 */

#ifndef OTR_TS_H
#define OTR_TS_H

#define TS_R111  1.0e3     /* series into the level pot */
#define TS_RLEV  100.0e3   /* LEVEL, 100K linear        */

#include <math.h>
#include <string.h>

#include "trajdump.h"

#define TSN      14
#define TS_IN    0
#define TS_NINV  1
#define TS_OUT   2
#define TS_A     3
#define TS_C     4
#define TS_OUT2  5      /* after the post-clipper roll-off */
#define TS_ROWV  6
#define TS_ROWB  7
/* ---- IC1b: the real TS-808 tone/level section ------------------------
 * From the Ibanez schematic, cross-checked against two published analyses.
 * IC1b is a NON-INVERTING stage and the tone pot is strung from its (-)
 * input to its (+) input, with an RC from the wiper to ground -- so moving
 * the pot slides that RC between shunting the feedback leg (treble boost)
 * and shunting the input (treble cut). That interaction is the whole tone
 * control and is exactly what a fixed first-order RC cannot reproduce.
 *
 * Modelled as a NULLOR, not a macromodel: this stage is linear -- it sits
 * after the clipping and has no diodes -- so it contributes nodes to the
 * matrix but NOT nonlinear ports. The Newton system is untouched.
 *
 * What this replaces: TS_R8/TS_C5, a single RC cornered at 3386 Hz standing
 * in for the whole section. The real feedback pole is at 723 Hz, nearly five
 * times lower, which is why the clipper sounded harsh and naked. */
#define TS_P2    8      /* IC1b (+) input, and one end of the tone pot */
#define TS_N2    9      /* IC1b (-) input, and the other end           */
#define TS_W2    10     /* tone pot wiper                              */
#define TS_RC    11     /* junction of the wiper cap and its resistor  */
#define TS_O2    12     /* IC1b output                                 */
#define TS_ROWB2 13     /* nullor constraint row for IC1b              */

/* 1N4148 */
#define TS_IS    2.52e-9
#define TS_NEM   1.752
#define TS_VT    0.02585
#define TS_VTH   (TS_NEM * TS_VT)

/* passives */
#define TS_RF    51e3
#define TS_RDRV  500e3
#define TS_R4    4.7e3
#define TS_C3    47e-9
#define TS_R8    1.0e3      /* post-clipper roll-off. The clipping stage on
                               its own is flat from 720 Hz to well past
                               16 kHz, so without this the 4-10 kHz band --
                               pick noise and string scrape, no fundamental --
                               gets the same +35 dB as the mids. That is what
                               made it sound harsh. In the real pedal the job
                               is done by the tone/level section; this is its
                               first-order equivalent, cornered where a
                               TS-808 measures -3 dB with tone at noon. */
#define TS_C5    0.22e-6   /* C105 on the factory schematic MP-D01201A. With
                               R107 (our r8) at 1K this is the 723 Hz passive
                               low-pass that defines the Tube Screamer -- it
                               cuts the harsh overtones and the tone stage
                               after it boosts the upper mids back. 47nF put
                               it at 3386 Hz, nearly five times too high, with
                               nothing restoring the mids: that is exactly the
                               "harsh, naked clipping" this stage was reported
                               for. */
/* ---- tone/level section, stock TS-808 values ---- */
#define TS_TCIN  0.22e-6    /* coupling from the clipper into IC1b (+)     */
#define TS_TR5   10e3       /* bias resistor at IC1b (+)                   */
#define TS_TRT   20e3       /* tone pot                                    */
#define TS_TC6   0.22e-6    /* wiper cap                                   */
#define TS_TR8   220.0      /* wiper resistor                              */
#define TS_TRIN  10e3       /* unused in the factory topology               */
#define TS_TR109 10e3       /* R109: shunt to ground at the (+) node        */
#define TS_TR7   1.0e3      /* R110: IC1b feedback resistor                 */
#define TS_TC5   0.22e-6    /* across it: pole at 1/(2*pi*1k*0.22u) = 723 Hz */

#define TS_C4    51e-12     /* across the feedback resistor. Rolls the stage
                               off above 1/(2*pi*Rf*C4) and is the reason a
                               real TS-808 is not brittle. Omitting it left
                               the gain rising until the op-amp ran out of
                               bandwidth, which is audible as fizz and is
                               also the dominant source of aliasing. */

/* JRC4558 macromodel */
#define OP_GM     1.0e-3        /* input transconductance        */
#define OP_CC     53.0e-12      /* compensation cap: GBW = gm/Cc */
#define OP_RC     1.0e8         /* A0 = gm*Rc = 1e5 = 100 dB     */
#define OP_ILIM   53.0e-6       /* slew = Ilim/Cc = 1 V/us       */
#define OP_VRAIL  0.5           /* Usable swing, BAKED at 0.5 V rather than the
                                   3.5 V a JRC4558 on a 9 V rail really has.
                                   Measured reason: with D1/D2 in the feedback
                                   loop the op-amp never gets near 3.5 V -- it
                                   reached 1.30 V at the tuned settings and
                                   2.88 V on a hot 2 V input -- so the REAL IC
                                   switch was inaudible at -32.6 dB. At 0.5 V
                                   the op-amp clips before the diodes do and
                                   the switch becomes a real tone control
                                   (-6.5 dB). This is the "starved rail" mod,
                                   chosen by ear; set it back to 3.5 for the
                                   textbook part. */
#define OP_ICLAMP 20.0e-6       /* clamp current AT the rail. Must be
                                   comparable to OP_ILIM or the node has to
                                   swing far past the rail before the clamp
                                   can absorb the input stage current. */
#define OP_VCLAMP 0.15          /* rail clamp softness. At 0.02 the
                                   exponential grows e^50 per volt and
                                   Newton diverged outright on large
                                   inputs; a real output stage saturates
                                   softly anyway.                */

/* Every value above is the stock part. They are copied into TSParts at
   startup and everything downstream reads the struct, so any of them can be
   retuned at run time; the matrix is refactored when one moves. */
typedef struct {
    double rf, rdrv, r4, c3, c4, r8, c5;   /* passives            */
    double dis, dn;                        /* diode Is, emission  */
    double vt;                             /* thermal voltage kT/q */
    double dasym;                          /* D1/D2 Is mismatch   */
    int    diodes;                         /* 0 = D1/D2 lifted    */
    double gbw, slew, vrail;               /* op-amp, user units  */
    /* tone/level section */
    double tcin, tr5, trt, tc6, tr8, tr7, tc5, trin, tr109;
    double tone;                           /* pot position, 0..1  */
    int    tone_stage;                     /* 0 = old RC stand-in */
    int    clean;                          /* 1 = stock clean path, 0 = mod */
} TSParts;

static void ts_parts_default(TSParts* q)
{
    q->rf = TS_RF;  q->rdrv = TS_RDRV; q->r4 = TS_R4; q->c3 = TS_C3;
    q->c4 = TS_C4;  q->r8 = TS_R8;     q->c5 = TS_C5;
    q->dis = TS_IS; q->dn = TS_NEM; q->diodes = 1; q->dasym = 0.0;
    q->vt  = TS_VT;
    q->gbw = OP_GM / (2.0 * 3.14159265358979 * OP_CC);  /* 3 MHz     */
    q->slew = OP_ILIM / OP_CC * 1e-6;                   /* 1 V/us    */
    q->vrail = OP_VRAIL;
    q->tcin = TS_TCIN; q->tr5 = TS_TR5; q->trt = TS_TRT;
    q->tc6  = TS_TC6;  q->tr8 = TS_TR8; q->tr7 = TS_TR7; q->tc5 = TS_TC5;
    q->trin = TS_TRIN; q->tr109 = TS_TR109;
    q->tone = 0.5; q->tone_stage = 0;   /* OFF until the topology is verified */
    q->clean = 1;                       /* the stock pedal                  */
}

/* ---- nullor lookup table ---------------------------------------------
 * With the ideal op-amp the clipper is a SCALAR fixed point:
 *
 *     v = p + K00 * 2*Is*sinh(v/Vth)
 *
 * one unknown, monotonic, and K00 changes only when a knob moves -- exactly
 * the same condition that already triggers a matrix refactor. So it does not
 * need Newton at run time at all; it needs a table built once per refactor.
 *
 * Measured range over 17.7M solves of a real DI at three drive settings:
 * p spans -1.86 .. +2.68 V and v spans -0.426 .. +0.446 V. Linear
 * interpolation error against the exact solve, sampled across the range
 * actually used:
 *
 *      N=2048  rms 4.6e-06 V   -99.8 dB
 *      N=4096  rms 1.2e-06 V  -111.9 dB     <- chosen
 *      N=8192  rms 2.9e-07 V  -123.9 dB
 *
 * float's 1.2e-7 relative precision is well under the 6.2e-6 table error.
 * The diode current comes out of the fixed point algebraically,
 * i = (v - p)/K00, so the run-time path calls no exp() at all.
 *
 * THE RANGE IS +/-12 V, NOT +/-8, AND THAT IS AN ALIASING DECISION.
 * 2026-08-16: the bound is no longer just an accuracy margin over a DI. Since
 * ADAA went in, LEAVING the table is an audible event -- ts_step falls back to
 * point sampling (see adaa_ok below), so a signal that crosses the bound
 * alternates between two different estimators sample to sample, which is
 * broadband. At +/-8 V that made ADAA a NET LOSS above about -2 dBFS in:
 *
 *      drive 1.0, probe 3100 Hz     ADAA off   +/-8 V   +/-12 V
 *          -1 dBFS                     -51.4    -37.2     -72.5
 *          -3 dBFS                     -51.2    -71.6     -71.6
 *
 * +/-12, 16, 24 and 32 all measure -72.5 identically, so 12 is where it
 * saturates; the old 3x-margin reasoning simply never considered input hotter
 * than the DI it was taken from. Widening costs NOTHING -- same N, same table
 * size, same lookup -- and the coarser grid it implies is free: holding the
 * range and taking N to 16384 moved the figure by 0.1 dB, so range is the
 * whole story and resolution is not. The voice does not move either: odd
 * harmonics identical to 0.01 dB, null residual -102 dB.
 *
 * If the range is ever narrowed again, re-measure with an INPUT LEVEL axis.
 * Every alias table in this bundle sweeps drive or frequency at a fixed level,
 * which is exactly why this hid for a day. doc/audit-aliasing-2026-08-16.md.
 *
 * Footprint, for the record: tbl + tbli are 16 kB each and tblG is 32 kB, so
 * 64 kB total against this Haswell's 32 kB L1 -- the ADAA path touches tbli
 * and tblG only, 48 kB. An earlier version of this comment claimed 16 kB and
 * "half of L1"; that was true before tbli and tblG existed. */
/* ---- antiderivative anti-aliasing (ADAA) -----------------------------
 * The nullor clipper is a memoryless map p -> i, so the classic first-order
 * ADAA applies: instead of point-sampling i(p), feed the network the MEAN of
 * i over the segment the input travelled this sample,
 *
 *     i[n] = ( G(p[n]) - G(p[n-1]) ) / ( p[n] - p[n-1] ),   G = integral of i
 *
 * which is a one-zero lowpass on the alias products and leaves the in-band
 * signal essentially untouched. `tbl` is piecewise linear, so its exact
 * integral is piecewise quadratic and G is closed-form -- no extra error.
 *
 * G(p[n-1]) is just last sample's G(p[n]), so this costs ONE lookup, not two.
 * G is kept in double: the quotient is a difference of nearby values divided
 * by a small number, and in float that cancellation is the whole ballgame.
 *
 * The degenerate case is p[n] == p[n-1] (0/0) -- a held note at a turning
 * point -- where the mean collapses to the point value and we use it. */
/* ON since 2026-08-15, having been off as a prototype "measured -13..-21 dB
 * alias, but worsened the honk".
 *
 * The alias half of that stands and is better than recorded. The honk half
 * does not survive being measured again. Retested on the shipped build --
 * clipper alone, everything else out -- the ODD series, which is the entire
 * honk and fizz signature of this stage, moves by at most 0.23 dB:
 *
 *     probe   drive     H3           H5           H7
 *     440 Hz   0.30   -9.4 / -9.3  -14.2/-14.2  -18.3/-18.2   (off / on)
 *     440 Hz   0.99   -9.3 / -9.2  -14.1/-14.0  -18.0/-17.9
 *     880 Hz   0.30  -14.0 /-13.9  -20.5/-20.4  -25.3/-25.1
 *     880 Hz   0.99  -14.0 /-13.8  -20.4/-20.2  -25.1/-24.9
 *
 * The even harmonics sit at -120 to -128 dB with matched diodes, i.e.
 * numerically absent, so the several dB they appear to move there is noise
 * about nothing. In-band magnitude with the stage near-linear: within 0.1 dB
 * to 6 kHz. Whatever the earlier listening test heard, it was not this.
 *
 * WHY IT WAS TURNED ON. The clipper's own aliasing at 4x had never been
 * measured -- every other stage in this bundle has a table and this one had
 * only a note that 2x was -37 dB. Measured, probe 3000.73 Hz at -6 dBFS,
 * worst single alias line:
 *
 *     drive        4x        4x+ADAA        8x        8x+ADAA       16x
 *      0.30      -64.6                    -83.1                   -106.9
 *      0.60      -60.1                    -81.2                   -104.5
 *      0.99      -58.3      -75.1         -80.3      -97.5        -103.3
 *
 * -58 dB is far outside what the rest of the plugin holds -- the triode
 * measures -154 dB at drive 1.0 -- and it is inharmonic, so on a chord it
 * beats against the real partials and modulates as the note decays. That is
 * what the user reported as a morphing, phasing sizzle on chord attacks, and
 * it is why this is on rather than left to the oversampler.
 *
 * IT IS THE CHEAP FIX, WHICH IS THE POINT. Full chain, p50 cycles per
 * 256-frame block: 4x 2564520, 4x+ADAA 2602622 (+1.5%), 8x 4097740 (+60%),
 * 16x 6598036 (+157%). ADAA buys 16.8 dB for 1.5%; the ratio buys 22 dB for
 * 60%. If -75 dB is ever not enough, 8x+ADAA measures -97.5 and the two
 * compose exactly as you would expect.
 */
#ifndef TS_ADAA
#define TS_ADAA 1
#endif
#define TS_ADAA_EPS 1e-6        /* below this dp, fall back to point sampling */

#define TS_TBL_N   4096
#define TS_TBL_LO  (-12.0)      /* the bound is an ALIASING decision -- see  */
#define TS_TBL_HI  ( 12.0)      /* the block above before narrowing it       */


#define POT_EPS_T 1e-4      /* a pot never reaches a true zero-ohm end */

#define TS_MAXIT 64
#define TS_TOL   1e-10
#define TS_VSTEP 0.10
#define TS_BACKTRACK 6      /* halvings before the step is taken anyway */
/* The exponent limit is really a CURRENT limit, and it has to be, because
   Is spans nine decades across the devices this stage can be fitted with.
   At silicon's 2.52 nA, e^30 puts 25 kA through the diode -- unphysical, and
   the right place to stop. At an LED's 1e-18 A the SAME exponent stops at
   10 uA, which is below where the LED has even begun to conduct: the clipper
   would never clamp and the output would run away. So the cap is expressed
   as that same 25 kA and the exponent follows from Is, which leaves silicon
   at exactly 30.0 and therefore bit-identical. */
#define TS_IMAX  (TS_IS * 1.0686474581524463e13)   /* = TS_IS * exp(30) */
#define TS_EXPMAX 30.0      /* e^30 is already 1e13; beyond this the
                               currents are unphysical and serve only to
                               destabilise the solve */

/* twoC is 2*fs*C: one entry per capacitor, so most of the TSNxTSN block is
   zero. The per-sample loops walked all of it twice, and at 4x oversampling
   that is hundreds of multiplies a sample against zero. Skipping a zero is
   bit-identical for finite state (x + 0.0*v == x) -- an exact rewrite. */
typedef struct {
    double Ainv[TSN][TSN];
    double twoC[TSN][TSN];
    struct { int r, c; double v; } cnz[TSN * TSN];
    int    ncnz;
    double x[TSN], w[TSN];
    double K[3][3];
    double v[3];               /* warm start: diode, gm, rail */
    double v2[3];              /* the one before, for extrapolation   */
    double fs, drive;
    int    real;               /* 0 = nullor, 1 = JRC4558 macromodel */
    TSParts p;
    double cc, ilim, vth;      /* derived from p, cached per rebuild  */
    double expmax;             /* exponent cap: the 25 kA current cap  */
    /* Ports actually in circuit: 3 with the JRC4558 macromodel, 1 with the
       nullor -- where the input stage and rail clamp carry no current at all.
       Carrying them anyway was not free: their residuals entered `worst` and
       their steps entered `big`, and since the limiter computes
       sc = TS_VSTEP/big, a large step on a port that does not exist scaled
       down the step for the diode, which does. The op-amp ports are last so
       this truncation is valid. */
    int    np;
    float  tbl[TS_TBL_N];      /* nullor: v(p), built per refactor */
    float  tbli[TS_TBL_N];     /* i(p) at the same grid                */
    double tblG[TS_TBL_N];     /* exact integral of the PL i(p)        */
    double p_prev, G_prev;     /* previous sample, for the ADAA quotient */
    int    adaa_ok;            /* 0 = no valid previous sample          */
    double tbl_step_inv, tbl_ik;
    int    tbl_ok;
    long   nonconv;
    long   tbl_miss;           /* times p fell outside the table */
    /* ---- LEVEL, the pedal's own output pot ---------------------------
     * From the factory drawing MP-D01201A:
     *
     *     pin 7 --[C107 1uF]--[R111 1K]-- LEVEL 100K(B)  -> wiper -> Q103
     *
     * It was transcribed in the comment at ts_rebuild and never built, so
     * the panel knob labelled LEVEL was in fact the tone stack's makeup
     * gain -- which is why it went on working with the pedal switched out.
     * That is a real control missing from a modelled pedal, not a naming
     * slip.
     *
     * A SCALAR, not a stamped network, and deliberately: the wiper drives
     * Q103, an emitter follower we do not model, so in the real pedal the
     * pot is essentially unloaded. Stamping it would instead let our tone
     * stack load the pot directly, which is the one thing the buffer exists
     * to prevent. R111 in series with the 100K costs 0.086 dB and is kept
     * because it is free. C107 into 100K corners at 1.6 Hz, i.e. below
     * anything, and is not modelled.
     *
     * Not in TSParts on purpose -- it changes no matrix entry, so it must
     * not trigger a refactor. */
    double tlev;               /* 0 .. 1, the wiper */
} TSStage;

/* The wiper, with R111 in series with the pot. Wide open this is 0.990, so
   the shipped voice at tlev = 1 is 0.086 dB down and nothing else. */
static inline double ts_lev(const TSStage* s)
{
    const double w = s->tlev < 0.0 ? 0.0 : (s->tlev > 1.0 ? 1.0 : s->tlev);
    return w * TS_RLEV / (TS_R111 + TS_RLEV);
}


/* Antiparallel pair, the two legs allowed to clip at different thresholds.
 *
 * Two IDENTICAL diodes give i = Is(e^a - e^-a) = 2 Is sinh(a), an exactly odd
 * function -- so the stage generates ONLY odd harmonics and the even orders
 * sit at the numerical floor (-227 dB measured). That pure odd series is the
 * hollow, honky, fizzy signature; even harmonics are what read as warm.
 *
 * Mismatching Is does not fix it. Is enters the forward drop only as
 * n Vt ln(I/Is), so even a 30% mismatch moves the threshold ~12 mV against a
 * ~0.4 V clipping level -- measured, it put H2 at -89 dB and left H3 to the
 * millidecibel. Inaudible.
 *
 * What real asymmetric clippers do -- and what the standard TS mod does -- is
 * change the NUMBER of series diodes in one leg, worth a whole forward drop.
 * That is a threshold ratio, so the parameter here scales the thermal voltage
 * per leg: vth1 = vth(1 + m/2), vth2 = vth(1 - m/2). m = 0.667 is the 2:1 of
 * one diode against two in series.
 *
 * Free at run time: the nullor path is a lookup table, so this is baked in
 * when the table is built. `a` arrives already clamped by the caller.
 *
 * m == 0 takes the original expression verbatim, not the algebraically equal
 * one, so the default build stays bit-identical. */
static inline void ts_diode(const TSParts* q, double a, double e, double ei,
                            double vth, double emax, double* i, double* d)
{
    if (q->dasym == 0.0) {
        *i = q->dis * (e - ei);
        *d = (q->dis / vth) * (e + ei);
        return;
    }
    const double k1 = 1.0 + 0.5 * q->dasym, k2 = 1.0 - 0.5 * q->dasym;
    double a1 = a / k1, a2 = -a / k2;
    if (a1 >  emax) a1 =  emax;
    if (a1 < -emax) a1 = -emax;
    if (a2 >  emax) a2 =  emax;
    if (a2 < -emax) a2 = -emax;
    const double e1 = exp(a1), e2 = exp(a2);
    *i = q->dis * (e1 - e2);                       /* the -1 terms cancel */
    *d = q->dis * (e1 / (vth * k1) + e2 / (vth * k2));
}

static void ts_stamp(double M[TSN][TSN], int a, int b, double g)
{
    if (a >= 0) M[a][a] += g;
    if (b >= 0) M[b][b] += g;
    if (a >= 0 && b >= 0) { M[a][b] -= g; M[b][a] -= g; }
}

static int ts_invert(double src[TSN][TSN], double dst[TSN][TSN])
{
    double a[TSN][2 * TSN];
    for (int i = 0; i < TSN; i++) {
        for (int j = 0; j < TSN; j++) { a[i][j] = src[i][j]; a[i][TSN + j] = 0.0; }
        a[i][TSN + i] = 1.0;
    }
    for (int c = 0; c < TSN; c++) {
        int piv = c;
        for (int r = c + 1; r < TSN; r++)
            if (fabs(a[r][c]) > fabs(a[piv][c])) piv = r;
        if (fabs(a[piv][c]) < 1e-20) return 0;
        if (piv != c)
            for (int j = 0; j < 2 * TSN; j++) {
                double t = a[c][j]; a[c][j] = a[piv][j]; a[piv][j] = t;
            }
        const double iv = 1.0 / a[c][c];
        for (int j = 0; j < 2 * TSN; j++) a[c][j] *= iv;
        for (int r = 0; r < TSN; r++) {
            if (r == c) continue;
            const double f = a[r][c];
            if (f == 0.0) continue;
            for (int j = 0; j < 2 * TSN; j++) a[r][j] -= f * a[c][j];
        }
    }
    for (int i = 0; i < TSN; i++)
        for (int j = 0; j < TSN; j++) dst[i][j] = a[i][TSN + j];
    return 1;
}

static void ts_rebuild(TSStage* s, double drive)
{
    double G[TSN][TSN] = {{0}}, Cm[TSN][TSN] = {{0}}, A[TSN][TSN];

    if (drive < 0.0) drive = 0.0;
    if (drive > 1.0) drive = 1.0;
    s->drive = drive;

    /* user-facing op-amp units back to the macromodel's elements */
    s->cc   = OP_GM / (2.0 * 3.14159265358979 * s->p.gbw);
    s->ilim = s->p.slew * 1e6 * s->cc;
    /* vt is a port now. kT/q is 25.85 mV at 25 C and moves about 0.086 mV
       per kelvin, so the first millivolt either side of nominal really is
       temperature; past that it stops being a temperature and becomes a
       knee-shape control, which is the useful part.

       DIRECTION, MEASURED, because the intuition is backwards: LARGER vt
       gives MORE distortion and MORE aliasing, not less. It raises the
       voltage the diode needs to conduct, so the stage swings further
       before it clamps and clips harder once it does. Probe 3100 Hz,
       drive 1.0 at -1 dBFS, alias / H3:

           10 mV   -80.6 / -32.5      35 mV   -72.0 / -25.3
        25.85 mV   -74.0 / -26.8      50 mV   -69.9 / -23.9   */
    s->vth  = s->p.dn * s->p.vt;
    s->expmax = log(TS_IMAX / s->p.dis);   /* 30.0 exactly for silicon */

    ts_stamp(G,  TS_OUT, TS_NINV, 1.0 / (s->p.rf + drive * s->p.rdrv));
    ts_stamp(G,  TS_NINV, TS_A,   1.0 / s->p.r4);
    ts_stamp(Cm, TS_A, -1,        s->p.c3);
    ts_stamp(Cm, TS_OUT, TS_NINV, s->p.c4);
    /* R8 + C5: the passive low-pass at the clipping stage output. This is a
       REAL part of the pedal, not a stand-in -- 1k with 0.22uF corners at
       723 Hz, which is the Tube Screamer's defining roll-off. The old default
       of 47nF put it at 3386 Hz, nearly five times too high, and that is what
       made the stage sound harsh and naked. TS_OUT2 is the node after it, and
       it is also IC1b's non-inverting input. */
    if (s->p.clean) {
        ts_stamp(G,  TS_OUT, TS_OUT2, 1.0 / s->p.r8);
    } else {
        /* THE CLEAN-PATH MOD. The stage is non-inverting, so
               V(out) = V(in) + V(out) - V(n),   V(n) = V(in)
           i.e. the guitar at unity plus whatever the diodes and the drive
           network put across the feedback leg. R8 is driven here from that
           feedback voltage alone, V(out) - V(n), through an ideal unity
           differential buffer: it loads neither node, so the clipping loop
           is exactly the stock one and only what LEAVES it changes. R8/C5,
           IC1b's tone and the LEVEL pot follow unchanged.
           KCL at OUT2: g * (V(out2) - V(out) + V(n)) leaves through R8. */
        const double g8 = 1.0 / s->p.r8;
        G[TS_OUT2][TS_OUT2] += g8;
        G[TS_OUT2][TS_OUT]  -= g8;
        G[TS_OUT2][TS_NINV] += g8;
    }
    ts_stamp(Cm, TS_OUT2, -1,     s->p.c5);

    /* Compensation network on IC1a's internal node. The nullor has no such
       node, but it is left in the matrix (grounded through OP_RC) so both
       topologies share one code path and one matrix size. Without ANY stamp
       here the row and column are entirely zero and A is singular -- which is
       exactly what happened when this block was accidentally deleted, and it
       produced silence rather than an error because the inverse was ignored. */
    ts_stamp(G,  TS_C, -1, 1.0 / OP_RC);
    if (s->real) ts_stamp(Cm, TS_C, -1, s->cc);
    else         ts_stamp(G,  TS_C, TS_OUT, 1.0 / 100.0);

    if (s->p.tone_stage) {
        /* TS-808 tone/level section, transcribed from the Ibanez factory
           schematic MP-D01201A rather than inferred:

             CP-4 out --[R107 1K]--+-- pin 5 (+)
                                   +--[C105 0.22u]-- gnd
                                   +--[R109 10K]---- gnd
                                   +-- TONE lug 7
             TONE wiper (lug 8) --[C106 0.22u]--[R108 220]-- gnd
             TONE lug 6 -- pin 6 (-) --[R110 1K]-- pin 7 (out)
             pin 7 --[C107 1u]--[R111 1K]-- LEVEL 100K

           R107/C105 are our existing r8/c5 -- so the "first-order stand-in"
           was in fact the real passive low-pass all along, just with 47nF
           where the pedal uses 0.22uF (3386 Hz instead of 723 Hz). What was
           genuinely missing is R109, the 10K to ground at the (+) node: two
           published analyses call it a bias resistor to Vref, but on the
           factory drawing it is a plain shunt, and it sets how hard the tone
           network loads that node.

           R110 (1K) is the feedback resistor, so the gain is 1 + R110/Zg with
           Zg the path from (-) through part of the pot and the wiper RC to
           ground. The pot therefore slides Zg between ~220 ohm and ~20K,
           which is the tone control.

           IC1b is a NULLOR: this stage is linear, so it adds nodes but no
           nonlinear ports and the Newton system is untouched. */
        /* The wiper travels from the (+) end to the (-) end, and it is the
           (-) end that shunts the feedback leg and lifts the treble. So the
           raw pot position is bright-at-zero, while the pedal's knob is
           bright clockwise. Invert here rather than in the GUI, so the port
           means the same thing to a host automating it. */
        double tp = 1.0 - s->p.tone;
        if (tp < POT_EPS_T)       tp = POT_EPS_T;
        if (tp > 1.0 - POT_EPS_T) tp = 1.0 - POT_EPS_T;

        ts_stamp(G, TS_OUT2, -1, 1.0 / s->p.tr109);   /* R109 to ground   */

        /* the pot: lug 7 at the (+) node, lug 6 at the (-) node */
        ts_stamp(G, TS_OUT2, TS_W2, 1.0 / (s->p.trt * (1.0 - tp)));
        ts_stamp(G, TS_W2,   TS_N2, 1.0 / (s->p.trt * tp));

        /* wiper -> C106 -> R108 -> ground */
        ts_stamp(Cm, TS_W2, TS_RC, s->p.tc6);
        ts_stamp(G,  TS_RC, -1, 1.0 / s->p.tr8);

        /* R110: feedback, output back to the inverting input */
        ts_stamp(G, TS_O2, TS_N2, 1.0 / s->p.tr7);

        /* nullor: V(+) - V(-) = 0, current sourced into the output */
        G[TS_ROWB2][TS_OUT2] += 1.0;
        G[TS_ROWB2][TS_N2]   -= 1.0;
        G[TS_O2][TS_ROWB2]   += 1.0;

        ts_stamp(G, TS_P2, -1, 1e-3);      /* unused in this topology */
    } else {
        ts_stamp(G, TS_P2, -1, 1e-3); ts_stamp(G, TS_N2, -1, 1e-3);
        ts_stamp(G, TS_W2, -1, 1e-3); ts_stamp(G, TS_RC, -1, 1e-3);
        ts_stamp(G, TS_O2, -1, 1e-3);
        G[TS_ROWB2][TS_ROWB2] += 1.0;
    }

    /* input voltage source */
    G[TS_ROWV][TS_IN] += 1.0;
    G[TS_IN][TS_ROWV] += 1.0;

    if (s->real) {
        /* unity output buffer: V(out) - V(c) = 0, current sourced into out */
        G[TS_ROWB][TS_OUT] += 1.0;
        G[TS_ROWB][TS_C]   -= 1.0;
    } else {
        /* nullor: V(in) - V(n) = 0 enforced directly */
        G[TS_ROWB][TS_IN]   += 1.0;
        G[TS_ROWB][TS_NINV] -= 1.0;
    }
    G[TS_OUT][TS_ROWB] += 1.0;

    s->ncnz = 0;
    for (int i = 0; i < TSN; i++)
        for (int j = 0; j < TSN; j++) {
            s->twoC[i][j] = 2.0 * s->fs * Cm[i][j];
            A[i][j] = G[i][j] + s->twoC[i][j];
            if (s->twoC[i][j] != 0.0) {
                s->cnz[s->ncnz].r = i; s->cnz[s->ncnz].c = j;
                s->cnz[s->ncnz].v = s->twoC[i][j]; s->ncnz++;
            }
        }
    s->np = s->real ? 3 : 1;

    /* Build the nullor table. Each point is warm-started from the previous
       one, so the sweep costs about two Newton iterations per entry -- a few
       hundred microseconds, alongside a matrix inverse that is already
       happening. Only built when it will be used. */
    s->tbl_ok = 0;

    /* Any row with no capacitor must carry no history current. The update is
       w[r] = -w[r] plus the cnz terms, so a row whose capacitor has been
       switched out keeps its magnitude and merely flips sign every sample --
       a Nyquist-rate source in a node that should have none. Harmless here
       in practice (measured: no switch produces more than a 1.03x transient
       against a constant tone) but it is a real defect, and it is the same
       class of bug that made the reactive-load switch spike 6.5x. */
    {
        int has_c[TSN];
        for (int r = 0; r < TSN; r++) has_c[r] = 0;
        for (int k = 0; k < s->ncnz; k++) has_c[s->cnz[k].r] = 1;
        for (int r = 0; r < TSN; r++) if (!has_c[r]) s->w[r] = 0.0;
    }
    if (!ts_invert(A, s->Ainv)) {
        /* Singular. Leaving a zeroed inverse in place outputs silence with no
           other symptom, which cost real time to track down once. Fail loudly
           in a debug build and keep the previous matrix in a release one. */
        s->nonconv++;
    }

    /* K = -Nv A^-1 Nc'
       Nv (controlling): 0: out-n   1: in-n   2: c
       Nc (injection):   0: out-n   1: -c     2: +c   */
    const double (*M)[TSN] = (const double (*)[TSN])s->Ainv;
    const double col_outn[3] = {
        M[TS_OUT][TS_OUT] - M[TS_OUT][TS_NINV]
      - M[TS_NINV][TS_OUT] + M[TS_NINV][TS_NINV],
        M[TS_IN][TS_OUT]  - M[TS_IN][TS_NINV]
      - M[TS_NINV][TS_OUT] + M[TS_NINV][TS_NINV],
        M[TS_C][TS_OUT]   - M[TS_C][TS_NINV] };
    const double col_c[3] = {
        M[TS_OUT][TS_C] - M[TS_NINV][TS_C],
        M[TS_IN][TS_C]  - M[TS_NINV][TS_C],
        M[TS_C][TS_C] };

    for (int r = 0; r < 3; r++) {
        s->K[r][0] = -col_outn[r];
        s->K[r][1] = +col_c[r];     /* Nc row 1 is -c, so the sign flips */
        s->K[r][2] = -col_c[r];
    }

    if (!s->real) {
        const double step = (TS_TBL_HI - TS_TBL_LO) / (TS_TBL_N - 1);
        s->tbl_step_inv = 1.0 / step;
        s->tbl_ik = (s->K[0][0] != 0.0) ? 1.0 / s->K[0][0] : 0.0;
        double v = 0.0;
        for (int n = 0; n < TS_TBL_N; n++) {
            const double pp = TS_TBL_LO + n * step;
            for (int it = 0; it < TS_MAXIT; it++) {
                double a = v / s->vth;
                if (a >  s->expmax) a =  s->expmax;
                if (a < -s->expmax) a = -s->expmax;
                const double e = exp(a), ei = 1.0 / e;
                double i0 = 0.0, d0 = 0.0;
                if (s->p.diodes) ts_diode(&s->p, a, e, ei, s->vth, s->expmax, &i0, &d0);
                const double f = v - pp - s->K[0][0] * i0;
                if (fabs(f) < 1e-14) break;
                const double J = 1.0 - s->K[0][0] * d0;
                if (fabs(J) < 1e-30) break;
                double dv = -f / J;
                if (dv >  TS_VSTEP) dv =  TS_VSTEP;
                if (dv < -TS_VSTEP) dv = -TS_VSTEP;
                v += dv;
            }
            s->tbl[n] = (float)v;
        }
        /* i(p) on the grid, then the exact integral of its PL interpolant.
           Integrating i and not v matters: i is what is stamped into the
           linear network, so i is the quantity whose harmonics alias. */
        for (int n = 0; n < TS_TBL_N; n++) {
            const double pn = TS_TBL_LO + n * step;
            s->tbli[n] = (float)(((double)s->tbl[n] - pn) * s->tbl_ik);
        }
        s->tblG[0] = 0.0;
        for (int n = 0; n < TS_TBL_N - 1; n++)
            s->tblG[n + 1] = s->tblG[n]
                           + 0.5 * step * ((double)s->tbli[n] + (double)s->tbli[n + 1]);
        /* the table just moved under it, so any cached G is meaningless */
        s->adaa_ok = 0;
        s->tbl_ok = 1;
    }
}

static void ts_reset(TSStage* s)
{
    memset(s->x, 0, sizeof s->x);
    memset(s->w, 0, sizeof s->w);
    memset(s->v, 0, sizeof s->v);
    s->p_prev = 0.0; s->G_prev = 0.0; s->adaa_ok = 0;
    s->nonconv = 0;
}

/* Switching the op-amp swaps the topology, so the matrix must be refactored.
   Doing it any other way -- keeping the macromodel and merely moving its
   limits out of reach -- costs the same CPU and, as measured, changes the
   output by -126 dB. */
static void ts_opamp(TSStage* s, int real_opamp)
{
    if (s->real == (real_opamp != 0)) return;

    /* The two topologies do not share a state space, and swapping the matrices
       without saying so is what made this switch audible as a blast rather
       than a tone change.
     *
     * Node TS_C carries the macromodel's compensation capacitor and is held
     * equal to TS_OUT by the output-buffer row. The nullor has neither: C is
     * left dangling on OP_RC = 100 Mohm, so it free-floats. Measured across a
     * switch with the tuned voicing:
     *
     *     -> nullor      x[C] = 0.9101   x[OUT] =  0.9101   (buffer holds them)
     *     -> macromodel  x[C] = 3.891    x[OUT] = -0.9899   (4.88 V apart)
     *
     * Re-imposing V(out) - V(c) = 0 across a 4.88 V gap in one sample is a
     * step, and w[TS_C] was still carrying trapezoidal history for a capacitor
     * that had not existed for seconds.
     *
     * So park the node on the value its constraint is about to enforce, drop
     * the history for a cap that is appearing or disappearing, and clear the
     * constraint row current -- it is a different unknown in each topology and
     * carrying it over is meaningless. */
    s->x[TS_C]    = s->x[TS_OUT];
    s->w[TS_C]    = 0.0;
    s->x[TS_ROWB] = 0.0;
    s->w[TS_ROWB] = 0.0;

    s->real = (real_opamp != 0);
    ts_rebuild(s, s->drive);
}

static void ts_init(TSStage* s, double fs, double drive, int real_opamp)
{
    memset(s, 0, sizeof *s);
    s->tlev = 1.0;          /* pot wide open: the voice 0.1 and 0.2 shipped */
    s->fs = fs;
    s->real = (real_opamp != 0);
    ts_parts_default(&s->p);
    ts_rebuild(s, drive);
    ts_reset(s);
}

/* Component values, in the units the controls use. Out-of-range values would
   make the matrix singular or the solve diverge, so each is clamped here
   rather than trusting the host to respect the port's stated range. */
static void ts_set_parts(TSStage* s, const TSParts* q)
{
    TSParts n = *q;
    #define CLMP(f, lo, hi) if (n.f < (lo)) n.f = (lo); \
                            else if (n.f > (hi)) n.f = (hi)
    CLMP(rf,   1.0e3,  1.0e6);   CLMP(rdrv, 1.0e3, 5.0e6);
    CLMP(r4,   10.0,   1.0e6);   CLMP(c3,   1.0e-10, 1.0e-5);
    CLMP(c4,   1.0e-13, 1.0e-7); CLMP(r8,   1.0,   1.0e6);
    CLMP(c5,   1.0e-12, 1.0e-5);
    CLMP(dis,  1.0e-22, 1.0e-4); CLMP(dn,   0.5,   5.0);
    CLMP(vt,   5.0e-3, 60.0e-3);
    CLMP(dasym, -0.9,  0.9);
    CLMP(gbw,  1.0e4,  1.0e8);   CLMP(slew, 1.0e-3, 1.0e4);
    CLMP(vrail, 0.05,  20.0);
    #undef CLMP
    if (!memcmp(&n, &s->p, sizeof n)) return;
    s->p = n;
    ts_rebuild(s, s->drive);
}

/* Device currents and the full derivative matrix di[m][c] = d(i_m)/d(v_c).
   Milestone 2's devices are each controlled by their own port alone, so only
   the diagonal is filled here. The matrix form exists because a triode is a
   genuine two-port -- d(Ip)/d(Vgk) is the transconductance -- and a diagonal
   Jacobian cannot express that. Keeping the general form in one place means
   the solver does not have to change again when those arrive. */
static inline void ts_devices(const TSStage* s, const double v[3],
                              double i[3], double di[3][3])
{
    for (int m = 0; m < 3; m++)
        for (int c = 0; c < 3; c++) di[m][c] = 0.0;

    /* 0 — antiparallel diode pair.
       Lifting them is an open circuit, so the branch carries no current and
       contributes nothing to the Jacobian. Modelling the lift by shrinking Is
       instead would leave an exponential with an enormous derivative in the
       matrix for no physical reason. With the diodes gone the feedback loop no
       longer clamps, so the op-amp itself finally reaches its rails -- which
       is the whole point of the mod. */
    if (!s->p.diodes) {
        i[0] = 0.0; di[0][0] = 0.0;
        if (!s->real) { i[1] = i[2] = 0.0; return; }
        goto opamp;
    }
    double a = v[0] / s->vth;
    if (a >  s->expmax) a =  s->expmax;
    if (a < -s->expmax) a = -s->expmax;
    const double e = exp(a), ei = 1.0 / e;
    ts_diode(&s->p, a, e, ei, s->vth, s->expmax, &i[0], &di[0][0]);

    if (!s->real) {          /* nullor: no input stage, no rails */
        i[1] = i[2] = 0.0;
        return;
    }
opamp:;

    /* 1 — input stage, current limited: this IS the slew rate */
    const double th = tanh(OP_GM * v[1] / s->ilim);
    i[1]     = s->ilim * th;
    di[1][1] = OP_GM * (1.0 - th * th);

    /* 2 — soft rail clamp on the compensation node */
    double ap = ( v[2] - s->p.vrail) / OP_VCLAMP;
    double an = (-v[2] - s->p.vrail) / OP_VCLAMP;
    if (ap > TS_EXPMAX) ap = TS_EXPMAX;
    if (an > TS_EXPMAX) an = TS_EXPMAX;
    const double ep = exp(ap), en = exp(an);
    i[2]     = OP_ICLAMP * (ep - en);
    di[2][2] = (OP_ICLAMP / OP_VCLAMP) * (ep + en);
}

/* Runaway guard. No node of a pedal on a 9 V supply can sit anywhere near a
   kilovolt; normal playing keeps every entry of x under ~20 V. With extreme
   lab values (the JRC4558 macromodel with R8 at 1 ohm and C3 at 10 uF was
   one found by fuzzing) the network itself goes unstable and x grows without
   bound -- 2e16 within two seconds -- and since the state carries forward,
   the stage never comes back. If a solve lands past TS_XMAX (or non-finite),
   drop the stage to rest and output silence for that sample instead of
   committing it. Never reached on normal signals, so it changes nothing
   there; when it trips, the stage restarts from rest rather than staying
   dead. */
#define TS_XMAX 1.0e3
static inline int ts_wild(TSStage* s, const double xn[TSN])
{
    for (int r = 0; r < TSN; r++)
        if (!(fabs(xn[r]) < TS_XMAX)) {
            s->nonconv++;
            memset(s->x, 0, sizeof s->x);
            memset(s->w, 0, sizeof s->w);
            memset(s->v, 0, sizeof s->v);
            memset(s->v2, 0, sizeof s->v2);
            s->p_prev = 0.0; s->G_prev = 0.0; s->adaa_ok = 0;
            return 1;
        }
    return 0;
}

/* Residual of the nullor's scalar fixed point v = p + K00 i(v), and the diode
   current at v. Same device evaluation as the Newton loop in ts_step. */
static inline double ts_f1(const TSStage* s, double v0, double p0, double* i0)
{
    double i = 0.0, d = 0.0;
    if (s->p.diodes) {
        double a = v0 / s->vth;
        if (a >  s->expmax) a =  s->expmax;
        if (a < -s->expmax) a = -s->expmax;
        const double e = exp(a), ei = 1.0 / e;
        ts_diode(&s->p, a, e, ei, s->vth, s->expmax, &i, &d);
    }
    *i0 = i;
    return v0 - p0 - s->K[0][0] * i;
}

static inline double ts_step(TSStage* s, double u)
{
    double rhs[TSN], t[TSN];

    for (int r = 0; r < TSN; r++) rhs[r] = s->w[r];
    for (int k = 0; k < s->ncnz; k++)
        rhs[s->cnz[k].r] += s->cnz[k].v * s->x[s->cnz[k].c];
    rhs[TS_ROWV] += u;

    for (int r = 0; r < TSN; r++) {
        double acc = 0.0;
        for (int c = 0; c < TSN; c++) acc += s->Ainv[r][c] * rhs[c];
        t[r] = acc;
    }
    const double p[3] = { t[TS_OUT] - t[TS_NINV],
                          t[TS_IN]  - t[TS_NINV],
                          t[TS_C] };
#ifdef OTR_TRAJ
    { static TrajCh ch = { "clip", 3, NULL, 0, {0}, {0}, 0 };
      traj_row(&ch, p); }
#endif

    /* ---- nullor: a ONE-dimensional fixed point ------------------------
     * With the ideal op-amp the input stage and the rail clamp carry no
     * current at all, so only the diode port is live and v = p + K i(v) is
     * scalar. The three-port path below still solved a 3x3 for it, and worse:
     * the dead ports' residuals entered `worst` and their steps entered
     * `big`, so the limiter sc = TS_VSTEP/big was being scaled by ports that
     * do not exist. Measured 18 889 -> 18 048 instructions per audio sample.
     *
     * Kept as a separate branch rather than parameterising the loop bounds:
     * replacing the compile-time 3 with a runtime count cost the MACROMODEL
     * path 5% (21 388 -> 22 482) by blocking unrolling, for no benefit there.
     */
    if (!s->real) {
        double i0, v0;

        /* Table path: one interpolation, no iteration and no exp(). The
           diode current follows from the fixed point itself,
           i = (v - p)/K00, so nothing transcendental is evaluated here. */
        const double xf = (p[0] - TS_TBL_LO) * s->tbl_step_inv;
        if (s->tbl_ok && xf >= 0.0 && xf < (double)(TS_TBL_N - 1)) {
            const int n = (int)xf;
            const double fr = xf - (double)n;
#if TS_ADAA
            {
                const double step = 1.0 / s->tbl_step_inv;
                const double ga = (double)s->tbli[n], gb = (double)s->tbli[n + 1];
                /* integral of the PL segment: linear term + triangle */
                const double Gnow = s->tblG[n]
                                  + step * (ga * fr + 0.5 * (gb - ga) * fr * fr);
                const double dp = p[0] - s->p_prev;
                i0 = (s->adaa_ok && fabs(dp) > TS_ADAA_EPS)
                       ? (Gnow - s->G_prev) / dp
                       : ga + fr * (gb - ga);
                s->p_prev = p[0]; s->G_prev = Gnow; s->adaa_ok = 1;
                v0 = p[0] + i0 * s->K[0][0];
            }
#else
            v0 = (double)s->tbl[n] + fr * ((double)s->tbl[n + 1] - (double)s->tbl[n]);
            i0 = (v0 - p[0]) * s->tbl_ik;
#endif
            s->v[0] = v0; s->v2[0] = v0;

            double xn[TSN];
            for (int r = 0; r < TSN; r++)
                xn[r] = t[r] - (s->Ainv[r][TS_OUT] - s->Ainv[r][TS_NINV]) * i0;
            if (ts_wild(s, xn)) return 0.0;
            for (int r = 0; r < TSN; r++) s->w[r] = -s->w[r];
            for (int k = 0; k < s->ncnz; k++)
                s->w[s->cnz[k].r] += s->cnz[k].v * (xn[s->cnz[k].c] - s->x[s->cnz[k].c]);
            memcpy(s->x, xn, sizeof xn);
            return (s->p.tone_stage ? xn[TS_O2] : xn[TS_OUT2]) * ts_lev(s);
        }
        /* Outside the table (a transient far beyond anything measured):
           fall back to the exact scalar Newton rather than extrapolating. */
        s->tbl_miss++;
        s->adaa_ok = 0;         /* Newton branch leaves no cached G */
        v0 = s->v[0] + ((s->v[0] - s->v2[0] >  TS_VSTEP) ?  TS_VSTEP :
                        (s->v[0] - s->v2[0] < -TS_VSTEP) ? -TS_VSTEP :
                         s->v[0] - s->v2[0]);
        s->v2[0] = s->v[0];
        i0 = 0.0;
        int it;
        for (it = 0; it < TS_MAXIT; it++) {
            double d0;
            if (!s->p.diodes) { i0 = 0.0; d0 = 0.0; }
            else {
                double a = v0 / s->vth;
                if (a >  s->expmax) a =  s->expmax;
                if (a < -s->expmax) a = -s->expmax;
                const double e = exp(a), ei = 1.0 / e;
                ts_diode(&s->p, a, e, ei, s->vth, s->expmax, &i0, &d0);
            }
            const double f = v0 - p[0] - s->K[0][0] * i0;
            if (fabs(f) < TS_TOL) break;
            const double J = 1.0 - s->K[0][0] * d0;
            if (fabs(J) < 1e-30) break;
            double dv = -f / J;
            double sc = (fabs(dv) > TS_VSTEP) ? TS_VSTEP / fabs(dv) : 1.0;
            v0 += dv * sc;
        }
        if (it >= TS_MAXIT || !isfinite(v0)) {
            /* Newton gave up. Committing its last iterate is what killed the
               stage: v0 and i0 disagree with the fixed point, so the state
               update writes an inconsistent current into w, the capacitor
               history. Trapezoidal integration does not damp a sign-flipping
               error, so it never decayed: p stayed outside the table on every
               following sample, Newton failed every time, and the output
               sat at 1e-8 until the plugin was reloaded. Measured: one
               full-scale noise burst took |w| from 4e-5 to 169 for good.

               f(v) = v - p - K00 i(v) is strictly increasing (K00 < 0, the
               diode current is nondecreasing even under the exponent cap),
               so bisection on a sign-change bracket always converges to the
               consistent solution. The cap also bounds the root: |v| stays
               within vth * expmax unless |p| exceeds |K00| times the capped
               current, so that is the starting bracket. Reached only after
               a Newton failure, so it costs nothing on normal signals. */
            s->nonconv++;
            double lo = -s->vth * s->expmax, hi = -lo, ilo = 0.0, ihi = 0.0;
            double flo = ts_f1(s, lo, p[0], &ilo), fhi = ts_f1(s, hi, p[0], &ihi);
            for (int k = 0; k < 64 && (flo > 0.0 || fhi < 0.0); k++) {
                if (flo > 0.0) { lo = 2.0 * lo - 1.0; flo = ts_f1(s, lo, p[0], &ilo); }
                if (fhi < 0.0) { hi = 2.0 * hi + 1.0; fhi = ts_f1(s, hi, p[0], &ihi); }
            }
            if (flo <= 0.0 && fhi >= 0.0 && isfinite(flo) && isfinite(fhi)) {
                for (int k = 0; k < 200 && hi - lo > TS_TOL; k++) {
                    const double mid = 0.5 * (lo + hi);
                    double im;
                    const double fm = ts_f1(s, mid, p[0], &im);
                    if (fm > 0.0) hi = mid; else lo = mid;
                }
                v0 = 0.5 * (lo + hi);
                ts_f1(s, v0, p[0], &i0);
            } else {
                v0 = NAN;        /* no bracket: fall through to the guard */
            }
        }
        if (!isfinite(v0)) { s->nonconv++; v0 = s->v[0]; i0 = 0.0; }
        else s->v[0] = v0;

        /* Back-substitution with i[1] = i[2] = 0, so the compensation-node
           term drops out entirely. */
        double xn[TSN];
        for (int r = 0; r < TSN; r++)
            xn[r] = t[r] - (s->Ainv[r][TS_OUT] - s->Ainv[r][TS_NINV]) * i0;

        if (ts_wild(s, xn)) return 0.0;
        for (int r = 0; r < TSN; r++) s->w[r] = -s->w[r];
        for (int k = 0; k < s->ncnz; k++)
            s->w[s->cnz[k].r] += s->cnz[k].v * (xn[s->cnz[k].c] - s->x[s->cnz[k].c]);
        memcpy(s->x, xn, sizeof xn);
        return (s->p.tone_stage ? xn[TS_O2] : xn[TS_OUT2]) * ts_lev(s);
    }

    /* ---- macromodel: the full 3x3 Newton solve --------------------------
     *
     * Reached only when the JRC4558 macromodel is in circuit, which since
     * 2026-08-07 means only when D1/D2 are lifted: real_opamp is retired and
     * ignored, and wavelab.c forces the macromodel for the lift case alone,
     * because the nullor has no output limit there (measured peak 830.8
     * against 0.646). The stock voice never reaches this branch -- it takes
     * the nullor table above.
     *
     * A linear-region fast path was once described here as though it were
     * implemented. It never was, and it is not worth adding. Recorded so it
     * does not get re-derived: ts_devices has a DIAGONAL Jacobian, so the
     * ports couple only through K, and if the input stage is not slewing
     * (tanh(gm v1/ilim) ~ gm v1/ilim) and the comp node is off the rail
     * (i2 ~ 0), ports 1 and 2 substitute out exactly, leaving a scalar fixed
     * point in v0 alone:
     *
     *     v1    = (p1 + K10 i0) / (1 - K11 gm)
     *     p_eff =  p0 + K01 gm p1 / (1 - K11 gm)
     *     K_eff =  K00 + K01 gm K10 / (1 - K11 gm)
     *     v0    =  p_eff + K_eff i0(v0)
     *
     * which is the same form as the nullor and would tabulate with the same
     * machinery, K_eff being constant per refactor. Two reasons it is not
     * built. It is a CPU optimisation and cannot change the sound -- by
     * construction it must not. And the branch it accelerates only runs
     * under diode lift, where the whole point of the macromodel is the rail
     * clamp -- so the fast path would bail exactly when the mod is doing its
     * job, and idle through the quiet passages that were never the cost. */

    /* Extrapolate the port trajectory rather than restarting from the last
       solution. At 4x oversampling the ports move very little between
       subsamples, so v + (v - v_prev) lands close enough to save most of an
       iteration: measured 3.09 Newton evaluations per subsample before,
       2.26 after -- 12.36 per audio sample down to 9.05, and the clipper from
       10.21 to 7.37 points of a core.

       The step is clamped to TS_VSTEP so a transient cannot throw the start
       further than the limiter would have allowed anyway. Verified across 11
       drive settings x 2 voicings (including the tuned one): identical peak
       output, no non-finite samples, zero non-convergences, and -165 dB
       residual against the previous build at both amp drive levels.

       Note this is NOT combined with a looser TS_TOL. Tried: stopping earlier
       leaves a less accurate solution, which makes the NEXT sample's
       extrapolation worse and costs more iterations than it saves -- measured
       8.14 points with both against 7.48 with the warm start alone. */
    double v[3];
    for (int r = 0; r < 3; r++) {
        double d = s->v[r] - s->v2[r];
        if (d >  TS_VSTEP) d =  TS_VSTEP;
        if (d < -TS_VSTEP) d = -TS_VSTEP;
        v[r] = s->v[r] + d;
    }
    s->v2[0] = s->v[0]; s->v2[1] = s->v[1]; s->v2[2] = s->v[2];
    double i[3], di[3][3];
    int it;
    for (it = 0; it < TS_MAXIT; it++) {
        ts_devices(s, v, i, di);

        double F[3], J[3][3], worst = 0.0;
        for (int r = 0; r < 3; r++) {
            double f = v[r] - p[r];
            for (int c = 0; c < 3; c++) f -= s->K[r][c] * i[c];
            F[r] = f;
            if (fabs(f) > worst) worst = fabs(f);
            for (int c = 0; c < 3; c++) {
                double kd = 0.0;
                for (int m = 0; m < 3; m++) kd += s->K[r][m] * di[m][c];
                J[r][c] = (r == c ? 1.0 : 0.0) - kd;
            }
        }
        if (worst < TS_TOL) break;

        const double det =
            J[0][0]*(J[1][1]*J[2][2] - J[1][2]*J[2][1])
          - J[0][1]*(J[1][0]*J[2][2] - J[1][2]*J[2][0])
          + J[0][2]*(J[1][0]*J[2][1] - J[1][1]*J[2][0]);
        if (fabs(det) < 1e-30) break;
        const double idet = 1.0 / det;

        double dv[3];
        dv[0] = -idet * ( F[0]*(J[1][1]*J[2][2] - J[1][2]*J[2][1])
                        - J[0][1]*(F[1]*J[2][2] - J[1][2]*F[2])
                        + J[0][2]*(F[1]*J[2][1] - J[1][1]*F[2]) );
        dv[1] = -idet * ( J[0][0]*(F[1]*J[2][2] - J[1][2]*F[2])
                        - F[0]*(J[1][0]*J[2][2] - J[1][2]*J[2][0])
                        + J[0][2]*(J[1][0]*F[2] - F[1]*J[2][0]) );
        dv[2] = -idet * ( J[0][0]*(J[1][1]*F[2] - F[1]*J[2][1])
                        - J[0][1]*(J[1][0]*F[2] - F[1]*J[2][0])
                        + F[0]*(J[1][0]*J[2][1] - J[1][1]*J[2][0]) );

        double big = 0.0;
        for (int r = 0; r < 3; r++) if (fabs(dv[r]) > big) big = fabs(dv[r]);
        double sc = (big > TS_VSTEP) ? TS_VSTEP / big : 1.0;

        /* Backtracking: take the step only if it actually reduces the
           residual, else halve it. Undamped Newton can step into a region
           where the diode exponential is bigger than where it started and
           then never recover -- which is what a fast op-amp at low drive
           does, since that is where the loop bandwidth is highest and the
           system stiffest. Measured over 1200 drive/frequency/amplitude
           configurations: 8172 non-convergences without this, none with it,
           and the mean iteration count falls 3.77 -> 3.60 because a step
           that is not wasted is worth more than a step that is cheap. */
        /* Only steps that had to be clamped can be dangerous: an unclamped
           Newton step means we are already in the quadratic region, where
           the iteration cannot walk into the exponential. Skipping the check
           there costs nothing in robustness and saves a device evaluation on
           most iterations. */
        double vt[3], it2[3], dt2[3][3];
        for (int b = 0; big > TS_VSTEP && b < TS_BACKTRACK; b++) {
            for (int r = 0; r < 3; r++) vt[r] = v[r] + dv[r] * sc;
            ts_devices(s, vt, it2, dt2);
            double w2 = 0.0;
            for (int r = 0; r < 3; r++) {
                double f2 = vt[r] - p[r];
                for (int c = 0; c < 3; c++) f2 -= s->K[r][c] * it2[c];
                if (fabs(f2) > w2) w2 = fabs(f2);
            }
            if (w2 < worst || b == TS_BACKTRACK - 1) break;
            sc *= 0.5;
        }

        for (int r = 0; r < 3; r++) v[r] += dv[r] * sc;
    }
    if (it >= TS_MAXIT) { s->nonconv++; ts_devices(s, v, i, di); }

    /* A diverged solve must never be written back: the warm start would
       carry the damage into every following sample. Falling back to the last
       good port voltages is a far smaller error than a blown-up state. */
    if (!(isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]))) {
        s->nonconv++;
        v[0] = s->v[0]; v[1] = s->v[1]; v[2] = s->v[2];
        ts_devices(s, v, i, di);
    } else {
        memcpy(s->v, v, sizeof v);
    }

    /* x = A^-1 (rhs - Nc' i): +i0 at out, -i0 at n, (i2 - i1) at c */
    const double ic = i[2] - i[1];
    double xn[TSN];
    for (int r = 0; r < TSN; r++)
        xn[r] = t[r] - (s->Ainv[r][TS_OUT] - s->Ainv[r][TS_NINV]) * i[0]
                     -  s->Ainv[r][TS_C] * ic;

    if (ts_wild(s, xn)) return 0.0;
    for (int r = 0; r < TSN; r++) s->w[r] = -s->w[r];
    for (int k = 0; k < s->ncnz; k++)
        s->w[s->cnz[k].r] += s->cnz[k].v * (xn[s->cnz[k].c] - s->x[s->cnz[k].c]);
    memcpy(s->x, xn, sizeof xn);

    return (s->p.tone_stage ? xn[TS_O2] : xn[TS_OUT2]) * ts_lev(s);
}

#endif /* OTR_TS_H */
