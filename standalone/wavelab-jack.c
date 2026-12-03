/* wavelab-jack — standalone JACK host for the Wave Lab LV2, built for live
 * debugging rather than for playing through.
 *
 * Why this exists: every measurement of this plugin so far has been either an
 * offline harness (which never reproduced the real problem) or the PROF build
 * inside REAPER (which works, but where REAPER's own threads, GUI and FX
 * workers are mixed into every number). This runs the SAME plugin binary with
 * nothing else in the process, so a block time is the plugin's block time.
 *
 * What it gives:
 *   - loads any bundle (shipping / PROF / framework) by path + URI
 *   - control ports by NAME, hot-reloaded from a text file while you play
 *   - per-block timing and per-stage non-convergence, logged lock-free
 *   - a status line on SIGUSR1
 *
 * Realtime discipline, learned the hard way earlier today: the process
 * callback does two CLOCK_MONOTONIC reads (vDSO, no syscall) and one store
 * into a preallocated ring. No malloc, no lock, no file I/O. A writer thread
 * at nice 19 drains it.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <jack/jack.h>
#include <pulse/simple.h>
#include <pulse/error.h>
#include <lv2/core/lv2.h>
#include <lv2/urid/urid.h>
#include <lv2/ui/ui.h>
#include <lv2/atom/atom.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <sched.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include "ports.inc"
#include "audio_settings.h"
#include "otr_standalone.h"

#define RING     32768                 /* power of two */
#define ATOM_CAP 8192
#define PA_MAX_FRAMES 4096         /* ceiling for --frames */

typedef struct { double t, ms; uint32_t n; } Rec;

static jack_client_t*        g_client;
static jack_port_t          *g_in, *g_out, *g_out_r;
/* PORTS row of the plug-in's right output, or -1 for a mono plug-in (0.1).
   0.2 is stereo at the microphones: `out` is left, `out_r` right. */
static int                   g_ix_out_r = -1;
/* PORTS row of mic_width: in a mono output mode it is pointed at zero for
   every block, so both channels are the fitted mic blend (audio_settings.h). */
static int                   g_ix_width = -1;
static const float           g_zero = 0.0f;
static const LV2_Descriptor* g_desc;
static LV2_Handle            g_h;
static float                 g_ctrl[N_PORTDEFS];
static float                 g_ui_seen[N_PORTDEFS]; /* last value the UI was told */
static uint8_t               g_atom[ATOM_CAP];

static Rec           g_ring[RING];
static unsigned long g_w, g_r, g_drop;
static volatile int  g_go = 1;
static double        g_t0;
static const char*   g_log = NULL;
static volatile sig_atomic_t g_status = 0;
static char          g_conf[512];
static time_t        g_conf_mtime;

/* control values staged by the reader thread, picked up by the RT callback.
   Plain float stores: a torn read is impossible for float on x86-64 and the
   worst case is one block with a stale value. */
static float g_stage[N_PORTDEFS];
static volatile int g_stage_dirty;

/* ---- GUI -------------------------------------------------------------
   The LV2 UI is X11UI and already opens its own display, creates its own
   top-level window when given no parent, maps it, and pumps its own X
   events from ui_idle(). So "standalone" needs nothing more than a URID
   map, an instantiate, and a timer calling ui_idle. No toolkit, no JUCE. */
static void*                 g_uilib;
static const LV2UI_Descriptor* g_ui;
static LV2UI_Handle          g_uih;
static const LV2UI_Idle_Interface* g_uiidle;

/* Minimal URID map. The UI refuses to instantiate without one. */
#define URID_MAX 256
static char*    g_urimap[URID_MAX];
static uint32_t g_nurid = 1;            /* 0 is reserved as "invalid" */
static pthread_mutex_t g_uridlock = PTHREAD_MUTEX_INITIALIZER;

static LV2_URID urid_map(LV2_URID_Map_Handle h, const char* uri)
{
    (void)h;
    pthread_mutex_lock(&g_uridlock);
    for (uint32_t i = 1; i < g_nurid; i++)
        if (!strcmp(g_urimap[i], uri)) { pthread_mutex_unlock(&g_uridlock); return i; }
    LV2_URID id = 0;
    if (g_nurid < URID_MAX) { g_urimap[g_nurid] = strdup(uri); id = g_nurid++; }
    pthread_mutex_unlock(&g_uridlock);
    return id;
}

/* The UI calls this when a knob moves. Control ports are plain floats, so
   staging it and letting the RT callback pick it up is enough. */
static void ui_write(LV2UI_Controller c, uint32_t port, uint32_t size,
                     uint32_t proto, const void* buf)
{
    (void)c;
    if (proto != 0 || size != sizeof(float)) return;   /* control ports only */
    if (port >= (uint32_t)N_PORTDEFS) return;
    g_stage[port] = *(const float*)buf;
    /* The pump below only pushes what CHANGED, so record the UI's own write
       as already seen. Without this a drag would be echoed straight back at
       the UI every frame, which is a feedback path and not a useful one. */
    g_ui_seen[port] = *(const float*)buf;
    __atomic_store_n(&g_stage_dirty, 1, __ATOMIC_RELEASE);
}

/* Push whatever moved into the UI.
 *
 * This did not exist. The values were pushed ONCE at gui_open -- "so the
 * knobs show where the DSP actually is" -- and never again, so every OUTPUT
 * control port was frozen at its opening value for the life of the window.
 * That is why the level meters read nothing: in_peak and out_peak are written
 * by the DSP every block and nobody was carrying them across. solver_nc had
 * been silently dead the same way.
 *
 * Change-driven rather than pushing all 79 every frame, which also picks up
 * a hot-reloaded --conf file for free. */
static void ui_pump(void)
{
    if (!g_ui || !g_ui->port_event || !g_uih) return;
    for (int i = 0; i < N_PORTDEFS; i++) {
        if (PORTS[i].type == 'A' || i == 31) continue;   /* audio, atom */
        const float v = g_ctrl[i];
        if (v == g_ui_seen[i]) continue;
        g_ui_seen[i] = v;
        g_ui->port_event(g_uih, (uint32_t)i, sizeof(float), 0, &v);
    }
}

static double now(void)
{ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec + (double)t.tv_nsec * 1e-9; }

static int port_by_name(const char* s)
{ for (int i = 0; i < N_PORTDEFS; i++) if (!strcmp(PORTS[i].sym, s)) return i;
  return -1; }

/* ---- realtime ----------------------------------------------------------
 *
 * One block of work, independent of who is driving it. Extracted from the
 * JACK callback so the PulseAudio backend can call exactly the same path --
 * the whole point of this program is that a block time is the plugin's block
 * time, and that stops being true the moment the two backends measure
 * different things. */
static void render_block(float* in, float* out, float* out_r, uint32_t n)
{
    const double t0 = now();

    if (g_stage_dirty) {                 /* one memcpy, no allocation */
        memcpy(g_ctrl, g_stage, sizeof g_ctrl);
        g_stage_dirty = 0;
    }

    g_desc->connect_port(g_h, 0, in);
    g_desc->connect_port(g_h, 1, out);
    const int mono = as_out_mode() != AS_OUT_STEREO;
    if (g_ix_out_r >= 0)
        g_desc->connect_port(g_h, (uint32_t)PORTS[g_ix_out_r].idx, mono ? NULL : out_r);
    if (g_ix_width >= 0)
        g_desc->connect_port(g_h, (uint32_t)PORTS[g_ix_width].idx,
                             mono ? (void*)&g_zero : (void*)&g_ctrl[g_ix_width]);
    if (mono && out_r) memset(out_r, 0, sizeof(float) * n);

    memset(g_atom, 0, 8);
    ((uint32_t*)g_atom)[0] = ATOM_CAP - 8;
    g_desc->run(g_h, n);

    const double t1 = now();
    const unsigned long w = g_w;
    if (w - __atomic_load_n(&g_r, __ATOMIC_RELAXED) >= RING) {
        __atomic_fetch_add(&g_drop, 1, __ATOMIC_RELAXED);
    } else {
        Rec* r = &g_ring[w & (RING - 1)];
        if (g_t0 == 0.0) g_t0 = t0;
        r->t = t0 - g_t0; r->ms = (t1 - t0) * 1e3; r->n = n;
        __atomic_store_n(&g_w, w + 1, __ATOMIC_RELEASE);
    }
}

static int process(jack_nframes_t n, void* arg)
{
    (void)arg;
    render_block((float*)jack_port_get_buffer(g_in,  n),
                 (float*)jack_port_get_buffer(g_out, n),
                 g_out_r ? (float*)jack_port_get_buffer(g_out_r, n) : NULL, n);
    return 0;
}

/* ---- PulseAudio backend -------------------------------------------------
 *
 * The fallback for machines with no JACK graph at all. Blocking read, render,
 * blocking write, on one thread -- pa_simple's whole reason to exist.
 *
 * This also covers PipeWire's Pulse server, so between this and JACK the two
 * backends reach every desktop this is likely to meet. Deliberately NOT an
 * ALSA-hardware backend as well: on any machine running a sound server,
 * opening the device directly either fails or takes it away from everything
 * else, which is a worse experience than the fallback it replaces. */
static pa_simple* g_pa_in;
static pa_simple* g_pa_out;
static uint32_t   g_pa_frames = 256;

static void* pulse_thread(void* a)
{
    (void)a;
    static float in[PA_MAX_FRAMES], out[PA_MAX_FRAMES], out_r[PA_MAX_FRAMES];
    static float il[2 * PA_MAX_FRAMES];          /* interleaved L R for Pulse */
    const size_t bytes = (size_t)g_pa_frames * sizeof(float);
    const int    st    = g_ix_out_r >= 0;
    while (__atomic_load_n(&g_go, __ATOMIC_ACQUIRE)) {
        int err = 0;
        if (pa_simple_read(g_pa_in, in, bytes, &err) < 0) {
            fprintf(stderr, "pulse read: %s\n", pa_strerror(err)); break;
        }
        render_block(in, out, st ? out_r : NULL, g_pa_frames);
        if (st) {
            const int m = as_out_mode();
            for (uint32_t i = 0; i < g_pa_frames; i++) {
                const float l = out[i];
                il[2 * i]     = m == AS_OUT_STEREO ? l : m == AS_OUT_MONO_2 ? 0.f : l;
                il[2 * i + 1] = m == AS_OUT_STEREO ? out_r[i] : m == AS_OUT_MONO_1 ? 0.f : l;
            }
        }
        if (pa_simple_write(g_pa_out, st ? il : out, st ? 2 * bytes : bytes, &err) < 0) {
            fprintf(stderr, "pulse write: %s\n", pa_strerror(err)); break;
        }
    }
    return NULL;
}

static int on_xrun(void* a) { (void)a; as_count_xrun(); fprintf(stderr, "XRUN\n"); return 0; }

/* ---- config file ------------------------------------------------------- */
static void load_conf(int announce)
{
    FILE* f = fopen(g_conf, "r");
    if (!f) return;
    float tmp[N_PORTDEFS];
    memcpy(tmp, g_stage, sizeof tmp);
    char line[256]; int nset = 0;
    while (fgets(line, sizeof line, f)) {
        char* h = strchr(line, '#'); if (h) *h = 0;
        char name[64]; double val;
        if (sscanf(line, " %63[a-z_0-9] = %lf", name, &val) != 2) continue;
        int p = port_by_name(name);
        if (p < 0) { fprintf(stderr, "  unknown port '%s'\n", name); continue; }
        if (p == 0 || p == 1 || p == 31) continue;   /* audio / atom */
        tmp[p] = (float)val; nset++;
    }
    fclose(f);
    memcpy(g_stage, tmp, sizeof tmp);
    __atomic_store_n(&g_stage_dirty, 1, __ATOMIC_RELEASE);
    if (announce) fprintf(stderr, "config: %d values from %s\n", nset, g_conf);
}

/* ---- writer / supervisor thread ---------------------------------------- */
static void* writer(void* a)
{
    (void)a;
    FILE* fp = g_log ? fopen(g_log, "w") : NULL;
    if (fp) {
        fprintf(fp, "# wavelab-jack: one line per process() call\n");
        fprintf(fp, "#%9s %9s %7s %9s %7s\n", "t_s", "block_ms", "frames",
                "budget_ms", "pct");
        fflush(fp);
    }
    double worst = 0, worst_t = 0, sum = 0;
    unsigned long nb = 0, over = 0;
    double next = 5.0, last = 0;

    while (__atomic_load_n(&g_go, __ATOMIC_ACQUIRE)) {
        unsigned long w = __atomic_load_n(&g_w, __ATOMIC_ACQUIRE);
        while (g_r != w) {
            Rec r = g_ring[g_r & (RING - 1)];
            __atomic_store_n(&g_r, g_r + 1, __ATOMIC_RELEASE);
            double sr = (double)jack_get_sample_rate(g_client);
            double budget = 1000.0 * r.n / sr;
            if (fp) fprintf(fp, "%10.3f %9.3f %7u %9.3f %6.1f%%%s\n",
                            r.t, r.ms, r.n, budget, 100.0 * r.ms / budget,
                            r.ms > budget ? "  OVER" : "");
            nb++; sum += r.ms; last = r.t;
            if (r.ms > budget) over++;
            if (r.ms > worst) { worst = r.ms; worst_t = r.t; }
        }
        if (fp && last >= next && nb) {
            fprintf(fp, "SUMMARY t=%.0fs blocks=%lu mean=%.3fms worst=%.3fms@%.1fs "
                    "over=%lu(%.2f%%) dropped=%lu\n", last, nb, sum / nb, worst,
                    worst_t, over, 100.0 * over / nb,
                    __atomic_load_n(&g_drop, __ATOMIC_RELAXED));
            fflush(fp);
            next = last + 5.0;
        }
        if (g_status) {
            g_status = 0;
            fprintf(stderr,
                "\n  blocks=%lu  mean=%.3f ms  worst=%.3f ms @%.1fs  over=%lu (%.2f%%)\n",
                nb, nb ? sum / nb : 0.0, worst, worst_t, over,
                nb ? 100.0 * over / nb : 0.0);
        }
        struct stat st;
        if (g_conf[0] && stat(g_conf, &st) == 0 && st.st_mtime != g_conf_mtime) {
            g_conf_mtime = st.st_mtime;
            load_conf(1);
        }
        usleep(200000);
    }
    if (fp) {
        if (nb) fprintf(fp, "FINAL blocks=%lu mean=%.3fms worst=%.3fms@%.1fs "
                        "over=%lu(%.2f%%) dropped=%lu\n", nb, sum / nb, worst,
                        worst_t, over, 100.0 * over / nb, g_drop);
        fclose(fp);
    }
    return NULL;
}

static void on_sig(int s) { if (s == SIGUSR1) g_status = 1; else g_go = 0; }

/* The UI's bundle path. LV2 hands this to instantiate() and the GUI resolves
   the PNGs under its skin/ directory against it; passing "" made skin_load
   bail on the empty
   string, so the photographic skin silently never appeared in the standalone
   while it worked fine in a host. Derive it from the UI binary's own
   directory, which IS the bundle for both an installed bundle and a build
   tree run with --so. */
static char g_bundle[1200];   /* >= uibuf, which is the longest path we pass */

static const char* bundle_of(const char* so)
{
    snprintf(g_bundle, sizeof g_bundle, "%s", so);
    char* slash = strrchr(g_bundle, '/');
    if (slash) slash[1] = 0;          /* keep the trailing slash */
    else       snprintf(g_bundle, sizeof g_bundle, "./");
    return g_bundle;
}

static int gui_open(const char* uiso, const char* uiuri, const char* plugin_uri)
{
    g_uilib = dlopen(uiso, RTLD_NOW);
    if (!g_uilib) { fprintf(stderr, "dlopen %s: %s\n", uiso, dlerror()); return 0; }
    /* UIs export lv2ui_descriptor, NOT lv2_descriptor -- getting this wrong
       is a segfault, which is exactly how an earlier attempt at inspecting
       the GUI died. */
    const LV2UI_Descriptor* (*df)(uint32_t) = dlsym(g_uilib, "lv2ui_descriptor");
    if (!df) { fprintf(stderr, "no lv2ui_descriptor in %s\n", uiso); return 0; }
    for (uint32_t i = 0; ; i++) {
        const LV2UI_Descriptor* d = df(i);
        if (!d) break;
        if (!uiuri || !strcmp(d->URI, uiuri)) { g_ui = d; break; }
    }
    if (!g_ui) { fprintf(stderr, "UI URI not found in %s\n", uiso); return 0; }

    static LV2_URID_Map map; map.handle = NULL; map.map = urid_map;
    static LV2_Feature f_map;
    f_map.URI = LV2_URID__map; f_map.data = &map;
    /* No parent feature: the UI then parents to the root window, i.e. it
       becomes a normal top-level application window and maps itself. */
    /* The standalone's own extra: its presence draws the AUDIO gear in the
       amp window, which opens the settings (audio_settings.c). */
    static OtrStandaloneSettings settings = { NULL, as_open };
    static LV2_Feature f_settings;
    f_settings.URI = OTR_STANDALONE_SETTINGS_URI; f_settings.data = &settings;
    const LV2_Feature* feats[] = { &f_map, &f_settings, NULL };

    LV2UI_Widget widget = NULL;
    g_uih = g_ui->instantiate(g_ui, plugin_uri, bundle_of(uiso),
                              ui_write, NULL, &widget, feats);
    if (!g_uih) { fprintf(stderr, "UI instantiate failed\n"); return 0; }
    if (g_ui->extension_data)
        g_uiidle = (const LV2UI_Idle_Interface*)
                   g_ui->extension_data(LV2_UI__idleInterface);

    /* The UI never names its own window -- inside a host the host owns the
       frame. Standing alone it needs a title, or it shows up as "N/A" in the
       task list. Its own display connection is private to it, so use a
       separate one purely to set the property. */
    if (widget) as_set_parent((unsigned long)(uintptr_t)widget);
    if (widget) {
        Display* d = XOpenDisplay(NULL);
        if (d) {
            Window w = (Window)(uintptr_t)widget;
            XStoreName(d, w, "On The Road Wave Lab");
            XSetIconName(d, w, "Wave Lab");
            XClassHint* ch = XAllocClassHint();
            if (ch) { ch->res_name = (char*)"wavelab"; ch->res_class = (char*)"WaveLab";
                      XSetClassHint(d, w, ch); XFree(ch); }
            XFlush(d);
            XCloseDisplay(d);
        }
    }

    /* Push the current values in so the knobs show where the DSP actually is. */
    if (g_ui->port_event)
        for (int i = 0; i < N_PORTDEFS; i++) {
            if (PORTS[i].type == 'A' || i == 31) continue;
            g_ui_seen[i] = g_ctrl[i];
            g_ui->port_event(g_uih, (uint32_t)i, sizeof(float), 0, &g_ctrl[i]);
        }
    return 1;
}

static void gui_close(void)
{
    if (g_uih && g_ui && g_ui->cleanup) g_ui->cleanup(g_uih);
    if (g_uilib) dlclose(g_uilib);
    g_uih = NULL; g_uilib = NULL;
}

/* isolcpus removes the reserved cores from EVERY process's default mask, so
   a freshly launched client lands on the crowded half while the cores set
   aside for audio sit idle -- measured here as the JACK thread on cpu 0,1,4,5
   with jackd alone on 2,3,6,7, and it xruns. Pin before jack_activate so the
   JACK-created RT thread inherits the mask. */
static int parse_cpus(const char* list, cpu_set_t* set)
{
    CPU_ZERO(set);
    int n = 0; const char* p = list;
    while (*p) {
        char* end; long a = strtol(p, &end, 10);
        if (end == p) break;
        long b = a;
        if (*end == '-') { p = end + 1; b = strtol(p, &end, 10); }
        for (long c = a; c <= b && c < CPU_SETSIZE; c++) { CPU_SET(c, set); n++; }
        p = (*end == ',') ? end + 1 : end;
        if (!*end) break;
    }
    return n;
}

static void pin_to(const char* list, const char* why)
{
    cpu_set_t set;
    if (parse_cpus(list, &set) <= 0) return;
    if (sched_setaffinity(0, sizeof set, &set) == 0)
        fprintf(stderr, "  cpus   : %s   (%s)\n", list, why);
    else
        fprintf(stderr, "  cpus   : FAILED to pin to %s: %s\n", list, strerror(errno));
}

static void usage(const char* a0)
{
    fprintf(stderr,
      "usage: %s [options]\n"
      "  --audio BACKEND jack | pulse | auto (default: auto -- JACK if a\n"
      "                  server is there, which covers real jackd AND\n"
      "                  PipeWire's JACK shim; PulseAudio otherwise)\n"
      "  --rate HZ       sample rate for the Pulse backend (default 48000)\n"
      "  --frames N      block size for the Pulse backend (default 256)\n"
      "  --so PATH       plugin binary   (default: installed WaveLab_v2.so)\n"
      "  --uri URI       plugin URI      (default: urn:saldev:otrwavelab_v2)\n"
      "  --conf PATH     control file, hot-reloaded (key=value per line)\n"
      "  --log PATH      per-block timing log\n"
      "  --connect       auto-connect to system capture/playback\n"
      "  --gui           open the plugin's own window (standalone app)\n"
      "  --cpus LIST     pin to these CPUs (default: the kernel-isolated set)\n"
      "  --no-pin        do not pin at all\n"
      "  --uiso PATH     UI binary (default: alongside --so, *_gui.so)\n"
      "  --name NAME     JACK client name (default wavelab)\n"
      "\nSIGUSR1 prints a status line. Port names are the LV2 symbols,\n"
      "e.g.  clip_on=1  pre_on=1  amp_on=1  pre_drive=12  tone_stage=1\n", a0);
}

int main(int argc, char** argv)
{
    /* Default bundle, built from $HOME rather than baked in. It used to be an
       absolute path with a username in it, which meant the program only ever
       worked on one machine -- fine for a debugging tool, not for something
       launched from a desktop menu. */
    char sobuf_def[1024];
    { const char* home = getenv("HOME");
      snprintf(sobuf_def, sizeof sobuf_def,
               "%s/.lv2/OnTheRoadWaveLab_v2.lv2/WaveLab_v2.so",
               home && *home ? home : "."); }

    for (int i = 0; i < N_PORTDEFS; i++) {
        if (!strcmp(PORTS[i].sym, "out_r"))     g_ix_out_r = i;
        if (!strcmp(PORTS[i].sym, "mic_width")) g_ix_width = i;
    }

    const char* so   = sobuf_def;
    const char* uri  = "urn:saldev:otrwavelab_v2";
    const char* name = "wavelab";
    const char* uiso = NULL;
    const char* cpus = NULL;
    const char* audio = "auto";
    const char* backend = "none";
    double want_rate = 48000.0;
    int autoconnect = 0, want_gui = 0, nopin = 0;
    g_conf[0] = 0;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--so")   && i + 1 < argc) so   = argv[++i];
        else if (!strcmp(argv[i], "--uri")  && i + 1 < argc) uri  = argv[++i];
        else if (!strcmp(argv[i], "--name") && i + 1 < argc) name = argv[++i];
        else if (!strcmp(argv[i], "--log")  && i + 1 < argc) g_log = argv[++i];
        else if (!strcmp(argv[i], "--conf") && i + 1 < argc)
            snprintf(g_conf, sizeof g_conf, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--uiso") && i + 1 < argc) uiso = argv[++i];
        else if (!strcmp(argv[i], "--connect")) autoconnect = 1;
        else if (!strcmp(argv[i], "--gui")) want_gui = 1;
        else if (!strcmp(argv[i], "--cpus") && i + 1 < argc) cpus = argv[++i];
        else if (!strcmp(argv[i], "--no-pin")) nopin = 1;
        else if (!strcmp(argv[i], "--audio") && i + 1 < argc) audio = argv[++i];
        else if (!strcmp(argv[i], "--rate") && i + 1 < argc)
            want_rate = atof(argv[++i]);
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) {
            long v = strtol(argv[++i], NULL, 10);
            if (v < 32) v = 32;
            if (v > PA_MAX_FRAMES) v = PA_MAX_FRAMES;
            g_pa_frames = (uint32_t)v;
        }
        else { usage(argv[0]); return 2; }
    }

    if (strcmp(audio, "auto") && strcmp(audio, "jack") && strcmp(audio, "pulse")) {
        fprintf(stderr, "unknown --audio '%s' (want jack, pulse or auto)\n", audio);
        return 2;
    }

    void* lib = dlopen(so, RTLD_NOW);
    if (!lib) { fprintf(stderr, "dlopen %s: %s\n", so, dlerror()); return 1; }
    const LV2_Descriptor* (*df)(uint32_t) = dlsym(lib, "lv2_descriptor");
    if (!df) { fprintf(stderr, "no lv2_descriptor in %s\n", so); return 1; }
    for (uint32_t i = 0; ; i++) {
        const LV2_Descriptor* d = df(i);
        if (!d) break;
        if (!strcmp(d->URI, uri)) { g_desc = d; break; }
    }
    if (!g_desc) { fprintf(stderr, "URI %s not in %s\n", uri, so); return 1; }

    char isobuf[128] = {0};
    if (!nopin) {
        if (!cpus) {
            FILE* f = fopen("/sys/devices/system/cpu/isolated", "r");
            if (f) {
                if (fgets(isobuf, sizeof isobuf, f)) {
                    isobuf[strcspn(isobuf, "\n")] = 0;
                    if (isobuf[0]) cpus = isobuf;
                }
                fclose(f);
            }
        }
        if (cpus) pin_to(cpus, cpus == isobuf ? "kernel-isolated set" : "requested");
        else fprintf(stderr, "  cpus   : no isolated cores; leaving affinity alone\n");
    }

    /* ---- pick an audio backend ------------------------------------
     *
     * The probe IS the connection attempt. There is no reliable way to ask
     * "is there a JACK server" short of trying to join it -- pgrep lies about
     * PipeWire (which serves the JACK API from a process not called jackd),
     * and an env var lies about everything.
     *
     * JACK first, deliberately: it is the one that gives a patchbay, and it
     * transparently covers BOTH a real jackd and PipeWire's JACK shim, since
     * whichever provides libjack answers the same call. Pulse is the fallback
     * for machines with no JACK graph at all.
     *
     * JackNoStartServer matters: without it, connecting on a Pulse-only box
     * spawns a jackd that then fights the sound server for the device. */
    if (!strcmp(audio, "jack") || !strcmp(audio, "auto")) {
        jack_status_t st;
        g_client = jack_client_open(name, JackNoStartServer, &st);
        if (!g_client && !strcmp(audio, "jack")) {
            fprintf(stderr, "cannot connect to JACK (asked for it explicitly)\n");
            return 1;
        }
        if (g_client) backend = "jack";
    }
    if (!g_client && strcmp(audio, "jack")) {
        pa_sample_spec ss;
        ss.format = PA_SAMPLE_FLOAT32NE; ss.rate = (uint32_t)want_rate; ss.channels = 1;
        pa_buffer_attr ba;
        memset(&ba, 0xff, sizeof ba);          /* -1 = let the server choose */
        ba.fragsize  = g_pa_frames * sizeof(float);
        ba.tlength   = g_pa_frames * sizeof(float) * 2;
        int err = 0;
        g_pa_in  = pa_simple_new(NULL, "Wave Lab", PA_STREAM_RECORD, NULL,
                                 "input",  &ss, NULL, &ba, &err);
        if (!g_pa_in) {
            fprintf(stderr, "no JACK server, and PulseAudio input failed: %s\n",
                    pa_strerror(err));
            fprintf(stderr, "start jackd or pipewire, or check your Pulse setup.\n");
            return 1;
        }
        /* the output is stereo when the plug-in is: interleaved L R */
        pa_sample_spec so_ss = ss;
        pa_buffer_attr so_ba = ba;
        if (g_ix_out_r >= 0) { so_ss.channels = 2; so_ba.tlength *= 2; }
        g_pa_out = pa_simple_new(NULL, "Wave Lab", PA_STREAM_PLAYBACK, NULL,
                                 "output", &so_ss, NULL, &so_ba, &err);
        if (!g_pa_out) {
            fprintf(stderr, "PulseAudio output failed: %s\n", pa_strerror(err));
            return 1;
        }
        backend = "pulse";
    }
    const double sr = g_client ? jack_get_sample_rate(g_client) : want_rate;

    g_h = g_desc->instantiate(g_desc, sr, "/", NULL);
    if (!g_h) { fprintf(stderr, "instantiate failed\n"); return 1; }

    for (int i = 0; i < N_PORTDEFS; i++) g_ctrl[i] = PORTS[i].def;
    memcpy(g_stage, g_ctrl, sizeof g_stage);
    if (g_conf[0]) {
        struct stat s2; if (stat(g_conf, &s2) == 0) g_conf_mtime = s2.st_mtime;
        load_conf(1);
        memcpy(g_ctrl, g_stage, sizeof g_ctrl);
    }
    for (int i = 0; i < N_PORTDEFS; i++) {
        /* Audio is bound per block. ANY audio port, not just 0 and 1: out_r
           (103) handed &g_ctrl[103] would have the DSP write a whole block
           of right-channel samples over the controls after it. */
        if (PORTS[i].type == 'A') continue;
        if (i == 31) { g_desc->connect_port(g_h, 31, g_atom); continue; }
        g_desc->connect_port(g_h, i, &g_ctrl[i]);
    }

    if (g_client) {
        g_in  = jack_port_register(g_client, "in",  JACK_DEFAULT_AUDIO_TYPE,
                                   JackPortIsInput, 0);
        g_out = jack_port_register(g_client, "out", JACK_DEFAULT_AUDIO_TYPE,
                                   JackPortIsOutput, 0);
        if (g_ix_out_r >= 0)
            g_out_r = jack_port_register(g_client, "out_r", JACK_DEFAULT_AUDIO_TYPE,
                                         JackPortIsOutput, 0);
        jack_set_process_callback(g_client, process, NULL);
        jack_set_xrun_callback(g_client, on_xrun, NULL);
    }

    pthread_t th;
    pthread_create(&th, NULL, writer, NULL);
    { struct sched_param sp; sp.sched_priority = 0;
      pthread_setschedparam(th, SCHED_OTHER, &sp); }

    if (g_desc->activate) g_desc->activate(g_h);

    pthread_t pth; int pth_started = 0;
    if (g_client) {
        if (jack_activate(g_client)) {
            fprintf(stderr, "jack_activate failed\n"); return 1;
        }
    } else {
        pthread_create(&pth, NULL, pulse_thread, NULL);
        pth_started = 1;
        /* Best effort only. Pulse gives us no realtime scheduling of its own
           and we are not going to demand it: if the policy is not permitted
           the stream still runs, just with the latency the server chose. */
        { struct sched_param sp; sp.sched_priority = 50;
          if (pthread_setschedparam(pth, SCHED_FIFO, &sp) != 0)
              fprintf(stderr, "  sched  : no SCHED_FIFO for the audio thread "
                              "(not fatal)\n"); }
    }

    /* Routing, buffer and output mode come from the Audio settings (the gear
       in the amp window), remembered in ~/.config/wavelab/audio.conf. With
       nothing saved yet an interface is chosen -- an external one before the
       built-in card -- so a first launch plays without a patchbay. --connect
       is kept for scripts and now means the same thing. */
    (void)autoconnect;
    as_init(g_client, g_in, g_out, g_out_r, sr);
    const int wired = as_start(1);

    const unsigned blk = g_client ? jack_get_buffer_size(g_client) : g_pa_frames;
    signal(SIGINT, on_sig); signal(SIGTERM, on_sig); signal(SIGUSR1, on_sig);
    fprintf(stderr,
        "Wave Lab running\n  plugin : %s\n  uri    : %s\n"
        "  audio  : %s\n"
        "  rate   : %.0f Hz   buffer %u frames (%.2f ms)\n"
        "  conf   : %s\n  log    : %s\n"
        "  ports  : %s\n"
        "SIGUSR1 for status, Ctrl-C to stop.\n",
        so, uri, backend, sr, blk, 1000.0 * blk / sr,
        g_conf[0] ? g_conf : "(none)", g_log ? g_log : "(none)",
        g_client ? (wired ? "from Audio settings (the gear in the window)"
                          : "not wired: open Audio settings (the gear)")
                 : "default Pulse source and sink");

    char uibuf[1100];   /* must hold `so` (up to 1024) plus "_gui" */
    if (want_gui) {
        if (!uiso) {                       /* default: WaveLab_v1_gui.so beside the DSP */
            snprintf(uibuf, sizeof uibuf, "%s", so);
            char* dot = strstr(uibuf, ".so");
            if (dot) { strcpy(dot, "_gui.so"); uiso = uibuf; }
        }
        char uiuri[600];
        snprintf(uiuri, sizeof uiuri, "%s#gui", uri);
        if (gui_open(uiso, uiuri, uri))
            fprintf(stderr, "  gui    : %s\n", uiso);
        else
            fprintf(stderr, "  gui    : FAILED to open, running headless\n");
    }

    /* ~60 Hz is what a host would give an idleInterface UI. The DSP is on
       JACK's thread, so this loop only draws. */
    while (g_go) {
        if (g_uiidle && g_uiidle->idle && g_uih) {
            ui_pump();                              /* meters, solver health */
            if (g_uiidle->idle(g_uih) != 0) break;   /* window closed */
        }
        as_pump();                                  /* the settings window */
        usleep(g_uih ? 16000 : 200000);
    }
    gui_close();
    as_shutdown();                     /* release the buffer size we forced */

    __atomic_store_n(&g_go, 0, __ATOMIC_RELEASE);
    pthread_join(th, NULL);
    if (g_client) jack_deactivate(g_client);
    if (pth_started) pthread_join(pth, NULL);
    if (g_desc->deactivate) g_desc->deactivate(g_h);
    g_desc->cleanup(g_h);
    if (g_client) jack_client_close(g_client);
    if (g_pa_in)  pa_simple_free(g_pa_in);
    if (g_pa_out) pa_simple_free(g_pa_out);
    dlclose(lib);
    fprintf(stderr, "stopped.\n");
    return 0;
}
