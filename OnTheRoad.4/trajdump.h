/* Milestone 7 §2.1 — trajectory dump for rank measurement.
 *
 * Compile-gated with -DOTR_TRAJ; the shipping build never includes it. Each
 * call site declares its own channel so several stages can be dumped from
 * one run without interleaving. Rows go out as float32; min/max are tracked
 * over EVERY sample even when the file is subsampled, because the visited
 * range decides the table bounds and must not be estimated from a subset.
 *
 *   OTR_TRAJ_DIR    where the .bin files go
 *   OTR_TRAJ_EVERY  subsample factor for the file (default 16)
 */
#ifndef OTR_TRAJDUMP_H
#define OTR_TRAJDUMP_H
#ifdef OTR_TRAJ

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRAJ_MAXC 8

typedef struct {
    const char* name;
    int    n;                       /* columns */
    FILE*  f;
    long   rows;
    double lo[TRAJ_MAXC], hi[TRAJ_MAXC];
    int    init;
} TrajCh;

static long traj_every = 0;

static void traj_report(TrajCh* c)
{
    if (!c->init) return;
    if (c->f) { fclose(c->f); c->f = NULL; }
    fprintf(stderr, "  [%s] %ld samples\n", c->name, c->rows);
    for (int i = 0; i < c->n; i++)
        fprintf(stderr, "     col%d %14.6g .. %14.6g   span %.6g\n",
                i, c->lo[i], c->hi[i], c->hi[i] - c->lo[i]);
}

static TrajCh* traj_all[8];
static int     traj_nall = 0;
static void traj_atexit(void)
{
    for (int i = 0; i < traj_nall; i++) traj_report(traj_all[i]);
}

static void traj_row(TrajCh* c, const double* v)
{
    if (!c->init) {
        if (!traj_every) {
            const char* e = getenv("OTR_TRAJ_EVERY");
            traj_every = e ? atol(e) : 16;
            if (traj_every < 1) traj_every = 1;
        }
        const char* dir = getenv("OTR_TRAJ_DIR");
        if (dir) {
            char path[512];
            snprintf(path, sizeof path, "%s/%s.bin", dir, c->name);
            c->f = fopen(path, "wb");
        }
        for (int i = 0; i < c->n; i++) { c->lo[i] = 1e300; c->hi[i] = -1e300; }
        c->init = 1;
        if (traj_nall < 8) traj_all[traj_nall++] = c;
        if (traj_nall == 1) atexit(traj_atexit);
    }
    for (int i = 0; i < c->n; i++) {
        if (v[i] < c->lo[i]) c->lo[i] = v[i];
        if (v[i] > c->hi[i]) c->hi[i] = v[i];
    }
    if (c->f && (c->rows % traj_every) == 0) {
        float f[TRAJ_MAXC];
        for (int i = 0; i < c->n; i++) f[i] = (float)v[i];
        fwrite(f, sizeof(float), (size_t)c->n, c->f);
    }
    c->rows++;
}

#endif /* OTR_TRAJ */
#endif /* OTR_TRAJDUMP_H */
