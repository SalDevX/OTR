/* OnTheRoad -- the bass booster, at the very end of the chain.
 *
 * WHAT IT IS FOR. The Tube Screamer is a bass-cut pedal by design: C3 into
 * the inverting leg puts a high-pass at the front of the clipper, so the
 * drive it adds arrives with the bottom already gone. Through a 1x12 that
 * reads as thin. The usual fix on a session is a low shelf after the amp,
 * and that is exactly what this is -- it does not go into the pedal, it goes
 * after the cabinet, because that is where the body is missing.
 *
 * WHAT IT IS. A low shelf, then a soft saturator. Two blocks and no more:
 *
 *   1. A second-order low shelf, the Bristow-Johnson cookbook form with the
 *      shelf-slope parameter S. S below 1 makes the transition GENTLER than
 *      a Butterworth, which is what keeps a boost this size from sounding
 *      like a bump: at S = 0.3 the shelf is still handing back +2 dB at
 *      400 Hz and +0.7 dB at 800, so it lifts the whole bottom of the amp
 *      rather than a band of it.
 *
 *   2. The rational soft clip y = (1+k)x / (1+k|x|). Odd, memoryless, and
 *      exactly unity at |x| = 1 for any k, so the shaper cannot run away
 *      however hard the shelf pushes it. What it does at k = 0.31 is mostly
 *      COMPRESSION -- 0.3 dB at a tenth of full scale, 1.3 dB at half -- and
 *      that is the point of it here: it stops the boosted bottom from
 *      swamping the transient it was meant to support.
 *
 * NOTE THAT IT ALSO LIFTS THE LEVEL. The shaper's small-signal gain is
 * (1+k), i.e. +2.4 dB at the default, and that gain is NOT normalised away.
 * It is part of what the stage does when it is switched on, and taking it
 * out would leave the switch sounding like a tone control rather than a
 * booster. Everything the stage adds is on one switch, so the comparison a
 * player makes is in/out, not level-matched.
 *
 * TUNING. The defaults reproduce a setting the user had been running as a
 * separate plug-in after this one, which is where the whole idea came from:
 * 125 Hz, S = 0.3, a shelf reaching +10.68 dB, and 24% drive. Its own
 * "Boost" control was the gain AT THE CORNER, half the plateau in dB, so
 * +5.34 dB there is the +10.68 here -- the two numbers describe the same
 * curve and it is worth knowing which one you are reading.
 *
 * OVERSAMPLED 2x, and that decision is measured rather than assumed. The
 * shaper is gentle and the shelf ahead of it boosts only the bottom, so on
 * bass content 1x is already clean -- worst alias line, full-scale sine:
 *
 *      80 Hz   -108 dB        1.2 kHz    -79 dB
 *     220 Hz   -110 dB          3 kHz    -57 dB
 *                                6 kHz    -41 dB
 *
 * The top of that is over the line this bundle already drew: the triode was
 * moved off 1x for measuring -39.8 dB, which was reported as paper cracking.
 * Normally the cabinet's HF cliff sits directly in front of this stage and
 * no full-scale 6 kHz ever arrives -- but CABINET is a switch, and with it
 * off the power stage's full band lands here unfiltered. So the shaper runs
 * at 2x through the same polyphase kernel the triode uses. Measured again
 * with it in place:
 *
 *      80 Hz   -108 dB        1.2 kHz   -107 dB
 *     220 Hz   -110 dB          3 kHz    -86 dB
 *                                6 kHz    -67 dB
 *
 * -67 dB at the top is where the triode's own table puts 4x, which is the
 * figure this bundle already calls clean under everything.
 *
 * Only the SHAPER is oversampled. The shelf is linear and cannot alias, so
 * it stays at the base rate where it costs one biquad.
 *
 * COST. 160 multiply-adds a sample for the two FIRs, against the cabinet's
 * 1024-tap convolution in the same loop -- and none of it at all when the
 * switch is off, which is the state the stage ships in.
 *
 * LICENCE NOTE. The shelf is the public-domain Audio EQ Cookbook and the
 * shaper the published Tarrabia/de Jong rational curve. Neither is taken
 * from the GPL plug-in that prompted this, which would have been
 * incompatible with this bundle's ISC licence.
 */
#ifndef OTR_BASS_H
#define OTR_BASS_H

#include <math.h>
#include <string.h>

#include "fir.h"      /* otr_fir2: the 2x kernel, shared with the triode */

typedef struct {
    double f0;        /* shelf corner, Hz -- the MIDPOINT of the transition */
    double gain_db;   /* PLATEAU gain at DC, dB. Not the gain at f0.        */
    double slope;     /* cookbook S. 1.0 is as steep as it goes without     */
                      /* ripple; below that the shelf spreads out.          */
    double drive;     /* 0 .. <1. k = drive/(1-drive); 0 is a straight wire */
} BassParts;

typedef struct {
    double b0, b1, b2, a1, a2;
    double z1, z2;            /* transposed direct form II */
    double k, k1;             /* shaper: k, and 1+k        */
    int    shaping;           /* k > 0, hoisted out of the inner loop */

    /* 2x oversampling around the shaper only */
    double up[OTR_PH2];
    double dn[OTR_NTAP2];
    int    up_pos, dn_pos;
} Bass;

/* The setting this was built to reproduce. */
static void bass_defaults(BassParts* q)
{
    q->f0      = 125.05;
    q->gain_db = 10.68;       /* +5.34 dB at f0 */
    q->slope   = 0.30;
    q->drive   = 0.2385;      /* k = 0.3132, +2.4 dB small-signal */
}

/* Zero ENERGY, not zero volts: the shelf's state and both FIR histories go
   together, or switching the stage in leaves a step behind. */
static void bass_reset(Bass* s)
{
    s->z1 = s->z2 = 0.0;
    memset(s->up, 0, sizeof s->up);
    memset(s->dn, 0, sizeof s->dn);
    s->up_pos = s->dn_pos = 0;
}

static void bass_set(Bass* s, const BassParts* q, double fs)
{
    double f0 = q->f0, S = q->slope, d = q->drive;
    if (!(fs > 0.0)) fs = 48000.0;
    /* The shelf is only meaningful below Nyquist, and S = 0 divides by zero
       in the cookbook's alpha. Clamp rather than trust the caller: these
       arrive from ports. */
    if (f0 < 10.0)         f0 = 10.0;
    if (f0 > 0.45 * fs)    f0 = 0.45 * fs;
    if (S  < 0.05)         S  = 0.05;
    if (S  > 2.0)          S  = 2.0;
    if (d  < 0.0)          d  = 0.0;
    if (d  > 0.95)         d  = 0.95;

    /* A is the cookbook's: the square root of the plateau's amplitude, so
       that the shelf reaches gain_db at DC and half of it in dB at f0. */
    const double A  = pow(10.0, q->gain_db / 40.0);
    const double w  = 2.0 * M_PI * f0 / fs;
    const double sn = sin(w), cs = cos(w);
    const double alpha = sn / 2.0 * sqrt((A + 1.0 / A) * (1.0 / S - 1.0) + 2.0);
    const double tsa   = 2.0 * sqrt(A) * alpha;

    const double a0 =        (A + 1.0) + (A - 1.0) * cs + tsa;
    s->b0 =    A * ((A + 1.0) - (A - 1.0) * cs + tsa)  / a0;
    s->b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cs)     / a0;
    s->b2 =    A * ((A + 1.0) - (A - 1.0) * cs - tsa)  / a0;
    s->a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cs)        / a0;
    s->a2 =        ((A + 1.0) + (A - 1.0) * cs - tsa)  / a0;

    s->k       = d / (1.0 - d);
    s->k1      = 1.0 + s->k;
    s->shaping = (s->k > 1e-9);
}

static void bass_init(Bass* s, double fs)
{
    BassParts q;
    memset(s, 0, sizeof *s);
    bass_defaults(&q);
    bass_set(s, &q, fs);
    bass_reset(s);
}

static inline double bass_shape(const Bass* s, double v)
{
    return s->k1 * v / (1.0 + s->k * fabs(v));
}

static inline float bass_step(Bass* s, float x)
{
    /* Shelf first, at the base rate: the shaper is meant to be working on
       the boosted bottom, which is the whole reason it is here rather than
       in front of the pedal. */
    const double in = (double)x;
    double y = s->b0 * in + s->z1;
    s->z1 = s->b1 * in - s->a1 * y + s->z2;
    s->z2 = s->b2 * in - s->a2 * y;

    if (!s->shaping) return (float)y;

    /* Up 2x, shape each phase, back down. Same shape as the triode's block
       in wavelab.c, and the same kernel. */
    s->up[s->up_pos] = y;
    if (++s->up_pos == OTR_PH2) s->up_pos = 0;

    for (int ph = 0; ph < OTR_OS2; ++ph) {
        double acc = 0.0;
        int idx = s->up_pos;
        for (int k = 0; k < OTR_PH2; ++k) {
            idx = (idx == 0) ? OTR_PH2 - 1 : idx - 1;
            acc += otr_fir2[k * OTR_OS2 + ph] * s->up[idx];
        }
        s->dn[s->dn_pos] = bass_shape(s, acc * OTR_OS2);
        if (++s->dn_pos == OTR_NTAP2) s->dn_pos = 0;
    }

    double acc = 0.0;
    int idx = s->dn_pos;
    for (int k = 0; k < OTR_NTAP2; ++k) {
        idx = (idx == 0) ? OTR_NTAP2 - 1 : idx - 1;
        acc += otr_fir2[k] * s->dn[idx];
    }
    return (float)acc;
}

#endif /* OTR_BASS_H */
