/* otr-offline -- run the shipping .so over a WAV with no host and no deadline.
 *
 * This exists so every claim about the DSP can be checked against the same
 * binary the user loads, on the same audio, without JACK or REAPER in the
 * way. The plugin is dlopen'd exactly as a host would load it, every port is
 * connected, and control values come from the TTL defaults unless overridden.
 *
 *   otr-offline in.wav out.wav [sym=value ...] [--rate 48000] [--block 256]
 *   otr-offline in.wav /dev/null spk_on=0        (A/B against a second run)
 *
 * The notify port is an atom sequence; it gets a real buffer with a valid
 * empty-sequence header so the plugin's forge has somewhere legal to write.
 * Without the URID map feature the plugin skips the forge entirely, which is
 * what we want here -- no scope traffic in the measurement.
 */

#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <x86intrin.h>

#include <lv2/core/lv2.h>
#include "ports.inc"

/* ---- WAV ---------------------------------------------------------- */

typedef struct { int rate, chans, bits, isfloat; long frames; float* d; } Wav;

static uint32_t rd32(const uint8_t* p){ return (uint32_t)p[0]|((uint32_t)p[1]<<8)
    |((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24); }
static uint16_t rd16(const uint8_t* p){ return (uint16_t)((uint32_t)p[0]|((uint32_t)p[1]<<8)); }

static int wav_read(const char* path, Wav* w)
{
    FILE* f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); return 0; }
    fseek(f, 0, SEEK_END); const long sz = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* b = (uint8_t*)malloc((size_t)sz);
    if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return 0; }
    fclose(f);
    if (memcmp(b, "RIFF", 4) || memcmp(b + 8, "WAVE", 4)) {
        fprintf(stderr, "%s is not RIFF/WAVE\n", path); free(b); return 0; }
    long p = 12, dpos = -1; uint32_t dlen = 0;
    memset(w, 0, sizeof *w);
    while (p + 8 <= sz) {
        const uint32_t id = rd32(b + p), len = rd32(b + p + 4);
        if (!memcmp(&id, "fmt ", 4)) {
            const uint16_t fmt = rd16(b + p + 8);
            w->chans = rd16(b + p + 10);
            w->rate  = (int)rd32(b + p + 12);
            w->bits  = rd16(b + p + 22);
            w->isfloat = (fmt == 3) || (fmt == 0xFFFE && w->bits == 32);
        } else if (!memcmp(&id, "data", 4)) { dpos = p + 8; dlen = len; }
        p += 8 + len + (len & 1);
    }
    if (dpos < 0) { fprintf(stderr, "no data chunk\n"); free(b); return 0; }
    const int bps = w->bits / 8;
    w->frames = (long)dlen / (bps * w->chans);
    w->d = (float*)malloc(sizeof(float) * (size_t)w->frames * (size_t)w->chans);
    const uint8_t* s = b + dpos;
    for (long i = 0; i < w->frames * w->chans; i++) {
        if (w->isfloat)       memcpy(&w->d[i], s + i * 4, 4);
        else if (w->bits == 16) w->d[i] = (float)(int16_t)rd16(s + i * 2) / 32768.0f;
        else if (w->bits == 24) {
            int32_t v = (int32_t)((uint32_t)s[i*3] << 8 | (uint32_t)s[i*3+1] << 16
                                | (uint32_t)s[i*3+2] << 24);
            w->d[i] = (float)(v >> 8) / 8388608.0f;
        } else if (w->bits == 32) w->d[i] = (float)(int32_t)rd32(s + i * 4) / 2147483648.0f;
    }
    free(b);
    return 1;
}

static void wav_write(const char* path, const float* d, long n, int rate)
{
    if (!strcmp(path, "/dev/null")) return;
    FILE* f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "cannot write %s\n", path); return; }
    const uint32_t dl = (uint32_t)(n * 4), rl = 36 + dl;
    const uint32_t br = (uint32_t)rate * 4;
    fwrite("RIFF", 1, 4, f); fwrite(&rl, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    uint32_t c16 = 16; uint16_t fmt = 3, ch = 1, ba = 4, bits = 32;
    uint32_t sr = (uint32_t)rate;
    fwrite(&c16,4,1,f); fwrite(&fmt,2,1,f); fwrite(&ch,2,1,f); fwrite(&sr,4,1,f);
    fwrite(&br,4,1,f); fwrite(&ba,2,1,f); fwrite(&bits,2,1,f);
    fwrite("data",1,4,f); fwrite(&dl,4,1,f); fwrite(d,4,(size_t)n,f);
    fclose(f);
}

/* ---- main --------------------------------------------------------- */

int main(int argc, char** argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s in.wav out.wav [sym=value ...] "
                        "[--so path] [--block N]\n", argv[0]);
        return 1;
    }
    const char* sopath = "./OnTheRoad_v3.so";
    const char* sweep = NULL;   /* port to wiggle every block, as a drag does */
    const char* tog = NULL;     /* port to flip mid-render, to catch switch spikes */
    long block = 256;

    float val[N_PORTDEFS];
    for (int i = 0; i < N_PORTDEFS; i++) val[i] = PORTS[i].def;

    for (int a = 3; a < argc; a++) {
        if (!strcmp(argv[a], "--so") && a + 1 < argc) { sopath = argv[++a]; continue; }
        if (!strcmp(argv[a], "--block") && a + 1 < argc) { block = atol(argv[++a]); continue; }
        if (!strcmp(argv[a], "--sweep") && a + 1 < argc) { sweep = argv[++a]; continue; }
        if (!strcmp(argv[a], "--toggle") && a + 1 < argc) { tog = argv[++a]; continue; }
        char* eq = strchr(argv[a], '=');
        if (!eq) { fprintf(stderr, "bad option %s\n", argv[a]); return 1; }
        *eq = 0;
        int hit = -1;
        for (int i = 0; i < N_PORTDEFS; i++)
            if (!strcmp(PORTS[i].sym, argv[a])) hit = i;
        if (hit < 0) { fprintf(stderr, "unknown port %s\n", argv[a]); return 1; }
        val[hit] = (float)atof(eq + 1);
        fprintf(stderr, "  set %-14s = %g\n", PORTS[hit].sym, val[hit]);
    }

    Wav w;
    if (!wav_read(argv[1], &w)) return 1;
    fprintf(stderr, "  in   %s : %ld frames, %d ch, %d Hz\n",
            argv[1], w.frames, w.chans, w.rate);

    void* lib = dlopen(sopath, RTLD_NOW);
    if (!lib) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
    const LV2_Descriptor* (*desc_fn)(uint32_t) =
        (const LV2_Descriptor* (*)(uint32_t))dlsym(lib, "lv2_descriptor");
    if (!desc_fn) { fprintf(stderr, "no lv2_descriptor\n"); return 1; }
    const LV2_Descriptor* d = desc_fn(0);
    if (!d) { fprintf(stderr, "descriptor 0 is null\n"); return 1; }

    const LV2_Feature* const features[] = { NULL };
    LV2_Handle h = d->instantiate(d, (double)w.rate, "./", features);
    if (!h) { fprintf(stderr, "instantiate failed\n"); return 1; }

    float* in  = (float*)calloc((size_t)block, sizeof(float));
    float* out = (float*)calloc((size_t)block, sizeof(float));
    /* an atom sequence buffer with a legal empty header */
    uint8_t* notify = (uint8_t*)calloc(8192, 1);
    ((uint32_t*)notify)[0] = 0;           /* size    */
    ((uint32_t*)notify)[1] = 0;           /* type    */

    for (int i = 0; i < N_PORTDEFS; i++) {
        switch (PORTS[i].type) {
        case 'A': d->connect_port(h, (uint32_t)PORTS[i].idx,
                                  PORTS[i].idx == 0 ? in : out); break;
        case 'M': d->connect_port(h, (uint32_t)PORTS[i].idx, notify); break;
        default:  d->connect_port(h, (uint32_t)PORTS[i].idx, &val[i]); break;
        }
    }
    if (d->activate) d->activate(h);

    float* res = (float*)malloc(sizeof(float) * (size_t)w.frames);
    const long nblk = (w.frames + block - 1) / block;
    unsigned long long* bc =
        (unsigned long long*)malloc(sizeof(unsigned long long) * (size_t)nblk);
    /* Toggle test: flip a switch twice mid-render and compare the peak just
       after each flip against the steady-state peak. A switch that strands
       reactive state shows up here as a burst nothing else explains. */
    int tog_i = -1;
    long tog_at[2] = { 0, 0 };
    if (tog) {
        for (int i = 0; i < N_PORTDEFS; i++)
            if (!strcmp(PORTS[i].sym, tog)) tog_i = i;
        if (tog_i < 0) { fprintf(stderr, "unknown toggle port %s\n", tog); return 1; }
        tog_at[0] = w.frames / 3;
        tog_at[1] = (2 * w.frames) / 3;
    }
    int sweep_i = -1;
    if (sweep) {
        for (int i = 0; i < N_PORTDEFS; i++)
            if (!strcmp(PORTS[i].sym, sweep)) sweep_i = i;
        if (sweep_i < 0) { fprintf(stderr, "unknown sweep port %s\n", sweep); return 1; }
        fprintf(stderr, "  sweeping %s every block\n", sweep);
    }
    long done = 0, bi = 0;
    while (done < w.frames) {
        long n = w.frames - done; if (n > block) n = block;
        for (long i = 0; i < n; i++) in[i] = w.d[(done + i) * w.chans];
        /* Emulate a knob drag: the host writes a new value every block, so
           any refactor keyed on "did this change" fires every block. That is
           the condition a static render can never reproduce. */
        if (sweep_i >= 0) {
            const float lo = PORTS[sweep_i].def * 0.85f + 0.001f;
            const float hi = PORTS[sweep_i].def * 1.15f + 0.002f;
            const double ph = (double)(bi % 200) / 200.0;
            val[sweep_i] = lo + (float)((hi - lo) * ph);
        }
        if (tog_i >= 0) {
            for (int k = 0; k < 2; k++)
                if (done <= tog_at[k] && done + n > tog_at[k]) {
                    val[tog_i] = (val[tog_i] > 0.5f) ? 0.0f : 1.0f;
                    fprintf(stderr, "    (flip %d at %.2f s -> %g)\n",
                            k + 1, (double)done / w.rate, val[tog_i]);
                }
        }
        ((uint32_t*)notify)[0] = 0;
        const unsigned long long t0 = __rdtsc();
        d->run(h, (uint32_t)n);
        bc[bi++] = __rdtsc() - t0;
        memcpy(res + done, out, sizeof(float) * (size_t)n);
        done += n;
    }
    /* per-block cost distribution: a periodic spike shows up here as a tail
       that a mean cannot see */
    {
        unsigned long long* s =
            (unsigned long long*)malloc(sizeof(unsigned long long) * (size_t)bi);
        memcpy(s, bc, sizeof(unsigned long long) * (size_t)bi);
        for (long a = 1; a < bi; a++) {          /* insertion sort, offline */
            unsigned long long v = s[a]; long b = a - 1;
            while (b >= 0 && s[b] > v) { s[b+1] = s[b]; b--; }
            s[b+1] = v;
        }
        const double med = (double)s[bi/2];
        fprintf(stderr, "  blocks %ld of %ld frames\n", bi, block);
        fprintf(stderr, "  cycles/block  p50 %.0f  p90 %.0f  p99 %.0f  "
                        "p99.9 %.0f  max %.0f\n",
                med, (double)s[(long)(bi*0.90)], (double)s[(long)(bi*0.99)],
                (double)s[(long)(bi*0.999)], (double)s[bi-1]);
        fprintf(stderr, "  spike ratio   p99/p50 %.2fx   max/p50 %.2fx\n",
                (double)s[(long)(bi*0.99)] / med, (double)s[bi-1] / med);
        long over2 = 0, over3 = 0;
        for (long a = 0; a < bi; a++) {
            if ((double)bc[a] > 2.0 * med) over2++;
            if ((double)bc[a] > 3.0 * med) over3++;
        }
        fprintf(stderr, "  blocks over 2x median: %ld    over 3x: %ld\n",
                over2, over3);
        /* where are the worst ones? */
        fprintf(stderr, "  worst blocks at t = ");
        for (long k = 0; k < 8; k++) {
            long wi = -1; unsigned long long wv = 0;
            for (long a = 0; a < bi; a++) if (bc[a] > wv) { wv = bc[a]; wi = a; }
            fprintf(stderr, "%.2fs(%.1fx) ", wi * (double)block / w.rate,
                    (double)wv / med);
            bc[wi] = 0;
        }
        fprintf(stderr, "\n");
        free(s);
    }
    if (d->deactivate) d->deactivate(h);
    d->cleanup(h);

    if (tog_i >= 0) {
        const long win = (long)(0.20 * w.rate);      /* 200 ms after a flip */
        double base = 0.0, burst[2] = { 0.0, 0.0 };
        for (long i = 0; i < w.frames; i++) {
            const int in0 = (i >= tog_at[0] && i < tog_at[0] + win);
            const int in1 = (i >= tog_at[1] && i < tog_at[1] + win);
            const double v = fabs(res[i]);
            if (in0) { if (v > burst[0]) burst[0] = v; }
            else if (in1) { if (v > burst[1]) burst[1] = v; }
            else if (v > base) base = v;
        }
        fprintf(stderr, "  TOGGLE %-12s steady %.4f | after flip1 %.4f (x%.2f)"
                        " | after flip2 %.4f (x%.2f)%s\n",
                PORTS[tog_i].sym, base, burst[0], base > 0 ? burst[0]/base : 0.0,
                burst[1], base > 0 ? burst[1]/base : 0.0,
                (base > 0 && (burst[0] > 2*base || burst[1] > 2*base))
                    ? "   <-- SPIKE" : "");
    }

    double peak = 0.0, sum = 0.0;
    long bad = 0;
    for (long i = 0; i < w.frames; i++) {
        const double v = res[i];
        if (!(v == v) || fabs(v) > 1e6) bad++;
        if (fabs(v) > peak) peak = fabs(v);
        sum += v * v;
    }
    fprintf(stderr, "  out  %s : peak %.4f  rms %.5f  (%.2f dBFS)  nonfinite %ld\n",
            argv[2], peak, sqrt(sum / (double)w.frames),
            20.0 * log10(peak > 0 ? peak : 1e-12), bad);
    wav_write(argv[2], res, w.frames, w.rate);
    return 0;
}
