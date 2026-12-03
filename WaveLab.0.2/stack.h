/* OnTheRoad -- the Fender FMV tone stack as its own type.
 *
 * Lifted out of wavelab.c on 2026-08-17, unchanged. It was a SINGLETON: its
 * matrices, its capacitor history and its node voltages all lived directly in
 * the plugin struct, with one rebuild() writing into them. That was fine
 * while there was one stack, and stopped being fine the moment a second was
 * wanted for the studio preamp -- an Alembic F-2B has a stack of its own.
 *
 * Nothing about the circuit or the arithmetic changed in the move; the
 * functions took a plugin pointer and now take a Stack pointer. Verified by
 * nulling the whole plugin against the previous build.
 *
 * NODE_W is the volume WIPER, and it is what a caller reads: the pot is
 * inside the network rather than a gain applied afterwards, so its loading
 * of the stack is modelled rather than assumed.
 */
#ifndef OTR_STACK_H
#define OTR_STACK_H

#include <math.h>
#include <string.h>

#define N       8          /* 7 nodes + 1 source current */
#define NODE_IN 0
#define NODE_T  1
#define NODE_S  2
#define NODE_X  3          /* stack output = top of the volume pot */
#define NODE_B  4
#define NODE_M  5
#define NODE_W  6          /* volume wiper: the node a caller reads */
#define ROW_V   7

/* Blackface component values. */
#define RT_VAL  250e3      /* treble pot   */
#define RB_VAL  250e3      /* bass pot     */
#define RM_10K   10e3      /* mid pot, stock               */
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

#define RM_WIDE   2.5      /* Wide Mid switch: the common 25k modification */
#define POT_EPS 1e-4       /* a pot never reaches a true zero-ohm end */

typedef struct {
    double rt, rb, rm, rs, c1, c2, c3;
    /* 0.1 additions: the volume pot and its bright cap, and the fixed mid
       resistor the blackface normal channel uses in place of a mid pot. */
    double rv, cbr, rleak, rmfix;
    int    stack_deluxe;            /* 0 = three-pot FMV, 1 = treble/bass    */
    int    bright;                  /* bright cap fitted                     */
    double gridc;                   /* the following grid's own capacitance  */
} StackParts;
static void stamp(double M[N][N], int a, int b, double g)
{
    /* -1 means ground: it is not a matrix row */
    if (a >= 0) M[a][a] += g;
    if (b >= 0) M[b][b] += g;
    if (a >= 0 && b >= 0) { M[a][b] -= g; M[b][a] -= g; }
}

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


typedef struct {
    double Ainv[N][N];     /* inverse of (G + 2 fs C)                       */
    double twoC[N][N];     /* 2 fs C -- genuinely sparse, so the per-sample
                              loops walk the non-zeros instead of the block */
    struct { int r, c; double v; } cnz[N * N];
    int    ncnz;
    double w[N], x[N];     /* capacitor history, and last node voltages     */
    double fs;
    StackParts p;
} Stack;

static void stack_init(Stack* s, double fs)
{
    memset(s, 0, sizeof *s);
    s->fs = fs;
}

/* One sample. `src` drives the ideal source row; the return is the wiper. */
static inline double stack_step(Stack* s, double src)
{
    double rhs[N], xn[N];
    for (int r = 0; r < N; r++) rhs[r] = s->w[r];
    for (int k = 0; k < s->ncnz; k++)
        rhs[s->cnz[k].r] += s->cnz[k].v * s->x[s->cnz[k].c];
    rhs[ROW_V] += src;                       /* source drives its own row */

    for (int r = 0; r < N; r++) {
        double a = 0.0;
        for (int c = 0; c < N; c++) a += s->Ainv[r][c] * rhs[c];
        xn[r] = a;
    }

    for (int r = 0; r < N; r++) s->w[r] = -s->w[r];
    for (int k = 0; k < s->ncnz; k++)
        s->w[s->cnz[k].r] += s->cnz[k].v * (xn[s->cnz[k].c] - s->x[s->cnz[k].c]);
    memcpy(s->x, xn, sizeof xn);
    return xn[NODE_W];
}



static void stack_rebuild(Stack* s, double t, double b, double m, int wide_mid,
                          double vol)
{
    const StackParts* q = &s->p;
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
    /* The wiper IS the next tube's grid, and a grid is not a bare node:
       Miller Cgp(1+A) is ~100 pF on a 12AX7 gain stage, plus Cgk and
       wiring. Fed from a 1M pot whose source impedance reaches ~250k at
       mid rotation, that is a low-pass in the low kHz -- and it is the
       only thing that turns this network's treble rise over. Without it
       the response peaked at 20 kHz and was still climbing. */
    if (q->gridc > 0.0) stamp(Cm, NODE_W, -1, q->gridc);

    /* ideal voltage source from `in` to ground */
    G[ROW_V][NODE_IN] += 1.0;
    G[NODE_IN][ROW_V] += 1.0;

    double A[N][N];
    s->ncnz = 0;
    for (int i = 0; i < N; i++)
        for (int j = 0; j < N; j++) {
            s->twoC[i][j] = 2.0 * s->fs * Cm[i][j];
            A[i][j] = G[i][j] + s->twoC[i][j];
            if (s->twoC[i][j] != 0.0) {
                s->cnz[s->ncnz].r = i; s->cnz[s->ncnz].c = j;
                s->cnz[s->ncnz].v = s->twoC[i][j]; s->ncnz++;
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
        for (int k = 0; k < s->ncnz; k++) has_c[s->cnz[k].r] = 1;
        for (int r = 0; r < N; r++) if (!has_c[r]) s->w[r] = 0.0;
    }
    invert(A, s->Ainv);
}

#endif /* OTR_STACK_H */
