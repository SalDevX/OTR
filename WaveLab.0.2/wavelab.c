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
#include "stack.h"
#include "ts.h"
#include "f2b.h"
#include "spring.h"
#include "amp_pp.h"
#include "pre.h"
#include "fir.h"
#include "cab.h"
#include "bass.h"
#include <math.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__SSE2__) || defined(__x86_64__)
#  include <xmmintrin.h>
#  define OTR_HAVE_MXCSR 1
#endif

/* Overridable so a second bundle can be built from these exact sources under
   a different URI and installed alongside this one -- see the nogui target in
   the Makefile, which exists to A/B the GUI's cost against the DSP's. With no
   -D on the command line this is unchanged and the binary is identical. */
#ifndef OTR_URI
#define OTR_URI "urn:saldev:otrwavelab_v2"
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



/* Every component in both networks is a control port. The values below are
   the stock parts; the ports carry them in the units a schematic uses
   (kohm, nF, pF) so what is dialled in can be read straight off and baked
   back into the source. */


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
#define P_TS_CLEAN   119    /* clipper's clean path: 1 blended in (stock), 0 out */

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
#define P_TS_ASYM    75     /* clipper diode Is mismatch, -0.9..0.9      */
/* Health readout, not a control. Every stage has counted its non-convergences
   since it was written and NOTHING ever read the counter, so a solver in
   trouble was invisible and had to be inferred from CPU symptoms. Publishing
   it makes the plugin say so instead. */
#define P_SOLVER_NC  76
/* Input and output level, published for the panel meters. Output ports rather
   than atom keys on the scope object: the scope already carries ONE peak, for
   whichever end scope_src points at, and metering both ends at once is a
   different question from what the scope answers. A plain float port is also
   two lines here against a forge, a URID map and a parser on the UI side. */
#define P_IN_PEAK    77
#define P_OUT_PEAK   78
/* Appended AFTER the three readouts rather than slotted in beside the other
   switches. Index is the automation identity in a host, so inserting one in
   the middle would silently re-point every saved envelope past it. */
#define P_BASS_BOOST 79
#define P_AMP_RHT    80     /* supply resistance: rectifier + transformer */
#define P_AMP_CHT    81     /* reservoir cap                              */
#define P_AMP_RLOAD  82     /* OT primary, plate to plate                 */
#define P_AMP_TRI    83     /* screens strapped to plates: 0.1's voice    */
#define P_AMP_NFB    84     /* global negative feedback                   */
#define P_TBL_MISS   85     /* output: clipper table misses per second    */
#define P_TS_LEVEL   86     /* the pedal's own LEVEL pot                  */
#define P_AMP_PRS    87     /* presence: shunts the feedback tap at HF    */
#define P_OS_HI      88     /* region A at 8x instead of 4x               */
#define P_AMP_OS     89     /* the power stage at 2x instead of base rate */
#define P_AMP_SAG    90     /* B+ collapse under load, % of amp_rht       */
#define P_AMP_LLEAK  91     /* OT leakage inductance, mH                  */
#define P_AMP_CW     92     /* OT winding shunt capacitance, pF           */
#define P_GRID_C     93     /* capacitance at the volume wiper, pF        */
#define P_DIODE_TYPE 94     /* clipper diode set: 0 = the Is/n ports      */
#define P_DIODE_VT   95     /* diode thermal voltage kT/q, mV             */
#define P_MIC_B_DIST 96     /* second mic: distance, cm                   */
#define P_MIC_B_AXIS 97     /* second mic: off centre, cm                 */
#define P_MIC_B_TYPE 98     /* second mic: capsule                        */
#define P_MIC_BLEND  99     /* how much of mic B is in the sum            */
#define P_CAB_PREDLY 100    /* room pre-delay, ms                         */
#define P_CAB_MAKEUP 101    /* cabinet output trim, dB                    */
#define P_CAB_WOOD   102    /* panel resonance amount                     */
#define P_CAB_SIZE   120    /* room size, x the reference room            */
#define P_OUT_R      103    /* right output: the plugin is 1-in 2-out now */
#define P_MIC_WIDTH  104    /* how far apart the two mics are panned      */
/* ---- the studio preamp, an Alembic F-2B in front of the amp ---------- */
#define P_F2B_ON     105
#define P_F2B_MODE   106    /* 0 = in front of the amp, 1 = instead of it  */
#define P_F2B_DRIVE  107
#define P_F2B_BASS   108
#define P_F2B_MID    109
#define P_F2B_TREB   110
#define P_F2B_VOL    111
#define P_F2B_BRIGHT 112
#define P_F2B_MASTER 113
/* ---- the reverb tank, from OnTheRoad.4 (2026-12-03) ------------------ */
#define P_REV_ON     114
#define P_REV_MIX    115
#define P_REV_TAIL   116
#define P_REV_DAMP   117
#define P_REV_DISP   118
#define N_PORTS      90     /* was 75, which was wrong and unused: the ports
                               already ran 0..75, i.e. 76 of them */

/* One record per run() call, for the block log. */
typedef struct { double t; float ms; uint32_t n; } OtrBlk;

typedef struct {
    const float* in;
    float*       out;
    const float* treble;
    const float* bass;
    const float* mid;
    const float* level;
    const float* mid_pot;
    const float* bass_boost;
    const float* diode_type;
    const float* diode_vt;
    const float* mic_b_dist;
    const float* mic_b_axis;
    const float* mic_b_type;
    const float* mic_blend;
    const float* cab_predelay;
    const float* cab_makeup;
    const float* cab_wood;
    const float* cab_size;
    const float* mic_width;
    const float* f2b_on;    const float* f2b_mode;  const float* f2b_drive;
    const float* f2b_bass;  const float* f2b_mid;   const float* f2b_treb;
    const float* f2b_vol;   const float* f2b_bright;const float* f2b_master;
    const float* rev_on;    const float* rev_mix;   const float* rev_tail;
    const float* rev_damp;  const float* rev_disp;
    float*       out_r;
    const float* amp_sag;
    const float* amp_lleak;
    const float* amp_cw;
    const float* grid_c;
    const float* amp_rht;
    const float* amp_cht;
    const float* amp_rload;
    const float* amp_tri;
    const float* amp_nfb;
    const float* ts_level;
    const float* amp_prs;
    const float* os_hi;
    const float* amp_os;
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
    float   last_drive, last_rop, last_dtype, last_dvt;
    double  up_hist[OTR_PH];        /* input history, base rate  */
    double  dn_hist[OTR_NTAP8];     /* clipper output, OS rate; sized for 8x */
    /* Region A's ratio, chosen at run time. up_hist is untouched: both
       kernels are 40 taps per phase by construction. */
    /* Region C: the power stage. It runs at base rate by default -- see the
       note in amp_pp.h, which concluded oversampling bought nothing from a
       RESIDUAL comparison and was wrong: measured with an incommensurate
       probe the stage aliases at -39.8 dB at amp_drive 36 and -21.7 at 44.
       A null test cannot see aliasing, which is the fourth time that has
       caught us. */
    double  up3_hist[OTR_PH];       /* 40 taps per phase in every kernel  */
    double  dn3_hist[OTR_NTAP];     /* sized for the 4x decimator         */
    int     up3_pos, dn3_pos;
    float   last_amp_os;
    int           osC, ntapC;
    const double* firC;

    int           osA, ntapA;
    const double* firA;
    float         last_os_hi;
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

    Stack  stk;            /* the tone stack, its own type since 2026-08-17 */
    /* The studio preamp and its own 2x region. It sits ahead of everything,
       so it cannot share the clipper's region -- that one is downstream. */
    F2B    f2b;
    Spring rev;            /* the blackface tank, before the power stage    */
    float  last_rev[3];    /* tail, damping, dispersion: retune on change   */
    float  last_f2b[8];
    int    f2b_primed;
    double f2b_up[OTR_PH2];
    double f2b_dn[OTR_NTAP2];
    int    f2b_up_pos, f2b_dn_pos;

    float  last_t, last_b, last_m, last_mp, last_vol;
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
    const float* ts_clean;          /* 1 = the clipper's clean path in    */
    float        last_ts_clean;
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
    float*       solver_nc;         /* output: non-convergences per second */
    float*       tbl_miss;          /* output: clipper table misses per s   */
    long         tm_last;
    float        tm_rate;
    float*       in_peak;           /* output: input level, linear peak     */
    float*       out_peak;          /* output: output level, linear peak    */
    double       in_pk, out_pk;     /* decayed peaks, for the meters        */
    long         nc_last;           /* summed nonconv at the last publish  */
    long         nc_win;            /* samples accumulated toward 1 s      */
    float        nc_rate;           /* last published value, held between  */
#ifdef OTR_ITERSTATS
    float        nc_peak;           /* diagnostic: worst second seen       */
    /* PER-BLOCK iteration totals. Session totals and mean iterations are
       averages, and an average cannot see the thing that causes an xrun:
       one block that costs far more than the others. Raising A_MAXIT barely
       moves the mean while multiplying what the WORST block can cost, which
       is exactly the trap this array exists to catch. Deterministic, so
       unlike cycle counts it is immune to what else is on the machine. */
    long         blk_it[32768];
    int          blk_n;
    long         amp_mark, pre_mark;
#endif
    const float* diode_lift;        /* D1/D2 out of the feedback loop     */
    float        last_lift;
    AmpStage     amp;
    float        last_amp[19];      /* balance, area, turns, rk, vpp, hyst,
                                       the five speaker-load fields, then the
                                       supply's two -- MUST match ap[] below,
                                       which it did not when the supply was
                                       added and the memcpy ran off the end --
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
    const float* ts_asym;
    Cab          cab;
    Bass         bboost;   /* the BASS knob owns `bass`; this is the stage */
    Bass         bboost_r; /* the stage is after the cab, so it needs one
                              per channel now that the cab is stereo      */
    float        last_cab[18];
    int          cab_primed;
    int          cab_dirty;         /* a change is pending a rebuild        */
    double       cab_wait;          /* samples since the last rebuild       */
    int          amp_primed;
    double       flux_pk;           /* decayed peak, for the meter         */

    /* ---- block log ---------------------------------------------------
     * What run() actually experiences, recorded from INSIDE the host.
     * Everything about the spike hunt so far has been measured from the
     * outside -- ps, jackd, sysfs -- and every theory built that way died.
     * This records the only thing nobody has looked at: the block sizes the
     * host asks for, when it asks, and how long each one takes.
     *
     * Off unless OTR_BLOCKLOG names a file, so the shipping path pays one
     * predictable branch. When on it is still RT-safe: clock_gettime is
     * vDSO, the array is preallocated at instantiate, and the file is
     * written in cleanup(). No malloc, no lock, no I/O in run(). */
    OtrBlk*      blog;
    unsigned     blog_n, blog_cap;
    const char*  blog_path;
    double       blog_t0;
} OTR;

/* ---- small dense helpers ------------------------------------------- */


/* Gauss-Jordan with partial pivoting. N is 7, so this is not worth
   optimising; it only runs when a control moves. */

/* Rebuild the system for a set of pot positions. Costs one 7x7 inverse and
   runs only when a control actually changes, not per sample. */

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
    stack_init(&p->stk, rate);   /* memsets, so it goes FIRST */
    f2b_init(&p->f2b, rate * OTR_OS2);   /* it runs in its own 2x region */
    spring_init(&p->rev, rate);          /* base rate, like the stack     */
    p->last_rev[0] = 2.0f; p->last_rev[1] = 3400.0f; p->last_rev[2] = 0.62f;
    p->stk.p = (StackParts){ RT_VAL, RB_VAL, RM_10K, RS_VAL, C1_VAL, C2_VAL, C3_VAL,
                          RV_VAL, CBR_VAL, RLEAK_VAL, RMFIX_VAL, 0, 1 };
        stack_rebuild(&p->stk, 0.5, 0.5, 0.5, 0, 0.7);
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
    bass_init(&p->bboost, rate);
    bass_init(&p->bboost_r, rate);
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
    /* Region A starts at the ratio the bundle shipped, and last_os_hi
       agrees with it so the first block does not re-rate. */
    p->osA = OTR_OS; p->ntapA = OTR_NTAP; p->firA = otr_fir;
    p->last_os_hi = 0.0f;
    p->last_amp_os = 0.0f;
    p->osC = 1; p->ntapC = 1; p->firC = NULL;
    /* Block log, opt-in via the environment so the same installed bundle can
       be instrumented without a separate build:
           OTR_BLOCKLOG=/tmp/blk.csv reaper
       Sized for about 20 minutes at 512 frames; if the host uses smaller
       blocks it fills sooner and simply stops recording rather than wrapping,
       because the FIRST minutes are the ones with the startup transient in
       them and those are worth keeping. */
    {
        /* Two ways in, because the environment variable did not survive being
           launched from a desktop icon -- which is how a host normally starts.
           The marker file needs nothing remembered at launch time:
               touch /tmp/otr-blocklog
           and the log lands next to it as /tmp/otr-blocklog.csv. */
        static char bpbuf[512];
        const char* bp = getenv("OTR_BLOCKLOG");
        if (!(bp && *bp)) {
            FILE* mk = fopen("/tmp/otr-blocklog", "r");
            if (mk) {
                fclose(mk);
                snprintf(bpbuf, sizeof bpbuf, "/tmp/otr-blocklog.csv");
                bp = bpbuf;
            }
        }
        if (bp && *bp) {
            p->blog_cap  = 1u << 18;                 /* 262144 blocks */
            p->blog      = (OtrBlk*)calloc(p->blog_cap, sizeof *p->blog);
            p->blog_path = p->blog ? bp : NULL;
            p->blog_n    = 0;
            p->blog_t0   = 0.0;
            if (p->blog) fprintf(stderr, "wavelab: block log -> %s\n", bp);
        }
    }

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
        case P_TS_ASYM:    p->ts_asym    = (const float*)data; break;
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
        case P_TS_CLEAN:   p->ts_clean   = (const float*)data; break;
        case P_AMP_AREA:   p->amp_area   = (const float*)data; break;
        case P_AMP_TURNS:  p->amp_turns  = (const float*)data; break;
        case P_AMP_RK:     p->amp_rk     = (const float*)data; break;
        case P_AMP_VPP:    p->amp_vpp    = (const float*)data; break;
        case P_AMP_HYST:   p->amp_hyst   = (const float*)data; break;
        case P_AMP_FLUX:   p->amp_flux   = (float*)data; break;
        case P_SOLVER_NC:  p->solver_nc  = (float*)data; break;
        case P_TBL_MISS:   p->tbl_miss   = (float*)data; break;
        case P_TS_LEVEL:   p->ts_level   = (const float*)data; break;
        case P_AMP_PRS:    p->amp_prs    = (const float*)data; break;
        case P_OS_HI:      p->os_hi      = (const float*)data; break;
        case P_AMP_OS:     p->amp_os     = (const float*)data; break;
        case P_IN_PEAK:    p->in_peak    = (float*)data; break;
        case P_OUT_PEAK:   p->out_peak   = (float*)data; break;
        case P_BASS_BOOST: p->bass_boost = (const float*)data; break;
        case P_DIODE_TYPE: p->diode_type = (const float*)data; break;
        case P_DIODE_VT:   p->diode_vt   = (const float*)data; break;
        case P_MIC_B_DIST: p->mic_b_dist = (const float*)data; break;
        case P_MIC_B_AXIS: p->mic_b_axis = (const float*)data; break;
        case P_MIC_B_TYPE: p->mic_b_type = (const float*)data; break;
        case P_MIC_BLEND:  p->mic_blend  = (const float*)data; break;
        case P_CAB_PREDLY: p->cab_predelay = (const float*)data; break;
        case P_CAB_MAKEUP: p->cab_makeup   = (const float*)data; break;
        case P_CAB_WOOD:   p->cab_wood     = (const float*)data; break;
        case P_CAB_SIZE:   p->cab_size     = (const float*)data; break;
        case P_MIC_WIDTH:  p->mic_width    = (const float*)data; break;
        case P_F2B_ON:     p->f2b_on     = (const float*)data; break;
        case P_F2B_MODE:   p->f2b_mode   = (const float*)data; break;
        case P_F2B_DRIVE:  p->f2b_drive  = (const float*)data; break;
        case P_F2B_BASS:   p->f2b_bass   = (const float*)data; break;
        case P_F2B_MID:    p->f2b_mid    = (const float*)data; break;
        case P_F2B_TREB:   p->f2b_treb   = (const float*)data; break;
        case P_F2B_VOL:    p->f2b_vol    = (const float*)data; break;
        case P_F2B_BRIGHT: p->f2b_bright = (const float*)data; break;
        case P_F2B_MASTER: p->f2b_master = (const float*)data; break;
        case P_REV_ON:     p->rev_on     = (const float*)data; break;
        case P_REV_MIX:    p->rev_mix    = (const float*)data; break;
        case P_REV_TAIL:   p->rev_tail   = (const float*)data; break;
        case P_REV_DAMP:   p->rev_damp   = (const float*)data; break;
        case P_REV_DISP:   p->rev_disp   = (const float*)data; break;
        case P_OUT_R:      p->out_r        = (float*)data; break;
        case P_AMP_SAG:    p->amp_sag    = (const float*)data; break;
        case P_AMP_LLEAK:  p->amp_lleak  = (const float*)data; break;
        case P_AMP_CW:     p->amp_cw     = (const float*)data; break;
        case P_GRID_C:     p->grid_c     = (const float*)data; break;
        case P_AMP_RHT:    p->amp_rht    = (const float*)data; break;
        case P_AMP_CHT:    p->amp_cht    = (const float*)data; break;
        case P_AMP_RLOAD:  p->amp_rload  = (const float*)data; break;
        case P_AMP_TRI:    p->amp_tri    = (const float*)data; break;
        case P_AMP_NFB:    p->amp_nfb    = (const float*)data; break;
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
    memset(p->stk.x, 0, sizeof p->stk.x);
    memset(p->stk.w, 0, sizeof p->stk.w);
    f2b_reset(&p->f2b);
    spring_reset(&p->rev);
    memset(p->f2b_up, 0, sizeof p->f2b_up);
    memset(p->f2b_dn, 0, sizeof p->f2b_dn);
    p->f2b_up_pos = p->f2b_dn_pos = 0;
    memset(p->up_hist, 0, sizeof p->up_hist);
    memset(p->dn_hist, 0, sizeof p->dn_hist);
    p->up_pos = p->dn_pos = 0;
    memset(p->up2_hist, 0, sizeof p->up2_hist);
    memset(p->dn2_hist, 0, sizeof p->dn2_hist);
    p->up2_pos = p->dn2_pos = 0;
    cab_reset(&p->cab);         /* convolution history only; keeps the IR */
    bass_reset(&p->bboost);       /* shelf state and both FIR histories */
    bass_reset(&p->bboost_r);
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

/* vDSO, no syscall -- safe on the audio thread. */
static double otr_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec;
}

static void run(LV2_Handle h, uint32_t n)
{
    OTR* p = (OTR*)h;
    const double blk_t0 = (p->blog && p->blog_n < p->blog_cap) ? otr_now() : 0.0;

#ifdef OTR_HAVE_MXCSR
    const unsigned mxcsr = _mm_getcsr();
    _mm_setcsr(mxcsr | 0x8040u);
#endif
#ifdef OTR_ITERSTATS
    p->amp_mark = p->amp.it_total;
    p->pre_mark = p->pre.it_total;
#endif

    const float t  = p->treble ? *p->treble : 0.5f;
    const float b  = p->bass   ? *p->bass   : 0.5f;
    const float m  = p->mid    ? *p->mid    : 0.5f;
    /* mid_pot is retired. It widened the amp's MID range, and the switch it
       sat behind is now the BASS booster's -- so the tone stack is built with
       the mid pot in its NORMAL position always, whatever the port says. The
       port stays in the TTL so old sessions and old automation still load;
       it simply no longer does anything. */
    const float mp = 0.0f;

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
    /* The diode set overrides Is and n together, so like the bright cap it has
       to force the refactor itself -- it lives outside the tweak block. */
    const float dtype = p->diode_type ? *p->diode_type : 0.0f;
    if (dtype != p->last_dtype) { p->last_dtype = dtype; tw_changed = 1; }
    const float dvt = p->diode_vt ? *p->diode_vt : 25.85f;
    if (dvt != p->last_dvt) { p->last_dvt = dvt; tw_changed = 1; }
    /* The tone pot and the stage switch live outside the tweak block, so they
       have to force the refactor themselves -- exactly the bug the 0.1 stack
       parts had, where toggling the bright cap did nothing until an unrelated
       control moved. */
    const float tone_v = p->tone ? *p->tone : 0.5f;
    const float tone_e = (p->tone_on && *p->tone_on > 0.5f) ? 1.0f : 0.0f;
    if (tone_v != p->last_tone || tone_e != p->last_tone_on) {
        p->last_tone = tone_v; p->last_tone_on = tone_e; tw_changed = 1;
    }
    /* 0 or unconnected = stock, so older sessions sound as they did. */
    /* CLEAN, off by default (2026-12-04): the clean path is blended in
       only when the switch is lit. Unconnected = the default, off. */
    const float ts_cl = (p->ts_clean && *p->ts_clean > 0.5f) ? 1.0f : 0.0f;
    if (ts_cl != p->last_ts_clean) { p->last_ts_clean = ts_cl; tw_changed = 1; }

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
                            (!p->bright || *p->bright > 0.5f) ? 1 : 0,
                            (p->grid_c ? *p->grid_c : 15.0f) * 1e-12 };
    if (memcmp(&sp, &p->stk.p, sizeof sp)) { p->stk.p = sp; p->primed = 0; }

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
        q.vt   = (double)dvt * 1e-3;    /* mV -> V, applies to any set */
        /* Published SPICE models. Is and n are not independent knobs on a real
           part -- they are two numbers describing one junction -- so a device
           setting moves both, and the Is/n ports only apply at "Custom".
           Forward drop at 1 mA, which is what actually sets where the stage
           starts to clip: Si 0.58 V, Si x2 1.17, Ge 0.29, Schottky 0.09,
           LED red 1.70, LED green 2.19. */
        {   static const struct { double is, n; } DIODE[] = {
                { 0.0,      0.0    },   /* 0 Custom: the ports stay in charge */
                { 2.52e-9,  1.752  },   /* 1 Si 1N4148, the stock TS-808 pair */
                { 2.52e-9,  3.504  },   /* 2 two in series: twice the emission */
                { 2.00e-7,  1.300  },   /* 3 Ge 1N34A                          */
                { 3.17e-5,  1.000  },   /* 4 Schottky 1N5817                   */
                { 1.00e-18, 1.900  },   /* 5 LED red                           */
                { 1.00e-19, 2.300  }    /* 6 LED green                         */
            };
            int dt = (int)(dtype + 0.5f);
            if (dt < 0) dt = 0;
            if (dt > (int)(sizeof DIODE / sizeof DIODE[0]) - 1)
                dt = (int)(sizeof DIODE / sizeof DIODE[0]) - 1;
            if (dt > 0) { q.dis = DIODE[dt].is; q.dn = DIODE[dt].n; }
        }
        q.gbw  = tw[9] * 1e6;   q.slew = tw[10];       q.vrail = tw[11];
        q.diodes = (lift > 0.5f) ? 0 : 1;
        q.dasym  = p->ts_asym ? *p->ts_asym : 0.0f;
        q.tone       = p->tone ? *p->tone : 0.5f;
        q.tone_stage = (p->tone_on && *p->tone_on > 0.5f) ? 1 : 0;
        q.clean      = ts_cl > 0.5f;
        ts_set_parts(&p->ts, &q);
    }

    /* The matrices only depend on the pots, so refactor on change rather
       than per sample. An 8x8 inverse is ~1 us; a block is milliseconds. */
    const float vol = p->vol ? *p->vol : 0.7f;
    if (!p->primed || t != p->last_t || b != p->last_b ||
        m != p->last_m || mp != p->last_mp || vol != p->last_vol) {
        stack_rebuild(&p->stk, t, b, m, mp > 0.5f, vol);
        p->last_t = t; p->last_b = b; p->last_m = m; p->last_mp = mp;
        p->last_vol = vol;
        p->primed = 1;
    }

    const double g = pow(10.0, (p->level ? *p->level : 0.0f) / 20.0);

    /* ---- reverb tank ------------------------------------------------ */
    const int    rev_on  = (p->rev_on && *p->rev_on > 0.5f);
    const double rev_mix = rev_on ? (p->rev_mix ? *p->rev_mix : 0.0f) : 0.0;
    {
        const float rp[3] = { p->rev_tail ? *p->rev_tail : 2.0f,
                              p->rev_damp ? *p->rev_damp : 3400.0f,
                              p->rev_disp ? *p->rev_disp : 0.62f };
        if (memcmp(rp, p->last_rev, sizeof rp) != 0) {
            memcpy(p->last_rev, rp, sizeof rp);
            spring_set(&p->rev, p->fs, rp[0], rp[1], rp[2]);
        }
    }

    const int   clip = (p->clip_on && *p->clip_on > 0.5f);
    const float dr  = p->drive ? *p->drive : 0.5f;
    /* With D1/D2 lifted there is nothing left to clamp the loop, and the
       nullor is an idealisation with no output limit of its own: measured
       peak 830.8 against 0.646 with the macromodel. Force the real op-amp
       whenever the diodes are out, so the mod cannot produce a blast. */
    /* REAL IC retired 2026-08-07. The JRC4558 macromodel measured +47.6%
       against the nullor and did not earn it musically: it lifts H3 from
       -20.7 to -15.7 dB -- more honk, not less -- and improves the fizz
       ratio by only 1.7 dB. The nullor is now the only voice, and port 9 is
       ignored rather than removed so that saved sessions keep their port
       indices.

       The interlock stays. With D1/D2 lifted the nullor has no output limit
       of its own -- measured peak 830.8 against the macromodel's 0.646 --
       and diode_lift is still an automatable port even though the UI no
       longer exposes it. That one case must keep forcing the macromodel. */
    float rop = 0.0f;
    if (lift > 0.5f) rop = 1.0f;
    if (dr != p->last_drive) { ts_rebuild(&p->ts, dr); p->last_drive = dr; }
    /* The pedal's LEVEL pot. A scalar on the stage output, so it is set
       straight in rather than going through the parts struct -- it changes
       no matrix entry and must not trigger a refactor. */
    p->ts.tlev = p->ts_level ? *p->ts_level : 1.0f;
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
    const float ap[19] = {
        p->amp_bal   ? *p->amp_bal   : 1.0f,
        p->amp_area  ? *p->amp_area  : 6.0f,
        p->amp_turns ? *p->amp_turns : 3000.0f,
        p->amp_rk    ? *p->amp_rk    : 278.0f,
        p->amp_vpp   ? *p->amp_vpp   : 359.0f,
        (p->amp_hyst && *p->amp_hyst > 0.5f) ? 1.0f : 0.0f,
        (p->spk_on && *p->spk_on > 0.5f) ? 1.0f : 0.0f,
        p->spk_znom  ? *p->spk_znom  : 8.0f,
        p->spk_fs    ? *p->spk_fs    : 75.0f,
        p->spk_re    ? *p->spk_re    : 6.9f,
        p->spk_le    ? *p->spk_le    : 0.68f,
        /* SAG scales the supply resistance rather than replacing it: depth
           is the volts lost across rht and recovery is rht*cht, so one knob
           moves both exactly as the component does. 0 is bit-identical to
           having no sag control at all.

           Exponential, because the effect is: measured droop on a driven
           constant burst is -0.23 dB at the stock 130 ohm, -0.55 at 1k and
           -1.24 at 2k, so a linear control spends most of its travel below
           audibility. 20^(sag/100) puts stock at 0 and 2.6k at +100. */
        (float)((p->amp_rht ? *p->amp_rht : 130.0f)
            * pow(20.0, (p->amp_sag ? *p->amp_sag : 0.0f) / 100.0)),
        p->amp_cht   ? *p->amp_cht   : 16.0f,
        p->amp_rload ? *p->amp_rload : 4200.0f,
        (p->amp_tri && *p->amp_tri > 0.5f) ? 1.0f : 0.0f,
        p->amp_nfb   ? *p->amp_nfb   : 0.0f,
        p->amp_prs   ? *p->amp_prs   : 0.0f,
        p->amp_lleak ? *p->amp_lleak : 20.0f,
        p->amp_cw    ? *p->amp_cw    : 150.0f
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
        /* The supply. vpp above is the RAW rail; these two put B+ downstream
           of the rectifier so it can sag. */
        q.rht = ap[11];
        q.cht = ap[12] * 1e-6;          /* uF -> F */
        q.rload = ap[13];               /* OT primary, plate to plate */
        q.tri   = (ap[14] > 0.5f);      /* triode-connected */
        q.nfb   = ap[15];               /* global feedback  */
        /* Presence is the shunt cap. 0..1 maps onto 0..2.2uF, which is
           where it stays a PRESENCE control: past about 3uF it stops
           lifting the top and starts undoing the loop everywhere
           (+2.4 dB at 100 Hz at 15uF, measured). */
        q.prs   = ap[16] * 2.2e-6;
        q.lleak = ap[17] * 1e-3;        /* mH -> H  */
        q.cw    = ap[18] * 1e-12;       /* pF -> F  */
        p->amp.p = q;
        amp_rebuild(&p->amp);           /* clamps to the validated box */
        if (!p->amp_primed) amp_settle(p);
    }

    /* ---- the studio preamp ------------------------------------------ */
    const int f2b_on = (p->f2b_on && *p->f2b_on > 0.5f);
    /* 1 = INSTEAD OF: the F-2B replaces the amp's own preamp and drives the
       power stage directly, which is the studio use. 0 = IN FRONT, two
       Fender preamps in series, which is what patching one into an input
       actually does. */
    const int f2b_inst = (p->f2b_mode && *p->f2b_mode > 0.5f);
    {
        const float fp[8] = {
            p->f2b_drive  ? *p->f2b_drive  : 0.0f,
            p->f2b_bass   ? *p->f2b_bass   : 0.5f,
            p->f2b_mid    ? *p->f2b_mid    : 0.5f,
            p->f2b_treb   ? *p->f2b_treb   : 0.5f,
            p->f2b_vol    ? *p->f2b_vol    : 0.5f,
            (p->f2b_bright && *p->f2b_bright > 0.5f) ? 1.0f : 0.0f,
            p->f2b_master ? *p->f2b_master : 0.0f,
            0.0f
        };
        if (memcmp(fp, p->last_f2b, sizeof fp) != 0 || !p->f2b_primed) {
            memcpy(p->last_f2b, fp, sizeof fp);
            f2b_set(&p->f2b, fp[3], fp[1], fp[2], fp[4],
                    fp[5] > 0.5f, fp[0], fp[6]);
            if (!p->f2b_primed) {
                /* Both triodes bias through their cathode networks and start
                   nowhere near where they settle. 0.5 s, as pre_settle uses. */
                f2b_settle(&p->f2b, 0.5);
                p->f2b_primed = 1;
            }
        }
    }

    /* ---- cabinet, microphone and room ------------------------------
     * The IR is rebuilt only when a control actually moves. That costs a
     * pair of 4096-point FFTs, which is far too much to do every block but
     * is nothing as a one-off, and the result is faded into the live
     * coefficients over the following blocks rather than swapped in. */
    const int cab_on = (p->cab_on && *p->cab_on > 0.5f);
    /* Hoisted like cab_on: a port read per sample would be the same answer
       48000 times, and the branch is what keeps the stage free when it is
       off -- which is how it ships. */
    const int bass_on = (p->bass_boost && *p->bass_boost > 0.5f);
    const float cp[18] = {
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
        p->spk_fs     ? *p->spk_fs     : 75.0f,
        p->mic_b_dist ? *p->mic_b_dist : 15.0f,
        p->mic_b_axis ? *p->mic_b_axis : 0.0f,
        p->mic_b_type ? *p->mic_b_type : 0.0f,
        p->mic_blend  ? *p->mic_blend  : 0.25f,
        p->cab_predelay ? *p->cab_predelay : 0.0f,
        p->cab_makeup   ? *p->cab_makeup   : 0.0f,
        p->cab_wood     ? *p->cab_wood     : 0.35f,
        p->mic_width    ? *p->mic_width    : 0.6f,
        /* unconnected = the reference room, what every session had before */
        p->cab_size     ? *p->cab_size     : 1.0f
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
        p->cab.p.bdist   = cp[9]  * 0.01;       /* cm -> m */
        p->cab.p.baxis   = cp[10] * 0.01;
        p->cab.p.bmic    = (int)(cp[11] + 0.5f);
        p->cab.p.bblend  = cp[12];
        p->cab.p.predelay = cp[13] * 1e-3;      /* ms -> s */
        p->cab.p.makeup   = pow(10.0, cp[14] / 20.0);
        p->cab.p.wood     = cp[15];
        p->cab.p.width    = cp[16];
        p->cab.p.size     = cp[17];
        cab_rebuild(&p->cab);
        if (!p->cab_primed) {
            memcpy(p->cab.h, p->cab.target, sizeof p->cab.h);
            p->cab.fading = 0;
            p->cab_primed = 1;
        }
    }
    cab_fade(&p->cab);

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
    /* Region A's ratio. 4x is what the bundle shipped; 8x is for when the
       stages are being leaned on, where 4x measured -54.7 dB of fold-back at
       pre_drive 30 against -74.9 at 8x. It is a switch and not a default
       because it costs 48% and buys nothing when the stages are not pushed. */
    const float os_hif = (p->os_hi && *p->os_hi > 0.5f) ? 1.0f : 0.0f;
    if (os_hif != p->last_os_hi) {
        p->last_os_hi = os_hif;
        p->osA   = os_hif > 0.5f ? OTR_OS8   : OTR_OS;
        p->ntapA = os_hif > 0.5f ? OTR_NTAP8 : OTR_NTAP;
        p->firA  = os_hif > 0.5f ? otr_fir8  : otr_fir;
        /* The histories are at the OLD rate and the decimator length just
           changed; carrying them over is the same class of bug as the
           reactive-load switch stranding inductor current. Zero ENERGY. */
        memset(p->dn_hist, 0, sizeof p->dn_hist);
        memset(p->up_hist, 0, sizeof p->up_hist);
        p->dn_pos = p->up_pos = 0;
        /* the clipper is discretised at the oversampled rate, so it has to be
           re-derived, not just fed faster */
        p->ts.fs = p->fs * p->osA;
        ts_rebuild(&p->ts, p->drive ? *p->drive : 0.5f);
        ts_reset(&p->ts);
    }
    /* The power stage's ratio. Same argument as region A and the same
       reason it is a switch: this stage is 54% of the plugin, so 2x costs
       about half the whole thing again and buys nothing until it is pushed. */
    /* 0 / 1 / 2, not a boolean -- it selects base / 2x / 4x. It was a
       boolean when this was a toggle, which silently pinned 4x to 2x. */
    float amp_osf = p->amp_os ? *p->amp_os : 0.0f;
    if (amp_osf < 0.0f) amp_osf = 0.0f;
    if (amp_osf > 2.0f) amp_osf = 2.0f;
    if (amp_osf != p->last_amp_os) {
        p->last_amp_os = amp_osf;
        /* 0 = base, 1 = 2x, 2 = 4x. Both kernels are 40 taps per phase, so
           only the decimator length and the ratio change. */
        if (amp_osf > 1.5f)      { p->osC = OTR_OS;  p->ntapC = OTR_NTAP;  p->firC = otr_fir;  }
        else if (amp_osf > 0.5f) { p->osC = OTR_OS2; p->ntapC = OTR_NTAP2; p->firC = otr_fir2; }
        else                     { p->osC = 1;       p->ntapC = 1;         p->firC = NULL;     }
        p->amp.fs = p->fs * p->osC;
        amp_rebuild(&p->amp);
        amp_reset(&p->amp);
        amp_settle(p);
        memset(p->up3_hist, 0, sizeof p->up3_hist);
        memset(p->dn3_hist, 0, sizeof p->dn3_hist);
        p->up3_pos = p->dn3_pos = 0;
    }
    const int amp_ov = (amp_osf > 0.5f);

    const float pre_osf = (!p->pre_os || *p->pre_os > 0.5f) ? 1.0f : 0.0f;
    if (pre_osf != p->last_pre_os) {
        p->last_pre_os = pre_osf;
        pre_set_rate(p, p->fs * (pre_osf > 0.5f ? p->osA : OTR_OS2));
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
        if (!p->pre_primed) pre_settle(p);
    }

    /* Block peaks for the two level meters, taken at the very ends of the
       chain: blk_in before anything touches the signal, blk_out on what is
       actually handed back to the host. */
    double blk_in = 0.0, blk_out = 0.0;

    for (uint32_t i = 0; i < n; ++i) {
        double rhs[N], xn[N];
        double src = (double)p->in[i];
        { const double a = fabs(src); if (a > blk_in) blk_in = a; }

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
        /* ---- region F: the studio preamp, ahead of everything ---------
         *
         * Its own region and not the clipper's, because the clipper is
         * DOWNSTREAM: region A is entered after this and cannot contain it.
         * 2x, on the same measurement that puts the amp's V1a there -- it is
         * the same 12AX7, and that device measures -154 dB of fold-back at 2x
         * at drive 1.0. Two triodes and a stack, so it is the most expensive
         * thing in the plugin after the power stage; it costs nothing at all
         * when the switch is off, which is how it ships. */
        if (f2b_on) {
            p->f2b_up[p->f2b_up_pos] = src;
            if (++p->f2b_up_pos == OTR_PH2) p->f2b_up_pos = 0;
            for (int ph = 0; ph < OTR_OS2; ++ph) {
                double acc = 0.0;
                int idx = p->f2b_up_pos;
                for (int k = 0; k < OTR_PH2; ++k) {
                    idx = (idx == 0) ? OTR_PH2 - 1 : idx - 1;
                    acc += otr_fir2[k * OTR_OS2 + ph] * p->f2b_up[idx];
                }
                p->f2b_dn[p->f2b_dn_pos] = f2b_step(&p->f2b, acc * OTR_OS2);
                if (++p->f2b_dn_pos == OTR_NTAP2) p->f2b_dn_pos = 0;
            }
            double acc = 0.0;
            int idx = p->f2b_dn_pos;
            for (int k = 0; k < OTR_NTAP2; ++k) {
                idx = (idx == 0) ? OTR_NTAP2 - 1 : idx - 1;
                acc += otr_fir2[k] * p->f2b_dn[idx];
            }
            src = acc;
        }

        const int pre4 = (pre_on && pre_ov);    /* triode rides region A */
        const int pre2 = (pre_on && !pre_ov);   /* triode gets region B  */
        /* INSTEAD OF takes out the amp's PREAMP -- its V1a and its tone
           stack -- and lets the F-2B drive the power stage. It does NOT take
           out the pedal: a Tube Screamer is a pedal, not part of the amp's
           preamp, and it goes on working in front of whichever preamp is
           doing the work. Leaving the amp's stack in would be two tone
           stacks in series, which is not what the switch says. */
        const int amp_pre = !(f2b_on && f2b_inst);

        /* ---- region A: OTR_OS (4x) -- clipper, and the triode if 4x ---- */
        if (clip || (pre4 && amp_pre)) {
            const int osA = p->osA, ntA = p->ntapA;
            const double* fk = p->firA;
            p->up_hist[p->up_pos] = src;
            if (++p->up_pos == OTR_PH) p->up_pos = 0;

            for (int ph = 0; ph < osA; ++ph) {
                double acc = 0.0;
                int idx = p->up_pos;
                for (int k = 0; k < OTR_PH; ++k) {
                    idx = (idx == 0) ? OTR_PH - 1 : idx - 1;
                    acc += fk[k * osA + ph] * p->up_hist[idx];
                }
                /* interpolation gain is the ratio, for a unity-sum prototype */
                double y = acc * osA;
                if (clip) y = ts_step(&p->ts, y);
                if (pre4 && amp_pre) y = pre_step(&p->pre, y * pre_in) * pre_out;
                p->dn_hist[p->dn_pos] = y;
                if (++p->dn_pos == ntA) p->dn_pos = 0;
            }

            double acc = 0.0;
            int idx = p->dn_pos;
            for (int k = 0; k < ntA; ++k) {
                idx = (idx == 0) ? ntA - 1 : idx - 1;
                acc += fk[k] * p->dn_hist[idx];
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
        if (pre2 && amp_pre) {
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

        /* the wiper, not the stack output: the pot is in the network */
        double y = amp_pre ? stack_step(&p->stk, src) * g : src * g;

        /* ---- reverb tank, BEFORE the power stage ----------------------
           Ported from OnTheRoad.4. In the amp the recovered tank signal is
           mixed with the dry preamp signal and the sum drives the phase
           inverter, so the tail gets the same power-amp compression and
           speaker colouration the dry signal does. After the cab it would be
           a studio reverb sitting on top of an amp instead. Whatever feeds
           the power stage feeds the tank -- with the F-2B INSTEAD OF the
           amp's preamp, that is the F-2B. Mix 0 (the default) skips it
           entirely, so 0.1 sessions sound as they did. */
        if (rev_mix > 0.0)
            y += rev_mix * spring_step(&p->rev, y);
        if (amp_on) {
            if (amp_ov) {
                /* region C: the power stage at 2x */
                const int osC = p->osC, ntC = p->ntapC;
                const double* fc = p->firC;
                p->up3_hist[p->up3_pos] = y * a_in;
                if (++p->up3_pos == OTR_PH) p->up3_pos = 0;
                for (int ph = 0; ph < osC; ++ph) {
                    double acc = 0.0;
                    int idx = p->up3_pos;
                    for (int k = 0; k < OTR_PH; ++k) {
                        idx = (idx == 0) ? OTR_PH - 1 : idx - 1;
                        acc += fc[k * osC + ph] * p->up3_hist[idx];
                    }
                    p->dn3_hist[p->dn3_pos] = amp_step(&p->amp, acc * osC);
                    if (++p->dn3_pos == ntC) p->dn3_pos = 0;
                }
                double acc = 0.0;
                int idx = p->dn3_pos;
                for (int k = 0; k < ntC; ++k) {
                    idx = (idx == 0) ? ntC - 1 : idx - 1;
                    acc += fc[k] * p->dn3_hist[idx];
                }
                y = acc * a_out;
            } else {
                y = amp_step(&p->amp, y * a_in) * a_out;
            }
            const double f = fabs(p->amp.B_prev) / (A_MU0 * p->amp.p.ms);
            if (f > p->flux_pk) p->flux_pk = f;
        }
        /* The cabinet is the last thing in the chain because it is the last
           thing in the room. It runs whether or not the power stage does --
           a pedal into a cab with no amp is a real signal path. */
        /* From here the signal is a PAIR. With the cabinet off both sides
           carry the same thing, which is what a mono rig is. */
        double yl = y, yr = y;
        if (cab_on) {
            float L, R;
            cab_step(&p->cab, (float)y, &L, &R);
            yl = L; yr = R;
        }
        /* The bass booster is after the cabinet for the same reason the
           cabinet is last: it is a shelf you would patch in after the amp,
           and it is putting back the bottom the pedal's input cap took out
           in the first place. In front of the cab it would only be feeding
           the cone's own low-end alignment, which is not where the body is
           missing. */
        if (bass_on) {
            yl = bass_step(&p->bboost,   (float)yl);
            yr = bass_step(&p->bboost_r, (float)yr);
        }
        p->out[i] = (float)yl;
        /* A host may still connect only the left port -- the TTL declares the
           right one, but nothing obliges a mono chain to give us a buffer. */
        if (p->out_r) p->out_r[i] = (float)yr;
        { const double a = fabs(yl) > fabs(yr) ? fabs(yl) : fabs(yr);
          if (a > blk_out) blk_out = a; }

        if (scope_on) {
            p->ring[p->ring_w] = scope_in ? p->in[i] : p->out[i];
            p->ring_w = (p->ring_w + 1) & (SCOPE_RING - 1);
        }
    }

    /* Solver health, published once a second as a RATE rather than a running
       total: a total tells you a solve failed at some point in the session,
       a rate tells you whether it is failing NOW, which is the question.
       Summed over all three stages -- one number to watch, and any of them
       going bad is equally worth knowing about.

       The per-stage counters are zeroed by amp_settle/pre_settle when a
       component changes, so the delta can go negative; re-baseline rather
       than publish a nonsense figure. */
    if (p->solver_nc) {
        const long tot = p->ts.nonconv + p->pre.nonconv + p->amp.nonconv;
        if (tot < p->nc_last) p->nc_last = tot;          /* a stage reset */
        p->nc_win += (long)n;
        if (p->nc_win >= (long)p->fs) {
            p->nc_rate = (float)(tot - p->nc_last);
            p->nc_last = tot;
            p->nc_win  = 0;
#ifdef OTR_ITERSTATS
            if (p->nc_rate > p->nc_peak) p->nc_peak = p->nc_rate;
#endif
        }
        *p->solver_nc = p->nc_rate;
    }

    /* Clipper table misses, on the same one-second window and the same
       re-baselining rule. NOT a failure: outside the table the stage falls
       back to the exact scalar Newton, so the answer is right and only the
       cost changes. What it tells you is that the clipper is being driven
       past the +/-8 V the table covers, which was measured as a 3x margin
       over a real DI. It counted zero through the whole fizz hunt, which is
       how that suspect got eliminated, and nothing could read it. */
    if (p->tbl_miss) {
        const long tm = p->ts.tbl_miss;
        if (tm < p->tm_last) p->tm_last = tm;
        if (p->nc_win == 0) {                  /* the window just rolled */
            p->tm_rate = (float)(tm - p->tm_last);
            p->tm_last = tm;
        }
        *p->tbl_miss = p->tm_rate;
    }

    if (p->amp_flux) {
        *p->amp_flux = (float)(100.0 * p->flux_pk);
        /* ~1.5 s decay so a transient stays readable on the meter */
        p->flux_pk *= pow(0.5, (double)n / (p->fs * 1.5));
    }

    /* Level meters. Peak, not RMS: what a player wants off these is whether
       the stage in front is being driven and whether the output is about to
       clip, and both of those are peak questions.

       The decay is deliberately FASTER than the flux meter's 1.5 s. That one
       is showing core saturation, where the point is that a transient stays
       readable after it has gone; a level meter that hangs that long simply
       reads wrong while you play. 250 ms is the usual PPM-ish fallback and
       tracks playing dynamics without flickering. The rise is instant --
       a peak meter that misses the transient is not a peak meter. */
    {
        const double dec = pow(0.5, (double)n / (p->fs * 0.25));
        p->in_pk  *= dec;
        p->out_pk *= dec;
        if (blk_in  > p->in_pk)  p->in_pk  = blk_in;
        if (blk_out > p->out_pk) p->out_pk = blk_out;
        if (p->in_peak)  *p->in_peak  = (float)p->in_pk;
        if (p->out_peak) *p->out_peak = (float)p->out_pk;
    }

    if (scope_on) {
        p->since_emit += n;
        if (p->since_emit >= p->fs / SCOPE_HZ) {
            p->since_emit = 0.0;
            scope_emit(p);
        }
    }
    if (p->notify && p->map) lv2_atom_forge_pop(&p->forge, &seq);

    if (blk_t0 != 0.0 && p->blog_n < p->blog_cap) {
        const double t1 = otr_now();
        if (p->blog_t0 == 0.0) p->blog_t0 = blk_t0;
        p->blog[p->blog_n].t  = blk_t0 - p->blog_t0;
        p->blog[p->blog_n].ms = (float)((t1 - blk_t0) * 1e3);
        p->blog[p->blog_n].n  = n;
        p->blog_n++;
    }

#ifdef OTR_HAVE_MXCSR
    _mm_setcsr(mxcsr);
#endif
#ifdef OTR_ITERSTATS
    if (p->blk_n < (int)(sizeof p->blk_it / sizeof p->blk_it[0]))
        p->blk_it[p->blk_n++] = (p->amp.it_total - p->amp_mark)
                              + (p->pre.it_total - p->pre_mark);
#endif
}

static void cleanup(LV2_Handle h)
{
    {   /* dump the block log before anything is freed */
        OTR* p = (OTR*)h;
        if (p && p->blog && p->blog_path && p->blog_n) {
            FILE* f = fopen(p->blog_path, "w");
            if (f) {
                fprintf(f, "t_s,ms,frames\n");
                for (unsigned i = 0; i < p->blog_n; i++)
                    fprintf(f, "%.6f,%.4f,%u\n",
                            p->blog[i].t, (double)p->blog[i].ms, p->blog[i].n);
                fclose(f);
                fprintf(stderr, "wavelab: wrote %u blocks to %s\n",
                        p->blog_n, p->blog_path);
            }
        }
        if (p && p->blog) { free(p->blog); p->blog = NULL; }
    }
#ifdef OTR_ITERSTATS
    { const OTR* p = (const OTR*)h;
      const PreStage* s = &p->pre;
      fprintf(stderr, "  TRIODE solver: %ld calls, %ld iterations total, "
                      "mean %.2f/sample, nonconv %ld\n",
              s->it_calls, s->it_total,
              s->it_calls ? (double)s->it_total / s->it_calls : 0.0, s->nonconv);
      fprintf(stderr, "  solver_nc port: %s, PEAK rate %.0f/s, "
                      "totals ts=%ld pre=%ld amp=%ld\n",
              p->solver_nc ? "connected" : "NOT CONNECTED", (double)p->nc_peak,
              p->ts.nonconv, p->pre.nonconv, p->amp.nonconv);
      { const AmpStage* a = &p->amp;
        fprintf(stderr, "  AMP    solver: %ld calls, mean %.2f iter/sample, "
                        "nonconv %ld, clamped steps %ld\n",
                a->it_calls, a->it_calls ? (double)a->it_total / a->it_calls : 0.0,
                a->nonconv, a->it_clamped);
        fprintf(stderr, "  AMP    at bail-out: worst residual %.3e vs tol %.3e "
                        "-> %.1fx over\n",
                a->nc_resid_max, a->nc_resid_tol, a->nc_ratio_max);
        fprintf(stderr, "  AMP    iterations histogram:");
        for (int k = 0; k <= A_MAXIT + 1; k++)
            if (a->it_hist[k]) fprintf(stderr, "  %d:%ld", k, a->it_hist[k]);
        fprintf(stderr, "\n"); }
      /* The number that actually decides whether this is playable. */
      { OTR* q = (OTR*)h;
        if (q->blk_n > 1) {
            long* b = (long*)malloc(sizeof(long) * (size_t)q->blk_n);
            memcpy(b, q->blk_it, sizeof(long) * (size_t)q->blk_n);
            for (int i = 1; i < q->blk_n; i++) {   /* insertion sort, offline */
                long k = b[i]; int j = i - 1;
                while (j >= 0 && b[j] > k) { b[j+1] = b[j]; j--; }
                b[j+1] = k;
            }
            const int n = q->blk_n;
            const long p50 = b[n/2], p99 = b[(int)(n*0.99)],
                       p999 = b[(int)(n*0.999)], mx = b[n-1];
            fprintf(stderr, "  PER-BLOCK iterations (amp+pre), %d blocks:\n", n);
            fprintf(stderr, "    p50 %ld   p99 %ld   p99.9 %ld   MAX %ld"
                            "   max/p50 %.2fx\n",
                    p50, p99, p999, mx, p50 ? (double)mx/p50 : 0.0);
            free(b);
        } }
      fprintf(stderr, "  iterations histogram:");
      for (int k = 0; k <= P_MAXIT + 1; k++)
          if (s->it_hist[k]) fprintf(stderr, "  %d:%ld", k, s->it_hist[k]);
      fprintf(stderr, "\n"); }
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
