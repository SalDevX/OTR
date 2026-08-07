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

#define TSN      8
#define TS_IN    0
#define TS_NINV  1
#define TS_OUT   2
#define TS_A     3
#define TS_C     4
#define TS_OUT2  5      /* after the post-clipper roll-off */
#define TS_ROWV  6
#define TS_ROWB  7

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
#define OP_VRAIL  3.5           /* usable swing on 9 V           */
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
    double gbw, slew, vrail;               /* op-amp, user units  */
} TSParts;

static void ts_parts_default(TSParts* q)
{
    q->rf = TS_RF;  q->rdrv = TS_RDRV; q->r4 = TS_R4; q->c3 = TS_C3;
    q->c4 = TS_C4;  q->r8 = TS_R8;     q->c5 = TS_C5;
    q->dis = TS_IS; q->dn = TS_NEM;
    q->gbw = OP_GM / (2.0 * 3.14159265358979 * OP_CC);  /* 3 MHz     */
    q->slew = OP_ILIM / OP_CC * 1e-6;                   /* 1 V/us    */
    q->vrail = OP_VRAIL;
}

#define TS_MAXIT 64
#define TS_TOL   1e-10
#define TS_VSTEP 0.10
#define TS_BACKTRACK 6      /* halvings before the step is taken anyway */
#define TS_EXPMAX 30.0      /* e^30 is already 1e13; beyond this the
                               currents are unphysical and serve only to
                               destabilise the solve */

typedef struct {
    double Ainv[TSN][TSN];
    double twoC[TSN][TSN];
    double x[TSN], w[TSN];
    double K[3][3];
    double v[3];               /* warm start: diode, gm, rail */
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

    for (int i = 0; i < TSN; i++)
        for (int j = 0; j < TSN; j++) {
            s->twoC[i][j] = 2.0 * s->fs * Cm[i][j];
            A[i][j] = G[i][j] + s->twoC[i][j];
        }
    ts_invert(A, s->Ainv);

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
static inline void ts_devices(const TSStage* s, const double v[3],
                              double i[3], double di[3][3])
{
    for (int m = 0; m < 3; m++)
        for (int c = 0; c < 3; c++) di[m][c] = 0.0;

    /* 0 — antiparallel diode pair */
    double a = v[0] / s->vth;
    if (a >  TS_EXPMAX) a =  TS_EXPMAX;
    if (a < -TS_EXPMAX) a = -TS_EXPMAX;
    const double e = exp(a), ei = 1.0 / e;
    i[0]     = s->p.dis * (e - ei);
    di[0][0] = (s->p.dis / s->vth) * (e + ei);

    if (!s->real) {          /* nullor: no input stage, no rails */
        i[1] = i[2] = 0.0;
        return;
    }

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

static inline double ts_step(TSStage* s, double u)
{
    double rhs[TSN], t[TSN];

    for (int r = 0; r < TSN; r++) {
        double acc = s->w[r];
        for (int c = 0; c < TSN; c++) acc += s->twoC[r][c] * s->x[c];
        rhs[r] = acc;
    }
    rhs[TS_ROWV] += u;

    for (int r = 0; r < TSN; r++) {
        double acc = 0.0;
        for (int c = 0; c < TSN; c++) acc += s->Ainv[r][c] * rhs[c];
        t[r] = acc;
    }
    const double p[3] = { t[TS_OUT] - t[TS_NINV],
                          t[TS_IN]  - t[TS_NINV],
                          t[TS_C] };

    double v[3] = { s->v[0], s->v[1], s->v[2] };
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

    for (int r = 0; r < TSN; r++) {
        double acc = -s->w[r];
        for (int c = 0; c < TSN; c++) acc += s->twoC[r][c] * (xn[c] - s->x[c]);
        s->w[r] = acc;
    }
    memcpy(s->x, xn, sizeof xn);

    return xn[TS_OUT2];
}

#endif /* OTR_TS_H */
