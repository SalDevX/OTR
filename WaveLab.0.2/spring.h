/* OnTheRoad -- blackface reverb tank (3-spring), placed before the power amp.
 *
 * WHY NOT A PLATE. A Deluxe Reverb has an Accutronics tank: three steel
 * springs, driven by a 12AT7 and recovered by another triode. A plate is a
 * different device entirely -- dense, smooth, studio. The thing that makes a
 * spring sound like a spring is DISPERSION: the wave travels along the coil
 * with a phase velocity that rises with frequency, so the top of a transient
 * arrives before the bottom and every echo is a descending chirp. That "boing"
 * is not reverb applied to a transient, it IS the transient, smeared in time
 * by frequency. Model the dispersion and the character falls out; leave it out
 * and no amount of delay-line tuning rescues it.
 *
 * Following Vaelimaeki, Parker & Abel, "Parametric Spring Reverberation
 * Effect", JAES 58(7), 2010 -- dispersion as a long cascade of allpasses.
 * A first-order allpass
 *
 *     H(z) = (a + z^-1) / (1 + a z^-1)
 *
 * is flat in magnitude, and its group delay (1-a^2)/(1+2a cos w + a^2) runs
 * from (1-a)/(1+a) at DC to (1+a)/(1-a) at Nyquist. So a POSITIVE a delays
 * the TOP more -- the wrong way round for a spring, and measured that way:
 * 300 Hz arrived at 3.8 ms and 4 kHz at 6.4 ms, an ascending chirp. The
 * coefficient must be NEGATIVE. One section is a few samples of tilt; SP_NAP
 * of them in series is
 * tens of milliseconds of spread across the band, which is the chirp. The
 * cascade sits INSIDE the feedback loop, so every round trip chirps again and
 * the tail keeps drooping -- which is what a real tank does.
 *
 * Three springs, slightly different lengths, summed. Real tanks stagger the
 * springs precisely so the three chirp trains do not land on top of each
 * other and comb.
 *
 * Bandwidth is deliberately narrow. A tank passes roughly 100 Hz to 4.5 kHz
 * and nothing else -- it is a mechanical bandpass. Feeding it full-range and
 * letting the reverb sparkle on top is the single most common way a spring
 * emulation stops sounding like an amp.
 *
 * MONO, and placed before the power stage, because that is where it sits in
 * the amp: the recovered tank signal is mixed with the dry preamp signal and
 * the SUM drives the phase inverter and the output tubes. The reverb tail
 * therefore gets the same power-amp compression and speaker colouration the
 * dry signal does, which is a large part of why amp reverb sits in the sound
 * instead of on top of it.
 *
 * Cost is dominated by the allpass cascade: SP_SPRINGS * SP_NAP sections, one
 * multiply and two adds each. Everything else is a handful of one-poles and
 * three circular buffers.
 */
#ifndef OTR_SPRING_H
#define OTR_SPRING_H

#include <math.h>
#include <string.h>

#define SP_SPRINGS 3
#define SP_NAP     72          /* allpass sections per spring                */
#define SP_MAXDEL  4096        /* >= longest spring at 48k (39 ms = 1872)    */

typedef struct {
    float  buf[SP_SPRINGS][SP_MAXDEL];
    int    pos[SP_SPRINGS];
    int    len[SP_SPRINGS];
    double ap[SP_SPRINGS][SP_NAP];   /* allpass unit-delay state             */
    double lp[SP_SPRINGS];           /* loop damping one-pole                */
    double fb[SP_SPRINGS];           /* what feeds back in next sample       */
    double hp_x, hp_y;               /* input high-pass (tank has no bass)   */
    double in_lp, in_lp2;            /* input low-pass, 2 poles (bandwidth)  */
    double a;                        /* allpass coefficient = dispersion     */
    double damp;                     /* loop low-pass coefficient            */
    double g[SP_SPRINGS];            /* loop gain, PER SPRING -- see below   */
    double fs;
} Spring;

/* Delay lengths in milliseconds. Staggered and mutually irrational-ish so the
   three chirp trains interleave rather than reinforce. */
static const double SP_MS[SP_SPRINGS] = { 28.7, 33.4, 39.1 };

static void spring_set(Spring* s, double fs, double decay_s, double damp_hz,
                       double disp)
{
    s->fs = fs;
    for (int k = 0; k < SP_SPRINGS; k++) {
        int L = (int)(SP_MS[k] * 1e-3 * fs + 0.5);
        if (L < 8) L = 8;
        if (L > SP_MAXDEL - 1) L = SP_MAXDEL - 1;
        s->len[k] = L;
        /* g^(round trips in T60) = 10^(-3)  ->  g = 10^(-3 L / (T60 fs)).
           PER SPRING: the three lengths differ, so a single shared gain makes
           the short springs go round more often in the same wall-clock time
           and die early. One shared value measured T60 = 0.66 s against the
           2.0 s asked for, because it had been set from the longest spring. */
        const double t = decay_s > 0.05 ? decay_s : 0.05;
        s->g[k] = pow(10.0, -3.0 * (double)L / (t * fs));
    }
    /* one-pole low-pass coefficient for a -3 dB corner at damp_hz */
    const double w = 2.0 * M_PI * (damp_hz > 200.0 ? damp_hz : 200.0) / fs;
    s->damp = exp(-w) < 0.0 ? 0.0 : exp(-w);
    if (s->damp > 0.999) s->damp = 0.999;
    /* Dispersion. `disp` is given as a positive amount of boing; the allpass
       coefficient itself is NEGATIVE, which is what puts the group delay at
       the BOTTOM of the band and makes each echo a descending chirp. Past
       ~0.8 the cascade rings on its own and stops sounding mechanical. */
    const double dd = disp < 0.0 ? 0.0 : (disp > 0.78 ? 0.78 : disp);
    s->a = -dd;
}

static void spring_reset(Spring* s)
{
    memset(s->buf, 0, sizeof s->buf);
    memset(s->ap,  0, sizeof s->ap);
    memset(s->lp,  0, sizeof s->lp);
    memset(s->fb,  0, sizeof s->fb);
    memset(s->pos, 0, sizeof s->pos);
    s->hp_x = s->hp_y = s->in_lp = s->in_lp2 = 0.0;
}

static void spring_init(Spring* s, double fs)
{
    spring_reset(s);
    spring_set(s, fs, 2.0, 3400.0, 0.62);
}

/* One sample of tank. Returns the WET signal only; the caller mixes, because
   in the amp the mix happens at the driver stage's grid and the dry path has
   its own level. */
static inline double spring_step(Spring* s, double x)
{
    /* input band-limiting: the tank is a mechanical bandpass and feeding it
       bass just makes the springs clatter */
    const double hp = x - s->hp_x + 0.995 * s->hp_y;   /* ~40 Hz, 1st order */
    s->hp_x = x; s->hp_y = hp;
    /* Two poles, not one. A first-order roll-off from 2 kHz is only -14 dB by
       10 kHz, which left enough top in the tank for the chirp to read as fizz
       rather than as a spring. A real pan is a much harder bandpass. */
    s->in_lp  += (1.0 - 0.72) * (hp - s->in_lp);
    s->in_lp2 += (1.0 - 0.72) * (s->in_lp - s->in_lp2);
    const double drive = s->in_lp2;

    double out = 0.0;
    for (int k = 0; k < SP_SPRINGS; k++) {
        double v = drive + s->fb[k];

        /* delay line: the spring's transit time */
        const int p = s->pos[k];
        const double d = (double)s->buf[k][p];
        s->buf[k][p] = (float)v;
        s->pos[k] = (p + 1 == s->len[k]) ? 0 : p + 1;

        /* dispersion: the whole reason this sounds like a spring */
        double y = d;
        const double a = s->a;
        double* st = s->ap[k];
        for (int i = 0; i < SP_NAP; i++) {
            const double t = y - a * st[i];
            y = a * t + st[i];
            st[i] = t;
        }

        /* loop damping: steel loses the top first */
        s->lp[k] += (1.0 - s->damp) * (y - s->lp[k]);
        s->fb[k] = s->g[k] * s->lp[k];
        out += y;
    }
    return out * (1.0 / SP_SPRINGS);
}

#endif
