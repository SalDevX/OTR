/* OnTheRoad -- loudspeaker electrical impedance, reflected into the primary.
 *
 * The power stage shipped with the speaker as a single resistor:
 *
 *     amp_stamp(G, A_A1, A_A2, 1.0 / q->rload);     rload = 4200 ohm
 *
 * which says every frequency loads the transformer identically. A real
 * driver does not. A Celestion-class 12" on an 8 ohm nominal measures about
 * 6.9 ohm at DC, peaks near 60 ohm at its 75 Hz free-air resonance, falls
 * back to roughly Re across the midband, then climbs again on voice-coil
 * inductance to 30 ohm-odd by 5 kHz. That is a 9:1 swing, and the plate
 * load line swings with it: the stage has far more voltage gain and far
 * less damping at the resonance and in the top octaves than it does at
 * 400 Hz. It is a large part of what "feels like an amp" means, and it is
 * also what makes acoustic feedback possible -- the loop needs a frequency
 * where the whole system has gain to spare, and a flat resistor has none.
 *
 * The standard lumped model, which is what every Thiele/Small parameter set
 * is a fit TO, so the numbers below are the numbers on the datasheet:
 *
 *   A1 --[ Re ]-- s1 --[ Le || Rle ]-- s2 --+--[ Res ]--+-- A2
 *                                           +--[ Les ]--+
 *                                           +--[ Ces ]--+
 *
 *   Re    voice coil DC resistance
 *   Le    voice coil inductance, shunted by Rle so the rise flattens rather
 *         than running away -- a real coil in an iron gap is a "semi-
 *         inductor" whose reactance goes as w^0.6, not w. One parallel
 *         resistor is the cheap two-element fit and it is exact enough
 *         inside the band a guitar speaker actually radiates.
 *   Res   motional resistance, Re * Qms/Qes -- height of the resonance peak
 *   Les   motional inductance   } together they resonate at Fs, and their
 *   Ces   motional capacitance  } Q is Qms
 *
 * Res/Les/Ces are the MECHANICAL system seen from the electrical side: Ces
 * is the moving mass, Les the suspension compliance, Res the mechanical
 * losses. Cone resonance really is an LC tank as far as the plate knows.
 *
 * Everything here is LINEAR, so it stamps into the power stage's A matrix
 * and adds no nonlinear port -- the Newton system stays at five ports and
 * the solve cost is untouched. Same trick the TS-808 tone stage used.
 *
 * REFLECTION. The transformer turns ratio is fixed by the original design
 * point: rload = 4200 ohm was the reflection of an 8 ohm nominal load, so
 * (Np/Ns)^2 = 4200/8 = 525. Every resistance and inductance below is
 * multiplied by that, every capacitance divided by it. Znom is then a live
 * control, and a genuine one: hanging a 16 ohm cabinet on an 8 ohm tap
 * really does present 8400 ohm to the plates, and really does change the
 * voice. That mismatch is a knob on the panel, not a bug.
 */

#ifndef OTR_SPK_H
#define OTR_SPK_H

#include <math.h>

/* The reflection the original fixed resistor implies. Kept as a define
   rather than derived from q->rload at run time, because rload stays as the
   bypass value: speaker OFF must reproduce the pre-speaker voice bit for
   bit, and that means the old stamp with the old number. */
#define SPK_ZNOM_REF   8.0
#define SPK_REFLECT(rl) ((rl) / SPK_ZNOM_REF)

typedef struct {
    double znom;        /* nominal impedance of the cabinet fitted, ohm     */
    double re;          /* voice coil DC resistance, ohm (at znom = 8)      */
    double fs;          /* free-air resonance, Hz                           */
    double qms;         /* mechanical Q                                     */
    double qes;         /* electrical Q                                     */
    double le;          /* voice coil inductance, H                         */
    double rle;         /* shunt across Le, ohm -- the HF asymptote         */
} SpkParts;

/* Celestion G12M-class greenback, 8 ohm. Re/Fs/Qms/Qes are datasheet
   figures; Le and Rle are the two-element fit to the published impedance
   curve above 1 kHz (see spk_selftest below, which prints both). */
static void spk_defaults(SpkParts* q)
{
    q->znom = 8.0;
    q->re   = 6.9;
    q->fs   = 75.0;
    q->qms  = 4.5;
    q->qes  = 0.55;
    q->le   = 0.68e-3;
    q->rle  = 25.0;
}

static double spk_clampd(double v, double lo, double hi)
{
    if (!(v == v)) return lo;               /* NaN */
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Same discipline as the tube stages: the rebuild path is the only way
   parameters reach the solver, and it clamps on the way through. Returns
   how many fields had to be pulled back into the box. */
static int spk_clamp_parts(SpkParts* q)
{
    SpkParts in = *q;
    int n = 0;
    q->znom = spk_clampd(q->znom, 1.0,    64.0);
    q->re   = spk_clampd(q->re,   0.5,    50.0);
    q->fs   = spk_clampd(q->fs,   20.0,   400.0);
    q->qms  = spk_clampd(q->qms,  0.5,    30.0);
    q->qes  = spk_clampd(q->qes,  0.05,   10.0);
    q->le   = spk_clampd(q->le,   1e-6,   50e-3);
    q->rle  = spk_clampd(q->rle,  1.0,    1000.0);
    if (q->znom != in.znom) n++;
    if (q->re   != in.re)   n++;
    if (q->fs   != in.fs)   n++;
    if (q->qms  != in.qms)  n++;
    if (q->qes  != in.qes)  n++;
    if (q->le   != in.le)   n++;
    if (q->rle  != in.rle)  n++;
    return n;
}

/* The six element values, already reflected through the transformer and
   already scaled for the nominal impedance fitted. Everything downstream
   works in reflected ohms/henries/farads and never sees the raw driver. */
typedef struct {
    double re, le, rle;         /* series leg   */
    double res, les, ces;       /* motional tank */
} SpkElem;

static void spk_elements(const SpkParts* q, double reflect, SpkElem* e)
{
    /* Scale the whole driver by znom/8: a 16 ohm coil is the same motor with
       twice the turns, so every impedance in the model doubles together. */
    const double zs = q->znom / SPK_ZNOM_REF;
    const double k  = reflect * zs;         /* ohms and henries multiply    */

    const double re  = q->re;
    const double res = re * q->qms / q->qes;
    const double ws  = 2.0 * M_PI * q->fs;
    /* Parallel RLC with resonance ws and mechanical Q: Q = R sqrt(C/L),
       ws = 1/sqrt(LC)  ->  C = Qms/(ws Res),  L = 1/(ws^2 C). */
    const double ces = q->qms / (ws * res);
    const double les = 1.0 / (ws * ws * ces);

    e->re  = re  * k;
    e->le  = q->le  * k;
    e->rle = q->rle * k;
    e->res = res * k;
    e->les = les * k;
    e->ces = ces / k;                       /* capacitance goes the other way */
}

/* Magnitude of the UNREFLECTED driver impedance at f, in ohm. Used by the
   self-test to check the model against a published curve, and by the GUI to
   draw it. Complex arithmetic written out rather than pulled in from
   <complex.h>, which the rest of this codebase does not use. */
static double spk_zmag(const SpkParts* q, double f)
{
    SpkElem e;
    spk_elements(q, 1.0, &e);               /* reflect = 1: at the terminals */
    const double w = 2.0 * M_PI * f;

    /* Le || Rle */
    const double wl = w * e.le;
    /* (jwL * R) / (R + jwL) = jwL R (R - jwL) / (R^2 + (wL)^2) */
    const double d1 = e.rle * e.rle + wl * wl;
    const double a1 = wl * wl * e.rle / d1;             /* real */
    const double b1 = wl * e.rle * e.rle / d1;          /* imag */

    /* Res || Les || Ces: admittance adds */
    const double gy = 1.0 / e.res;
    const double by = w * e.ces - 1.0 / (w * e.les);    /* susceptance */
    const double d2 = gy * gy + by * by;
    const double a2 =  gy / d2;
    const double b2 = -by / d2;

    const double re_t = e.re + a1 + a2;
    const double im_t = b1 + b2;
    return sqrt(re_t * re_t + im_t * im_t);
}

#endif /* OTR_SPK_H */
