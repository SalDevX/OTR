/* OnTheRoad amp-stage load test.
 *
 * Runs the inner loop the milestone-3 amp would run -- real shapes, real
 * transcendentals -- so its cost can be measured on the target machine before
 * the amp exists. Audio passes through untouched.
 *
 * Everything configurable is configurable because it is a real architectural
 * choice still open: oversampling ratio, port count, Newton iterations, and
 * dense LU versus block-Jacobi (an inexact Newton that keeps the full coupled
 * residual, so interstage loading stays exact and only the inner solve is
 * approximated).
 */

#include <lv2/core/lv2.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__SSE2__) || defined(__x86_64__)
#  include <xmmintrin.h>
#  define LT_HAVE_MXCSR 1
#endif

#define LT_URI "urn:saldev:ontheroad_load"

#define MNA     25
#define PMAX    14
#define NTRIODE 6
#define NTAP    160

/* Dempwolf-Zoelzer ECC83 */
#define TG   2.242e-3
#define TMU  103.2
#define TGAM 1.26
#define TC   3.40
#define TGG  6.177e-4
#define TXI  1.314
#define TCG  11.99

/* Jiles-Atherton, soft transformer steel */
#define JMU0 (4e-7 * 3.14159265358979323846)
#define JMS  1.70e6
#define JA   44.4
#define JK   47.7
#define JC   0.09
#define JAL  1.6e-5

typedef struct {
    const float* in;
    float*       out;
    const float* enable;
    const float* os;
    const float* ports;
    const float* iters;
    const float* solver;
    const float* partition;
    float*       cpu_mean;
    float*       cpu_peak;
    float*       ns_samp;

    double fs;

    double Ainv[MNA][MNA], twoC[MNA][MNA], x[MNA], w[MNA];
    double K[PMAX][PMAX], v[PMAX], iv[PMAX], D[PMAX][PMAX];
    double J[PMAX][PMAX], F[PMAX];
    double fir[NTAP], uph[NTAP], dnh[NTAP];
    int    up, dn;

    double Bp, Mp, gp;
    double sink;

    double acc_ns, acc_frames, peak_frac, mean_frac;
} LT;

/* ---- devices ------------------------------------------------------ */

static inline double softplus_e(double z, double c, double* e)
{
    *e = exp(-fabs(z));
    return ((z > 0.0 ? z : 0.0) + log1p(*e)) / c;
}

/* pow(s,X) = s*pow(s,X-1), so one pow serves the current and its derivative;
   the softplus and the sigmoid share one exp. Both are exact rewrites. */
static void triode(double vgk, double vpk, double* ig, double* ip,
                   double d[2][2])
{
    double eg, ek;
    const double zg = TCG * vgk;
    const double sg = softplus_e(zg, TCG, &eg);
    const double sgm_g = zg >= 0.0 ? 1.0 / (1.0 + eg) : eg / (1.0 + eg);

    const double u = vgk + vpk / TMU;
    const double zk = TC * u;
    const double sk = softplus_e(zk, TC, &ek);
    const double sgm_k = zk >= 0.0 ? 1.0 / (1.0 + ek) : ek / (1.0 + ek);

    const double pg = pow(sg, TXI - 1.0);
    const double pk = pow(sk, TGAM - 1.0);

    *ig = TGG * (sg * pg);
    const double ik = TG * (sk * pk);
    *ip = ik - *ig;

    const double dg = TGG * TXI * pg * sgm_g;
    const double dk = TG * TGAM * pk * sgm_k;
    d[0][0] = dg;      d[0][1] = 0.0;
    d[1][0] = dk - dg; d[1][1] = dk / TMU;
}

static inline double chi_ja(double h, double m, double delta)
{
    const double he = h + JAL * m;
    const double a = he / JA;
    double L, dL;
    if (fabs(a) < 1e-3) {
        L = a / 3.0 - a * a * a / 45.0;
        dL = 1.0 / 3.0 - a * a / 15.0;
    } else {
        const double s = sinh(a);
        L = 1.0 / tanh(a) - 1.0 / a;
        dL = 1.0 / (a * a) - 1.0 / (s * s);
    }
    const double man = JMS * L, dman = (JMS / JA) * dL;
    const double mirr = (m - JC * man) / (1.0 - JC);
    const double diff = man - mirr;
    const double dmirr = (delta * diff < 0.0) ? 0.0 : diff / (delta * JK);
    const double S = JC * dman + (1.0 - JC) * dmirr;
    return S / (1.0 - JAL * S);
}

static double core_solve(double B, double Bp, double Mp, double gp, double* g)
{
    const double dB = B - Bp;
    const double d = dB >= 0.0 ? 1.0 : -1.0;
    double M = Mp + gp * dB;
    for (int k = 0; k < 3; k++) {          /* measured mean was 2.8 */
        const double c = chi_ja(B / JMU0 - M, M, d);
        M = Mp + 0.5 * (gp + c / (JMU0 * (1.0 + c))) * dB;
    }
    const double c = chi_ja(B / JMU0 - M, M, d);
    *g = c / (JMU0 * (1.0 + c));
    return M;
}

/* ---- linear solves ------------------------------------------------ */

static void lu_solve(double A[PMAX][PMAX], double b[PMAX], int n)
{
    for (int c = 0; c < n; c++) {
        int p = c;
        for (int r = c + 1; r < n; r++)
            if (fabs(A[r][c]) > fabs(A[p][c])) p = r;
        if (p != c) {
            for (int j = 0; j < n; j++) {
                const double t = A[c][j]; A[c][j] = A[p][j]; A[p][j] = t;
            }
            const double t = b[c]; b[c] = b[p]; b[p] = t;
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
        double s = b[r];
        for (int j = r + 1; j < n; j++) s -= A[r][j] * b[j];
        b[r] = s / A[r][r];
    }
}

/* Block-Jacobi over the 2x2 device blocks: an inexact Newton. The residual
   still uses the full coupled K, so the converged answer and the interstage
   loading are unchanged; only the step direction is approximate. */
static void blk_solve(double A[PMAX][PMAX], double b[PMAX], int n, int sweeps)
{
    double y[PMAX];
    for (int s = 0; s < sweeps; s++) {
        for (int q = 0; q + 1 < n; q += 2) {
            const double a = A[q][q], bb = A[q][q + 1];
            const double c = A[q + 1][q], d = A[q + 1][q + 1];
            const double det = a * d - bb * c;
            const double r0 = b[q], r1 = b[q + 1];
            y[q] = (d * r0 - bb * r1) / det;
            y[q + 1] = (-c * r0 + a * r1) / det;
        }
        if (n & 1) y[n - 1] = b[n - 1] / A[n - 1][n - 1];
        for (int r = 0; r < n; r++) {
            double t = b[r];
            for (int c = 0; c < n; c++)
                if ((c >> 1) != (r >> 1)) t -= A[r][c] * y[c];
            b[r] = t;
        }
    }
    memcpy(b, y, sizeof(double) * (size_t)n);
}

/* Partitioned: each stage solved on its own against a Thevenin equivalent of
   its neighbours, instead of one simultaneous 13-port solve. The linear solve
   is O(n^3), so five small stages cost far less than one large one -- and the
   MNA shrinks with them, since each stage carries only its own nodes.
   Interstage loading becomes a per-sample linear equivalent rather than a full
   coupled solve; the error that introduces is measurable against the
   simultaneous version and has to be reported, not assumed away. */
#define NSTAGE 5
static const int STAGE_P[NSTAGE] = { 2, 2, 4, 4, 1 };   /* V1a V1b LTP PWR core */
#define STAGE_MNA 6

static double subsample_part(LT* p, double u, int budget, int iters, int blk)
{
    double t[STAGE_MNA];
    int base = 0;
    double outv = 0.0;

    for (int st = 0; st < NSTAGE; st++) {
        int np = STAGE_P[st];
        /* honour the port budget here too. Without this the control silently
           did nothing in partitioned mode and every setting measured the same
           five stages -- a sweep that looked like data and was not. */
        if (base >= budget) break;
        if (base + np > budget) np = budget - base;
        if (np <= 0) break;

        for (int r = 0; r < STAGE_MNA; r++) {
            double s = p->w[r];
            for (int c = 0; c < STAGE_MNA; c++) s += p->twoC[r][c] * p->x[c];
            t[r] = s;
        }
        t[0] += u;
        for (int r = 0; r < STAGE_MNA; r++) {
            double s = 0.0;
            for (int c = 0; c < STAGE_MNA; c++) s += p->Ainv[r][c] * t[c];
            t[r] = s;
        }

        for (int it = 0; it < iters; it++) {
            const int ntri = np / 2;
            for (int q = 0; q < ntri; q++) {
                double ig, ip, d[2][2];
                const int g = base + 2 * q;
                triode(p->v[g] * 0.01 - 2.0, 100.0 + p->v[g + 1], &ig, &ip, d);
                p->iv[g] = ig; p->iv[g + 1] = ip;
                p->D[g][g] = d[0][0];         p->D[g][g + 1] = d[0][1];
                p->D[g + 1][g] = d[1][0];     p->D[g + 1][g + 1] = d[1][1];
            }
            if (np == 1) {
                double g;
                const double B = p->Bp + 1.575e-6 * p->v[base];
                const double M = core_solve(B, p->Bp, p->Mp, p->gp, &g);
                p->iv[base] = (B / JMU0 - M) * 1e-4;
                p->D[base][base] = 1.575e-6 * 1e-4 * (1.0 / JMU0 - g);
            }
            double JJ[PMAX][PMAX], FF[PMAX];
            for (int r = 0; r < np; r++) {
                double f = p->v[base + r] - t[r % STAGE_MNA];
                for (int c = 0; c < np; c++)
                    f -= p->K[base + r][base + c] * p->iv[base + c];
                FF[r] = f;
                for (int c = 0; c < np; c++) {
                    double kd = 0.0;
                    const int lo = (c / 2) * 2;
                    const int hi = (lo + 1 < np) ? lo + 1 : lo;
                    for (int m = lo; m <= hi; m++)
                        kd += p->K[base + r][base + m] * p->D[base + m][base + c];
                    JJ[r][c] = (r == c ? 1.0 : 0.0) - kd;
                }
            }
            if (blk && np > 1) blk_solve(JJ, FF, np, 2);
            else               lu_solve(JJ, FF, np);
            for (int r = 0; r < np; r++) p->v[base + r] -= FF[r] * 0.5;
        }

        for (int r = 0; r < STAGE_MNA; r++) {
            double s = -p->w[r];
            for (int c = 0; c < STAGE_MNA; c++)
                s += p->twoC[r][c] * (t[c] - p->x[c]);
            p->w[r] = s;
        }
        for (int r = 0; r < STAGE_MNA; r++) p->x[r] = t[r];
        outv = t[3];
        u = outv;                       /* stage output feeds the next */
        base += np;
    }

    if (base > 0) {
        double g;
        const double B = p->Bp + 1.575e-6 * p->v[base - 1];
        p->Mp = core_solve(B, p->Bp, p->Mp, p->gp, &g);
        p->Bp = B; p->gp = g;
    }
    return outv;
}

/* ---- one oversampled subsample ------------------------------------ */

static double subsample(LT* p, double u, int np, int iters, int blk)
{
    double rhs[MNA], t[MNA];

    for (int r = 0; r < MNA; r++) {
        double s = p->w[r];
        for (int c = 0; c < MNA; c++) s += p->twoC[r][c] * p->x[c];
        rhs[r] = s;
    }
    rhs[0] += u;
    for (int r = 0; r < MNA; r++) {
        double s = 0.0;
        for (int c = 0; c < MNA; c++) s += p->Ainv[r][c] * rhs[c];
        t[r] = s;
    }

    const int ntri = (np - 1) / 2 < NTRIODE ? (np - 1) / 2 : NTRIODE;

    for (int it = 0; it < iters; it++) {
        memset(p->D, 0, sizeof p->D);
        for (int q = 0; q < ntri; q++) {
            double ig, ip, d[2][2];
            triode(p->v[2 * q] * 0.01 - 2.0, 100.0 + p->v[2 * q + 1],
                   &ig, &ip, d);
            p->iv[2 * q] = ig; p->iv[2 * q + 1] = ip;
            p->D[2 * q][2 * q]         = d[0][0];
            p->D[2 * q][2 * q + 1]     = d[0][1];
            p->D[2 * q + 1][2 * q]     = d[1][0];
            p->D[2 * q + 1][2 * q + 1] = d[1][1];
        }
        {
            const int q = np - 1;
            double g;
            const double B = p->Bp + 1.575e-6 * p->v[q];
            const double M = core_solve(B, p->Bp, p->Mp, p->gp, &g);
            p->iv[q] = (B / JMU0 - M) * 1e-4;
            p->D[q][q] = 1.575e-6 * 1e-4 * (1.0 / JMU0 - g);
        }
        for (int r = 0; r < np; r++) {
            double f = p->v[r] - t[r % MNA];
            for (int c = 0; c < np; c++) f -= p->K[r][c] * p->iv[c];
            p->F[r] = f;
            for (int c = 0; c < np; c++) {
                double kd = 0.0;
                const int lo = (c / 2) * 2;
                const int hi = (lo + 1 < np) ? lo + 1 : lo;
                for (int m = lo; m <= hi; m++) kd += p->K[r][m] * p->D[m][c];
                p->J[r][c] = (r == c ? 1.0 : 0.0) - kd;
            }
        }
        if (blk) blk_solve(p->J, p->F, np, 2);
        else     lu_solve(p->J, p->F, np);
        for (int r = 0; r < np; r++) p->v[r] -= p->F[r] * 0.5;
    }

    {
        double g;
        const double B = p->Bp + 1.575e-6 * p->v[np - 1];
        p->Mp = core_solve(B, p->Bp, p->Mp, p->gp, &g);
        p->Bp = B; p->gp = g;
    }

    for (int r = 0; r < MNA; r++) {
        double s = -p->w[r];
        for (int c = 0; c < MNA; c++) s += p->twoC[r][c] * (t[c] - p->x[c]);
        p->w[r] = s;
    }
    memcpy(p->x, t, sizeof p->x);
    return p->x[3];
}

/* ---- LV2 ---------------------------------------------------------- */

static LV2_Handle instantiate(const LV2_Descriptor* d, double rate,
                              const char* path, const LV2_Feature* const* f)
{
    (void)d; (void)path; (void)f;
    LT* p = (LT*)calloc(1, sizeof(LT));
    if (!p) return NULL;
    p->fs = rate;
    srand(1);
    for (int i = 0; i < MNA; i++)
        for (int j = 0; j < MNA; j++) {
            p->Ainv[i][j] = (rand() / (double)RAND_MAX - 0.5) * 1e-3;
            p->twoC[i][j] = (i == j) ? 1e-3 : 1e-6;
        }
    for (int i = 0; i < PMAX; i++)
        for (int j = 0; j < PMAX; j++)
            p->K[i][j] = (i == j) ? -1e3 : -1.0;
    for (int i = 0; i < NTAP; i++) p->fir[i] = 1.0 / NTAP;
    p->gp = 1.0 / JMU0;
    return (LV2_Handle)p;
}

static void connect_port(LV2_Handle h, uint32_t port, void* data)
{
    LT* p = (LT*)h;
    switch (port) {
        case 0: p->in       = (const float*)data; break;
        case 1: p->out      = (float*)data;       break;
        case 2: p->enable   = (const float*)data; break;
        case 3: p->os       = (const float*)data; break;
        case 4: p->ports    = (const float*)data; break;
        case 5: p->iters    = (const float*)data; break;
        case 6: p->solver   = (const float*)data; break;
        case 10: p->partition = (const float*)data; break;
        case 7: p->cpu_mean = (float*)data;       break;
        case 8: p->cpu_peak = (float*)data;       break;
        case 9: p->ns_samp  = (float*)data;       break;
    }
}

static void activate(LV2_Handle h)
{
    LT* p = (LT*)h;
    memset(p->x, 0, sizeof p->x);
    memset(p->w, 0, sizeof p->w);
    memset(p->v, 0, sizeof p->v);
    memset(p->uph, 0, sizeof p->uph);
    memset(p->dnh, 0, sizeof p->dnh);
    p->up = p->dn = 0;
    p->Bp = p->Mp = 0.0;
    p->gp = 1.0 / JMU0;
    p->acc_ns = p->acc_frames = 0.0;
    p->peak_frac = p->mean_frac = 0.0;
}

static void run(LV2_Handle h, uint32_t n)
{
    LT* p = (LT*)h;

    /* audio is passed through whatever happens, so this is safe to leave in
       a live chain while measuring */
    if (p->in && p->out && p->in != p->out)
        memmove(p->out, p->in, sizeof(float) * n);

    const int on = (!p->enable || *p->enable > 0.5f);
    if (!on || n == 0) {
        if (p->cpu_mean) *p->cpu_mean = 0.0f;
        if (p->cpu_peak) *p->cpu_peak = 0.0f;
        if (p->ns_samp)  *p->ns_samp  = 0.0f;
        return;
    }

    int os = p->os ? (int)(*p->os + 0.5f) : 4;
    if (os < 1) os = 1;
    if (os > 8) os = 8;
    int np = p->ports ? (int)(*p->ports + 0.5f) : 13;
    if (np < 3) np = 3;
    if (np > PMAX) np = PMAX;
    int iters = p->iters ? (int)(*p->iters + 0.5f) : 4;
    if (iters < 1) iters = 1;
    if (iters > 12) iters = 12;
    const int blk = (p->solver && *p->solver > 0.5f);
    const int part = (p->partition && *p->partition > 0.5f);

#ifdef LT_HAVE_MXCSR
    const unsigned mxcsr = _mm_getcsr();
    _mm_setcsr(mxcsr | 0x8040u);
#endif

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);

    const int taps = NTAP / os;
    for (uint32_t i = 0; i < n; ++i) {
        p->uph[p->up] = (double)p->out[i];
        if (++p->up == NTAP) p->up = 0;
        for (int ph = 0; ph < os; ph++) {
            double s = 0.0;
            int idx = p->up;
            for (int k = 0; k < taps; k++) {
                idx = idx ? idx - 1 : NTAP - 1;
                s += p->fir[k * os + ph] * p->uph[idx];
            }
            p->dnh[p->dn] = part ? subsample_part(p, s * os, np, iters, blk)
                                 : subsample(p, s * os, np, iters, blk);
            if (++p->dn == NTAP) p->dn = 0;
        }
        double s = 0.0;
        int idx = p->dn;
        for (int k = 0; k < NTAP; k++) {
            idx = idx ? idx - 1 : NTAP - 1;
            s += p->fir[k] * p->dnh[idx];
        }
        p->sink += s;
    }

    clock_gettime(CLOCK_MONOTONIC, &t1);

#ifdef LT_HAVE_MXCSR
    _mm_setcsr(mxcsr);
#endif

    const double ns = (double)(t1.tv_sec - t0.tv_sec) * 1e9
                    + (double)(t1.tv_nsec - t0.tv_nsec);
    const double avail = (double)n / p->fs * 1e9;      /* block deadline */
    const double frac = ns / avail * 100.0;

    if (frac > p->peak_frac) p->peak_frac = frac;
    p->acc_ns += ns;
    p->acc_frames += n;
    p->mean_frac = p->acc_ns / (p->acc_frames / p->fs * 1e9) * 100.0;

    /* keep the accumulator from ageing into insensitivity over a long take */
    if (p->acc_frames > p->fs * 20.0) {
        p->acc_ns *= 0.5;
        p->acc_frames *= 0.5;
    }

    if (p->cpu_mean) *p->cpu_mean = (float)p->mean_frac;
    if (p->cpu_peak) *p->cpu_peak = (float)p->peak_frac;
    if (p->ns_samp)  *p->ns_samp  = (float)(ns / n);

    /* the sink is consumed here so the optimiser cannot delete the work */
    if (!isfinite(p->sink)) p->sink = 0.0;
    if (p->out && n) p->out[0] += (float)(p->sink * 1e-300);
}

static void cleanup(LV2_Handle h) { free(h); }

static const LV2_Descriptor descriptor = {
    LT_URI, instantiate, connect_port, activate, run, NULL, cleanup, NULL
};

LV2_SYMBOL_EXPORT
const LV2_Descriptor* lv2_descriptor(uint32_t i)
{
    return i == 0 ? &descriptor : NULL;
}
