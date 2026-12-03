/* OnTheRoad -- cabinet, microphone and room, synthesised rather than sampled.
 *
 * WHY NOT A SAMPLED IR SET. Mic position is the control that matters on a
 * real session -- an inch across the cone is a bigger change than swapping
 * the mic -- and a sampled library can only give it to you in the handful of
 * places somebody stood a microphone. Continuous position needs a model. So
 * the response here is assembled from the physics, on a frequency grid, and
 * converted to a minimum-phase FIR whenever a control moves:
 *
 *   driver LF alignment  x  baffle step  x  cone breakup  x  HF cliff
 *     x  piston directivity off the cone axis
 *     x  the cabinet's other drivers (2x12, 4x12), summed by path length
 *     x  proximity boost and 1/r level
 *     x  microphone response and its own polar rolloff
 *     +  discrete early reflections for the room
 *
 * Every one of those is a closed-form magnitude, so the whole curve is a
 * product of terms and the parameters mean what they say. Nothing is fitted
 * to a measurement of one particular cabinet, which is also the honest
 * limitation: this is a plausible 12" guitar cabinet, not a cloned one.
 *
 * MINIMUM PHASE. A real cabinet measurement is very nearly minimum phase
 * once the bulk propagation delay is removed, so building the phase from the
 * magnitude by the real-cepstrum fold costs nothing in realism and gives an
 * IR with all its energy at the front -- which is what keeps it short enough
 * to convolve directly. The propagation delay is deliberately NOT restored
 * for the direct sound (it is inaudible on its own and would waste taps),
 * but the reflections carry their true delay relative to it, because that
 * difference is the entire perceptual content of "room".
 *
 * COST. One 1024-tap dot product a sample, ~1% of the current per-sample
 * budget. The FFT work happens only when a control moves, and the result is
 * faded into the live coefficients over a few blocks so nothing clicks.
 */

#ifndef OTR_CAB_H
#define OTR_CAB_H

#include <math.h>
#include <string.h>

#define CAB_NTAP  1024              /* 21.3 ms at 48k                      */
#define CAB_NFFT  4096              /* 4x the IR, so the cepstrum does not
                                       time-alias back onto itself          */
#define CAB_HIST  (2 * CAB_NTAP)    /* written twice, so the read is linear */

/* The room tail's delays are SECONDS, not samples: CAB_CD / CAB_AD below
   are the reference room at 48 kHz and are scaled by fs/48000 and by the
   room size. Until 2026-12-04 they were used as raw sample counts, so at
   96 kHz every delay was half as long -- a room half the size, with its
   echoes twice as dense -- while the decay time stayed put. Buffers are
   sized for the largest room at 192 kHz; above that the room is capped. */
#define CAB_SIZE_MIN  0.4
#define CAB_SIZE_MAX  2.5
#define CAB_REF_FS    48000.0
#define CAB_FS_MAX    192000.0
#define CAB_CMAX  14848             /* 1481 x 2.5 x 4, rounded up           */
#define CAB_AMAX  6016              /*  601 x 2.5 x 4                       */

/* ---- parameters ---------------------------------------------------- */

typedef struct {
    int    cab;      /* 0 = 1x12 open back, 1 = 2x12 open, 2 = 4x12 closed */
    int    mic;      /* 0 = dynamic, 1 = ribbon, 2 = condenser             */
    double dist;     /* mic distance from the baffle, m                    */
    double axis;     /* lateral offset from the cone centre, m             */
    double angle;    /* mic tilt off its own axis, degrees                 */
    double room;     /* early reflection level, 0..1                       */
    double lowcut;   /* Hz, post high-pass                                 */
    double highcut;  /* Hz, post low-pass                                  */
    double fs_drv;   /* driver free-air resonance, from spk.h              */
    /* Second microphone. Multi-mic mixes are what commercial IR packs
       actually are, and their upper-mid scoop is not EQ -- it is path-length
       combing between capsules at different distances. Measured against the
       Origin Effects library, one mic on axis sits 4-7 dB hotter than every
       one of their mixes from 600 Hz to 4 kHz, and that flatness is what
       reads as honky next to them. blend 0 is exactly one mic. */
    double bdist, baxis;    /* mic B position                                */
    double bblend;          /* 0 = A only, 1 = B only                        */
    double width;           /* 0 = both channels the blend, 1 = A|B split    */
    double predelay;        /* seconds before the room arrives               */
    double makeup;          /* linear gain on the cabinet's output           */
    double wood;            /* panel resonance amount, 0..1                  */
    /* How big the room is, as a multiple of the reference room (1). Scales
       the reflections' extra paths, the tail's delays and its decay time
       together -- a room twice the size has its walls twice as far away
       and, by Sabine, about twice the reverberation time. Room (above) is
       only how MUCH of it reaches the mic. */
    double size;
    int    bmic;            /* B's capsule; often not the same as A's        */
} CabParts;

static void cab_defaults(CabParts* q)
{
    q->cab = 1; q->mic = 2;
    q->dist = 0.025; q->axis = 0.0; q->angle = 0.0;
    q->room = 0.15;
    q->lowcut = 70.0; q->highcut = 18000.0;
    q->fs_drv = 75.0;
    q->bdist = 0.15; q->baxis = 0.0; q->bblend = 0.25; q->bmic = 0;
    q->predelay = 0.0; q->makeup = 1.0; q->wood = 0.35; q->width = 0.6;
    q->size = 1.0;
}

static double cab_clampd(double v, double lo, double hi)
{
    if (!(v == v)) return lo;
    return v < lo ? lo : (v > hi ? hi : v);
}

static int cab_clamp_parts(CabParts* q)
{
    CabParts in = *q;
    int n = 0;
    if (q->cab < 0) q->cab = 0;
    if (q->cab > 2) q->cab = 2;
    if (q->mic < 0) q->mic = 0;
    if (q->mic > 2) q->mic = 2;
    q->dist    = cab_clampd(q->dist,    0.005, 3.0);
    q->axis    = cab_clampd(q->axis,   -0.20,  0.20);
    q->angle   = cab_clampd(q->angle,   0.0,   90.0);
    q->room    = cab_clampd(q->room,    0.0,   1.0);
    q->lowcut  = cab_clampd(q->lowcut,  20.0,  500.0);
    q->highcut = cab_clampd(q->highcut, 1000.0, 20000.0);
    q->fs_drv  = cab_clampd(q->fs_drv,  20.0,  400.0);
    q->bdist   = cab_clampd(q->bdist,   0.005, 3.0);
    q->baxis   = cab_clampd(q->baxis,  -0.20,  0.20);
    q->bblend  = cab_clampd(q->bblend,  0.0,   1.0);
    q->width   = cab_clampd(q->width,   0.0,   1.0);
    q->predelay= cab_clampd(q->predelay,0.0,   0.050);
    q->size    = cab_clampd(q->size,    CAB_SIZE_MIN, CAB_SIZE_MAX);
    q->makeup  = cab_clampd(q->makeup,  0.05,  16.0);
    q->wood    = cab_clampd(q->wood,    0.0,   1.0);
    if (q->cab != in.cab || q->mic != in.mic) n++;
    if (q->dist != in.dist)       n++;
    if (q->axis != in.axis)       n++;
    if (q->angle != in.angle)     n++;
    if (q->room != in.room)       n++;
    if (q->bdist != in.bdist)     n++;
    if (q->baxis != in.baxis)     n++;
    if (q->bblend != in.bblend)   n++;
    if (q->width != in.width)     n++;
    if (q->predelay != in.predelay) n++;
    if (q->size != in.size)       n++;
    if (q->wood != in.wood)       n++;
    if (q->lowcut != in.lowcut)   n++;
    if (q->highcut != in.highcut) n++;
    return n;
}

/* ---- per-cabinet geometry ------------------------------------------ */

typedef struct {
    double baffle_w;    /* baffle width, m -- sets the baffle step        */
    double cone_a;      /* effective piston radius, m                     */
    double fb_ratio;    /* box tuning as a multiple of the driver Fs      */
    double fb_q;        /* alignment Q                                    */
    int    open;        /* open back: dipole notch and less low end       */
} CabGeom;

static void cab_geom(int which, CabGeom* g)
{
    switch (which) {
    case 0:  /* 1x12 open back combo */
        g->baffle_w = 0.50; g->cone_a = 0.125;
        g->fb_ratio = 1.35; g->fb_q = 1.05; g->open = 1; break;
    case 1:  /* 2x12 open back */
        g->baffle_w = 0.70; g->cone_a = 0.125;
        g->fb_ratio = 1.25; g->fb_q = 1.10; g->open = 1; break;
    default: /* 4x12 closed back */
        /* A sealed box always tunes ABOVE the driver's free-air Fs, but by
           less the bigger it is -- Fc = Fs sqrt(1 + Vas/Vb). A 4x12 is
           ~110 litres against a combo's ~40, so it lands lower than the
           small open-back cabinets above despite being the sealed one.
           Tuning it high made the biggest cabinet the thinnest, which is
           the opposite of what it is famous for. */
        g->baffle_w = 0.75; g->cone_a = 0.125;
        g->fb_ratio = 1.18; g->fb_q = 0.85; g->open = 0; break;
    }
}

/* ---- magnitude terms ------------------------------------------------
 * All return a linear magnitude at frequency f. Written as closed forms
 * rather than as biquads because the curve is only ever evaluated on an
 * FFT grid, never run as a filter -- so there is no reason to accept
 * bilinear warping or to care about pole placement.
 */

/* Nth-order Butterworth low-pass magnitude */
static double cab_lp(double f, double fc, double order)
{
    return 1.0 / sqrt(1.0 + pow(f / fc, 2.0 * order));
}

/* second-order high-pass with an alignment Q */
static double cab_hp2(double f, double fc, double q)
{
    const double r = f / fc, r2 = r * r;
    const double d = (1.0 - r2) * (1.0 - r2) + (r / q) * (r / q);
    return r2 / sqrt(d);
}

/* peaking bell, gain in dB, bandwidth as a Q */
static double cab_bell(double f, double fc, double q, double gdb)
{
    const double a = pow(10.0, gdb / 20.0) - 1.0;
    const double r = f / fc;
    /* a resonance-shaped weight that is 1 at fc and falls away either side */
    const double w = 1.0 / (1.0 + q * q * (r - 1.0 / r) * (r - 1.0 / r));
    return 1.0 + a * w;
}

/* first-order shelf: unity above fc, rising at 6 dB/oct below it, capped */
static double cab_prox(double f, double fc, double maxdb)
{
    const double cap = pow(10.0, maxdb / 20.0);
    const double g = sqrt(1.0 + (fc / f) * (fc / f));
    return g > cap ? cap : g;
}

/* Off-axis loss.
 *
 * The textbook answer is the rigid-piston far field, 2 J1(x)/x with
 * x = k a sin(theta), and for a mic out in the room that is right. Used on
 * its own it is badly wrong for the case people actually care about. The
 * formula only holds beyond the Rayleigh distance a^2/lambda, which for a
 * 12" cone at 4 kHz is 18 cm -- so a microphone 2 cm off the grille is
 * deep in the NEAR field, where it is not listening to the cone as a whole
 * at all. It hears mostly the patch in front of it, and the interference
 * pattern that produces those J1 nulls has not formed yet.
 *
 * Modelling only the far field put a 16 dB notch at 2 kHz on a perfectly
 * ordinary close-mic position, which is not a thing that happens.
 *
 * So: both terms, blended in the log domain by how far into the far field
 * this frequency and distance actually are. Near field is a smooth HF loss
 * that grows as the mic moves off the dust cap toward the surround -- the
 * centre of the cone radiates the top end, the outer cone does not -- with
 * no nulls. Far field is the piston. The crossover is a^2 f / c, so it
 * happens at a different distance for every frequency, which is itself the
 * correct behaviour.
 */
static double cab_directivity(double f, double a, double r, double theta,
                              double offset)
{
    const double rayleigh = a * a * f / 343.0;
    double w = r / (r + rayleigh);          /* 0 = near field, 1 = far      */
    if (w > 1.0) w = 1.0;

    /* far field: rigid piston */
    double dfar = 1.0;
    const double st = sin(theta);
    if (st > 1e-6) {
        const double x = 2.0 * M_PI * f / 343.0 * a * st;
        if (x > 1e-6) {
            dfar = 2.0 * j1(x) / x;         /* libm Bessel, 1st kind        */
            if (dfar < 0.0) dfar = -dfar;
            /* past the first null the lobes are tiny and a paper cone is
               not rigid anyway, so hold a floor rather than pretend */
            if (dfar < 0.02) dfar = 0.02;
        }
    }

    /* near field: how far across the cone, 0 at the dust cap, 1 at the rim */
    double u = fabs(offset) / a;
    if (u > 1.5) u = 1.5;
    const double fc = 11000.0 * exp(-1.55 * u);
    const double dnear = cab_lp(f, fc, 1.4);

    const double db = w * 20.0 * log10(dfar) + (1.0 - w) * 20.0 * log10(dnear);
    return pow(10.0, db / 20.0);
}

/* Microphone on-axis response */
static double cab_micresp(int mic, double f)
{
    switch (mic) {
    case 0:  /* moving coil, 57-ish: presence peak, tight bottom, dead top */
        return cab_hp2(f, 55.0, 0.8)
             * cab_bell(f, 5500.0, 1.1, 5.0)
             * cab_bell(f, 350.0, 1.4, -1.5)
             * cab_lp(f, 14000.0, 2.0);
    case 1:  /* ribbon: flat and extended low, gentle early HF slope */
        return cab_hp2(f, 35.0, 0.7)
             * cab_bell(f, 4000.0, 0.8, 1.5)
             * cab_lp(f, 8500.0, 1.6);
    default: /* condenser: flat, small air lift */
        return cab_hp2(f, 25.0, 0.7)
             * cab_bell(f, 10000.0, 0.9, 2.5)
             * cab_lp(f, 20000.0, 3.0);
    }
}

/* How directional the mic itself is, and how much proximity it develops.
   A pressure-gradient capsule (ribbon, figure of eight) has the strongest
   proximity effect; a cardioid dynamic less; an omni-leaning condenser
   least. Same physics, different first-order gradient content. */
static double cab_micprox_fc(int mic, double r)
{
    /* Proximity corner ~ c/(2 pi r), but r must be the distance at which
       the wavefront's CURVATURE is measured, not the gap to the grille.
       Proximity is a response to a curved wavefront, and a 12" cone at
       2 cm is radiating an almost flat one -- which is exactly why close
       miking a guitar cabinet does not produce the enormous bass lift that
       close miking a mouth does. Using the geometric distance gave +12 dB
       at 100 Hz on a normal 57 position. Folding in the source radius
       through sqrt(r^2 + a^2) keeps the effect real, keeps it decreasing
       with distance, and puts it at a believable size. */
    const double a = 0.125;
    const double rc = sqrt(r * r + a * a);
    const double base = 343.0 / (2.0 * M_PI * rc);
    switch (mic) {
    case 0:  return base * 0.45;
    case 1:  return base * 0.80;
    default: return base * 0.20;
    }
}

static double cab_micpolar(int mic, double f, double angdeg)
{
    if (angdeg < 1.0) return 1.0;
    const double t = angdeg * M_PI / 180.0;
    /* cardioid-ish pattern, plus the HF beaming every real capsule has */
    const double pat = (mic == 1) ? fabs(cos(t))          /* figure of 8 */
                                  : 0.5 + 0.5 * cos(t);   /* cardioid    */
    /* HF beaming. The pattern above is the LOW-frequency one and it is right
       -- a cardioid measures -6 dB at 90 degrees, which this gives. What a
       real capsule also does is get MORE directional with frequency, so the
       top falls away off-axis faster than the pattern alone predicts.
       The old form capped that at 0.55, i.e. -5.2 dB, no matter the angle,
       which left 90 degrees only 2.4 dB darker than on-axis at 8 kHz where an
       SM57 is nearer 10. The floor has to fall with angle instead:
           beam survives fl = 1 - S*sin^2(theta)   of the top
       Fitted to a 57's published off-axis behaviour, absolute against on
       axis: -2.0 dB at 45/1k and -5.5 at 45/8k, -6.0 at 90/1k and -16 at
       90/8k. A ribbon keeps its pattern much better with frequency, so it
       gets a fraction of the effect rather than the same. */
    const double sn = sin(t), s2 = sn * sn;
    const double S  = (mic == 1) ? 0.34 : 0.85;
    const double fl = 1.0 - S * s2;
    const double beam = cab_lp(f, 2300.0, 1.5);
    const double g = pat * (fl + (1.0 - fl) * beam);
    return g < 0.02 ? 0.02 : g;
}

/* ---- the driver's breakup and its cliff, FITTED ---------------------
 *
 * Was five hand-placed bells and a 3.2-order low-pass at 4800 Hz. Measured
 * against a real Celestion V30 in a 4x12 with an SM57 dead centre on axis,
 * that section was +7 dB at 2-3 kHz where the real driver is flat, and
 * +16 dB at 8 kHz because its cliff was roughly half the order it needed.
 * Through flat monitors the whole plugin read +21 dB at 3 kHz against the
 * real cab's -0.2, which is what "harsh and brittle" was.
 *
 * There are now THREE of these, one per cab_type, each fitted to a different
 * measured cabinet from the Origin Effects library: a Brown Deluxe 1x12 for
 * the open 1x12 (this plugin models an AB763 Deluxe, so that is its own
 * cabinet), an American Twin 2x12 for the open 2x12, and a British
 * Checkerboard 4x12 for the closed 4x12. They are genuinely different voices
 * -- the Twin is scooped 8.3 dB at 3 kHz where the Deluxe is only 0.3 -- and
 * before this the three cab types shared one curve and differed only by
 * baffle width, which is why they measured within 1-2 dB of each other.
 *
 * Each table IS that measurement, with the model's other terms divided out
 * of it -- so it is the breakup section only. Alignment, baffle step,
 * directivity, proximity and mic response all stay parametric and keep
 * varying with position, which is the whole reason this is not a sampled
 * IR. A magnitude curve for the driver fixes no mic position at all.
 *
 * Pinned flat below 300 Hz: the cabinet alignment is already modelled
 * above and the fit would otherwise apply it a second time. The old bells
 * were within 0.1 dB of flat down there too, so nothing is lost.
 *
 * The cliff is the point: -4.8 dB at 4.4 kHz to -25.3 at 8.3 kHz, about
 * 20 dB in under an octave. That collapse is why a real cranked amp is
 * not fizzy, and the model simply did not have it. */
#define CAB_NDRV 56
static const float CAB_DRV_F[CAB_NDRV] = {
         20.00f,      22.68f,      25.71f,      29.15f,      33.05f,      37.48f,      42.49f,      48.18f,
         54.63f,      61.94f,      70.22f,      79.62f,      90.28f,     102.36f,     116.06f,     131.59f,
        149.20f,     169.16f,     191.80f,     217.47f,     246.57f,     279.57f,     316.98f,     359.40f,
        407.49f,     462.03f,     523.86f,     593.96f,     673.45f,     763.57f,     865.75f,     981.61f,
       1112.97f,    1261.91f,    1430.79f,    1622.26f,    1839.36f,    2085.51f,    2364.60f,    2681.04f,
       3039.82f,    3446.62f,    3907.86f,    4430.82f,    5023.77f,    5696.07f,    6458.34f,    7322.62f,
       8302.56f,    9413.63f,   10673.40f,   12101.75f,   13721.25f,   15557.47f,   17639.43f,   20000.00f,
};
static const float CAB_DRV_DB[3][CAB_NDRV] = {
    /* cab_type 0: fitted to Brown Deluxe 1x12 (open) */
    {
        0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,
        0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,
        0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.13f,     0.26f,
       -0.18f,    -1.01f,    -1.68f,    -2.45f,    -2.11f,    -1.86f,    -2.05f,    -1.61f,
       -1.09f,    -1.41f,    -1.19f,    -0.28f,     0.10f,     1.04f,     1.16f,     0.65f,
       -0.30f,    -1.96f,    -4.23f,    -7.67f,   -10.99f,   -16.57f,   -21.38f,   -24.98f,
      -27.28f,   -33.21f,   -35.22f,   -40.16f,   -44.11f,   -47.97f,   -51.49f,   -54.04f,
    },
    /* cab_type 1: fitted to American Twin 2x12 (open) */
    {
        0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,
        0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,
        0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.01f,    -0.16f,
       -0.47f,    -0.64f,    -0.35f,    -0.05f,    -0.12f,    -0.59f,    -0.83f,    -1.51f,
       -2.35f,    -2.45f,    -2.79f,    -3.74f,    -4.73f,    -5.09f,    -6.27f,    -7.48f,
       -8.28f,   -10.45f,   -12.06f,   -14.36f,   -19.06f,   -21.14f,   -23.31f,   -27.83f,
      -31.17f,   -33.43f,   -38.51f,   -40.95f,   -41.95f,   -41.76f,   -40.84f,   -40.53f,
    },
    /* cab_type 2: fitted to British Checkerboard 4x12 (closed) */
    {
        0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,
        0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,
        0.00f,     0.00f,     0.00f,     0.00f,     0.00f,     0.00f,    -0.07f,    -0.52f,
       -1.29f,    -2.21f,    -2.53f,    -2.30f,    -2.50f,    -3.24f,    -3.22f,    -3.59f,
       -4.28f,    -3.29f,    -2.68f,    -2.51f,    -1.34f,    -1.47f,    -3.30f,    -4.21f,
       -4.95f,    -5.10f,    -6.43f,    -8.47f,   -11.06f,   -14.02f,   -19.19f,   -23.86f,
      -27.58f,   -30.46f,   -32.11f,   -33.38f,   -34.03f,   -37.19f,   -40.50f,   -44.04f,
    },
};

/* log-frequency, linear-decibel interpolation. Called once per grid point
   when a control moves, never per sample, so the binary search is free. */
static double cab_breakup(int type, double f)
{
    if (type < 0) type = 0;
    if (type > 2) type = 2;
    const float* db = CAB_DRV_DB[type];
    if (f <= CAB_DRV_F[0])            return pow(10.0, db[0] / 20.0);
    if (f >= CAB_DRV_F[CAB_NDRV - 1]) return pow(10.0, db[CAB_NDRV-1] / 20.0);
    int lo = 0, hi = CAB_NDRV - 1;
    while (hi - lo > 1) {
        const int m = (lo + hi) / 2;
        if ((double)CAB_DRV_F[m] <= f) lo = m; else hi = m;
    }
    const double w = (log(f) - log((double)CAB_DRV_F[lo]))
                   / (log((double)CAB_DRV_F[hi]) - log((double)CAB_DRV_F[lo]));
    return pow(10.0, ((double)db[lo] + w * ((double)db[hi] - (double)db[lo])) / 20.0);
}

/* The loudspeaker itself: box alignment, baffle step, cone breakup and the
   cliff. The breakup peaks are what a listener identifies as "guitar
   speaker" -- a driver that is flat to 10 kHz sounds like a hi-fi and no
   amount of amp modelling rescues it. */
static double cab_driver(const CabParts* q, const CabGeom* g, double f)
{
    const double fb = q->fs_drv * g->fb_ratio;
    double m = cab_hp2(f, fb, g->fb_q);

    /* Baffle step: below the frequency whose wavelength the baffle can no
       longer support, the cabinet radiates into 4 pi instead of 2 pi and
       loses 6 dB. First-order transition, 0.5 well below and 1.0 well
       above. */
    const double fstep = 343.0 / (M_PI * g->baffle_w);
    const double rs = f / fstep;
    m *= 0.5 + 0.5 * rs / sqrt(1.0 + rs * rs);

    /* PANEL RESONANCE -- the "wood".
     *
     * A guitar cab is a plywood box and its panels flex. Those modes store
     * energy and give it back slightly late, which is most of what people
     * mean by a cabinet sounding wooden rather than like a driver on a
     * baffle. The model had box ALIGNMENT and baffle step and no panel modes
     * at all, so that character was simply absent.
     *
     * Three modes in the 90-240 Hz region, which is where 12-18 mm ply on a
     * cabinet-sized panel actually sits, at moderate Q. Because the response
     * is realised as minimum phase, a magnitude peak here becomes a genuine
     * ringing decay in the impulse response -- the resonance is not faked
     * with an EQ bump, it rings, which is the audible part.
     *
     * A closed back is stiffer and better braced than an open one, so it
     * gets less of it. */
    if (q->wood > 1e-4) {
        const double w = q->wood * (g->open ? 1.0 : 0.7);
        m *= cab_bell(f,  96.0, 5.0, 3.4 * w);
        m *= cab_bell(f, 158.0, 6.5, 2.6 * w);
        m *= cab_bell(f, 237.0, 8.0, 1.8 * w);
    }

    if (g->open) {
        /* open back: a dipole cancellation notch where the path round the
           baffle is half a wavelength, and less weight under it */
        const double fnull = 343.0 / (2.0 * g->baffle_w);
        m *= cab_bell(f, fnull, 2.2, -4.0);
        m *= cab_bell(f, fnull * 0.55, 1.6, 2.0);
    }

    /* cone breakup and the cliff above it, from the measured curve */
    m *= cab_breakup(q->cab, f);
    return m;
}

/* Two capsules summed WITH their path difference, which is the only reason
   two mics comb at all. A magnitude-only sum would be a smooth average and
   would produce none of the scoop this exists for.

   The excess phase is then discarded by the minimum-phase construction
   downstream, which is fine: the audible content of a two-mic blend is the
   notches it puts in the MAGNITUDE, and those survive intact because they
   are computed here, before the cepstrum ever sees the curve. */
static double cab_mag(const CabParts* q, const CabGeom* g, double f);

/* The blend of two already-computed mic magnitudes ma (A) and mb (B) at f.
   Split out so the rebuild can compute each mic's curve ONCE
   and mix it for both output channels -- they differ only in the blend. */
static double cab_mix2(const CabParts* q, const CabGeom* g, double f,
                       double ma, double mb, double blend)
{
    if (blend <= 1e-4) return ma;                  /* one mic, exactly */
    CabParts qb = *q;
    qb.dist = q->bdist; qb.axis = q->baxis; qb.mic = q->bmic;
    const double ra = sqrt(q->dist * q->dist + q->axis * q->axis);
    const double rb = sqrt(qb.dist * qb.dist + qb.axis * qb.axis);
    const double dr = rb - ra;
    const double ph = -2.0 * M_PI * f * dr / 343.0;
    const double a = 1.0 - blend, b = blend;

    /* COHERENCE. A textbook two-point sum combs forever, and that is not what
       two mics on a guitar cab do: a 12" cone is not a point source, so at
       2 kHz -- where the wavelength is comparable to the cone -- different
       parts of it reach the two capsules with different path differences and
       the comb washes out. Without this the notches came out 14 dB deep and
       periodic, and fitted the Origin mixes WORSE than a single mic did.

       So the sum crosses over from coherent (complex, combs) at low frequency
       to incoherent (power, smooth) at high, with the corner set by the
       spread in path difference across the cone. That spread is what actually
       decorrelates them, so it is what sets the frequency. */
    const double sig = 0.5 * g->cone_a * fabs(dr) / (rb > ra ? rb : ra);
    const double w   = 2.0 * M_PI * f * sig / 343.0;
    double coh = exp(-0.5 * w * w);
    if (coh < 0.0) coh = 0.0;

    const double re = a * ma + b * mb * cos(ph);
    const double im =              b * mb * sin(ph);
    const double pc = re * re + im * im;                  /* coherent power  */
    const double pi_ = a * a * ma * ma + b * b * mb * mb; /* incoherent      */
    const double pw = coh * pc + (1.0 - coh) * pi_;
    return sqrt(pw > 0.0 ? pw : 0.0);
}



/* ---- every speaker in the box ------------------------------------------
 *
 * The mic is placed against ONE driver -- the only one, the left one, the
 * top left one -- and until 2026-12-04 that one driver was the whole
 * cabinet at every distance. Close in that is nearly true: the others are
 * 36 cm away and well off the mic's axis. Pulled back it is not: at a metre
 * from a 4x12 the mic is about as far from all four, and they arrive
 * together, each with its own path length, its own off-axis loss and its
 * own angle into the mic.
 *
 * So each driver contributes its own directivity, proximity, mic polar and
 * level, and they are summed with their path differences -- coherently at
 * low frequency, where that combs and lobes, and by power at high, where a
 * cone the size of a wavelength and four drivers that are never quite
 * matched wash the comb out. Same crossover cab_mix2 uses for two mics.
 *
 * POSITIONS are the picture's (SPK_DX_M in the GUI): 12-inch drivers on
 * 36 cm centres, relative to the miked one, y up.
 *
 * ANCHORED TO THE MEASUREMENT. The breakup tables for the 2x12 and 4x12
 * were fitted to close-miked recordings of real multi-speaker cabinets, so
 * at that position the neighbours' bleed is already in them. The factor is
 * therefore divided by its own value at the fit position (a dynamic at the
 * dust cap, 2.5 cm out, on axis), which leaves the fitted curve exactly
 * where it was and adds only what CHANGES as the mic moves away from it.
 * The 1x12 has no neighbours and is untouched, bit for bit. */
#define CAB_SPK_PITCH 0.36
static int cab_drv_pos(int cab, double* dx, double* dy)
{
    dx[0] = 0.0; dy[0] = 0.0;
    if (cab == 1) { dx[1] = CAB_SPK_PITCH; dy[1] = 0.0; return 2; }
    if (cab == 2) {
        dx[1] = CAB_SPK_PITCH; dy[1] = 0.0;
        dx[2] = 0.0;           dy[2] = -CAB_SPK_PITCH;
        dx[3] = CAB_SPK_PITCH; dy[3] = -CAB_SPK_PITCH;
        return 4;
    }
    return 1;
}

/* |all drivers| / |the miked driver alone|, at f, for a mic at (axis, dist)
   with tilt angle. Everything common to all drivers (the driver's own
   response, the mic's on-axis response, the post filters) cancels in the
   ratio and is left to cab_mag. */
static double cab_neigh(int cab, const CabGeom* g, double f, double dist,
                        double axis, double angle, int mic)
{
    double dx[4], dy[4];
    const int n = cab_drv_pos(cab, dx, dy);
    if (n < 2) return 1.0;
    const double ae = 0.5 * g->cone_a;          /* level: an extended source */
    double t[4], ph[4], st[4], r0 = 0.0;
    for (int i = 0; i < n; i++) {
        const double lx = axis - dx[i], ly = -dy[i];
        const double lat = sqrt(lx * lx + ly * ly);
        const double r = sqrt(lat * lat + dist * dist);
        const double th = atan2(lat, dist);
        if (i == 0) r0 = r;
        /* the miked driver keeps the polar the single-driver model gives it;
           the others are also off the mic's own axis by their bearing */
        const double bear = th * 180.0 / M_PI;
        const double ang = (i == 0) ? angle : sqrt(angle * angle + bear * bear);
        double v = cab_directivity(f, g->cone_a, r, th, lat)
                 * cab_micpolar(mic, f, ang > 180.0 ? 180.0 : ang)
                 * cab_prox(f, cab_micprox_fc(mic, r), 8.0);
        v *= sqrt(r0 * r0 + ae * ae) / sqrt(r * r + ae * ae);
        t[i]  = v;
        ph[i] = -2.0 * M_PI * f * (r - r0) / 343.0;
        st[i] = sin(th);
    }
    double p = 0.0;
    for (int i = 0; i < n; i++) {
        p += t[i] * t[i];
        for (int j = i + 1; j < n; j++) {
            /* path spread across the two cones as seen from the mic, plus
               ~1 cm for two drivers that are never quite the same */
            const double sp = 0.5 * g->cone_a * fabs(st[i] - st[j]);
            const double sg = sqrt(sp * sp + 0.012 * 0.012);
            const double w = 2.0 * M_PI * f * sg / 343.0;
            const double coh = exp(-0.5 * w * w);
            p += 2.0 * coh * t[i] * t[j] * cos(ph[i] - ph[j]);
        }
    }
    if (p < 1e-12) p = 1e-12;
    return sqrt(p) / (t[0] > 1e-9 ? t[0] : 1e-9);
}

/* The neighbours' factor at the fit position. Depends on the cabinet and
   the frequency only, so the rebuild tabulates it once per cabinet. */
static double cab_neigh_ref(int cab, const CabGeom* g, double f)
{
    return cab_neigh(cab, g, f, 0.025, 0.0, 0.0, 0);
}

/* The complete on-axis-plus-geometry magnitude at f, direct sound only.
   ref is cab_neigh_ref at f if the caller has it, or < 0 to compute it. */
static double cab_mag_r(const CabParts* q, const CabGeom* g, double f, double ref)
{
    const double r     = sqrt(q->dist * q->dist + q->axis * q->axis);
    const double theta = atan2(fabs(q->axis), q->dist);

    double m = cab_driver(q, g, f);
    if (q->cab == 1 || q->cab == 2) {        /* the other drivers, anchored */
        if (ref < 0.0) ref = cab_neigh_ref(q->cab, g, f);
        m *= cab_neigh(q->cab, g, f, q->dist, q->axis, q->angle, q->mic) / ref;
    }
    m *= cab_directivity(f, g->cone_a, r, theta, q->axis);
    m *= cab_micresp(q->mic, f);
    m *= cab_micpolar(q->mic, f, q->angle);
    m *= cab_prox(f, cab_micprox_fc(q->mic, r), 8.0);
    /* post filters */
    m *= cab_hp2(f, q->lowcut, 0.71);
    m *= cab_lp(f, q->highcut, 2.0);
    return m;
}

static double cab_mag(const CabParts* q, const CabGeom* g, double f)
{
    return cab_mag_r(q, g, f, -1.0);
}

/* ---- FFT ------------------------------------------------------------
 * Radix-2 in place, iterative. This runs only when a control moves, never
 * per sample, so it is written for clarity and not for speed. */

static void cab_fft(double* re, double* im, int n, int inverse)
{
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            double t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        const double ang = 2.0 * M_PI / len * (inverse ? 1.0 : -1.0);
        const double wr = cos(ang), wi = sin(ang);
        for (int i = 0; i < n; i += len) {
            double cr = 1.0, ci = 0.0;
            for (int k = 0; k < len / 2; k++) {
                const int a = i + k, b = i + k + len / 2;
                const double xr = re[b] * cr - im[b] * ci;
                const double xi = re[b] * ci + im[b] * cr;
                re[b] = re[a] - xr; im[b] = im[a] - xi;
                re[a] += xr;        im[a] += xi;
                const double nr = cr * wr - ci * wi;
                ci = cr * wi + ci * wr; cr = nr;
            }
        }
    }
    if (inverse)
        for (int i = 0; i < n; i++) { re[i] /= n; im[i] /= n; }
}

/* ---- the engine ------------------------------------------------------ */

/* h[] and target[] hold the impulse response REVERSED -- h[i] is tap
   NTAP-1-i. That is what lets cab_step be a straight dot product against a
   contiguous history window instead of walking one array backwards, which
   no vectoriser will touch. Everything that reasons about the IR as an IR
   works in the `ir` scratch buffer and reverses on the way out. */
typedef struct {
    /* ---- the diffuse tail ----------------------------------------------
     *
     * The FIR carries the direct sound and three discrete early reflections,
     * and then stops at 21 ms with nothing behind it. Measured against real
     * cabinet IRs that is 30 dB short: at 20 ms a V30 capture still has
     * -28.7 dB of energy arriving and this model had -62.7. That gap is
     * exactly the "dry, no space around it" this stage was reported for.
     *
     * NOT done by lengthening the FIR. 4096 taps would put the coefficients
     * and the history at 32 kB between them, which is this Haswell's entire
     * L1 -- and an interleaved cab FIR tripling L1 misses is a bug this
     * bundle has already had once. A Schroeder network buys a denser and
     * longer tail than 85 ms of taps could, for about ten operations a
     * sample instead of three thousand more multiply-adds.
     *
     * Four damped combs into two allpasses: the combs set the decay, the
     * allpasses smear the echo density so it reads as room rather than as
     * repeats. Delays are mutually prime so the comb peaks do not line up.
     * The one-pole in each feedback path is the absorption that makes a
     * real room's tail darker than its early reflections.
     *
     * cab_room 0 leaves every buffer untouched and silent, so the control
     * still bypasses to exactly the previous behaviour. */
    /* Pre-delay ahead of the room only. The direct sound is not delayed --
       delaying that would just add latency and change nothing you can hear.
       What a pre-delay is FOR is widening the gap between the direct sound
       and the space behind it, which is what makes a room read as large. */
    float  pdbuf[16384];        /* 50 ms pre-delay + 26 ms of path (the
                                   largest room's farthest wall), at 192k */
    int    pdpos, pdlen;
    int    rfd[3];              /* reflection delays, in samples             */
    float  rfg[3], rfa[3], rflp[3];   /* gain, absorption coeff, filter state */
    float  mkup;                /* makeup, applied to the cabinet's output  */
    float  cbuf[4][CAB_CMAX];
    float  abuf[4][CAB_AMAX];
    int    cpos[4], apos[4];
    int    cd[4], ad[4];        /* this room's comb and allpass delays      */
    float  clp[4];              /* one-pole state in each comb's feedback   */
    float  cfb[4], cdamp;       /* feedback gain and damping, per rebuild   */
    float  room_g;              /* how much tail to mix in                  */
    /* Two coefficient sets, left and right. They are not one mic each: each
       channel is its own COHERENT blend of the same pair, weighted apart by
       mic_width. At width 0 both use the fitted mic_blend and the two sets are
       identical, so the stereo build collapses to exactly the mono voicing the
       cabinet curves were fitted against. At width 1 they are mic A and mic B
       alone. Doing it this way rather than convolving two min-phase IRs and
       summing keeps the path-length comb inside each channel, where it
       belongs -- summing two min-phase IRs would have thrown the relative
       delay away and with it the whole reason the blend exists. */
    float  h[2][CAB_NTAP];      /* live coefficients, reversed              */
    float  target[2][CAB_NTAP]; /* what the current parameters ask for      */
    float  hist[CAB_HIST];      /* each sample written twice; see cab_step  */
    int    pos;
    int    fading;              /* coefficients not yet settled on target   */
    double fs;
    CabParts p;
    int    nclamp;
    /* Rebuild scratch. In the struct rather than static-local because two
       plugin instances can rebuild concurrently in different host threads,
       and too large to sit on the audio thread's stack. */
    double re[CAB_NFFT], im[CAB_NFFT];
    double ir[CAB_NTAP], dry[CAB_NTAP];
    /* The rebuild's log-frequency grid: each mic's curve is evaluated on it
       once and mixed per channel, and the neighbours' fit-position factor
       is kept per cabinet and sample rate, since no control moves it. */
    double lgA[192], lgB[192];
    double nref[192];
    int    nref_cab;            /* -1 = not built                           */
    double nref_fs;
} Cab;

/* Build target[] from p. Allocates nothing and touches no live state, so it
   is safe to call from run() -- but it does a pair of 4096-point FFTs and a
   few thousand transcendentals, so it is called only when something moved. */
static void cab_tail_setup(Cab* c);      /* defined with the tail below */

static void cab_rebuild(Cab* c)
{
    c->nclamp = cab_clamp_parts(&c->p);
    CabGeom g; cab_geom(c->p.cab, &g);

    double* const re = c->re;
    double* const im = c->im;
    const int half = CAB_NFFT / 2;

    /* Built twice, once per output channel. The two differ only in how far
       the blend is pushed toward one mic or the other:

           left  = blend * (1 - width)          -> width 1 gives mic A alone
           right = blend + width * (1 - blend)  -> width 1 gives mic B alone

       so width 0 leaves both at the fitted blend and the two channels come
       out identical.

       Each mic's curve is evaluated on the log grid ONCE, here, and only
       the blend is redone per channel: the 2x12 and 4x12 now sum every
       driver at every point, and evaluating that per channel doubled the
       cost for nothing. */
    static const int NLG = 192;
    const double fmin = 10.0, fmax = c->fs * 0.5;
    const double lstep = log(fmax / fmin) / (NLG - 1);
    const int multi = (c->p.cab == 1 || c->p.cab == 2);
    if (multi && (c->nref_cab != c->p.cab || c->nref_fs != c->fs)) {
        for (int i = 0; i < NLG; i++)
            c->nref[i] = cab_neigh_ref(c->p.cab, &g, fmin * exp(lstep * i));
        c->nref_cab = c->p.cab; c->nref_fs = c->fs;
    }
    {
        CabParts qb = c->p;
        qb.dist = c->p.bdist; qb.axis = c->p.baxis; qb.mic = c->p.bmic;
        const int needb = c->p.bblend > 1e-4 || c->p.width > 1e-4;
        for (int i = 0; i < NLG; i++) {
            const double f = fmin * exp(lstep * i);
            const double rf = multi ? c->nref[i] : -1.0;
            c->lgA[i] = cab_mag_r(&c->p, &g, f, rf);
            c->lgB[i] = needb ? cab_mag_r(&qb, &g, f, rf) : c->lgA[i];
        }
    }
    for (int ch = 0; ch < 2; ch++) {
    const double bl = (ch == 0)
        ? c->p.bblend * (1.0 - c->p.width)
        : c->p.bblend + c->p.width * (1.0 - c->p.bblend);

    /* Log magnitude on the half spectrum, mirrored -- the cepstrum needs a
       real, even log|H|, which is exactly what a magnitude-only curve is.

       Evaluated on a LOG-SPACED table and interpolated onto the linear FFT
       grid, rather than called on all 2049 bins. cab_mag costs about 25
       transcendentals a call, so the direct version was ~50 000 pow/log/exp
       /Bessel evaluations and it dominated the whole rebuild: 2.331 ms, or
       44% of one 256-frame block, executed on the AUDIO THREAD every time a
       control moved. Dragging a knob fired it on consecutive blocks and
       produced exactly the dropouts it was meant to avoid.

       Interpolating is not a compromise here: every feature of this curve
       is log-spaced (octave-wide bells, first-order shelves, Butterworth
       skirts), so 192 points resolve it far better than 2049 linear ones
       resolve the bottom two octaves. Checked against the direct version
       below. */
    {
        double lf[192], lm[192];
        for (int i = 0; i < NLG; i++) {
            const double f = fmin * exp(lstep * i);
            double m = cab_mix2(&c->p, &g, f, c->lgA[i], c->lgB[i], bl);
            if (m < 1e-7) m = 1e-7;
            lf[i] = log(f);
            lm[i] = log(m);
        }
        const double l0 = lf[0], linv = 1.0 / lstep;
        for (int k = 0; k <= half; k++) {
            const double f = (double)k * c->fs / (double)CAB_NFFT;
            double v;
            if (k == 0 || f <= fmin) {
                /* below the table the response is a steep high-pass skirt;
                   extrapolate down it rather than holding a level, so DC
                   does not get lifted into the impulse response */
                v = lm[0] + (log(f > 1e-3 ? f : 1e-3) - l0) * 2.0;
            } else {
                double x = (log(f) - l0) * linv;
                if (x > NLG - 1.0001) x = NLG - 1.0001;
                const int i = (int)x;
                const double fr = x - (double)i;
                v = lm[i] + fr * (lm[i + 1] - lm[i]);
            }
            re[k] = v;
            im[k] = 0.0;
        }
    }
    for (int k = half + 1; k < CAB_NFFT; k++) {
        re[k] = re[CAB_NFFT - k]; im[k] = 0.0;
    }

    /* real cepstrum, fold the anticausal half onto the causal one */
    cab_fft(re, im, CAB_NFFT, 1);
    for (int k = 1; k < half; k++)   { re[k] *= 2.0; im[k] *= 2.0; }
    for (int k = half + 1; k < CAB_NFFT; k++) { re[k] = 0.0; im[k] = 0.0; }

    /* Back to the spectrum and exponentiate: H_min = exp(FFT(folded)).
       The cepstrum is real, so its transform is conjugate-symmetric and only
       the lower half needs the three transcendentals -- the upper half is
       the mirror. Halves 12 288 exp/cos/sin calls to 6 147. */
    cab_fft(re, im, CAB_NFFT, 0);
    for (int k = 0; k <= half; k++) {
        const double e = exp(re[k]);
        const double xr = e * cos(im[k]), xi = e * sin(im[k]);
        re[k] = xr; im[k] = xi;
        if (k > 0 && k < half) { re[CAB_NFFT - k] = xr; im[CAB_NFFT - k] = -xi; }
    }
    cab_fft(re, im, CAB_NFFT, 1);

    /* take the head, with a raised-cosine fade over the last eighth so the
       truncation does not ripple the top end */
    const int fade = CAB_NTAP / 8;
    for (int i = 0; i < CAB_NTAP; i++) {
        double w = 1.0;
        if (i >= CAB_NTAP - fade)
            w = 0.5 + 0.5 * cos(M_PI * (double)(i - (CAB_NTAP - fade)) / fade);
        c->ir[i] = re[i] * w;
    }

    /* The early reflections used to be convolved into this IR. They are not
       any more: a delayed, absorbed copy of the direct sound is exactly what
       a delay line does, and putting them in the FIR capped their delay at
       CAB_NTAP. With a room pre-delay of 30 ms the first reflection landed at
       1559 samples in a 1024-tap IR and was silently dropped by the bounds
       check -- so the control deleted the early room instead of moving it.
       They now live in cab_step, off the same buffer the pre-delay uses,
       where nothing constrains how late they can arrive. */

    /* Normalise the midband to unity, so changing mic position or cabinet
       does not change level. Taken from the analytic curve rather than by
       summing the IR: twenty cab_mag calls cost nothing where an FFT of the
       finished IR cost 0.477 ms of a 5.3 ms block on the audio thread.

       The room is deliberately excluded from the reference -- it is a comb,
       so its contribution to any single bin is arbitrary and would make the
       Room control shift the level. That is truer now than it was: the
       reflections are not even in this IR any more. */
    double lg = 0.0;
    int nf = 0;
    for (double f = 150.0; f <= 2000.0; f *= 1.15) {
        double m = cab_mag(&c->p, &g, f);
        if (m < 1e-9) m = 1e-9;
        lg += log(m);
        nf++;
    }
    const double sc = (nf > 0) ? exp(-lg / nf) : 1.0;
    /* RESTORE THE PATH DIFFERENCE.
     *
     * The minimum-phase construction deliberately throws the propagation
     * delay away -- for one mic that is free, since a constant delay is
     * inaudible and would only waste taps. For two it is not: with the delay
     * gone the two channels differ in MAGNITUDE alone, and two magnitude
     * variants of the same cabinet are almost perfectly correlated. Measured
     * before this was put back, L/R correlation was 0.996 at every width and
     * the control did essentially nothing.
     *
     * Stereo width is mostly TIME. So the further microphone gets its true
     * extra path back, scaled by width so that width 0 still collapses to one
     * signal. It follows that moving mic B further away widens the image --
     * which is exactly what happens in a room, and is the honest way for this
     * control to behave. */
    int off = 0;
    if (ch == 1) {
        const double ra = sqrt(c->p.dist  * c->p.dist  + c->p.axis  * c->p.axis);
        const double rb = sqrt(c->p.bdist * c->p.bdist + c->p.baxis * c->p.baxis);
        off = (int)(c->p.width * (rb - ra) / 343.0 * c->fs + 0.5);
        if (off < 0) off = 0;
        if (off > CAB_NTAP / 4) off = CAB_NTAP / 4;
    }
    memset(c->target[ch], 0, sizeof c->target[ch]);
    for (int i = 0; i < CAB_NTAP - off; i++)
        c->target[ch][CAB_NTAP - 1 - off - i] = (float)(c->ir[i] * sc); /* reversed */
    }   /* per-channel */

    cab_tail_setup(c);          /* decay and mix follow room and fs */
    c->fading = 1;
}

static void cab_init(Cab* c, double fs)
{
    memset(c, 0, sizeof *c);
    c->fs = fs;
    c->nref_cab = -1;
    cab_defaults(&c->p);
    cab_rebuild(c);
    memcpy(c->h, c->target, sizeof c->h);
    c->fading = 0;
}

static void cab_reset(Cab* c)
{
    memset(c->hist, 0, sizeof c->hist);
    c->pos = 0;
}

/* Ease the live coefficients toward the target once per block. A minimum-
   phase FIR interpolated toward another minimum-phase FIR is not itself the
   response of any intermediate mic position, but the parameter steps are
   small and the alternative -- swapping coefficient sets between two
   samples -- clicks. Called once a block, so 1024 operations per 256
   samples: four per sample, against the 1024 the convolution already does. */
static inline void cab_fade(Cab* c)
{
    if (!c->fading) return;
    float worst = 0.0f;
    for (int ch = 0; ch < 2; ch++)
        for (int i = 0; i < CAB_NTAP; i++) {
            const float d = c->target[ch][i] - c->h[ch][i];
            c->h[ch][i] += d * 0.25f;
            const float ad = d < 0 ? -d : d;
            if (ad > worst) worst = ad;
        }
    if (worst < 1e-7f) {
        memcpy(c->h, c->target, sizeof c->h);
        c->fading = 0;
    }
}

/* Mutually prime delays, in samples at 48k -- the reference room, scaled
   to the actual rate and size by cab_tail_setup. Schroeder's originals scaled up
   from 44.1k and then nudged onto primes so no two comb peaks coincide. */
static const int CAB_CD[4] = { 1217, 1291, 1399, 1481 };
/* Two allpass pairs, one per output, with different delays. Same comb bank
   feeds both: one room, two slightly different views of it. That is what
   makes the space wide without touching the direct sound's image. */
static const int CAB_AD[4] = {  601,  479,  557,  431 };

/* Set the tail's decay and colour. RT60 is deliberately short -- this is a
   room a cabinet is standing in, not a hall -- and the damping is what keeps
   the tail darker than the direct sound, as absorption does. */
static int cab_is_prime(int n)
{
    if (n < 2) return 0;
    if (n % 2 == 0) return n == 2;
    for (int d = 3; d * d <= n; d += 2) if (n % d == 0) return 0;
    return 1;
}

/* the prime nearest n (the lower on a tie), at most hi */
static int cab_prime_near(int n, int hi)
{
    if (n > hi) n = hi;
    if (n < 2) n = 2;
    for (int o = 0; o < n; o++) {
        if (n - o >= 2 && cab_is_prime(n - o)) return n - o;
        if (n + o <= hi && cab_is_prime(n + o)) return n + o;
    }
    return n;
}

static void cab_tail_setup(Cab* c)
{
    /* 0.26 s left the tail 10-25 dB short of commercial IRs past 100 ms --
       measured against the Origin Effects library, which runs to -44..-58 dB
       at 200 ms where this reached -69. */
    const double rt60 = 0.45 * c->p.size;       /* seconds, scales with size */
    double sc = c->fs / CAB_REF_FS * c->p.size;
    {   /* what the buffers hold */
        const double scmax = CAB_FS_MAX / CAB_REF_FS * CAB_SIZE_MAX;
        if (sc > scmax) sc = scmax;
    }
    for (int k = 0; k < 4; k++) {
        /* nearest prime, so the combs' peaks still do not line up; the
           reference delays are prime, so at 48 kHz and size 1 they are
           exactly what they were */
        c->cd[k] = cab_prime_near((int)(CAB_CD[k] * sc + 0.5), CAB_CMAX - 1);
        c->ad[k] = cab_prime_near((int)(CAB_AD[k] * sc + 0.5), CAB_AMAX - 1);
        if (c->cpos[k] >= c->cd[k]) c->cpos[k] = 0;
        if (c->apos[k] >= c->ad[k]) c->apos[k] = 0;
        c->cfb[k] = (float)pow(10.0, -3.0 * (double)c->cd[k] / (rt60 * c->fs));
    }
    /* The absorption one-pole: 0.38 a sample at 48 kHz, the same corner
       (about 7.4 kHz) at any rate. pow(x, 1) is exact, so 48 kHz is too. */
    c->cdamp  = (float)pow(0.38, CAB_REF_FS / c->fs);
    /* room 0..1 onto a sane mix. The early reflections already carry the
       first 10 ms of the room, so this only has to supply what is behind
       them; too much and the cab stops sounding close-miked. */
    c->room_g = (float)(0.42 * c->p.room);
    c->mkup   = (float)c->p.makeup;
    /* Floor bounce first and always -- a cab sits on a floor and the mic is a
       foot off it -- then the back wall behind the amp and one side. The
       floor one is inverted because that reflection is off a rigid boundary
       at grazing incidence. Delays are the true extra path plus whatever
       pre-delay asks for; gains fall as 1/r along that path. */
    {
        const double r0 = sqrt(c->p.dist * c->p.dist + c->p.axis * c->p.axis);
        const double paths[3] = { 0.85 * c->p.size, 2.30 * c->p.size,
                                   3.60 * c->p.size };
        const double gains[3] = { -0.55, 0.40, 0.28 };
        const double lps[3]   = { 6500.0, 3500.0, 2500.0 };
        const int cap = (int)(sizeof c->pdbuf / sizeof c->pdbuf[0]) - 2;
        for (int k = 0; k < 3; k++) {
            int d = (int)((paths[k] / 343.0 + c->p.predelay) * c->fs + 0.5);
            if (d < 1) d = 1;
            if (d > cap) d = cap;
            c->rfd[k] = d;
            c->rfg[k] = (float)(c->p.room * gains[k] * (r0 / (r0 + paths[k])));
            c->rfa[k] = (float)exp(-2.0 * M_PI * lps[k] / c->fs);
        }
    }
    int pl = (int)(c->p.predelay * c->fs + 0.5);
    if (pl < 0) pl = 0;
    if (pl > (int)(sizeof c->pdbuf / sizeof c->pdbuf[0])) 
        pl = (int)(sizeof c->pdbuf / sizeof c->pdbuf[0]);
    c->pdlen = pl;
}

/* Four damped combs in parallel into two allpass pairs, one per output. */
static inline void cab_tail(Cab* c, float x, float* outL, float* outR)
{
    if (c->room_g <= 0.0f) { *outL = *outR = 0.0f; return; }
    float acc = 0.0f;
    for (int k = 0; k < 4; k++) {
        float* b = c->cbuf[k];
        const int d = c->cd[k];
        const float y = b[c->cpos[k]];
        /* one-pole lowpass inside the feedback: the absorption */
        c->clp[k] = y * (1.0f - c->cdamp) + c->clp[k] * c->cdamp;
        b[c->cpos[k]] = x + c->clp[k] * c->cfb[k];
        if (++c->cpos[k] >= d) c->cpos[k] = 0;
        acc += y;
    }
    acc *= 0.25f;
    float o[2] = { acc, acc };
    for (int side = 0; side < 2; side++)
        for (int j = 0; j < 2; j++) {
            const int k = side * 2 + j;
            float* b = c->abuf[k];
            const int d = c->ad[k];
            const float bufout = b[c->apos[k]];
            const float in = o[side] + 0.5f * bufout;
            b[c->apos[k]] = in;
            if (++c->apos[k] >= d) c->apos[k] = 0;
            o[side] = bufout - 0.5f * in;
        }
    *outL = o[0] * c->room_g;
    *outR = o[1] * c->room_g;
}

/* The history is written at pos and at pos+NTAP, so the taps are always
   contiguous from a single base pointer and the dot product vectorises
   without a wrap test in the inner loop. */
/* The room behind the direct sound: the three discrete reflections and the
   diffuse tail, fed the cabinet's mono output. The room hears the CABINET,
   not the amp, so it is fed the FIR's output and added behind it -- which
   is also why it needs no colouring of its own beyond the absorption in the
   combs. One shared buffer: the discrete reflections read taps out of it
   and the diffuse tail is fed from the pre-delay point. */
static inline void cab_room_step(Cab* c, float dir, float* room_out,
                                 float* tl, float* tr)
{
    const int NB = (int)(sizeof c->pdbuf / sizeof c->pdbuf[0]);
    c->pdbuf[c->pdpos] = dir;
    float room = 0.0f;
    for (int k = 0; k < 3; k++) {
        int r = c->pdpos - c->rfd[k];
        if (r < 0) r += NB;
        /* one-pole absorption: soft boundaries eat the top of every bounce,
           which is why a reflection never sounds like the direct sound
           arriving twice */
        c->rflp[k] = c->pdbuf[r] * (1.0f - c->rfa[k]) + c->rflp[k] * c->rfa[k];
        room += c->rfg[k] * c->rflp[k];
    }
    int t = c->pdpos - c->pdlen;
    if (t < 0) t += NB;
    const float tin = c->pdlen > 0 ? c->pdbuf[t] : dir;
    if (++c->pdpos >= NB) c->pdpos = 0;
    cab_tail(c, tin, tl, tr);
    *room_out = room;
}

static inline void cab_step(Cab* c, float x, float* outL, float* outR)
{
    c->hist[c->pos] = x;
    c->hist[c->pos + CAB_NTAP] = x;
    if (++c->pos == CAB_NTAP) c->pos = 0;

    const float* v = &c->hist[c->pos];      /* oldest .. newest, in order */

    /* Eight partial sums rather than one.
     *
     * Floating point addition is not associative, so a compiler may not
     * re-order a single-accumulator reduction, and without that it cannot
     * vectorise -- 1024 scalar FMAs a sample, which measured slower than
     * the entire rest of the plugin put together. Splitting the reduction
     * by hand states that the regrouping is wanted, and eight accumulators
     * is exactly one AVX2 vector, so the loop becomes 128 vector FMAs.
     * The grouping is fixed and explicit, so the result is deterministic
     * and identical on every run -- unlike -ffast-math, which would buy
     * the same thing by letting the compiler regroup everything else too.
     */
    float d2[2];
    for (int ch = 0; ch < 2; ch++) {
    const float* h = c->h[ch];              /* reversed, so this pairs up  */
    float a0=0.f,a1=0.f,a2=0.f,a3=0.f,a4=0.f,a5=0.f,a6=0.f,a7=0.f;
    for (int i = 0; i < CAB_NTAP; i += 8) {
        a0 += h[i+0]*v[i+0]; a1 += h[i+1]*v[i+1];
        a2 += h[i+2]*v[i+2]; a3 += h[i+3]*v[i+3];
        a4 += h[i+4]*v[i+4]; a5 += h[i+5]*v[i+5];
        a6 += h[i+6]*v[i+6]; a7 += h[i+7]*v[i+7];
    }
    d2[ch] = ((a0+a1)+(a2+a3)) + ((a4+a5)+(a6+a7));
    }
    /* The room is fed from the MONO sum and shared, so widening the mics
       does not also widen the room -- a cabinet in a room has one room. The
       tail is decorrelated between the outputs by its own allpass pair
       instead, which is what gives the space width without smearing the
       direct sound's image. */
    const float dir = 0.5f * (d2[0] + d2[1]);
    float room, tl, tr;
    cab_room_step(c, dir, &room, &tl, &tr);
    *outL = (d2[0] + room + tl) * c->mkup;
    *outR = (d2[1] + room + tr) * c->mkup;
}

/* The room's own impulse response, for the GUI's picture of it: what
   cab_room_step adds behind a direct sound of 1. Runs the real code, so the
   picture cannot drift from what is heard. It CLEARS the room state, so it
   is only ever called on a Cab that is not processing audio. */
static inline void cab_room_ir(Cab* c, float* out, int n)
{
    memset(c->pdbuf, 0, sizeof c->pdbuf);
    memset(c->cbuf, 0, sizeof c->cbuf);
    memset(c->abuf, 0, sizeof c->abuf);
    memset(c->rflp, 0, sizeof c->rflp);
    memset(c->clp, 0, sizeof c->clp);
    memset(c->cpos, 0, sizeof c->cpos);
    memset(c->apos, 0, sizeof c->apos);
    c->pdpos = 0;
    for (int i = 0; i < n; i++) {
        float room, tl, tr;
        cab_room_step(c, i == 0 ? 1.0f : 0.0f, &room, &tl, &tr);
        out[i] = room + 0.5f * (tl + tr);
    }
}

#endif /* OTR_CAB_H */
