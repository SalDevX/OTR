/* OnTheRoad 0.0 — Fender FMV tone stack, nodal DK method.
 *
 * Milestone 1: the network is linear, so there is no Newton solve yet. The
 * MNA system is assembled from the topology, capacitors are discretised with
 * the trapezoidal rule, and each sample is one matrix-vector solve against a
 * precomputed inverse.
 *
 * Matched to ngspice on the same netlist to within 0.072 dB, 20 Hz - 15 kHz.
 *
 * Node ordering (ground excluded, so it never appears in the matrix):
 *   0 in    1 t (top of treble pot)   2 s (after slope resistor)
 *   3 out   4 b (treble bottom / bass top)   5 m (bass bottom / mid top)
 *   6 input source current
 */

#include <lv2/core/lv2.h>
#include <lv2/atom/atom.h>
#include <lv2/atom/forge.h>
#include <lv2/urid/urid.h>
#include "ts.h"
#include "amp3.h"
#include "fir.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#if defined(__SSE2__) || defined(__x86_64__)
#  include <xmmintrin.h>
#  define OTR_HAVE_MXCSR 1
#endif

#define OTR_URI "urn:saldev:otrwavelab_v0"

/* ---- scope -----------------------------------------------------------
 * A tuning aid, so what matters is that the trace is stable and that peaks
 * survive decimation -- a scope that samples every Nth point hides exactly
 * the clipped corners you are trying to look at. Each displayed point is
 * therefore the largest-magnitude sample in its bucket, and the frame is
 * aligned to a rising zero crossing so the waveform stands still.
 */
#define SCOPE_URI_FRAME OTR_URI "#scopeFrame"
#define SCOPE_URI_DATA  OTR_URI "#scopeData"
#define SCOPE_URI_PEAK  OTR_URI "#scopePeak"
#define SCOPE_URI_RMS   OTR_URI "#scopeRms"
#define SCOPE_URI_FS    OTR_URI "#scopeFs"
#define SCOPE_URI_DEC   OTR_URI "#scopeDec"

#define SCOPE_N      256
#define SCOPE_RING   32768          /* power of two: index masking      */
#define SCOPE_MAXDEC 64
#define SCOPE_HZ     25.0
/* The scope is disengaged in the UI (its panel is PANEL_OFF). Emitting frames
   anyway cost the UI a full re-render 25 times a second -- the direct cause of
   the intermittent crackling, since each of those repaints ran 4-60 ms against
   a 5.33 ms audio deadline. The plumbing is left intact exactly as it was:
   set this to 1 and the scope works again. */
#define OTR_SCOPE_EMIT 0
#define SCOPE_BYTES  (SCOPE_N * 4 + 256)

#define N       7          /* 6 nodes + 1 source current */
#define NODE_IN 0
#define NODE_T  1
#define NODE_S  2
#define NODE_OUT 3
#define NODE_B  4
#define NODE_M  5
#define ROW_V   6

/* Blackface component values. */
#define RT_VAL  250e3      /* treble pot   */
#define RB_VAL  250e3      /* bass pot     */
#define RM_10K   10e3      /* mid pot, stock               */
#define RM_WIDE   2.5      /* Wide Mid switch: the common 25k modification,
                              kept as a ratio so baking a new pot value in
                              does not silently change what the switch does */
#define RS_VAL  100e3      /* slope resistor */
#define C1_VAL  250e-12    /* treble cap   */
#define C2_VAL  100e-9     /* bass cap     */
#define C3_VAL   47e-9     /* mid cap      */

#define POT_EPS 1e-4

/* Every component in both networks is a control port. The values below are
   the stock parts; the ports carry them in the units a schematic uses
   (kohm, nF, pF) so what is dialled in can be read straight off and baked
   back into the source. */
typedef struct {
    double rt, rb, rm, rs, c1, c2, c3;
} StackParts;

#define N_TWEAK 19          /* ports 10..28 */

/* Wave Lab adds the milestone-3 power stage after the tone stack. Ports 0..31
   are byte-for-byte the OnTheRoad layout so a preset or automation lane from
   the pedal maps unchanged; everything new is appended. */
#define P_AMP_ON     32
#define P_AMP_DRIVE  33
#define P_AMP_MASTER 34
#define P_AMP_GAP    35
#define P_AMP_AREA   36
#define P_AMP_TURNS  37
#define P_AMP_RK     38
#define P_AMP_VPP    39
#define P_AMP_HYST   40
#define P_AMP_FLUX   41
#define P_DIODE_LIFT 42
#define N_PORTS      43

typedef struct {
    const float* in;
    float*       out;
    const float* treble;
    const float* bass;
    const float* mid;
    const float* level;
    const float* mid_pot;
    const float* drive;
    const float* clip_on;
    const float* real_op;
    const float* tweak[N_TWEAK];    /* ports 10..28, schematic order */
    float        last_tweak[N_TWEAK];

    const float*       scope_time;
    const float*       scope_src;
    LV2_Atom_Sequence* notify;
    LV2_URID_Map*      map;
    LV2_Atom_Forge     forge;
    struct { LV2_URID frame, data, peak, rms, fs, dec, Float; } urid;
    float  ring[SCOPE_RING];
    int    ring_w;
    double since_emit;

    double fs;

    /* TS-808 clipping stage, oversampled OTR_OS times */
    TSStage ts;
    float   last_drive, last_rop;
    double  up_hist[OTR_PH];        /* input history, base rate  */
    double  dn_hist[OTR_NTAP];      /* clipper output, OS rate   */
    int     up_pos, dn_pos;

    double Ainv[N][N];     /* inverse of (G + 2 fs C)            */
    double twoC[N][N];     /* 2 fs C, sparse but kept dense here */
    double x[N], w[N];     /* solution and integrator state      */

    float  last_t, last_b, last_m, last_mp;
    StackParts sp;
    int    primed;

    /* ---- Wave Lab: power tube + gapped hysteretic output transformer ---- */
    const float* amp_on;
    const float* amp_drive;
    const float* amp_master;
    const float* amp_gap;
    const float* amp_area;
    const float* amp_turns;
    const float* amp_rk;
    const float* amp_vpp;
    const float* amp_hyst;
    float*       amp_flux;          /* output: core flux, % of saturation */
    const float* diode_lift;        /* D1/D2 out of the feedback loop     */
    float        last_lift;
    AmpStage     amp;
    float        last_amp[6];       /* gap, area, turns, rk, vpp, hyst     */
    int          amp_primed;
    double       flux_pk;           /* decayed peak, for the meter         */
} OTR;

/* ---- small dense helpers ------------------------------------------- */

static void stamp(double M[N][N], int a, int b, double g)
{
    /* -1 means ground: it is not a matrix row */
    if (a >= 0) M[a][a] += g;
    if (b >= 0) M[b][b] += g;
    if (a >= 0 && b >= 0) { M[a][b] -= g; M[b][a] -= g; }
}

/* Gauss-Jordan with partial pivoting. N is 7, so this is not worth
   optimising; it only runs when a control moves. */
static int invert(double src[N][N], double dst[N][N])
{
    double a[N][2 * N];
    for (int i = 0; i < N; i++) {
        for (int j = 0; j < N; j++) { a[i][j] = src[i][j]; a[i][N + j] = 0.0; }
        a[i][N + i] = 1.0;
    }
    for (int c = 0; c < N; c++) {
        int piv = c;
        for (int r = c + 1; r < N; r++)
            if (fabs(a[r][c]) > fabs(a[piv][c])) piv = r;
        if (fabs(a[piv][c]) < 1e-18) return 0;
        if (piv != c)
            for (int j = 0; j < 2 * N; j++) {
                double tmp = a[c][j]; a[c][j] = a[piv][j]; a[piv][j] = tmp;
            }
        const double inv = 1.0 / a[c][c];
        for (int j = 0; j < 2 * N; j++) a[c][j] *= inv;
        for (int r = 0; r < N; r++) {
            if (r == c) continue;
            const double f = a[r][c];
            if (f == 0.0) continue;
            for (int j = 0; j < 2 * N; j++) a[r][j] -= f * a[c][j];
        }
    }
    for (int i = 0; i < N; i++)
        for (int j = 0; j < N; j++) dst[i][j] = a[i][N + j];
    return 1;
}

/* Rebuild the system for a set of pot positions. Costs one 7x7 inverse and
   runs only when a control actually changes, not per sample. */
static void rebuild(OTR* p, double t, double b, double m, int wide_mid)
{
    const StackParts* q = &p->sp;
    double G[N][N] = {{0}}, Cm[N][N] = {{0}};

    if (t < POT_EPS)     t = POT_EPS;
    if (t > 1 - POT_EPS) t = 1 - POT_EPS;
    if (b < POT_EPS)     b = POT_EPS;
    if (b > 1 - POT_EPS) b = 1 - POT_EPS;
    if (m < POT_EPS)     m = POT_EPS;
    if (m > 1 - POT_EPS) m = 1 - POT_EPS;

    /* the mid-pot switch stays a x2.5 shortcut on top of the pot value */
    const double RM_VAL = q->rm * (wide_mid ? RM_WIDE : 1.0);

    stamp(G,  NODE_IN, NODE_S,  1.0 / q->rs);
    stamp(G,  NODE_T,  NODE_OUT, 1.0 / (q->rt * (1.0 - t)));
    stamp(G,  NODE_OUT, NODE_B,  1.0 / (q->rt * t));
    stamp(G,  NODE_B,  NODE_M,  1.0 / (q->rb * b));
    stamp(G,  NODE_M,  -1,      1.0 / (RM_VAL * m));

    stamp(Cm, NODE_IN, NODE_T,  q->c1);
    stamp(Cm, NODE_S,  NODE_B,  q->c2);
    stamp(Cm, NODE_S,  NODE_M,  q->c3);

    /* ideal voltage source from `in` to ground */
    G[ROW_V][NODE_IN] += 1.0;
    G[NODE_IN][ROW_V] += 1.0;

    double A[N][N];
    for (int i = 0; i < N; i++)
        for (int j = 0; j < N; j++) {
            p->twoC[i][j] = 2.0 * p->fs * Cm[i][j];
            A[i][j] = G[i][j] + p->twoC[i][j];
        }
    invert(A, p->Ainv);
}

/* The cathode bypass is 100 uF into 278 ohm -- 28 ms -- and the gapped core
   needs its DC operating point before it means anything. Settling one second
   of silence at instantiate keeps the first note the user plays from landing
   on a stage that is still charging. */
/* Settle the tube's bias before the first note.
 *
 * This used to run a full second of amp_step: 23.8 ms of solid compute inside
 * instantiate(), against a 5.33 ms block deadline at 48k/256. Measured, the
 * bias is fully settled after 200 ms -- plate 350.000060 V against
 * 350.000000 V at a second, core flux differing by 4.5e-8 of saturation -- so
 * 800 ms of that was waste. 200 ms costs ~4.8 ms.
 *
 * Spreading the settle across the first blocks instead was tried and reverted:
 * it needs the stage bypassed and muted while it runs, and even then the
 * settled state did not match settling in silence (-45.9 dB against the old
 * behaviour). Not worth an audio change to save 4.8 ms once. */
#define AMP_SETTLE_SEC 0.20

static void amp_settle(OTR* p)
{
    const long n = (long)(AMP_SETTLE_SEC * p->fs);
    for (long k = 0; k < n; k++) amp_step(&p->amp, 0.0);
    p->amp.nonconv = 0;
    p->amp_primed = 1;
}

/* ---- LV2 ----------------------------------------------------------- */

static LV2_Handle instantiate(const LV2_Descriptor* d, double rate,
                              const char* path, const LV2_Feature* const* f)
{
    (void)d; (void)path;
    OTR* p = (OTR*)calloc(1, sizeof(OTR));
    if (!p) return NULL;
    for (int i = 0; f && f[i]; i++)
        if (!strcmp(f[i]->URI, LV2_URID__map)) p->map = (LV2_URID_Map*)f[i]->data;
    if (p->map) {
        p->urid.frame = p->map->map(p->map->handle, SCOPE_URI_FRAME);
        p->urid.data  = p->map->map(p->map->handle, SCOPE_URI_DATA);
        p->urid.peak  = p->map->map(p->map->handle, SCOPE_URI_PEAK);
        p->urid.rms   = p->map->map(p->map->handle, SCOPE_URI_RMS);
        p->urid.fs    = p->map->map(p->map->handle, SCOPE_URI_FS);
        p->urid.dec   = p->map->map(p->map->handle, SCOPE_URI_DEC);
        p->urid.Float = p->map->map(p->map->handle, LV2_ATOM__Float);
        lv2_atom_forge_init(&p->forge, p->map);
    }
    p->fs = rate;
    p->sp = (StackParts){ RT_VAL, RB_VAL, RM_10K, RS_VAL, C1_VAL, C2_VAL, C3_VAL };
    rebuild(p, 0.5, 0.5, 0.5, 0);
    ts_init(&p->ts, rate * OTR_OS, 0.5, 1);
    p->last_drive = 0.5f;
    p->last_rop = 1.0f;

    /* The power stage runs at base rate. Measured (render/compare): the
       single-ended residual against the 8x push-pull reference is -9.32 dB at
       1x, 2x and 4x identically, so oversampling this stage buys nothing and
       is not offered. The TS clipper keeps its own OTR_OS path. */
    amp_init(&p->amp, rate);
    amp_settle(p);
    return (LV2_Handle)p;
}

static void connect_port(LV2_Handle h, uint32_t port, void* data)
{
    OTR* p = (OTR*)h;
    switch (port) {
        case 0: p->in = (const float*)data; break;
        case 1: p->out = (float*)data; break;
        case 2: p->treble = (const float*)data; break;
        case 3: p->bass = (const float*)data; break;
        case 4: p->mid = (const float*)data; break;
        case 5: p->level = (const float*)data; break;
        case 6: p->mid_pot = (const float*)data; break;
        case 7: p->drive = (const float*)data; break;
        case 8: p->clip_on = (const float*)data; break;
        case 9: p->real_op = (const float*)data; break;
        case 29: p->scope_time = (const float*)data; break;
        case 30: p->scope_src  = (const float*)data; break;
        case 31: p->notify = (LV2_Atom_Sequence*)data; break;
        case P_AMP_ON:     p->amp_on     = (const float*)data; break;
        case P_AMP_DRIVE:  p->amp_drive  = (const float*)data; break;
        case P_AMP_MASTER: p->amp_master = (const float*)data; break;
        case P_AMP_GAP:    p->amp_gap    = (const float*)data; break;
        case P_AMP_AREA:   p->amp_area   = (const float*)data; break;
        case P_AMP_TURNS:  p->amp_turns  = (const float*)data; break;
        case P_AMP_RK:     p->amp_rk     = (const float*)data; break;
        case P_AMP_VPP:    p->amp_vpp    = (const float*)data; break;
        case P_AMP_HYST:   p->amp_hyst   = (const float*)data; break;
        case P_AMP_FLUX:   p->amp_flux   = (float*)data; break;
        case P_DIODE_LIFT: p->diode_lift = (const float*)data; break;
        default:
            if (port >= 10 && port < 10 + N_TWEAK)
                p->tweak[port - 10] = (const float*)data;
            break;
    }
}

static void activate(LV2_Handle h)
{
    OTR* p = (OTR*)h;
    memset(p->x, 0, sizeof p->x);
    memset(p->w, 0, sizeof p->w);
    memset(p->up_hist, 0, sizeof p->up_hist);
    memset(p->dn_hist, 0, sizeof p->dn_hist);
    p->up_pos = p->dn_pos = 0;
    ts_reset(&p->ts);
    memset(p->ring, 0, sizeof p->ring);
    p->ring_w = 0;
    p->since_emit = 0.0;
    p->primed = 0;
}

/* Most recent rising zero crossing at or before `from`, searched back up to
   `span` samples. Returns `from` unchanged when the signal never crosses,
   which free-runs the trace rather than freezing it. */
static int scope_trigger(const OTR* p, int from, int span, float hyst)
{
    int armed = 0;
    for (int k = 0; k < span; k++) {
        const int i = (from - k) & (SCOPE_RING - 1);
        const float v = p->ring[i];
        if (v > hyst) { armed = 1; continue; }
        if (armed && v <= 0.0f) return i;
    }
    return from;
}

static void scope_emit(OTR* p)
{
    int dec = (int)(p->scope_time ? *p->scope_time : 4.0f);
    if (dec < 1) dec = 1;
    if (dec > SCOPE_MAXDEC) dec = SCOPE_MAXDEC;

    const int want  = SCOPE_N * dec;
    int       start = (p->ring_w - want) & (SCOPE_RING - 1);

    float peak = 0.0f;
    double ss = 0.0;
    for (int k = 0; k < want; k++) {
        const float v = p->ring[(start + k) & (SCOPE_RING - 1)];
        const float a = fabsf(v);
        if (a > peak) peak = a;
        ss += (double)v * v;
    }

    /* Align to a rising edge so the trace stands still. Searching backwards
       keeps the frame inside data already captured. */
    if (peak > 1e-6f) {
        const int span = (SCOPE_RING - want - 4 < 4096) ? SCOPE_RING - want - 4 : 4096;
        if (span > 0) start = scope_trigger(p, start, span, peak * 0.25f);
    }

    float pts[SCOPE_N];
    for (int k = 0; k < SCOPE_N; k++) {
        float best = 0.0f, bmag = -1.0f;
        for (int j = 0; j < dec; j++) {
            const float v = p->ring[(start + k * dec + j) & (SCOPE_RING - 1)];
            const float a = fabsf(v);
            if (a > bmag) { bmag = a; best = v; }
        }
        pts[k] = best;
    }

    LV2_Atom_Forge_Frame fr;
    lv2_atom_forge_frame_time(&p->forge, 0);
    lv2_atom_forge_object(&p->forge, &fr, 0, p->urid.frame);
    lv2_atom_forge_key(&p->forge, p->urid.peak);
    lv2_atom_forge_float(&p->forge, peak);
    lv2_atom_forge_key(&p->forge, p->urid.rms);
    lv2_atom_forge_float(&p->forge, (float)sqrt(ss / want));
    lv2_atom_forge_key(&p->forge, p->urid.fs);
    lv2_atom_forge_float(&p->forge, (float)p->fs);
    lv2_atom_forge_key(&p->forge, p->urid.dec);
    lv2_atom_forge_int(&p->forge, dec);
    lv2_atom_forge_key(&p->forge, p->urid.data);
    lv2_atom_forge_vector(&p->forge, sizeof(float), p->urid.Float, SCOPE_N, pts);
    lv2_atom_forge_pop(&p->forge, &fr);
}

static void run(LV2_Handle h, uint32_t n)
{
    OTR* p = (OTR*)h;

#ifdef OTR_HAVE_MXCSR
    const unsigned mxcsr = _mm_getcsr();
    _mm_setcsr(mxcsr | 0x8040u);
#endif

    const float t  = p->treble ? *p->treble : 0.5f;
    const float b  = p->bass   ? *p->bass   : 0.5f;
    const float m  = p->mid    ? *p->mid    : 0.5f;
    const float mp = (p->mid_pot && *p->mid_pot > 0.5f) ? 1.0f : 0.0f;

    /* Component values. Ports carry schematic units; scale to SI here. */
    static const float DEF[N_TWEAK] = {
        51.0f, 500.0f, 4.7f, 47.0f, 51.0f, 1.0f, 47.0f,   /* TS passives   */
        2.52f, 1.752f,                                    /* diode         */
        3.0f, 1.0f, 0.5f,                                 /* op-amp, rail baked at 0.5 */
        250.0f, 250.0f, 10.0f, 100.0f,                    /* stack R       */
        250.0f, 100.0f, 47.0f                             /* stack C       */
    };
    float tw[N_TWEAK];
    int   tw_changed = 0;
    for (int k = 0; k < N_TWEAK; ++k) {
        tw[k] = p->tweak[k] ? *p->tweak[k] : DEF[k];
        if (tw[k] != p->last_tweak[k]) tw_changed = 1;
    }
    const float lift = (p->diode_lift && *p->diode_lift > 0.5f) ? 1.0f : 0.0f;
    if (lift != p->last_lift) { p->last_lift = lift; tw_changed = 1; }
    if (tw_changed || !p->primed) {
        memcpy(p->last_tweak, tw, sizeof tw);

        TSParts q;
        q.rf   = tw[0] * 1e3;   q.rdrv = tw[1] * 1e3;  q.r4 = tw[2] * 1e3;
        q.c3   = tw[3] * 1e-9;  q.c4   = tw[4] * 1e-12;
        q.r8   = tw[5] * 1e3;   q.c5   = tw[6] * 1e-9;
        q.dis  = tw[7] * 1e-9;  q.dn   = tw[8];
        q.gbw  = tw[9] * 1e6;   q.slew = tw[10];       q.vrail = tw[11];
        q.diodes = (lift > 0.5f) ? 0 : 1;
        ts_set_parts(&p->ts, &q);

        const StackParts sp = { tw[12]*1e3, tw[13]*1e3, tw[14]*1e3, tw[15]*1e3,
                                tw[16]*1e-12, tw[17]*1e-9, tw[18]*1e-9 };
        if (memcmp(&sp, &p->sp, sizeof sp)) { p->sp = sp; p->primed = 0; }
        /* clearing `primed` makes the refactor below pick it up */
    }

    /* The matrices only depend on the pots, so refactor on change rather
       than per sample. A 7x7 inverse is ~1 us; a block is milliseconds. */
    if (!p->primed || t != p->last_t || b != p->last_b ||
        m != p->last_m || mp != p->last_mp) {
        rebuild(p, t, b, m, mp > 0.5f);
        p->last_t = t; p->last_b = b; p->last_m = m; p->last_mp = mp;
        p->primed = 1;
    }

    const double g = pow(10.0, (p->level ? *p->level : 0.0f) / 20.0);

    const int   clip = (p->clip_on && *p->clip_on > 0.5f);
    const float dr  = p->drive ? *p->drive : 0.5f;
    /* With D1/D2 lifted there is nothing left to clamp the loop, and the
       nullor is an idealisation with no output limit of its own: measured
       peak 830.8 against 0.646 with the macromodel. Force the real op-amp
       whenever the diodes are out, so the mod cannot produce a blast. */
    float rop = (!p->real_op || *p->real_op > 0.5f) ? 1.0f : 0.0f;
    if (lift > 0.5f) rop = 1.0f;
    if (dr != p->last_drive) { ts_rebuild(&p->ts, dr); p->last_drive = dr; }
    if (rop != p->last_rop) { ts_opamp(&p->ts, rop > 0.5f); p->last_rop = rop; }

    /* The notify port must be prepared even when nothing is sent, or the
       host reads whatever the previous cycle left behind. */
    LV2_Atom_Forge_Frame seq;
    const int scope_on = OTR_SCOPE_EMIT && (p->notify && p->map &&
                          p->notify->atom.size >= SCOPE_BYTES);
    if (p->notify && p->map) {
        lv2_atom_forge_set_buffer(&p->forge, (uint8_t*)p->notify,
                                  p->notify->atom.size);
        lv2_atom_forge_sequence_head(&p->forge, &seq, 0);
    }
    const int scope_in = (p->scope_src && *p->scope_src > 0.5f);

    /* ---- power stage parameters ------------------------------------ */
    const int amp_on = (p->amp_on && *p->amp_on > 0.5f);
    const double a_in  = pow(10.0, (p->amp_drive  ? *p->amp_drive  : 12.0f) / 20.0);
    const double a_out = pow(10.0, (p->amp_master ? *p->amp_master : -34.0f) / 20.0);
    const float ap[6] = {
        p->amp_gap   ? *p->amp_gap   : 0.25f,
        p->amp_area  ? *p->amp_area  : 6.0f,
        p->amp_turns ? *p->amp_turns : 3000.0f,
        p->amp_rk    ? *p->amp_rk    : 278.0f,
        p->amp_vpp   ? *p->amp_vpp   : 350.0f,
        (p->amp_hyst && *p->amp_hyst > 0.5f) ? 1.0f : 0.0f
    };
    if (memcmp(ap, p->last_amp, sizeof ap) != 0 || !p->amp_primed) {
        memcpy(p->last_amp, ap, sizeof ap);
        AmpParts q; amp_defaults(&q);
        q.gap = ap[0] * 1e-3;           /* mm  -> m   */
        q.area = ap[1] * 1e-4;          /* cm2 -> m2  */
        q.turns = ap[2];
        q.rk = ap[3];
        q.vpp = ap[4];
        /* hyst off sets c = 1, so M = Man exactly -- the anhysteretic curve
           with the irreversible term removed rather than scaled down. Killing
           it by shrinking k instead makes dMirr/dHe enormous and the Jacobian
           stiff: measured 65 non-convergences against 4 with hysteresis on,
           i.e. the reference was harder to solve than the thing under test. */
        q.jc = ap[5] > 0.5f ? A_JC : 1.0;
        p->amp.p = q;
        amp_rebuild(&p->amp);           /* clamps to the validated box */
        if (!p->amp_primed) amp_settle(p);
    }

    for (uint32_t i = 0; i < n; ++i) {
        double rhs[N], xn[N];
        double src = (double)p->in[i];

        if (clip) {
            /* Polyphase interpolate to OTR_OS, solve the circuit at each
               subsample, then FIR-decimate back. The clipper is the only
               nonlinear element, so it is the only thing that needs this. */
            p->up_hist[p->up_pos] = src;
            if (++p->up_pos == OTR_PH) p->up_pos = 0;

            for (int ph = 0; ph < OTR_OS; ++ph) {
                double acc = 0.0;
                int idx = p->up_pos;
                for (int k = 0; k < OTR_PH; ++k) {
                    idx = (idx == 0) ? OTR_PH - 1 : idx - 1;
                    acc += otr_fir[k * OTR_OS + ph] * p->up_hist[idx];
                }
                /* interpolation gain is OTR_OS for a unity-sum prototype */
                const double y = ts_step(&p->ts, acc * OTR_OS);
                p->dn_hist[p->dn_pos] = y;
                if (++p->dn_pos == OTR_NTAP) p->dn_pos = 0;
            }

            double acc = 0.0;
            int idx = p->dn_pos;
            for (int k = 0; k < OTR_NTAP; ++k) {
                idx = (idx == 0) ? OTR_NTAP - 1 : idx - 1;
                acc += otr_fir[k] * p->dn_hist[idx];
            }
            src = acc;
        }

        for (int r = 0; r < N; r++) {
            double s = p->w[r];
            for (int c = 0; c < N; c++) s += p->twoC[r][c] * p->x[c];
            rhs[r] = s;
        }
        rhs[ROW_V] += src;                       /* source drives its own row */

        for (int r = 0; r < N; r++) {
            double s = 0.0;
            for (int c = 0; c < N; c++) s += p->Ainv[r][c] * rhs[c];
            xn[r] = s;
        }

        for (int r = 0; r < N; r++) {
            double s = -p->w[r];
            for (int c = 0; c < N; c++) s += p->twoC[r][c] * (xn[c] - p->x[c]);
            p->w[r] = s;
        }
        memcpy(p->x, xn, sizeof xn);

        double y = xn[NODE_OUT] * g;
        if (amp_on) {
            y = amp_step(&p->amp, y * a_in) * a_out;
            const double f = fabs(p->amp.B_prev) / (A_MU0 * p->amp.p.ms);
            if (f > p->flux_pk) p->flux_pk = f;
        }
        p->out[i] = (float)y;

        if (scope_on) {
            p->ring[p->ring_w] = scope_in ? p->in[i] : p->out[i];
            p->ring_w = (p->ring_w + 1) & (SCOPE_RING - 1);
        }
    }

    if (p->amp_flux) {
        *p->amp_flux = (float)(100.0 * p->flux_pk);
        /* ~1.5 s decay so a transient stays readable on the meter */
        p->flux_pk *= pow(0.5, (double)n / (p->fs * 1.5));
    }

    if (scope_on) {
        p->since_emit += n;
        if (p->since_emit >= p->fs / SCOPE_HZ) {
            p->since_emit = 0.0;
            scope_emit(p);
        }
    }
    if (p->notify && p->map) lv2_atom_forge_pop(&p->forge, &seq);

#ifdef OTR_HAVE_MXCSR
    _mm_setcsr(mxcsr);
#endif
}

static void cleanup(LV2_Handle h) { free(h); }

static const LV2_Descriptor descriptor = {
    OTR_URI, instantiate, connect_port, activate, run, NULL, cleanup, NULL
};

LV2_SYMBOL_EXPORT
const LV2_Descriptor* lv2_descriptor(uint32_t i)
{
    return i == 0 ? &descriptor : NULL;
}
