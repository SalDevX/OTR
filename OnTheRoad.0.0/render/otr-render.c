/* otr-render — offline render of a WAV through the push-pull power stage and
 * hysteretic output transformer.
 *
 * There is no deadline here, so the settings are chosen for accuracy rather
 * than for what fits in a live buffer: high oversampling, a long Kaiser
 * decimator computed at startup for whatever ratio is asked for, and a full
 * bias settle before the first sample.
 *
 * This exists because the same stage does not fit in a live chain on the
 * target machine. That was measured, not assumed: 5 nonlinear ports with a
 * nested flux solve is several times the work of the 3-port pedal, and no
 * amount of shaving constants closed the gap.
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "amp.h"

/* ---- WAV ---------------------------------------------------------- */

typedef struct {
    int    rate, chans, bits, isfloat;
    long   frames;
    float* d;                 /* interleaved */
} Wav;

static uint32_t rd32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t rd16(const uint8_t* p) {
    return (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8));
}

static int wav_read(const char* path, Wav* w)
{
    FILE* f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); return 0; }
    fseek(f, 0, SEEK_END);
    const long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* b = (uint8_t*)malloc((size_t)sz);
    if (fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return 0; }
    fclose(f);
    if (memcmp(b, "RIFF", 4) || memcmp(b + 8, "WAVE", 4)) {
        fprintf(stderr, "%s is not a RIFF/WAVE file\n", path); free(b); return 0;
    }
    long p = 12, dpos = -1; uint32_t dlen = 0;
    memset(w, 0, sizeof *w);
    while (p + 8 <= sz) {
        const uint32_t id = rd32(b + p), len = rd32(b + p + 4);
        if (!memcmp(&id, "fmt ", 4)) {
            const uint16_t fmt = rd16(b + p + 8);
            w->chans = rd16(b + p + 10);
            w->rate  = (int)rd32(b + p + 12);
            w->bits  = rd16(b + p + 22);
            w->isfloat = (fmt == 3);
        } else if (!memcmp(&id, "data", 4)) {
            dpos = p + 8; dlen = len;
        }
        p += 8 + len + (len & 1);
    }
    if (dpos < 0 || !w->chans) { fprintf(stderr, "no data chunk\n"); free(b); return 0; }
    const int bps = w->bits / 8;
    w->frames = dlen / (uint32_t)(bps * w->chans);
    w->d = (float*)malloc(sizeof(float) * (size_t)w->frames * (size_t)w->chans);
    const uint8_t* s = b + dpos;
    for (long i = 0; i < w->frames * w->chans; i++) {
        const uint8_t* q = s + (long)bps * i;
        double v = 0.0;
        if (w->isfloat && w->bits == 32) { float t; memcpy(&t, q, 4); v = t; }
        else if (w->bits == 16) v = (int16_t)rd16(q) / 32768.0;
        else if (w->bits == 24) {
            int32_t t = (int32_t)((uint32_t)q[0] | ((uint32_t)q[1] << 8)
                                | ((uint32_t)q[2] << 16));
            if (t & 0x800000) t -= 0x1000000;
            v = t / 8388608.0;
        } else if (w->bits == 32) v = (int32_t)rd32(q) / 2147483648.0;
        w->d[i] = (float)v;
    }
    free(b);
    return 1;
}

static int wav_write(const char* path, const float* d, long frames,
                     int chans, int rate)
{
    FILE* f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "cannot write %s\n", path); return 0; }
    const uint32_t dlen = (uint32_t)(frames * chans * 4);
    const uint32_t hdr[] = { 0x46464952u, 36u + dlen, 0x45564157u,
                             0x20746d66u, 16u, 0x00030001u | ((uint32_t)chans << 16),
                             (uint32_t)rate, (uint32_t)(rate * chans * 4),
                             0x00200004u | ((uint32_t)(chans * 4 - 4) << 16),
                             0x61746164u, dlen };
    /* written field by field to stay endian-explicit */
    uint8_t h[44]; int o = 0;
    memcpy(h + o, "RIFF", 4); o += 4;
    uint32_t v = 36 + dlen; memcpy(h + o, &v, 4); o += 4;
    memcpy(h + o, "WAVEfmt ", 8); o += 8;
    v = 16; memcpy(h + o, &v, 4); o += 4;
    uint16_t s16 = 3; memcpy(h + o, &s16, 2); o += 2;             /* float */
    s16 = (uint16_t)chans; memcpy(h + o, &s16, 2); o += 2;
    v = (uint32_t)rate; memcpy(h + o, &v, 4); o += 4;
    v = (uint32_t)(rate * chans * 4); memcpy(h + o, &v, 4); o += 4;
    s16 = (uint16_t)(chans * 4); memcpy(h + o, &s16, 2); o += 2;
    s16 = 32; memcpy(h + o, &s16, 2); o += 2;
    memcpy(h + o, "data", 4); o += 4;
    memcpy(h + o, &dlen, 4); o += 4;
    (void)hdr;
    fwrite(h, 1, 44, f);
    fwrite(d, 4, (size_t)frames * (size_t)chans, f);
    fclose(f);
    return 1;
}

/* ---- Kaiser decimator, built for whatever ratio is asked for ------- */

static double bessel_i0(double x)
{
    double s = 1.0, t = 1.0;
    for (int k = 1; k < 60; k++) {
        t *= (x / (2.0 * k)) * (x / (2.0 * k));
        s += t;
        if (t < 1e-18 * s) break;
    }
    return s;
}

static double* kaiser_fir(int ntap, int os, double beta, double cut)
{
    double* h = (double*)malloc(sizeof(double) * (size_t)ntap);
    const double m = (double)(ntap - 1);
    const double fc = cut / os;                 /* fraction of oversampled Nyquist */
    double sum = 0.0;
    const double i0b = bessel_i0(beta);
    for (int i = 0; i < ntap; i++) {
        const double x = (double)i - m / 2.0;
        const double sinc = (fabs(x) < 1e-12) ? fc
                          : sin(M_PI * fc * x) / (M_PI * x);
        const double r = 2.0 * (double)i / m - 1.0;
        const double wk = bessel_i0(beta * sqrt(1.0 - r * r)) / i0b;
        h[i] = sinc * wk;
        sum += h[i];
    }
    for (int i = 0; i < ntap; i++) h[i] /= sum;   /* unity DC, like fir.h */
    return h;
}

/* ---- options ------------------------------------------------------ */

typedef struct { const char* name; double* slot; const char* unit; } Opt;

int main(int argc, char** argv)
{
    if (argc < 3) {
        fprintf(stderr,
"otr-render — power stage + hysteretic output transformer, offline\n\n"
"  otr-render in.wav out.wav [name=value ...]\n\n"
"  drive=40      input gain, dB          level=-46     output trim, dB\n"
"  os=8          oversampling            taps=512      decimator length\n"
"  bplus=350     supply, V               rk=139        cathode R, ohm\n"
"  rload=4200    reflected load, ohm     rpri=60       primary DCR, ohm\n"
"  turns=3000    primary turns           area=6        core area, cm2\n"
"  path=30       magnetic path, cm       ms=1700       saturation, kA/m\n"
"  k=47.7        coercivity, A/m         c=0.09        reversible fraction\n"
"  alpha=16      mean field, x1e-6       balance=1     PI balance\n"
"  mu=9.8        tube mu                 tubeg=1       tube current scale\n"
"  hyst=1        0 disables hysteresis   norm=0        peak-normalise output\n\n"
"  Smaller area or fewer turns saturate the core earlier. Watch the reported\n"
"  peak flux: below about 50%% of saturation you are hearing the tubes, not\n"
"  the transformer.\n");
        return 1;
    }

    double drive = 40, level = -46, os = 8, taps = 512, norm = 0, hyst = 1;
    double bplus = 350, rk = 139, rload = 4200, rpri = 60;
    double turns = 3000, area = 6, path = 30;
    double ms = 1700, jk = 47.7, jc = 0.09, alpha = 16, balance = 1;
    double mu = 9.8, tubeg = 1;
    const Opt opts[] = {
        {"drive",&drive,"dB"},{"level",&level,"dB"},{"os",&os,""},{"taps",&taps,""},
        {"bplus",&bplus,"V"},{"rk",&rk,"ohm"},{"rload",&rload,"ohm"},{"rpri",&rpri,"ohm"},
        {"turns",&turns,""},{"area",&area,"cm2"},{"path",&path,"cm"},
        {"ms",&ms,"kA/m"},{"k",&jk,"A/m"},{"c",&jc,""},{"alpha",&alpha,"x1e-6"},
        {"balance",&balance,""},{"mu",&mu,""},{"tubeg",&tubeg,""},
        {"hyst",&hyst,""},{"norm",&norm,""},
    };
    for (int a = 3; a < argc; a++) {
        char* eq = strchr(argv[a], '=');
        if (!eq) { fprintf(stderr, "bad option %s\n", argv[a]); return 1; }
        *eq = 0;
        int hit = 0;
        for (size_t i = 0; i < sizeof opts / sizeof opts[0]; i++)
            if (!strcmp(argv[a], opts[i].name)) { *opts[i].slot = atof(eq + 1); hit = 1; }
        if (!hit) { fprintf(stderr, "unknown option %s\n", argv[a]); return 1; }
    }

    Wav w;
    if (!wav_read(argv[1], &w)) return 1;
    const int OS = (int)(os + 0.5);
    const int NT = ((int)(taps + 0.5) / OS) * OS;      /* whole phases */

    printf("  in   %s : %ld frames, %d ch, %d Hz, %d bit%s\n",
           argv[1], w.frames, w.chans, w.rate, w.bits, w.isfloat ? " float" : "");
    printf("  %dx oversampling, %d-tap Kaiser decimator\n", OS, NT);

    AmpStage s;
    amp_init(&s, (double)w.rate * OS);
    AmpParts q; amp_defaults(&q);
    q.vpp = bplus; q.rk = rk; q.rload = rload; q.rpri = rpri;
    q.turns = turns; q.area = area * 1e-4; q.path = path * 1e-2;
    q.ms = ms * 1e3; q.jk = jk;
    /* hyst=0 sets c=1, so M = Man exactly: the anhysteretic curve, with the
       irreversible term removed rather than scaled down. Disabling it by
       shrinking k instead makes dMirr/dHe enormous and the Jacobian stiff --
       measured 65 non-convergences against 4 with hysteresis on, i.e. the
       reference was harder to solve than the thing under test. */
    q.jc = hyst > 0.5 ? jc : 1.0;
    q.jal = alpha * 1e-6; q.balance = balance; q.tmu = mu; q.tg = A_TG * tubeg;
    const double crit = amp_ja_stability(&q);
    if (crit >= 0.9) {
        printf("  note: alpha(1-c)Ms/k = %.2f is at or past the singular point;"
               " alpha scaled to hold 0.9\n", crit);
        q.jal *= 0.9 / crit;
    }
    s.p = q;
    amp_rebuild(&s);

    printf("  settling the bias..."); fflush(stdout);
    for (long k = 0; k < (long)w.rate * OS; k++) amp_step(&s, 0.0);
    s.nonconv = 0;
    printf(" plate %.1f V, cathode %.2f V, idle flux %.2e T\n",
           s.x[A_A1], s.x[A_K], s.B_prev);

    double* h = kaiser_fir(NT, OS, 9.0, 0.85);
    double* up = (double*)calloc((size_t)NT, sizeof(double));
    double* dn = (double*)calloc((size_t)NT, sizeof(double));
    int ui = 0, di = 0;
    const int PH = NT / OS;

    float* out = (float*)malloc(sizeof(float) * (size_t)w.frames);
    const double gi = pow(10.0, drive / 20.0), go = pow(10.0, level / 20.0);
    const double bs = A_MU0 * s.p.ms;
    double bpk = 0.0, opk = 0.0;

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (long n = 0; n < w.frames; n++) {
        double x = 0.0;
        for (int c = 0; c < w.chans; c++) x += w.d[n * w.chans + c];
        x /= w.chans;

        up[ui] = x * gi;
        if (++ui == NT) ui = 0;
        for (int ph = 0; ph < OS; ph++) {
            double acc = 0.0;
            int idx = ui;
            for (int k = 0; k < PH; k++) {
                idx = idx ? idx - 1 : NT - 1;
                acc += h[k * OS + ph] * up[idx];
            }
            dn[di] = amp_step(&s, acc * OS);
            if (++di == NT) di = 0;
            const double b = fabs(s.B_prev);
            if (b > bpk) bpk = b;
        }
        double acc = 0.0;
        int idx = di;
        for (int k = 0; k < NT; k++) {
            idx = idx ? idx - 1 : NT - 1;
            acc += h[k] * dn[idx];
        }
        const double y = acc * go;
        if (fabs(y) > opk) opk = fabs(y);
        out[n] = (float)y;

        if ((n & 0xFFFF) == 0) {
            printf("\r  rendering %3.0f%%", 100.0 * (double)n / (double)w.frames);
            fflush(stdout);
        }
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    const double secs = (double)(t1.tv_sec - t0.tv_sec)
                      + 1e-9 * (double)(t1.tv_nsec - t0.tv_nsec);

    int normed = 0;
    if (norm > 0.5 && opk > 0.0) {
        const double g = 0.891 / opk;                   /* -1 dBFS */
        for (long n = 0; n < w.frames; n++) out[n] = (float)(out[n] * g);
        printf("\r  normalised by %+.1f dB                \n", 20.0 * log10(g));
        normed = 1;
    } else {
        printf("\r  rendering done                        \n");
    }

    printf("  peak core flux %.1f%% of saturation (%.4f of %.3f T)\n",
           bpk / bs * 100.0, bpk, bs);
    printf("  output peak    %.2f dBFS%s\n",
           normed ? -1.0 : 20.0 * log10(opk + 1e-12),
           (!normed && opk > 1.0) ? "   CLIPPED — lower level=" : "");
    printf("  non-convergences %ld\n", s.nonconv);
    printf("  %.1f s of audio in %.1f s  (%.2fx realtime)\n",
           (double)w.frames / w.rate, secs, (double)w.frames / w.rate / secs);

    wav_write(argv[2], out, w.frames, 1, w.rate);
    printf("  out  %s : mono float\n", argv[2]);
    return 0;
}
