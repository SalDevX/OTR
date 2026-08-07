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
#include "amp_pp.h"
#include "pre.h"
#include "fir.h"
#include "cab.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#if defined(__SSE2__) || defined(__x86_64__)
#  include <xmmintrin.h>
#  define OTR_HAVE_MXCSR 1
#endif

/* overridable so a profiling variant can carry its own URI and be
   loaded alongside the real plugin instead of colliding with it */
#ifndef OTR_URI
#define OTR_URI "urn:saldev:ontheroad_v3"
#endif

#ifdef OTR_BLOCKLOG
/* Per-block wall-clock inside run(), recorded in the HOST, because an
   offline average has twice now failed to explain what the live rig does.
   A real-time thread does not die on the average; it dies on the worst
   block. Nothing is written from the audio thread -- a histogram is kept in
   memory and dumped at cleanup(), so removing the plugin produces the file.
   OTR_BLOCKLOG_FILE names it, default /tmp/otr-blocklog.txt. */
#include <x86intrin.h>
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <unistd.h>
#define BL_BINS 64
typedef struct {
    unsigned long long bin[BL_BINS];   /* log2 buckets of cycles/block   */
    unsigned long long worst[8];
    double             worst_at[8];
    unsigned long long nblk, nsamp, tot;
    double             fs, elapsed;
    unsigned long long over[4];        /* blocks past 25/50/75/100% budget */
    /* Per-region cycles. Two rdtsc per region per sample is ~150 cycles
       against ~22 000, i.e. under 1% -- cheap enough to leave on while
       still resolving which stage owns a spike. */
    unsigned long long reg[5];         /* A(4x) B(2x) stack amp cab */
    unsigned long long reg_worst[5];   /* the region totals in the worst block */
    unsigned long long it_ts, it_pre, it_amp, it_m;
    unsigned long long it_worst[4];
    volatile int       stop;
    pthread_t          th;
    int                th_on;
} BlockLog;
static void bl_add(BlockLog* b, unsigned long long cyc, uint32_t n, double fs,
                   const unsigned long long* reg, const unsigned long long* its)
{
    for (int i = 0; i < 5; i++) b->reg[i] += reg[i];
    for (int i = 0; i < 4; i++) {
        ((unsigned long long*)&b->it_ts)[i] += its[i];
    }
    b->nblk++; b->nsamp += n; b->tot += cyc; b->fs = fs;
    b->elapsed += (double)n / fs;
    int k = 0; unsigned long long v = cyc;
    while (v > 1 && k < BL_BINS - 1) { v >>= 1; k++; }
    b->bin[k]++;
    for (int i = 0; i < 8; i++)
        if (cyc > b->worst[i]) {
            for (int j = 7; j > i; j--) {
                b->worst[j] = b->worst[j-1]; b->worst_at[j] = b->worst_at[j-1];
            }
            b->worst[i] = cyc; b->worst_at[i] = b->elapsed;
            if (i == 0) {          /* keep the breakdown of the worst block */
                for (int j = 0; j < 5; j++) b->reg_worst[j] = reg[j];
                for (int j = 0; j < 4; j++) b->it_worst[j] = its[j];
            }
            break;
        }
    /* budget for this block at the host rate, assuming a 3.2 GHz core */
    /* The invariant TSC ticks at the max NON-turbo ratio -- measured 1.995 GHz
       on this part -- not at whatever the core is boosting to. Budgeting at
       3.2 GHz overstated the headroom by 1.6x and hid real overruns. */
    const double budget = (double)n / fs * 1.995e9;
    if (cyc > budget * 0.25) b->over[0]++;
    if (cyc > budget * 0.50) b->over[1]++;
    if (cyc > budget * 0.75) b->over[2]++;
    if (cyc > budget)        b->over[3]++;
}
/* Depending on cleanup() to write the log was a mistake: a host keeps the
   library mapped and may not destroy the instance when the user removes it
   from a track, so the file never appeared. A tiny writer thread dumps on a
   timer instead -- file I/O off the audio thread, and the numbers land on
   disk whether or not the plugin is ever torn down. Reading the counters
   without a lock is a benign race: they are statistics, and a torn read
   costs one wrong sample in a histogram of tens of thousands. */
static void bl_dump(const BlockLog* b);
static void* bl_thread(void* arg)
{
    BlockLog* b = (BlockLog*)arg;
    while (!b->stop) {
        for (int i = 0; i < 20 && !b->stop; i++) usleep(100000);  /* 2 s */
        if (b->nblk) bl_dump(b);
    }
    if (b->nblk) bl_dump(b);
    return NULL;
}

static void bl_dump(const BlockLog* b)
{
    /* Check BEFORE opening. Opening with "w" truncates, so the original
       order destroyed an existing log and then bailed -- which is exactly
       how one run's evidence got wiped. */
    if (b->nblk == 0) return;
    const char* path = getenv("OTR_BLOCKLOG_FILE");
    if (!path) path = "/tmp/otr-blocklog.txt";
    /* write to a temp and rename, so a reader never sees a half-written
       file and a crash mid-dump cannot leave an empty one */
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = fopen(tmp, "w");
    if (!f) return;
    const double avg_n = (double)b->nsamp / (double)b->nblk;
    fprintf(f, "blocks %llu   avg %.0f frames   fs %.0f   audio %.1f s\n",
            b->nblk, avg_n, b->fs, b->elapsed);
    fprintf(f, "mean %.0f cycles/block = %.0f cycles/sample\n",
            (double)b->tot / (double)b->nblk, (double)b->tot / (double)b->nsamp);
    fprintf(f, "budget/block (TSC 1.995 GHz) = %.0f ticks\n", avg_n / b->fs * 1.995e9);
    fprintf(f, "blocks over  25%% of budget: %llu (%.2f%%)\n", b->over[0],
            100.0*(double)b->over[0]/(double)b->nblk);
    fprintf(f, "blocks over  50%% of budget: %llu (%.2f%%)\n", b->over[1],
            100.0*(double)b->over[1]/(double)b->nblk);
    fprintf(f, "blocks over  75%% of budget: %llu (%.2f%%)\n", b->over[2],
            100.0*(double)b->over[2]/(double)b->nblk);
    fprintf(f, "blocks over 100%% of budget: %llu (%.2f%%)  <- these are xruns\n",
            b->over[3], 100.0*(double)b->over[3]/(double)b->nblk);
    fprintf(f, "\nworst blocks (cycles, and when):\n");
    for (int i = 0; i < 8 && b->worst[i]; i++)
        fprintf(f, "   %12llu at %8.2f s   = %.1f%% of budget\n",
                b->worst[i], b->worst_at[i],
                100.0*(double)b->worst[i]/(avg_n / b->fs * 1.995e9));
    /* Where the cycles go. The regions are timed inside the sample loop, so
       they sum to slightly less than the block total -- the remainder is
       parameter handling, the scope and the loop itself. */
    {
        static const char* RN[5] = { "region A  4x clipper+V1a", "region B  2x V1a",
                                     "(unused)", "power amp + transformer",
                                     "cabinet convolution" };
        unsigned long long rs = 0;
        for (int i = 0; i < 5; i++) rs += b->reg[i];
        fprintf(f, "\nwhere the cycles go (mean over all blocks):\n");
        for (int i = 0; i < 5; i++) {
            if (!b->reg[i]) continue;
            fprintf(f, "   %-26s %10.0f cyc/sample  %5.1f%% of measured\n",
                    RN[i], (double)b->reg[i] / (double)b->nsamp,
                    100.0 * (double)b->reg[i] / (double)(rs ? rs : 1));
        }
        fprintf(f, "   %-26s %10.0f cyc/sample\n", "TOTAL measured",
                (double)rs / (double)b->nsamp);

        fprintf(f, "\nsolver iterations per sample (mean):\n");
        fprintf(f, "   clipper Newton   %8.3f\n", (double)b->it_ts  / (double)b->nsamp);
        fprintf(f, "   V1a Newton       %8.3f\n", (double)b->it_pre / (double)b->nsamp);
        fprintf(f, "   power amp Newton %8.3f\n", (double)b->it_amp / (double)b->nsamp);
        fprintf(f, "   flux inner solve %8.3f\n", (double)b->it_m   / (double)b->nsamp);

        fprintf(f, "\nTHE WORST BLOCK, broken down:\n");
        for (int i = 0; i < 5; i++) {
            if (!b->reg_worst[i]) continue;
            fprintf(f, "   %-26s %12llu cyc  %5.1f%% of that block\n",
                    RN[i], b->reg_worst[i],
                    100.0 * (double)b->reg_worst[i] / (double)(b->worst[0] ? b->worst[0] : 1));
        }
        fprintf(f, "   iterations: clip %llu  V1a %llu  amp %llu  flux %llu\n",
                b->it_worst[0], b->it_worst[1], b->it_worst[2], b->it_worst[3]);
        fprintf(f, "   (mean block would be: clip %.0f  V1a %.0f  amp %.0f  flux %.0f)\n",
                (double)b->it_ts/(double)b->nblk, (double)b->it_pre/(double)b->nblk,
                (double)b->it_amp/(double)b->nblk, (double)b->it_m/(double)b->nblk);
    }

    fprintf(f, "\nhistogram (log2 cycles/block):\n");
    for (int k = 0; k < BL_BINS; k++)
        if (b->bin[k]) fprintf(f, "   2^%-2d %12llu\n", k, b->bin[k]);
    fclose(f);
    rename(tmp, path);
}
#endif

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

/* 0.1: the volume pot is now IN the network rather than a gain multiply after
 * it. That is the whole point of the bright cap -- a cap across the top half
 * of a pot passes treble at low settings and closes as the wiper comes up, and
 * that interaction is exactly what a scalar gain cannot produce. It also means
 * the pot loads the tone stack, which the unloaded 0.0 network never did.
 *
 *   stack out ---+--[ Rv(1-vol) ]--+--- wiper (the output)
 *                |                 |
 *                +----[ Cbr ]------+
 *                                  |
 *                            [ Rv(vol) ]   and [ Rleak ] to ground
 *                                  |
 *                                 gnd
 *
 * Rleak stands for the input impedance of whatever follows -- the next grid.
 * It is a control port because it is a lumped stand-in, not a coupled solve.
 */
#define N       8          /* 7 nodes + 1 source current */
#define NODE_IN 0
#define NODE_T  1
#define NODE_S  2
#define NODE_X  3          /* stack output = top of the volume pot */
#define NODE_B  4
#define NODE_M  5
#define NODE_W  6          /* volume wiper: the node the plugin outputs */
#define ROW_V   7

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

/* 0.1 additions. The volume pot and mid resistor are the standard blackface
   parts; the bright cap value is the one usually quoted for a blackface
   volume pot and is a control port so it can be corrected against the
   schematic without a rebuild. */
#define RV_VAL    1e6      /* volume pot                   */
#define CBR_VAL   120e-12  /* bright cap across its top    */
#define RLEAK_VAL 1e6      /* what the wiper drives        */
#define RMFIX_VAL 6.8e3    /* fixed mid resistor           */

#define POT_EPS 1e-4

/* Every component in both networks is a control port. The values below are
   the stock parts; the ports carry them in the units a schematic uses
   (kohm, nF, pF) so what is dialled in can be read straight off and baked
   back into the source. */
typedef struct {
    double rt, rb, rm, rs, c1, c2, c3;
    /* 0.1 additions: the volume pot and its bright cap, and the fixed mid
       resistor the blackface normal channel uses in place of a mid pot. */
    double rv, cbr, rleak, rmfix;
    int    stack_deluxe;            /* 0 = three-pot FMV, 1 = treble/bass    */
    int    bright;                  /* bright cap fitted                     */
} StackParts;

#define N_TWEAK 19          /* ports 10..28 */

/* Wave Lab adds the milestone-3 power stage after the tone stack. Ports 0..31
   are byte-for-byte the OnTheRoad layout so a preset or automation lane from
   the pedal maps unchanged; everything new is appended. */
#define P_AMP_ON     32
#define P_AMP_DRIVE  33
#define P_AMP_MASTER 34
/* 0.1: this index carried the air gap in 0.0. A push-pull primary is not
   gapped -- the two halves' DC magnetomotive force cancels, so there is
   nothing to keep out of saturation and no gap to set. The index is reused
   for the phase inverter's balance, which is the push-pull control that
   actually exists. A 0.0 preset moved here will land on a different meaning;
   that is stated rather than papered over. */
#define P_AMP_BAL    35
#define P_AMP_AREA   36
#define P_AMP_TURNS  37
#define P_AMP_RK     38
#define P_AMP_VPP    39
#define P_AMP_HYST   40
#define P_AMP_FLUX   41
#define P_DIODE_LIFT 42

/* ---- 0.1: preamp triode, volume pot, bright cap, Deluxe stack ------- */
#define P_PRE_ON     43
#define P_PRE_DRIVE  44     /* dB into the grid                          */
#define P_PRE_TRIM   45     /* dB out of the plate                       */
#define P_PRE_RP     46     /* plate load, kohm                          */
#define P_PRE_RK     47     /* cathode bias, ohm                         */
#define P_PRE_CK     48     /* cathode bypass, uF                        */
#define P_PRE_VPP    49     /* B+ at the stage, V                        */
#define P_PRE_RL     50     /* lumped interstage load, kohm              */
#define P_STACK_TYPE 51     /* 0 = three-pot FMV, 1 = blackface T/B      */
#define P_MID_FIX    52     /* fixed mid resistor, kohm                  */
#define P_VOL        53     /* volume pot position                       */
#define P_VOL_POT    54     /* volume pot value, kohm                    */
#define P_BRIGHT     55     /* bright cap fitted                         */
#define P_BRIGHT_PF  56     /* bright cap, pF                            */
#define P_GRID_LEAK  57     /* what follows the wiper, kohm              */
#define P_PRE_OS     58     /* run the triode at OTR_OS instead of base  */
#define P_TONE       59     /* TS-808 tone pot, 0..1                     */
#define P_TONE_ON    60     /* real tone/level section in circuit        */

/* ---- speaker as a load, and speaker as a radiator -------------------
 * Two different things that a "cabinet" control usually conflates. The
 * first five ports are the electrical impedance the output transformer
 * sees, which changes how the power stage BEHAVES. The rest are the
 * acoustic response and the microphone, which change what you HEAR. They
 * are separately switchable because they are separately real. */
#define P_SPK_ON     61     /* reactive load instead of a fixed resistor  */
#define P_SPK_ZNOM   62     /* nominal impedance of the cabinet, ohm      */
#define P_SPK_FS     63     /* driver free-air resonance, Hz              */
#define P_SPK_RE     64     /* voice coil DC resistance, ohm              */
#define P_SPK_LE     65     /* voice coil inductance, mH                  */

#define P_CAB_ON     66     /* cabinet + mic + room convolution           */
#define P_CAB_TYPE   67     /* 0 = 1x12 open, 1 = 2x12 open, 2 = 4x12     */
#define P_MIC_TYPE   68     /* 0 = dynamic, 1 = ribbon, 2 = condenser     */
#define P_MIC_DIST   69     /* mic distance from the grille, cm           */
#define P_MIC_AXIS   70     /* offset from the cone centre, cm            */
#define P_MIC_ANGLE  71     /* mic tilt off its own axis, degrees         */
#define P_CAB_ROOM   72     /* early reflection level, 0..1               */
#define P_CAB_LOCUT  73     /* post high-pass, Hz                         */
#define P_CAB_HICUT  74     /* post low-pass, Hz                          */
#define N_PORTS      75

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
    /* Second region for the triode, ratio selectable at runtime (OTR_OS2 or
       OTR_OS). The two stages want different ratios -- the clipper needs 4x
       and the triode usually does not -- so they get a region each rather
       than sharing the worse of the two. Sized for the larger ratio; note
       OTR_PH == OTR_PH2 == 40 by construction, both filters being 40 taps
       per phase, so only the decimator history differs in length. */
    double  up2_hist[OTR_PH  > OTR_PH2  ? OTR_PH  : OTR_PH2];
    double  dn2_hist[OTR_NTAP > OTR_NTAP2 ? OTR_NTAP : OTR_NTAP2];
    int     up2_pos, dn2_pos;

    double Ainv[N][N];     /* inverse of (G + 2 fs C)            */
    double twoC[N][N];     /* 2 fs C -- genuinely sparse, so the per-sample
                              loops walk the non-zero list below instead of
                              all N*N. Bit-identical: skipping a zero cannot
                              change a finite sum, and row-major order is
                              preserved. */
    struct { int r, c; double v; } cnz[N * N];
    int    ncnz;
    double x[N], w[N];     /* solution and integrator state      */

    float  last_t, last_b, last_m, last_mp, last_vol;
    StackParts sp;
    int    primed;

    /* ---- 0.1: 12AX7 preamp gain stage ------------------------------- */
    const float* pre_on;
    const float* pre_drive;
    const float* pre_trim;
    const float* pre_rp;
    const float* pre_rk;
    const float* pre_ck;
    const float* pre_vpp;
    const float* pre_rl;
    const float* pre_os;
    float        last_tone, last_tone_on;
    const float* tone;              /* TS-808 tone pot                    */
    const float* tone_on;           /* IC1b tone/level section engaged    */
    PreStage     pre;
    float        last_pre[5];       /* rp, rk, ck, vpp, rl                 */
    int          pre_primed;
    float        last_pre_os;

    /* ---- 0.1: volume pot, bright cap, stack type -------------------- */
    const float* stack_type;
    const float* mid_fix;
    const float* vol;
    const float* vol_pot;
    const float* bright;
    const float* bright_pf;
    const float* grid_leak;

    /* ---- Wave Lab: power tube + gapped hysteretic output transformer ---- */
    const float* amp_on;
    const float* amp_drive;
    const float* amp_master;
    const float* amp_bal;
    const float* amp_area;
    const float* amp_turns;
    const float* amp_rk;
    const float* amp_vpp;
    const float* amp_hyst;
    float*       amp_flux;          /* output: core flux, % of saturation */
    const float* diode_lift;        /* D1/D2 out of the feedback loop     */
    float        last_lift;
    AmpStage     amp;
    float        last_amp[11];      /* balance, area, turns, rk, vpp, hyst,
                                       then the five speaker-load fields --
                                       one list, because both rebuild the
                                       same matrix and there is no reason
                                       to keep two change detectors        */

    const float* spk_on;
    const float* spk_znom;
    const float* spk_fs;
    const float* spk_re;
    const float* spk_le;

    const float* cab_on;
    const float* cab_type;
    const float* mic_type;
    const float* mic_dist;
    const float* mic_axis;
    const float* mic_angle;
    const float* cab_room;
    const float* cab_lowcut;
    const float* cab_highcut;
    Cab          cab;
    float        last_cab[9];
    int          cab_primed;
    int          cab_dirty;         /* a change is pending a rebuild        */
    double       cab_wait;          /* samples since the last rebuild       */
#ifdef OTR_BLOCKLOG
    BlockLog     blog;
#endif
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
static void rebuild(OTR* p, double t, double b, double m, int wide_mid,
                    double vol)
{
    const StackParts* q = &p->sp;
    double G[N][N] = {{0}}, Cm[N][N] = {{0}};

    if (t < POT_EPS)     t = POT_EPS;
    if (t > 1 - POT_EPS) t = 1 - POT_EPS;
    if (b < POT_EPS)     b = POT_EPS;
    if (b > 1 - POT_EPS) b = 1 - POT_EPS;
    if (m < POT_EPS)     m = POT_EPS;
    if (m > 1 - POT_EPS) m = 1 - POT_EPS;
    if (vol < POT_EPS)     vol = POT_EPS;
    if (vol > 1 - POT_EPS) vol = 1 - POT_EPS;

    /* the mid-pot switch stays a x2.5 shortcut on top of the pot value */
    const double RM_VAL = q->rm * (wide_mid ? RM_WIDE : 1.0);

    stamp(G,  NODE_IN, NODE_S,  1.0 / q->rs);
    stamp(G,  NODE_T,  NODE_X,  1.0 / (q->rt * (1.0 - t)));
    stamp(G,  NODE_X,  NODE_B,  1.0 / (q->rt * t));
    stamp(G,  NODE_B,  NODE_M,  1.0 / (q->rb * b));
    /* Blackface normal channel: the mid leg is a FIXED resistor to ground, not
       a pot. Same network otherwise -- and the treble/bass/slope/cap values
       this plugin already ships ARE the blackface ones (250k/250k/100k,
       250 pF/0.1 uF/0.047 uF), so the mid leg is the entire difference. */
    if (q->stack_deluxe) stamp(G, NODE_M, -1, 1.0 / q->rmfix);
    else                 stamp(G, NODE_M, -1, 1.0 / (RM_VAL * m));

    stamp(Cm, NODE_IN, NODE_T,  q->c1);
    stamp(Cm, NODE_S,  NODE_B,  q->c2);
    stamp(Cm, NODE_S,  NODE_M,  q->c3);

    /* volume pot across the stack output, wiper to ground through the bottom
       half, plus the following stage's grid leak */
    stamp(G,  NODE_X,  NODE_W,  1.0 / (q->rv * (1.0 - vol)));
    stamp(G,  NODE_W,  -1,      1.0 / (q->rv * vol));
    stamp(G,  NODE_W,  -1,      1.0 / q->rleak);
    if (q->bright) stamp(Cm, NODE_X, NODE_W, q->cbr);

    /* ideal voltage source from `in` to ground */
    G[ROW_V][NODE_IN] += 1.0;
    G[NODE_IN][ROW_V] += 1.0;

    double A[N][N];
    p->ncnz = 0;
    for (int i = 0; i < N; i++)
        for (int j = 0; j < N; j++) {
            p->twoC[i][j] = 2.0 * p->fs * Cm[i][j];
            A[i][j] = G[i][j] + p->twoC[i][j];
            if (p->twoC[i][j] != 0.0) {
                p->cnz[p->ncnz].r = i; p->cnz[p->ncnz].c = j;
                p->cnz[p->ncnz].v = p->twoC[i][j]; p->ncnz++;
            }
        }

    /* Any row with no capacitor must carry no history current. The update is
       w[r] = -w[r] plus the cnz terms, so a row whose capacitor has been
       switched out keeps its magnitude and merely flips sign every sample --
       a Nyquist-rate source in a node that should have none. Harmless here
       in practice (measured: no switch produces more than a 1.03x transient
       against a constant tone) but it is a real defect, and it is the same
       class of bug that made the reactive-load switch spike 6.5x. */
    {
        int has_c[N];
        for (int r = 0; r < N; r++) has_c[r] = 0;
        for (int k = 0; k < p->ncnz; k++) has_c[p->cnz[k].r] = 1;
        for (int r = 0; r < N; r++) if (!has_c[r]) p->w[r] = 0.0;
    }
    invert(A, p->Ainv);
}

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

/* The preamp needs longer than the power stage: its cathode bypass is 25 uF
   into 1.5 kohm (37 ms) and the input coupling cap is 22 nF into 1 Mohm
   (22 ms), so 200 ms leaves both still moving. 500 ms puts the plate within
   a microvolt of its final 167.749 V. */
#define PRE_SETTLE_SEC 0.50

static void pre_settle(OTR* p)
{
    const long n = (long)(PRE_SETTLE_SEC * p->pre.fs);
    for (long k = 0; k < n; k++) pre_step(&p->pre, 0.0);
    p->pre.nonconv = 0;
    p->pre_primed = 1;
}

/* Rebuild the triode at a new sample rate. Only the discretisation
   coefficients depend on fs: twoC is 2*fs*C and Ainv follows from it. The
   state does NOT. s->x holds node voltages in volts, and s->w holds the
   trapezoidal companion currents in amperes (w = -w + twoC*dv, which is
   i[n] = (2C/T)(v[n]-v[n-1]) - i[n-1]). Both are physical quantities, so
   they stay valid when the step size changes; only one step's worth of
   truncation error is introduced, which is nothing beside a state reset.

   This used to call pre_reset() + pre_settle() here, which cost a measured
   29.2 ms on the audio thread -- 5.5x a 256-frame block at 48 kHz, so
   toggling the oversampling switch was a guaranteed dropout. It was also
   wrong musically: zeroing a settled operating point and rebuilding it from
   silence is a far larger discontinuity than carrying it across. */
static void pre_set_rate(OTR* p, double fs)
{
    if (p->pre.fs == fs) return;
    p->pre.fs = fs;
    pre_rebuild(&p->pre);
    /* the polyphase history is shared with the clipper and owned by
       activate(); changing the triode's rate must not disturb it */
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
    p->sp = (StackParts){ RT_VAL, RB_VAL, RM_10K, RS_VAL, C1_VAL, C2_VAL, C3_VAL,
                          RV_VAL, CBR_VAL, RLEAK_VAL, RMFIX_VAL, 0, 1 };
    rebuild(p, 0.5, 0.5, 0.5, 0, 0.7);
    ts_init(&p->ts, rate * OTR_OS, 0.5, 1);
    p->last_drive = 0.5f;
    p->last_rop = 1.0f;

    /* The power stage runs at base rate. Measured (render/compare): the
       single-ended residual against the 8x push-pull reference is -9.32 dB at
       1x, 2x and 4x identically, so oversampling this stage buys nothing and
       is not offered. The TS clipper keeps its own OTR_OS path. */
    amp_init(&p->amp, rate);
    amp_settle(p);
    cab_init(&p->cab, rate);
#ifdef OTR_BLOCKLOG
    if (pthread_create(&p->blog.th, NULL, bl_thread, &p->blog) == 0)
        p->blog.th_on = 1;
#endif
    /* The triode is the one stage that genuinely needs oversampling, and it is
       measured rather than assumed. Alias energy relative to the fundamental,
       bin-centred unwindowed FFT, decimator at constant taps per phase:

                       1x         2x         4x      harmonics
         0.2 V     -141.5     -149.1     -155.1        -38.1
         1.0 V     -108.6     -160.6     -166.8        -22.0
         3.0 V      -52.6      -93.2     -146.7         -7.7

       The harmonic column does not move. Oversampling changes nothing about
       the musical distortion; it only removes the fold-back, which at -52.6 dB
       is inharmonic hash sitting on top of the note. That is the "paper
       cracking" the stage had when pushed.

       2026-08-04: re-measured through the plugin rather than the bare stage,
       probe 3000.73 Hz bin-centred, alias relative to the fundamental:

                       1x         2x         4x
         drive 0.20  -140.6     -150.5     -157.1
         drive 0.50  -126.4     -157.1     -164.1
         drive 1.00   -62.4     -154.0     -154.4
         drive 2.00   -39.8        --      -131.8

       2x tracks 4x within a dB at every drive, so the earlier "4x, not 2x"
       call does not survive measurement -- it compared 2x against 4x instead
       of asking whether 2x was audible. It is not. 1x still is. The triode
       therefore runs at OTR_OS2 and the clipper keeps OTR_OS, which is where
       the 4x is genuinely needed: at 2x the clipper aliases at -37 dB. */
    /* The OS switch defaults ON, which is 4x, so prime at that rate --
       last_pre_os below must agree or the first block would re-rate. */
    pre_init(&p->pre, rate * OTR_OS);
    pre_settle(p);
    p->last_pre_os = 1.0f;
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
        case P_SPK_ON:     p->spk_on     = (const float*)data; break;
        case P_SPK_ZNOM:   p->spk_znom   = (const float*)data; break;
        case P_SPK_FS:     p->spk_fs     = (const float*)data; break;
        case P_SPK_RE:     p->spk_re     = (const float*)data; break;
        case P_SPK_LE:     p->spk_le     = (const float*)data; break;
        case P_CAB_ON:     p->cab_on     = (const float*)data; break;
        case P_CAB_TYPE:   p->cab_type   = (const float*)data; break;
        case P_MIC_TYPE:   p->mic_type   = (const float*)data; break;
        case P_MIC_DIST:   p->mic_dist   = (const float*)data; break;
        case P_MIC_AXIS:   p->mic_axis   = (const float*)data; break;
        case P_MIC_ANGLE:  p->mic_angle  = (const float*)data; break;
        case P_CAB_ROOM:   p->cab_room   = (const float*)data; break;
        case P_CAB_LOCUT:  p->cab_lowcut = (const float*)data; break;
        case P_CAB_HICUT:  p->cab_highcut= (const float*)data; break;
        case P_AMP_ON:     p->amp_on     = (const float*)data; break;
        case P_AMP_DRIVE:  p->amp_drive  = (const float*)data; break;
        case P_AMP_MASTER: p->amp_master = (const float*)data; break;
        case P_AMP_BAL:    p->amp_bal    = (const float*)data; break;
        case P_PRE_ON:     p->pre_on     = (const float*)data; break;
        case P_PRE_DRIVE:  p->pre_drive  = (const float*)data; break;
        case P_PRE_TRIM:   p->pre_trim   = (const float*)data; break;
        case P_PRE_RP:     p->pre_rp     = (const float*)data; break;
        case P_PRE_RK:     p->pre_rk     = (const float*)data; break;
        case P_PRE_CK:     p->pre_ck     = (const float*)data; break;
        case P_PRE_VPP:    p->pre_vpp    = (const float*)data; break;
        case P_PRE_RL:     p->pre_rl     = (const float*)data; break;
        case P_STACK_TYPE: p->stack_type = (const float*)data; break;
        case P_MID_FIX:    p->mid_fix    = (const float*)data; break;
        case P_VOL:        p->vol        = (const float*)data; break;
        case P_VOL_POT:    p->vol_pot    = (const float*)data; break;
        case P_BRIGHT:     p->bright     = (const float*)data; break;
        case P_BRIGHT_PF:  p->bright_pf  = (const float*)data; break;
        case P_GRID_LEAK:  p->grid_leak  = (const float*)data; break;
        case P_PRE_OS:     p->pre_os     = (const float*)data; break;
        case P_TONE:       p->tone       = (const float*)data; break;
        case P_TONE_ON:    p->tone_on    = (const float*)data; break;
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
    memset(p->up2_hist, 0, sizeof p->up2_hist);
    memset(p->dn2_hist, 0, sizeof p->dn2_hist);
    p->up2_pos = p->dn2_pos = 0;
    cab_reset(&p->cab);         /* convolution history only; keeps the IR */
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

#ifdef OTR_BLOCKLOG
    const unsigned long long bl_t0 = __rdtsc();
#endif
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
    /* The tone pot and the stage switch live outside the tweak block, so they
       have to force the refactor themselves -- exactly the bug the 0.1 stack
       parts had, where toggling the bright cap did nothing until an unrelated
       control moved. */
    const float tone_v = p->tone ? *p->tone : 0.5f;
    const float tone_e = (p->tone_on && *p->tone_on > 0.5f) ? 1.0f : 0.0f;
    if (tone_v != p->last_tone || tone_e != p->last_tone_on) {
        p->last_tone = tone_v; p->last_tone_on = tone_e; tw_changed = 1;
    }

    /* The 0.1 stack parts live on their own ports, not in the tweak block, so
       they have to force the refactor themselves -- otherwise turning the
       bright cap off would do nothing until some unrelated tweak moved. */
    const StackParts sp = { tw[12]*1e3, tw[13]*1e3, tw[14]*1e3, tw[15]*1e3,
                            tw[16]*1e-12, tw[17]*1e-9, tw[18]*1e-9,
                            (p->vol_pot   ? *p->vol_pot   : 1000.0f) * 1e3,
                            (p->bright_pf ? *p->bright_pf : 120.0f) * 1e-12,
                            (p->grid_leak ? *p->grid_leak : 1000.0f) * 1e3,
                            (p->mid_fix   ? *p->mid_fix   : 6.8f) * 1e3,
                            (p->stack_type && *p->stack_type > 0.5f) ? 1 : 0,
                            (!p->bright || *p->bright > 0.5f) ? 1 : 0 };
    if (memcmp(&sp, &p->sp, sizeof sp)) { p->sp = sp; p->primed = 0; }

    if (tw_changed || !p->primed) {
        memcpy(p->last_tweak, tw, sizeof tw);

        /* Start from the defaults and override, rather than assigning every
           field. This struct was previously filled member by member, so when
           IC1b added vrail2 and tone_stage they were left reading whatever
           was on the stack -- and tone_stage selects the topology. Any field
           added from here on inherits a sane value instead. */
        TSParts q; ts_parts_default(&q);
        q.rf   = tw[0] * 1e3;   q.rdrv = tw[1] * 1e3;  q.r4 = tw[2] * 1e3;
        q.c3   = tw[3] * 1e-9;  q.c4   = tw[4] * 1e-12;
        q.r8   = tw[5] * 1e3;   q.c5   = tw[6] * 1e-9;
        q.dis  = tw[7] * 1e-9;  q.dn   = tw[8];
        q.gbw  = tw[9] * 1e6;   q.slew = tw[10];       q.vrail = tw[11];
        q.diodes = (lift > 0.5f) ? 0 : 1;
        q.tone       = p->tone ? *p->tone : 0.5f;
        q.tone_stage = (p->tone_on && *p->tone_on > 0.5f) ? 1 : 0;
        ts_set_parts(&p->ts, &q);
    }

    /* The matrices only depend on the pots, so refactor on change rather
       than per sample. An 8x8 inverse is ~1 us; a block is milliseconds. */
    const float vol = p->vol ? *p->vol : 0.7f;
    if (!p->primed || t != p->last_t || b != p->last_b ||
        m != p->last_m || mp != p->last_mp || vol != p->last_vol) {
        rebuild(p, t, b, m, mp > 0.5f, vol);
        p->last_t = t; p->last_b = b; p->last_m = m; p->last_mp = mp;
        p->last_vol = vol;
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
    const float ap[11] = {
        p->amp_bal   ? *p->amp_bal   : 1.0f,
        p->amp_area  ? *p->amp_area  : 6.0f,
        p->amp_turns ? *p->amp_turns : 3000.0f,
        p->amp_rk    ? *p->amp_rk    : 278.0f,
        p->amp_vpp   ? *p->amp_vpp   : 350.0f,
        (p->amp_hyst && *p->amp_hyst > 0.5f) ? 1.0f : 0.0f,
        (p->spk_on && *p->spk_on > 0.5f) ? 1.0f : 0.0f,
        p->spk_znom  ? *p->spk_znom  : 8.0f,
        p->spk_fs    ? *p->spk_fs    : 75.0f,
        p->spk_re    ? *p->spk_re    : 6.9f,
        p->spk_le    ? *p->spk_le    : 0.68f
    };
    if (memcmp(ap, p->last_amp, sizeof ap) != 0 || !p->amp_primed) {
        memcpy(p->last_amp, ap, sizeof ap);
        AmpParts q; amp_defaults(&q);
        /* Phase-inverter balance. 1.0 is a perfectly matched pair, which is
           what makes the DC cancel in the core and what kills even harmonics.
           Moving it off 1.0 is the push-pull asymmetry knob: it is the reason
           a real amp is not perfectly even-harmonic-free. */
        q.balance = ap[0];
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
        /* The load the transformer works into. OFF restores the original
           fixed 4200 ohm resistor exactly, which is the A/B reference. */
        q.spk_on    = (ap[6] > 0.5f);
        q.spk.znom  = ap[7];
        q.spk.fs    = ap[8];
        q.spk.re    = ap[9];
        q.spk.le    = ap[10] * 1e-3;    /* mH -> H */
        p->amp.p = q;
        amp_rebuild(&p->amp);           /* clamps to the validated box */
        if (!p->amp_primed) amp_settle(p);
    }

    /* ---- cabinet, microphone and room ------------------------------
     * The IR is rebuilt only when a control actually moves. That costs a
     * pair of 4096-point FFTs, which is far too much to do every block but
     * is nothing as a one-off, and the result is faded into the live
     * coefficients over the following blocks rather than swapped in. */
    const int cab_on = (p->cab_on && *p->cab_on > 0.5f);
    const float cp[9] = {
        p->cab_type   ? *p->cab_type   : 1.0f,
        p->mic_type   ? *p->mic_type   : 0.0f,
        p->mic_dist   ? *p->mic_dist   : 2.5f,
        p->mic_axis   ? *p->mic_axis   : 5.0f,
        p->mic_angle  ? *p->mic_angle  : 0.0f,
        p->cab_room   ? *p->cab_room   : 0.15f,
        p->cab_lowcut ? *p->cab_lowcut : 70.0f,
        p->cab_highcut? *p->cab_highcut: 12000.0f,
        /* the driver resonance is shared with the load model above, so
           changing the speaker retunes the cabinet with it */
        p->spk_fs     ? *p->spk_fs     : 75.0f
    };
    /* Rate limit.
     *
     * A rebuild is ~0.7 ms and it happens on THIS thread. Dragging a knob
     * changes the value every block, so without a limit it fired every
     * block: 0.7 ms of a 5.3 ms budget on top of the DSP, repeated for as
     * long as the mouse moved, which is precisely the dropout the user hit.
     * The ear cannot tell a cabinet that retunes 50 times a second from one
     * that retunes 190 times, so mark dirty and coalesce. The pending
     * change is never dropped -- only deferred -- so releasing the knob
     * always lands on the value asked for. */
    if (memcmp(cp, p->last_cab, sizeof cp) != 0) {
        memcpy(p->last_cab, cp, sizeof cp);
        p->cab_dirty = 1;
    }
    p->cab_wait += (double)n;
    if ((p->cab_dirty && p->cab_wait >= p->fs * 0.020) || !p->cab_primed) {
        p->cab_dirty = 0;
        p->cab_wait  = 0.0;
        p->cab.p.cab     = (int)(cp[0] + 0.5f);
        p->cab.p.mic     = (int)(cp[1] + 0.5f);
        p->cab.p.dist    = cp[2] * 0.01;        /* cm -> m */
        p->cab.p.axis    = cp[3] * 0.01;
        p->cab.p.angle   = cp[4];
        p->cab.p.room    = cp[5];
        p->cab.p.lowcut  = cp[6];
        p->cab.p.highcut = cp[7];
        p->cab.p.fs_drv  = cp[8];
        cab_rebuild(&p->cab);
        if (!p->cab_primed) {
            memcpy(p->cab.h, p->cab.target, sizeof p->cab.h);
            p->cab.fading = 0;
            p->cab_primed = 1;
        }
    }
    cab_fade(&p->cab);

    /* Build a slice of the V1a stage table. The whole thing is ~24 ms of
       Newton solving -- 225% of a 512-frame block if done at once -- so it
       is spread four rows at a time, a few hundred microseconds a block,
       completing in about a third of a second. Until then pre_step solves
       exactly, which is simply what the plugin did before this existed. */
    if (!p->pre.tbl.ok) pre_tbl_build(&p->pre, 4);

    /* ---- preamp triode parameters ---------------------------------- */
    const int pre_on = (p->pre_on && *p->pre_on > 0.5f);
    const double pre_in  = pow(10.0, (p->pre_drive ? *p->pre_drive :   0.0f) / 20.0);
    const double pre_out = pow(10.0, (p->pre_trim  ? *p->pre_trim  : -35.0f) / 20.0);
    const float pp[5] = {
        p->pre_rp  ? *p->pre_rp  : 100.0f,
        p->pre_rk  ? *p->pre_rk  : 1500.0f,
        p->pre_ck  ? *p->pre_ck  : 25.0f,
        p->pre_vpp ? *p->pre_vpp : 250.0f,
        p->pre_rl  ? *p->pre_rl  : 220.0f
    };
    const float pre_osf = (!p->pre_os || *p->pre_os > 0.5f) ? 1.0f : 0.0f;
    if (pre_osf != p->last_pre_os) {
        p->last_pre_os = pre_osf;
        pre_set_rate(p, p->fs * (pre_osf > 0.5f ? OTR_OS : OTR_OS2));
    }
    const int pre_ov = (pre_osf > 0.5f);
    if (memcmp(pp, p->last_pre, sizeof pp) != 0 || !p->pre_primed) {
        memcpy(p->last_pre, pp, sizeof pp);
        PreParts q; pre_defaults(&q);
        q.rp = pp[0] * 1e3;             /* kohm -> ohm */
        q.rk = pp[1];
        q.ck = pp[2] * 1e-6;            /* uF   -> F   */
        q.vpp = pp[3];
        q.rl = pp[4] * 1e3;
        p->pre.p = q;
        pre_rebuild(&p->pre);           /* clamps, as the power stage does */
        /* K just changed, so the stage table is stale. Start a fresh build;
           the exact Newton solve carries the audio until it completes. */
        pre_tbl_refresh(&p->pre);
        if (!p->pre_primed) pre_settle(p);
    }

#ifdef OTR_BLOCKLOG
    unsigned long long bl_reg[5] = {0,0,0,0,0}, bl_t;
    const unsigned long long bl_it0[4] = {
        (unsigned long long)p->ts.iters,  (unsigned long long)p->pre.iters,
        (unsigned long long)p->amp.iters, (unsigned long long)p->amp.miters };
#  define BL_T0()      (bl_t = __rdtsc())
#  define BL_T1(k)     (bl_reg[k] += __rdtsc() - bl_t)
#else
#  define BL_T0()      ((void)0)
#  define BL_T1(k)     ((void)0)
#endif
    for (uint32_t i = 0; i < n; ++i) {
        double rhs[N], xn[N];
        double src = (double)p->in[i];

        /* ---- ONE oversampled region, not two ---------------------------
         *
         * The clipper and V1a are adjacent in the chain, so running each in
         * its own 4x region meant: upsample, clip, DOWNsample, UPsample,
         * triode, downsample. That is a whole resample round trip between two
         * stages that never see base rate anyway -- pure waste, and worse
         * than waste: the intermediate decimation band-limits the clipper's
         * output to 0.85 Nyquist and the re-interpolation puts images back,
         * so the triode was fed a signal that had been through a filter pair
         * for no reason.
         *
         * Now: upsample once, run whichever stages are engaged at 4x,
         * downsample once. Measured 18 984 -> see doc/milestone5.md.
         *
         * REVISED 2026-08-04: the two stages do not want the same ratio, so
         * they now get a region each. Measured alias, bin-centred unwindowed
         * FFT at 3000.73 Hz, against measured CPU cost:
         *
         *              alias @ drive 1.0      cost (CPU ms / 256 blk)
         *   clipper   2x -37.0   4x -53.5      1.884 at 4x
         *   triode    2x -154.0  4x -154.4     2.040 at 4x, 1.05 at 2x
         *
         * The clipper genuinely needs 4x -- diode clipping throws off far
         * more high-frequency content than a triode, and at 2x its fold-back
         * is audible hash. The triode is indistinguishable at 2x, so running
         * it at 4x was buying nothing and costing ~1 ms a block. Sharing one
         * region forced the triode up to the clipper's ratio; two regions let
         * each sit where its own measurement puts it.
         *
         * The extra round trip this costs is small: triode at 4x measured
         * 2.040 ms against 0.523 at 1x, almost exactly 4x, so the FIR work is
         * near-free and the Newton solves are the entire cost.
         */
        /* When the triode is ALSO at 4x it shares region A with the clipper
           rather than getting its own: same ratio, so a second round trip
           would be pure overhead. Measured -- forcing the split in that case
           cost 5.361 ms against 4.876 merged. Region B exists only for the
           case the ratios genuinely differ. */
        const int pre4 = (pre_on && pre_ov);    /* triode rides region A */
        const int pre2 = (pre_on && !pre_ov);   /* triode gets region B  */

        /* ---- region A: OTR_OS (4x) -- clipper, and the triode if 4x ---- */
        BL_T0();
        if (clip || pre4) {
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
                double y = acc * OTR_OS;
                if (clip) y = ts_step(&p->ts, y);
                if (pre4) y = pre_step(&p->pre, y * pre_in) * pre_out;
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

        /* ---- region B: V1a triode, ratio from the OS switch ----
         *
         * 2x is transparent up to about 1.0 at the grid and degrades past it;
         * 4x holds everywhere. Measured alias, triode alone:
         *
         *     drive      4x        2x
         *      1.0    -154.4    -154.0
         *      2.0    -131.8     -79.3
         *      4.0     -89.8     -60.6
         *      8.0     -67.0     -44.2
         *
         * -44.2 dB is the neighbourhood of the -39.8 dB that 1x produced,
         * i.e. audible hash, so 2x is not unconditionally safe at the drives
         * this stage is capable of. The switch therefore picks the ratio
         * rather than the code picking it: OFF = 2x and cheap, ON = 4x and
         * clean under everything. */
        BL_T1(0);
        BL_T0();
        if (pre2) {
            p->up2_hist[p->up2_pos] = src;
            if (++p->up2_pos == OTR_PH2) p->up2_pos = 0;

            for (int ph = 0; ph < OTR_OS2; ++ph) {
                double acc = 0.0;
                int idx = p->up2_pos;
                for (int k = 0; k < OTR_PH2; ++k) {
                    idx = (idx == 0) ? OTR_PH2 - 1 : idx - 1;
                    acc += otr_fir2[k * OTR_OS2 + ph] * p->up2_hist[idx];
                }
                double y = pre_step(&p->pre, acc * OTR_OS2 * pre_in) * pre_out;
                p->dn2_hist[p->dn2_pos] = y;
                if (++p->dn2_pos == OTR_NTAP2) p->dn2_pos = 0;
            }

            double acc = 0.0;
            int idx = p->dn2_pos;
            for (int k = 0; k < OTR_NTAP2; ++k) {
                idx = (idx == 0) ? OTR_NTAP2 - 1 : idx - 1;
                acc += otr_fir2[k] * p->dn2_hist[idx];
            }
            src = acc;
        }

        /* 1x is no longer offered: it measured -39.8 dB alias at drive 2.0,
           which is the "paper cracking" this stage was reported for. The
           cheap option is now 2x, which is 90 dB better there. */

        for (int r = 0; r < N; r++) rhs[r] = p->w[r];
        for (int k = 0; k < p->ncnz; k++)
            rhs[p->cnz[k].r] += p->cnz[k].v * p->x[p->cnz[k].c];
        rhs[ROW_V] += src;                       /* source drives its own row */

        for (int r = 0; r < N; r++) {
            double s = 0.0;
            for (int c = 0; c < N; c++) s += p->Ainv[r][c] * rhs[c];
            xn[r] = s;
        }

        for (int r = 0; r < N; r++) p->w[r] = -p->w[r];
        for (int k = 0; k < p->ncnz; k++)
            p->w[p->cnz[k].r] += p->cnz[k].v * (xn[p->cnz[k].c] - p->x[p->cnz[k].c]);
        memcpy(p->x, xn, sizeof xn);

        /* the wiper, not the stack output: the pot is in the network now */
        BL_T1(1);

        double y = xn[NODE_W] * g;
        BL_T0();
        if (amp_on) {
            y = amp_step(&p->amp, y * a_in) * a_out;
            const double f = fabs(p->amp.B_prev) / (A_MU0 * p->amp.p.ms);
            if (f > p->flux_pk) p->flux_pk = f;
        }
        /* The cabinet is the last thing in the chain because it is the last
           thing in the room. It runs whether or not the power stage does --
           a pedal into a cab with no amp is a real signal path. */
        BL_T1(3);
        /* The cabinet is NOT run here. See the batched pass after the loop. */
        p->out[i] = (float)y;

        if (scope_on) {
            p->ring[p->ring_w] = scope_in ? p->in[i] : p->out[i];
            p->ring_w = (p->ring_w + 1) & (SCOPE_RING - 1);
        }
    }

    /* ---- cabinet, batched over the whole block ----------------------
     *
     * Run per sample, interleaved with the amp and the triode, this was
     * measured at 85 extra L1 misses a sample -- it TRIPLED the miss rate
     * of the whole plugin while adding only 4% to the instruction count.
     * Not because it is big: its working set is ~12 kB of history plus
     * coefficients and would sit in a 32 kB L1 quite happily. The problem
     * is that the stages between two cab_step() calls sweep their own
     * tables and evict it every time, so all 12 kB is refetched 48 000
     * times a second.
     *
     * Batched, the same 12 kB is fetched once per BLOCK and stays hot for
     * every sample in it. Identical arithmetic and identical output -- the
     * filter is time-invariant, so the order the samples are fed to it in
     * does not change what comes out. In place on p->out, so it costs no
     * buffer either.
     *
     * The cost of the interleaving was invisible on an idle machine, where
     * a miss lands in L2 for ~12 cycles. Under a loaded L2/L3 those misses
     * are what turned a 21% plugin into an unusable one.
     */
    BL_T0();
    if (cab_on)
        for (uint32_t i = 0; i < n; ++i)
            p->out[i] = cab_step(&p->cab, p->out[i]);
    BL_T1(4);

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

#ifdef OTR_BLOCKLOG
    {   const unsigned long long its[4] = {
            (unsigned long long)p->ts.iters  - bl_it0[0],
            (unsigned long long)p->pre.iters - bl_it0[1],
            (unsigned long long)p->amp.iters - bl_it0[2],
            (unsigned long long)p->amp.miters- bl_it0[3] };
        bl_add(&p->blog, __rdtsc() - bl_t0, n, p->fs, bl_reg, its); }
#endif
#ifdef OTR_HAVE_MXCSR
    _mm_setcsr(mxcsr);
#endif
}

static void cleanup(LV2_Handle h)
{
#ifdef OTR_BLOCKLOG
    { OTR* q = (OTR*)h;
      q->blog.stop = 1;
      if (q->blog.th_on) pthread_join(q->blog.th, NULL);
      bl_dump(&q->blog); }
#endif
    free(h);
}

static const LV2_Descriptor descriptor = {
    OTR_URI, instantiate, connect_port, activate, run, NULL, cleanup, NULL
};

LV2_SYMBOL_EXPORT
const LV2_Descriptor* lv2_descriptor(uint32_t i)
{
    return i == 0 ? &descriptor : NULL;
}
