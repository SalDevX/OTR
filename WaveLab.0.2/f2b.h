/* OnTheRoad -- the studio preamp: an Alembic F-2B, in front of the amp.
 *
 * WHAT IT IS. Two 12AX7 halves either side of a Fender FMV tone stack, with
 * the volume pot inside that stack and a master on the way out:
 *
 *     in -> V1a -> [ treble / bass / mid / volume + bright ] -> V1b -> master
 *
 * That is the whole circuit. The F-2B's front end IS a blackface Fender
 * preamp in a rack box, which is why it sits in front of so many amps and
 * why it costs so little to build here: this bundle already had both halves
 * of it. pre.h is a real 12AX7 -- DK-solved, grid conduction and all, so it
 * blocks and recovers on a hard attack the way the tube does -- and stack.h
 * is the same FMV network the amp's own tone controls use, volume pot and
 * bright cap included. Nothing here is a waveshaper standing in for a valve.
 *
 * PROMPTED BY guitarix's gx_studiopre, which models the same box and is ISC
 * like this bundle, so there was no licence obstacle to reading it. None of
 * it is taken: the circuit is the circuit, and the parts underneath this are
 * the ones that were already here.
 *
 * TWO WAYS TO WIRE IT, because both are things people actually do:
 *
 *   IN FRONT   the F-2B drives the amp's own preamp, which is what happens
 *              when you patch one into an input. Two Fender preamps in
 *              series, and the second one is being driven hard.
 *   INSTEAD    the F-2B replaces the amp's preamp and feeds the power stage
 *              directly, which is the studio use -- a clean, controlled
 *              front end into a power amp and a speaker.
 *
 * GAIN STRUCTURE. Each triode is fed a grid voltage and hands back a plate
 * swing some 35 dB larger, so each stage is trimmed on the way out exactly
 * as the amp's V1a is. The trims are NOT controls: they are what makes the
 * stage unity-ish so the knobs mean what they say. DRIVE sets how hard V1a
 * is pushed, MASTER what leaves.
 *
 * OVERSAMPLING is the caller's business -- run() wraps this in a region, the
 * same as it does for the amp's triode. Measured on that identical device,
 * 2x holds to -154 dB at drive 1.0 and only falls apart past drive 2.0.
 */
#ifndef OTR_F2B_H
#define OTR_F2B_H

#include <math.h>
#include <string.h>

#include "stack.h"
#include "pre.h"

/* Trim per stage, in dB. The same -35 the amp's V1a carries, and for the
   same reason: a 12AX7 stage is not unity and the knobs should still mean
   what they say. */
#define F2B_TRIM_DB (-35.0)

typedef struct {
    PreStage v1, v2;        /* the two halves of the 12AX7            */
    Stack    stk;           /* tone stack, volume pot and bright cap  */
    double   fs;
    double   in_g, out_g;   /* DRIVE and MASTER, linear               */
    double   trim;          /* per-stage make-up, linear              */
    int      primed;
} F2B;

static void f2b_init(F2B* f, double fs)
{
    memset(f, 0, sizeof *f);
    f->fs = fs;
    f->trim = pow(10.0, F2B_TRIM_DB / 20.0);
    f->in_g = 1.0;
    f->out_g = 1.0;
    stack_init(&f->stk, fs);
    /* The F-2B's stack is the blackface one, which is what stack.h already
       defaults to -- same pots, same caps, same slope resistor. The mid leg
       is a POT here, not the Deluxe's fixed resistor, so stack_deluxe is 0. */
    f->stk.p = (StackParts){ RT_VAL, RB_VAL, RM_10K, RS_VAL,
                             C1_VAL, C2_VAL, C3_VAL,
                             RV_VAL, CBR_VAL, RLEAK_VAL, RMFIX_VAL, 0, 1 };
    stack_rebuild(&f->stk, 0.5, 0.5, 0.5, 0, 0.5);
    pre_init(&f->v1, fs);
    pre_init(&f->v2, fs);
}

/* The sample rate the caller runs this at -- it changes when the region's
   oversampling ratio does, and both the stack's companion capacitors and the
   triodes' are derived from it, so neither can be left behind. */
static void f2b_set_rate(F2B* f, double fs)
{
    if (f->fs == fs) return;
    f->fs = fs;
    f->stk.fs = fs;
    f->v1.fs = fs;
    f->v2.fs = fs;
    pre_rebuild(&f->v1);
    pre_rebuild(&f->v2);
    f->primed = 0;          /* the stack refactors on the next parameter pass */
}

/* in: 0..1 pots, dB for drive and master. */
static void f2b_set(F2B* f, double treble, double bass, double mid,
                    double vol, int bright, double drive_db, double master_db)
{
    f->stk.p.bright = bright ? 1 : 0;
    stack_rebuild(&f->stk, treble, bass, mid, 0, vol);
    f->in_g  = pow(10.0, drive_db  / 20.0);
    f->out_g = pow(10.0, master_db / 20.0);
    f->primed = 1;
}

static inline double f2b_step(F2B* f, double u)
{
    /* V1a, then the stack it drives, then V1b. The stack returns the volume
       WIPER, so the pot loads the network rather than scaling its output --
       which is the whole reason the bright cap does anything at low volume. */
    const double a = pre_step(&f->v1, u * f->in_g) * f->trim;
    const double b = stack_step(&f->stk, a);
    return pre_step(&f->v2, b) * f->trim * f->out_g;
}

/* Settle the DC operating points before any audio arrives. Both triodes bias
   through their cathode networks and start far from where they end up; the
   amp's V1a needs the same treatment for the same reason. */
static void f2b_settle(F2B* f, double secs)
{
    const long n = (long)(secs * f->fs);
    for (long k = 0; k < n; k++) f2b_step(f, 0.0);
    f->v1.nonconv = f->v2.nonconv = 0;
}

static void f2b_reset(F2B* f)
{
    pre_reset(&f->v1);
    pre_reset(&f->v2);
    memset(f->stk.w, 0, sizeof f->stk.w);
    memset(f->stk.x, 0, sizeof f->stk.x);
}

#endif /* OTR_F2B_H */
