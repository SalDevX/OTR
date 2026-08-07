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

#include <math.h>
#include <string.h>

#define TSN      12
#define TS_IN    0
#define TS_NINV  1
#define TS_OUT   2
#define TS_A     3
#define TS_C     4
#define TS_OUT2  5      /* after the post-clipper roll-off */
#define TS_ROWV  6
#define TS_ROWB  7
/* ---- IC1b, the second JRC4558 half: the tone/level stage --------------
   Framework only for now. The tone NETWORK is not wired yet -- IC1b is
   currently a unity-gain follower fed from TS_OUT2, so it is genuinely in
   the circuit and genuinely solved, but contributes only its own bandwidth,
   slew and rails. Dropping the real network in is then a change to the
   passive stamps in ts_rebuild and nothing else.

   No Vref node. The real pedal biases both halves at 4.5 V on a 9 V supply
   and couples in and out; this model is AC-referenced to 0 with symmetric
   +/-vrail, which is the same thing for everything audible. Adding a 4.5 V
   node would buy an offset that the coupling caps immediately remove. */
#define TS_N2    8      /* IC1b inverting input                */
#define TS_O2    9      /* IC1b output                          */
#define TS_C2    10     /* IC1b compensation node               */
#define TS_ROWB2 11     /* IC1b output-buffer row               */

/* Nonlinear ports. Was 3 (diode pair + IC1a input stage + IC1a rail clamp);
   IC1b adds its own input stage and rail clamp. The Newton system is now
   5-D and K is built from the tables below rather than hand-expanded. */
#define TS_NP    5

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
#define TS_C5    47e-9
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
    int    diodes;                         /* 0 = D1/D2 lifted    */
    double gbw, slew, vrail;               /* IC1a, user units    */
    /* IC1b. Its rail is the REAL JRC4558 figure, not IC1a's starved 0.5 V:
       that value is a deliberate mod to make the clipping stage's op-amp
       clip before the diodes, and it only makes sense inside the feedback
       loop that has diodes in it. A 0.5 V rail on the tone stage would just
       chop the signal. */
    double vrail2;
    int    tone_stage;                     /* 0 = old R8/C5 only, 1 = IC1b */
} TSParts;

/* Port tables. Each nonlinear port has a CONTROLLING voltage (node pv_a
   minus node pv_b) and a current INJECTION (into pi_a, out of pi_b). -1 is
   ground. They differ for the transconductances, which is exactly what makes
   those controlled sources rather than two-terminal elements.

       0  D1/D2 pair       controls out-n     injects out -> n
       1  IC1a input stage controls in-n      injects out of c
       2  IC1a rail clamp  controls c         injects into c
       3  IC1b input stage controls out2-n2   injects out of c2
       4  IC1b rail clamp  controls c2        injects into c2                */
static const int ts_pv_a[TS_NP] = { TS_OUT,  TS_IN,   TS_C, TS_OUT2, TS_C2 };
static const int ts_pv_b[TS_NP] = { TS_NINV, TS_NINV, -1,   TS_N2,   -1    };
static const int ts_pi_a[TS_NP] = { TS_OUT,  -1,      TS_C, -1,      TS_C2 };
static const int ts_pi_b[TS_NP] = { TS_NINV, TS_C,    -1,   TS_C2,   -1    };

static void ts_parts_default(TSParts* q)
{
    q->rf = TS_RF;  q->rdrv = TS_RDRV; q->r4 = TS_R4; q->c3 = TS_C3;
    q->c4 = TS_C4;  q->r8 = TS_R8;     q->c5 = TS_C5;
    q->dis = TS_IS; q->dn = TS_NEM; q->diodes = 1;
    q->gbw = OP_GM / (2.0 * 3.14159265358979 * OP_CC);  /* 3 MHz     */
    q->slew = OP_ILIM / OP_CC * 1e-6;                   /* 1 V/us    */
    q->vrail = OP_VRAIL;
    q->vrail2 = 3.5;        /* the textbook JRC4558 swing on a 9 V rail */
    q->tone_stage = 1;
}

#define TS_MAXIT 64
#define TS_TOL   1e-10
#define TS_VSTEP 0.10
#define TS_BACKTRACK 6      /* halvings before the step is taken anyway */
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
    /* The A^-1 multiply was TSN*TSN = 144 multiply-adds a sample once IC1b
       pushed TSN to 12, and most of them were against structural zeros.
       Two facts make it much smaller, and both come from the topology:

         rnz  rhs can only be non-zero where w is, and w is only ever written
              at capacitor rows (w[r] = -w[r] then w[cnz.r] += ...), plus the
              input source row. Those are the only COLUMNS of Ainv that can
              contribute.
         onz  t and xn are only ever READ at: the capacitor rows and columns
              (for the w update and next sample's x), the nodes the port
              tables name, and the output node. Those are the only ROWS
              worth computing.

       Everything skipped is multiplied by an exact structural zero or never
       read, so this is an exact rewrite, not an approximation -- the same
       argument that made the twoC sparsification bit-identical. */
    int    rnz[TSN], nrnz;      /* rhs columns that can be non-zero */
    int    onz[TSN], nonz;      /* node rows actually needed        */
    /* Ports actually in the system: 3 with IC1b bypassed, 5 with it in.
       This is not just a saving. Carrying ports 3 and 4 with i = 0 still put
       their residuals into `worst` AND their steps into `big`, and since the
       limiter computes sc = TS_VSTEP/big, a large dummy step scaled down the
       step for the REAL ports too. Measured: the solve went bimodal, 0.95 ms
       or 4.96 ms on identical input, while the three-port build sat steady at
       1.89. IC1b's ports are last precisely so this truncation is valid. */
    int    np;
    double x[TSN], w[TSN];
    double K[TS_NP][TS_NP];
    double v[TS_NP];           /* warm start, one per nonlinear port  */
    double v2[TS_NP];          /* the one before, for extrapolation   */
    double fs, drive;
    int    real;               /* 0 = nullor, 1 = JRC4558 macromodel */
    TSParts p;
    double cc, ilim, vth;      /* derived from p, cached per rebuild  */
    long   nonconv;
} TSStage;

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
    s->vth  = s->p.dn * TS_VT;

    ts_stamp(G,  TS_OUT, TS_NINV, 1.0 / (s->p.rf + drive * s->p.rdrv));
    ts_stamp(G,  TS_NINV, TS_A,   1.0 / s->p.r4);
    ts_stamp(Cm, TS_A, -1,        s->p.c3);
    ts_stamp(Cm, TS_OUT, TS_NINV, s->p.c4);
    ts_stamp(G,  TS_OUT, TS_OUT2, 1.0 / s->p.r8);
    ts_stamp(Cm, TS_OUT2, -1,     s->p.c5);

    /* Compensation network on the internal node. The nullor has no such
       node, but it is left in the matrix (grounded through OP_RC) so both
       topologies share one code path and one matrix size. */
    ts_stamp(G,  TS_C, -1, 1.0 / OP_RC);
    if (s->real) ts_stamp(Cm, TS_C, -1, s->cc);
    else {
        /* ...and in the nullor it must be PARKED, not merely present. Left on
           OP_RC alone the node is effectively floating and wanders wherever
           the last solve put it -- measured drifting to 3.891 V while TS_OUT
           sat at -0.9899. Switching back re-imposes V(out) - V(c) = 0 across
           that gap in one sample. Tying it to TS_OUT through 100 ohm keeps it
           where the macromodel's buffer would hold it, so the switch back is
           continuous. The node drives nothing in this topology, so this
           changes no audible behaviour -- it only stops the state rotting. */
        ts_stamp(G, TS_C, TS_OUT, 1.0 / 100.0);
    }

    /* ---- IC1b: the tone/level stage --------------------------------
       PLACEHOLDER TOPOLOGY. Wired as a unity-gain follower: TS_OUT2 drives
       the non-inverting input (see ts_pv_a[3]) and the output feeds the
       inverting node back through 100 ohm. The real tone network replaces
       these two stamps and nothing else -- the ports, the Jacobian and the
       back-substitution are already general.

       100 ohm rather than a short because MNA cannot stamp a zero-ohm
       branch without another row, and it is the same trick already used to
       park the nullor's compensation node. 1 Mohm to ground gives the
       inverting node a DC path so the matrix stays non-singular when the
       tone network is later AC-coupled. */
    if (s->p.tone_stage) {
        ts_stamp(G, TS_N2, TS_O2, 1.0 / 100.0);
        ts_stamp(G, TS_N2, -1,    1.0 / 1.0e6);
        ts_stamp(G, TS_C2, -1,    1.0 / OP_RC);
        ts_stamp(Cm, TS_C2, -1,   s->cc);
        /* unity output buffer: V(o2) - V(c2) = 0 */
        G[TS_ROWB2][TS_O2] += 1.0;
        G[TS_ROWB2][TS_C2] -= 1.0;
        G[TS_O2][TS_ROWB2] += 1.0;
    } else {
        /* Stage bypassed: park its nodes so they cannot float and rot the
           state, exactly as the nullor path parks TS_C. */
        ts_stamp(G, TS_N2, -1, 1.0 / 1.0e3);
        ts_stamp(G, TS_O2, -1, 1.0 / 1.0e3);
        ts_stamp(G, TS_C2, -1, 1.0 / 1.0e3);
        G[TS_ROWB2][TS_ROWB2] += 1.0;   /* keep the row well-conditioned */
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
    ts_invert(A, s->Ainv);

    s->np = s->p.tone_stage ? TS_NP : 3;

    /* Build the two index sets. Done here, once per refactor, not per sample. */
    {
        int rmark[TSN] = {0}, omark[TSN] = {0};
        for (int k = 0; k < s->ncnz; k++) {
            rmark[s->cnz[k].r] = 1;              /* w lives on capacitor rows */
            omark[s->cnz[k].r] = 1;              /* ...and w is updated there */
            omark[s->cnz[k].c] = 1;              /* x is read there next time */
        }
        rmark[TS_ROWV] = 1;                      /* the input source          */
        for (int r = 0; r < TS_NP; r++) {        /* nodes p is taken from     */
            if (ts_pv_a[r] >= 0) omark[ts_pv_a[r]] = 1;
            if (ts_pv_b[r] >= 0) omark[ts_pv_b[r]] = 1;
        }
        omark[TS_OUT2] = 1;                      /* both possible outputs     */
        omark[TS_O2]   = 1;
        s->nrnz = s->nonz = 0;
        for (int r = 0; r < TSN; r++) {
            if (rmark[r]) s->rnz[s->nrnz++] = r;
            if (omark[r]) s->onz[s->nonz++] = r;
        }
    }

    /* K = -Nv A^-1 Nc', built from the port tables rather than expanded by
       hand. With 3 ports the expansion was readable; with 5 it would be 25
       terms and every sign an opportunity. M[-1][*] and M[*][-1] read as
       zero, which is what makes a grounded terminal drop out.

       Verified identical to the previous hand-written version for ports
       0..2: e.g. r=1,c=1 gives -(0 - M[in][c] - 0 + M[n][c]) = +col_c[1],
       which is the sign flip the old comment noted for the -c injection. */
    const double (*M)[TSN] = (const double (*)[TSN])s->Ainv;
    for (int r = 0; r < TS_NP; r++) {
        const int va = ts_pv_a[r], vb = ts_pv_b[r];
        for (int c = 0; c < TS_NP; c++) {
            const int ia = ts_pi_a[c], ib = ts_pi_b[c];
            double t = 0.0;
            if (va >= 0 && ia >= 0) t += M[va][ia];
            if (va >= 0 && ib >= 0) t -= M[va][ib];
            if (vb >= 0 && ia >= 0) t -= M[vb][ia];
            if (vb >= 0 && ib >= 0) t += M[vb][ib];
            s->K[r][c] = -t;
        }
    }
}

static void ts_reset(TSStage* s)
{
    memset(s->x, 0, sizeof s->x);
    memset(s->w, 0, sizeof s->w);
    memset(s->v, 0, sizeof s->v);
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
    CLMP(dis,  1.0e-15, 1.0e-4); CLMP(dn,   0.5,   5.0);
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
/* One op-amp's two ports: input stage (which IS the slew limit) and the soft
   rail clamp on its compensation node. Shared by IC1a and IC1b so there is
   one description of a JRC4558 rather than two that can drift apart. */
static inline void ts_opamp_ports(double ilim, double vrail, double vin,
                                  double vc, double* i_in, double* d_in,
                                  double* i_cl, double* d_cl)
{
    const double th = tanh(OP_GM * vin / ilim);
    *i_in = ilim * th;
    *d_in = OP_GM * (1.0 - th * th);

    double ap = ( vc - vrail) / OP_VCLAMP;
    double an = (-vc - vrail) / OP_VCLAMP;
    if (ap > TS_EXPMAX) ap = TS_EXPMAX;
    if (an > TS_EXPMAX) an = TS_EXPMAX;
    const double ep = exp(ap), en = exp(an);
    *i_cl = OP_ICLAMP * (ep - en);
    *d_cl = (OP_ICLAMP / OP_VCLAMP) * (ep + en);
}

/* Dense LU with partial pivoting, same as the power stage uses. Cramer's rule
   served the 3-port version; at five ports it is neither shorter nor better
   conditioned, and hand-expanding 25 cofactors is a bug waiting to happen. */
static int ts_lu(double A[TS_NP][TS_NP], double b[TS_NP], int n)
{
    for (int c = 0; c < n; c++) {
        int piv = c;
        for (int r = c + 1; r < n; r++)
            if (fabs(A[r][c]) > fabs(A[piv][c])) piv = r;
        if (fabs(A[piv][c]) < 1e-30) return 0;
        if (piv != c) {
            for (int j = 0; j < n; j++) {
                const double t = A[c][j]; A[c][j] = A[piv][j]; A[piv][j] = t;
            }
            const double t = b[c]; b[c] = b[piv]; b[piv] = t;
        }
        const double inv = 1.0 / A[c][c];
        for (int r = c + 1; r < n; r++) {
            const double f = A[r][c] * inv;
            if (f == 0.0) continue;
            for (int j = c; j < n; j++) A[r][j] -= f * A[c][j];
            b[r] -= f * b[c];
        }
    }
    for (int r = n - 1; r >= 0; r--) {
        double acc = b[r];
        for (int j = r + 1; j < n; j++) acc -= A[r][j] * b[j];
        b[r] = acc / A[r][r];
    }
    return 1;
}

static inline void ts_devices(const TSStage* s, const double v[TS_NP],
                              double i[TS_NP], double di[TS_NP][TS_NP])
{
    for (int m = 0; m < TS_NP; m++)
        for (int c = 0; c < TS_NP; c++) di[m][c] = 0.0;

    /* IC1b first: it is unconditional and independent of the diode/nullor
       branching below, which uses goto and early returns. */
    if (s->p.tone_stage) {
        ts_opamp_ports(s->ilim, s->p.vrail2, v[3], v[4],
                       &i[3], &di[3][3], &i[4], &di[4][4]);
    } else {
        i[3] = i[4] = 0.0;
    }

    /* 0 — antiparallel diode pair.
       Lifting them is an open circuit, so the branch carries no current and
       contributes nothing to the Jacobian. Modelling the lift by shrinking Is
       instead would leave an exponential with an enormous derivative in the
       matrix for no physical reason. With the diodes gone the feedback loop no
       longer clamps, so the op-amp itself finally reaches its rails -- which
       is the whole point of the mod. */
    if (!s->p.diodes) {
        i[0] = 0.0; di[0][0] = 0.0;
    } else {
        double a = v[0] / s->vth;
        if (a >  TS_EXPMAX) a =  TS_EXPMAX;
        if (a < -TS_EXPMAX) a = -TS_EXPMAX;
        const double e = exp(a), ei = 1.0 / e;
        i[0]     = s->p.dis * (e - ei);
        di[0][0] = (s->p.dis / s->vth) * (e + ei);
    }

    if (!s->real) {          /* nullor: no input stage, no rails */
        i[1] = i[2] = 0.0;
        return;
    }

    /* 1 — input stage, current limited: this IS the slew rate
       2 — soft rail clamp on the compensation node */
    ts_opamp_ports(s->ilim, s->p.vrail, v[1], v[2],
                   &i[1], &di[1][1], &i[2], &di[2][2]);
}

static inline double ts_step(TSStage* s, double u)
{
    double rhs[TSN], t[TSN];

    /* The COLUMN loop below is deliberately dense. Iterating only the
       non-zero columns was tried and measured slower: it turns a contiguous
       dot product the compiler vectorises with AVX2/FMA into a gather, and
       54 gathered multiply-adds lose to 64 vectorised ones. Structural
       counts said the sparse version did 81 operations against the old 80 --
       i.e. no saving at all -- while giving up the vectorisation. The ROW
       loop stays sparse: that indirection is paid once per row, not per
       multiply, and it genuinely removes rows nothing reads.

       rhs must therefore be fully zeroed, since the dense loop reads every
       column. Twelve stores is far cheaper than losing the vector path. */
    memset(rhs, 0, sizeof rhs);
    for (int k = 0; k < s->nrnz; k++) rhs[s->rnz[k]] = s->w[s->rnz[k]];
    for (int k = 0; k < s->ncnz; k++)
        rhs[s->cnz[k].r] += s->cnz[k].v * s->x[s->cnz[k].c];
    rhs[TS_ROWV] += u;

    for (int a = 0; a < s->nonz; a++) {
        const int r = s->onz[a];
        double acc = 0.0;
        for (int c = 0; c < TSN; c++) acc += s->Ainv[r][c] * rhs[c];
        t[r] = acc;
    }
    /* p = Nv A^-1 b, one entry per port, from the same tables that build K */
    double p[TS_NP];
    for (int r = 0; r < s->np; r++) {
        const int va = ts_pv_a[r], vb = ts_pv_b[r];
        p[r] = (va >= 0 ? t[va] : 0.0) - (vb >= 0 ? t[vb] : 0.0);
    }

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
    double v[TS_NP];
    for (int r = 0; r < s->np; r++) {
        double d = s->v[r] - s->v2[r];
        if (d >  TS_VSTEP) d =  TS_VSTEP;
        if (d < -TS_VSTEP) d = -TS_VSTEP;
        v[r] = s->v[r] + d;
    }
    memcpy(s->v2, s->v, sizeof s->v2);
    double i[TS_NP], di[TS_NP][TS_NP];
    int it;
    for (it = 0; it < TS_MAXIT; it++) {
        ts_devices(s, v, i, di);

        double F[TS_NP], J[TS_NP][TS_NP], worst = 0.0;
        for (int r = 0; r < s->np; r++) {
            double f = v[r] - p[r];
            for (int c = 0; c < s->np; c++) f -= s->K[r][c] * i[c];
            F[r] = f;
            if (fabs(f) > worst) worst = fabs(f);
            for (int c = 0; c < s->np; c++) {
                double kd = 0.0;
                for (int m = 0; m < s->np; m++) kd += s->K[r][m] * di[m][c];
                J[r][c] = (r == c ? 1.0 : 0.0) - kd;
            }
        }
        if (worst < TS_TOL) break;

        double dv[TS_NP];
        for (int r = 0; r < s->np; r++) dv[r] = -F[r];
        if (!ts_lu(J, dv, s->np)) break;

        double big = 0.0;
        for (int r = 0; r < s->np; r++) if (fabs(dv[r]) > big) big = fabs(dv[r]);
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
        double vt[TS_NP], it2[TS_NP], dt2[TS_NP][TS_NP];
        for (int b = 0; big > TS_VSTEP && b < TS_BACKTRACK; b++) {
            for (int r = 0; r < s->np; r++) vt[r] = v[r] + dv[r] * sc;
            ts_devices(s, vt, it2, dt2);
            double w2 = 0.0;
            for (int r = 0; r < s->np; r++) {
                double f2 = vt[r] - p[r];
                for (int c = 0; c < s->np; c++) f2 -= s->K[r][c] * it2[c];
                if (fabs(f2) > w2) w2 = fabs(f2);
            }
            if (w2 < worst || b == TS_BACKTRACK - 1) break;
            sc *= 0.5;
        }

        for (int r = 0; r < s->np; r++) v[r] += dv[r] * sc;
    }
    if (it >= TS_MAXIT) { s->nonconv++; ts_devices(s, v, i, di); }

    /* A diverged solve must never be written back: the warm start would
       carry the damage into every following sample. Falling back to the last
       good port voltages is a far smaller error than a blown-up state. */
    int ok = 1;
    for (int r = 0; r < s->np; r++) if (!isfinite(v[r])) ok = 0;
    if (!ok) {
        s->nonconv++;
        memcpy(v, s->v, sizeof v);
        ts_devices(s, v, i, di);
    } else {
        memcpy(s->v, v, sizeof v);
    }

    /* x = A^-1 (rhs - Nc' i), summed over the ports using the same injection
       table that built K. For ports 0..2 this expands to exactly the old
       hand-written form: +i0 at out, -i0 at n, and (i2 - i1) at c. */
    double xn[TSN];
    for (int a = 0; a < s->nonz; a++) {
        const int r = s->onz[a];
        double acc = t[r];
        for (int c = 0; c < s->np; c++) {
            if (i[c] == 0.0) continue;   /* lifted diodes */
            const int ia = ts_pi_a[c], ib = ts_pi_b[c];
            double g = 0.0;
            if (ia >= 0) g += s->Ainv[r][ia];
            if (ib >= 0) g -= s->Ainv[r][ib];
            acc -= g * i[c];
        }
        xn[r] = acc;
    }

    /* w is non-zero only on capacitor rows, which are all in rnz. */
    for (int k = 0; k < s->nrnz; k++) s->w[s->rnz[k]] = -s->w[s->rnz[k]];
    for (int k = 0; k < s->ncnz; k++)
        s->w[s->cnz[k].r] += s->cnz[k].v * (xn[s->cnz[k].c] - s->x[s->cnz[k].c]);
    /* x is only ever read at cnz columns, all of which are in onz. */
    for (int a = 0; a < s->nonz; a++) s->x[s->onz[a]] = xn[s->onz[a]];

    return s->p.tone_stage ? xn[TS_O2] : xn[TS_OUT2];
}

#endif /* OTR_TS_H */
