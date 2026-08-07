/* OnTheRoad Power Amp — push-pull pair into a hysteretic output transformer.
 *
 * Cut down from the push-pull version, which measured 15.4-18.7% of a core and
 * did not fit in a live chain. One tube instead of two is THREE nonlinear ports
 * instead of five, and the Newton solve is the whole cost: 9.8% of a core at
 * 1x, the same as the TS-808 pedal.
 *
 * Push-pull cancels the DC in the core; a single-ended stage does not, so the
 * bias current alone would saturate it. That is solved physically, with a gap:
 *
 *     N*i = H_core*le + (B/mu0)*lg
 *
 * The gap dominates the reluctance and sets where the idle point sits. At the
 * default 0.25 mm the core idles at 42% of saturation and peaks at 82% on a
 * real DI -- it saturates on transients without living there.
 *
 * Measured against the same circuit rendered at 8x: peak error -42.6 dB, rms
 * -60.3 dB, correlation 1.000000, identical peak flux. 1x is reference quality
 * here, which is why it defaults to 1x.
 *
 * Separate plugin rather than folded into OnTheRoad: OnTheRoad works.
 */

#include <lv2/core/lv2.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "amp3.h"
#include "fir.h"
#include "fir2.h"

#if defined(__SSE2__) || defined(__x86_64__)
#  include <xmmintrin.h>
#  define AP_HAVE_MXCSR 1
#endif

#define AP_URI "urn:saldev:ontheroad_amp"

#define AP_NTWEAK 14        /* ports 4..17 */

typedef struct {
    const float* in;
    float*       out;
    const float* drive;
    const float* level;
    const float* tw[AP_NTWEAK];
    const float* hyst;
    const float* bypass;
    const float* osr;
    float*       flux_pct;
    float*       clip_pct;

    double  fs;
    AmpStage amp;

    double up[OTR_NTAP], dn[OTR_NTAP];   /* sized for the larger filter */
    int    upi, dni;

    float  last_tw[AP_NTWEAK];
    int    primed;
    int    cur_os;
    int    sw_state;    /* 0 idle, 1 fading out, 2 fading in */
    int    sw_count, sw_len, sw_want;

    double bpk, cpk;        /* running peaks for the readouts */
    double decay;

    /* The settled DC operating point, computed ONCE off the audio thread.
       This used to be re-simulated inside activate(), which measured 185-225 ms
       -- 138-169x a 64-sample block budget. REAPER calls activate() on every
       transport start, so that was a guaranteed dropout every time you hit
       play, and no steady-state benchmark could see it. */
    AmpStage settled;
    int      have_settled;
} AmpPlug;

/* schematic units, in port order 4..17 */
static const float AP_DEF[AP_NTWEAK] = {
    350.0f,     /*  4 B+            V      */
    278.0f,     /*  5 cathode R     ohm    */
    4200.0f,    /*  6 reflected load ohm   */
    60.0f,      /*  7 primary DCR   ohm    */
    3000.0f,    /*  8 turns                */
    0.25f,      /*  9 core area     cm2    */
    30.0f,      /* 10 core path     cm     */
    1700.0f,    /* 11 Ms            kA/m   */
    47.7f,      /* 12 k             A/m    */
    0.09f,      /* 13 c                    */
    16.0f,      /* 14 alpha         x1e-6  */
    0.25f,      /* 15 core gap      mm     */
    9.8f,       /* 16 tube mu              */
    1.0f,       /* 17 tube gain     x      */
};

static void ap_apply(AmpPlug* p, const float* tw)
{
    AmpParts q;
    amp_defaults(&q);
    q.vpp     = tw[0];
    q.rk      = tw[1];
    q.rload   = tw[2];
    q.rpri    = tw[3];
    q.turns   = tw[4];
    q.area    = tw[5] * 1e-4;      /* cm2 -> m2 */
    q.path    = tw[6] * 1e-2;      /* cm  -> m  */
    q.ms      = tw[7] * 1e3;       /* kA/m -> A/m */
    q.jk      = tw[8];
    q.jc      = tw[9];
    q.jal     = tw[10] * 1e-6;
    q.gap     = tw[11] * 1e-3;     /* mm -> m */
    q.tmu     = tw[12];
    q.tg      = A_TG * tw[13];

    /* alpha*(1-c)*Ms/k >= 1 makes dM/dH singular and the magnetisation runs
       away past saturation. Every one of these is a control port, so it is
       clamped here rather than trusted. */
    const double crit = amp_ja_stability(&q);
    if (crit >= 0.9) q.jal *= 0.9 / crit;

    p->amp.p = q;
    amp_rebuild(&p->amp);
}

static LV2_Handle instantiate(const LV2_Descriptor* d, double rate,
                              const char* path, const LV2_Feature* const* f)
{
    (void)d; (void)path; (void)f;
    AmpPlug* p = (AmpPlug*)calloc(1, sizeof(AmpPlug));
    if (!p) return NULL;
    p->fs = rate;
    p->cur_os = 1;
    amp_init(&p->amp, rate * p->cur_os);
    ap_apply(p, AP_DEF);
    memcpy(p->last_tw, AP_DEF, sizeof AP_DEF);
    p->decay = exp(-1.0 / (rate * 0.25));

    /* Settle the bias here, in instantiate, which the host calls off the audio
       thread when the plugin is inserted. The cathode bypass is a 13.9 ms time
       constant and the gapped core has to charge to its standing flux, so a
       cold start would otherwise sweep the operating point through the first
       few hundred ms of the take. */
    for (long k = 0; k < 100000; k++) amp_step(&p->amp, 0.0);
    p->settled = p->amp;
    p->have_settled = 1;
    return (LV2_Handle)p;
}

static void connect_port(LV2_Handle h, uint32_t port, void* data)
{
    AmpPlug* p = (AmpPlug*)h;
    switch (port) {
        case 0: p->in    = (const float*)data; break;
        case 1: p->out   = (float*)data;       break;
        case 2: p->drive = (const float*)data; break;
        case 3: p->level = (const float*)data; break;
        case 18: p->hyst     = (const float*)data; break;
        case 22: p->osr      = (const float*)data; break;
        case 19: p->bypass   = (const float*)data; break;
        case 20: p->flux_pct = (float*)data;       break;
        case 21: p->clip_pct = (float*)data;       break;
        default:
            if (port >= 4 && port < 4 + AP_NTWEAK)
                p->tw[port - 4] = (const float*)data;
            break;
    }
}

static void activate(LV2_Handle h)
{
    AmpPlug* p = (AmpPlug*)h;
    /* Restore the operating point rather than re-deriving it. This has to be
       cheap: hosts call activate() on transport start, and simulating the
       settle here measured 185-225 ms of blocking work. */
    if (p->have_settled) p->amp = p->settled;
    else                 amp_reset(&p->amp);
    memset(p->up, 0, sizeof p->up);
    memset(p->dn, 0, sizeof p->dn);
    p->upi = p->dni = 0;
    p->bpk = p->cpk = 0.0;
    p->primed = 0;
    p->sw_state = 0;
}

static void run(LV2_Handle h, uint32_t n)
{
    AmpPlug* p = (AmpPlug*)h;
    if (!p->in || !p->out) return;

    if (p->bypass && *p->bypass > 0.5f) {
        if (p->in != p->out) memmove(p->out, p->in, sizeof(float) * n);
        if (p->flux_pct) *p->flux_pct = 0.0f;
        if (p->clip_pct) *p->clip_pct = 0.0f;
        return;
    }

    float tw[AP_NTWEAK];
    int changed = !p->primed;
    for (int k = 0; k < AP_NTWEAK; k++) {
        tw[k] = p->tw[k] ? *p->tw[k] : AP_DEF[k];
        if (tw[k] != p->last_tw[k]) changed = 1;
    }
    if (changed) {
        memcpy(p->last_tw, tw, sizeof tw);
        ap_apply(p, tw);
        p->primed = 1;
    }

    /* Hysteresis off: k -> 0 collapses Jiles-Atherton onto its single-valued
       anhysteretic curve. Same saturation, no memory -- which isolates what
       the hysteresis itself contributes. */
    /* Oversampling is a rate change, so the matrices have to be refactored.
       The circuit state survives; the trapezoidal history does not, since it
       carries a factor of the sample rate, so switching costs a transient
       about as long as the cathode bypass -- roughly 14 ms. That is a switch,
       not a per-sample cost. */
    int want = p->osr ? (int)(*p->osr + 0.5f) : 1;
    if (want < 1) want = 1;
    if (want > 2) want = 2;
    /* A rate change invalidates the trapezoidal history and measured as a
       1.38 full-scale step -- a loud click. Fading in afterwards is not
       enough on its own, because the switch still steps the output to zero;
       the fade has to go DOWN first, then switch at the bottom, then back up. */
    if (want != p->cur_os && p->sw_state == 0) {
        p->sw_state = 1;
        p->sw_len = (int)(p->fs * 0.012);
        p->sw_count = p->sw_len;
        p->sw_want = want;
    }
    const int os = p->cur_os;

    /* c = 1 makes M = Man exactly: the anhysteretic curve with the
       irreversible term removed, not merely scaled. Shrinking k instead left
       the Jacobian stiff and the reference harder to solve than the test. */
    const int hy = (!p->hyst || *p->hyst > 0.5f);
    if (!hy) p->amp.p.jc = 1.0;

    const double g_in  = pow(10.0, (p->drive ? *p->drive : 34.0f) / 20.0);
    const double g_out = pow(10.0, (p->level ? *p->level : -46.0f) / 20.0);
    const double bs    = A_MU0 * p->amp.p.ms;

#ifdef AP_HAVE_MXCSR
    const unsigned mxcsr = _mm_getcsr();
    _mm_setcsr(mxcsr | 0x8040u);
#endif

    for (uint32_t i = 0; i < n; ++i) {
        double acc;

        if (os == 1) {
            /* no resampling at all: the solve runs at the host rate */
            acc = amp_step(&p->amp, (double)p->in[i] * g_in);
            const double b = fabs(p->amp.B_prev);
            if (b > p->bpk) p->bpk = b;
        } else {
            p->up[p->upi] = (double)p->in[i] * g_in;
            if (++p->upi == OTR_NTAP2) p->upi = 0;
            for (int ph = 0; ph < OTR_OS2; ph++) {
                double a = 0.0;
                int idx = p->upi;
                for (int k = 0; k < OTR_PH2; k++) {
                    idx = idx ? idx - 1 : OTR_NTAP2 - 1;
                    a += otr_fir2[k * OTR_OS2 + ph] * p->up[idx];
                }
                p->dn[p->dni] = amp_step(&p->amp, a * OTR_OS2);
                if (++p->dni == OTR_NTAP2) p->dni = 0;
                const double b = fabs(p->amp.B_prev);
                if (b > p->bpk) p->bpk = b;
            }
            acc = 0.0;
            int idx = p->dni;
            for (int k = 0; k < OTR_NTAP2; k++) {
                idx = idx ? idx - 1 : OTR_NTAP2 - 1;
                acc += otr_fir2[k] * p->dn[idx];
            }
        }

        double y = acc * g_out;
        if (p->sw_state) {
            const double t = (double)p->sw_count / (double)p->sw_len;
            const double r = 0.5 - 0.5 * cos(3.14159265358979323846
                                             * (p->sw_state == 1 ? t : 1.0 - t));
            y *= r;
            if (--p->sw_count <= 0) {
                if (p->sw_state == 1) {
                    p->cur_os = p->sw_want;
                    p->amp.fs = p->fs * p->sw_want;
                    amp_rebuild(&p->amp);
                    memset(p->up, 0, sizeof p->up);
                    memset(p->dn, 0, sizeof p->dn);
                    p->upi = p->dni = 0;
                    p->sw_state = 2;
                    p->sw_count = p->sw_len;
                } else {
                    p->sw_state = 0;
                }
            }
        }
        if (fabs(y) > p->cpk) p->cpk = fabs(y);
        p->out[i] = (float)y;

        p->bpk *= p->decay;
        p->cpk *= p->decay;
    }

#ifdef AP_HAVE_MXCSR
    _mm_setcsr(mxcsr);
#endif

    if (p->flux_pct) *p->flux_pct = (float)(p->bpk / bs * 100.0);
    if (p->clip_pct) *p->clip_pct = (float)(p->cpk * 100.0);
}

static void cleanup(LV2_Handle h) { free(h); }

static const LV2_Descriptor descriptor = {
    AP_URI, instantiate, connect_port, activate, run, NULL, cleanup, NULL
};

LV2_SYMBOL_EXPORT
const LV2_Descriptor* lv2_descriptor(uint32_t i)
{
    return i == 0 ? &descriptor : NULL;
}
