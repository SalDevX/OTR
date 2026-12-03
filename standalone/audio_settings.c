/* audio_settings.c -- see audio_settings.h.
 *
 * ROUTING is plain JACK connections: an "interface" is a JACK client that
 * owns physical ports (PipeWire names it after the device, and gives a
 * device's capture and playback the same client name -- "Scarlett 2i2 3rd
 * Gen Direct Scarlett 2i2 USB"), and choosing one disconnects our three
 * ports and reconnects them there. Nothing else in the graph is touched.
 *
 * THE BUFFER is PipeWire's clock.force-quantum, set with pw-metadata.
 * jack_set_buffer_size() returns success under PipeWire and changes nothing
 * while a forced quantum is in place (measured 2026-12-04), so it is only the
 * fallback for a real jackd. The quantum is global: every application on the
 * graph runs at it while Wave Lab is open, and as_shutdown() releases it.
 *
 * MONO is decided in the audio thread (wavelab-jack.c reads as_out_mode()):
 * the DSP's width input is pointed at zero, so both channels carry the
 * fitted mic blend, and only `out` is connected.
 */
#define _GNU_SOURCE
#include "audio_settings.h"

#include <cairo/cairo-xlib.h>
#include <cairo/cairo.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <math.h>
#include <fcntl.h>
#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char** environ;

/* ---- state ------------------------------------------------------------- */
#define MAXDEV  16
#define MAXPORT 8

typedef struct {
    char name[256];
    char cap[MAXPORT][320];  int ncap;   /* capture: we read from these   */
    char pb[MAXPORT][320];   int npb;    /* playback: we write to these   */
} Dev;

static jack_client_t* c_cl;
static jack_port_t   *c_in, *c_out, *c_out_r;
static double         c_rate = 48000.0;

static Dev  devs[MAXDEV];
static int  ndev;

static struct {
    char device[256];
    int  in_ch;        /* 0 = channel 1, 1 = channel 2, 2 = 1 + 2          */
    int  out_mode;     /* AS_OUT_*                                         */
    int  buffer;       /* frames, 0 = the system's own choice              */
} cfg = { "", 0, AS_OUT_STEREO, 0 };

static volatile int  rt_out_mode = AS_OUT_STEREO;
static volatile unsigned xruns;
static unsigned      xruns_at_open;
static int           we_forced_quantum;
static char          status_msg[200];

static const int BUFS[] = { 0, 64, 128, 192, 256, 384, 512, 1024 };
#define NBUF ((int)(sizeof BUFS / sizeof BUFS[0]))

int  as_out_mode(void)    { return __atomic_load_n(&rt_out_mode, __ATOMIC_RELAXED); }
void as_count_xrun(void)  { __atomic_fetch_add(&xruns, 1, __ATOMIC_RELAXED); }

/* ---- config file ------------------------------------------------------- */
static void conf_path(char* p, size_t n)
{
    const char* x = getenv("XDG_CONFIG_HOME");
    const char* h = getenv("HOME");
    if (x && *x) snprintf(p, n, "%s/wavelab/audio.conf", x);
    else         snprintf(p, n, "%s/.config/wavelab/audio.conf", h ? h : ".");
}

static int conf_load(void)
{
    char p[600]; conf_path(p, sizeof p);
    FILE* f = fopen(p, "r");
    if (!f) return 0;
    char line[400];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char* eq = strchr(line, '=');
        if (!eq || line[0] == '#') continue;
        *eq = 0;
        const char *k = line, *v = eq + 1;
        if (!strcmp(k, "device")) snprintf(cfg.device, sizeof cfg.device, "%s", v);
        else if (!strcmp(k, "input"))
            cfg.in_ch = !strcmp(v, "2") ? 1 : !strcmp(v, "both") ? 2 : 0;
        else if (!strcmp(k, "output"))
            cfg.out_mode = !strcmp(v, "mono")  ? AS_OUT_MONO_BOTH
                         : !strcmp(v, "mono1") ? AS_OUT_MONO_1
                         : !strcmp(v, "mono2") ? AS_OUT_MONO_2 : AS_OUT_STEREO;
        else if (!strcmp(k, "buffer")) cfg.buffer = atoi(v);
    }
    fclose(f);
    return 1;
}

static void conf_save(void)
{
    char p[600]; conf_path(p, sizeof p);
    char d[600]; snprintf(d, sizeof d, "%s", p);
    char* sl = strrchr(d, '/');
    if (sl) { *sl = 0; char* up = strrchr(d, '/'); if (up) { *up = 0; mkdir(d, 0755); *up = '/'; } mkdir(d, 0755); }
    char tmp[620]; snprintf(tmp, sizeof tmp, "%s.new", p);
    FILE* f = fopen(tmp, "w");
    if (!f) return;
    static const char* OUT[] = { "stereo", "mono", "mono1", "mono2" };
    fprintf(f, "# Wave Lab standalone: audio settings (the gear in the amp window)\n");
    fprintf(f, "device=%s\ninput=%s\noutput=%s\nbuffer=%d\n", cfg.device,
            cfg.in_ch == 1 ? "2" : cfg.in_ch == 2 ? "both" : "1",
            OUT[cfg.out_mode], cfg.buffer);
    fclose(f);
    rename(tmp, p);
}

/* ---- devices ----------------------------------------------------------- */
static Dev* dev_get(const char* name, int create)
{
    for (int i = 0; i < ndev; i++) if (!strcmp(devs[i].name, name)) return &devs[i];
    if (!create || ndev == MAXDEV) return NULL;
    Dev* d = &devs[ndev++];
    memset(d, 0, sizeof *d);
    snprintf(d->name, sizeof d->name, "%s", name);
    return d;
}

static void scan(void)
{
    ndev = 0;
    if (!c_cl) return;
    for (int dir = 0; dir < 2; dir++) {
        const char** p = jack_get_ports(c_cl, NULL, JACK_DEFAULT_AUDIO_TYPE,
            JackPortIsPhysical | (dir ? JackPortIsInput : JackPortIsOutput));
        for (int i = 0; p && p[i]; i++) {
            const char* colon = strchr(p[i], ':');
            if (!colon) continue;
            char nm[256];
            snprintf(nm, sizeof nm, "%.*s", (int)(colon - p[i]), p[i]);
            Dev* d = dev_get(nm, 1);
            if (!d) continue;
            if (dir == 0 && d->ncap < MAXPORT) snprintf(d->cap[d->ncap++], 320, "%s", p[i]);
            if (dir == 1 && d->npb  < MAXPORT) snprintf(d->pb[d->npb++],   320, "%s", p[i]);
        }
        if (p) jack_free(p);
    }
}

static int dev_index(const char* name)
{
    for (int i = 0; i < ndev; i++) if (!strcmp(devs[i].name, name)) return i;
    return -1;
}

/* With nothing saved: an interface with both directions, an external one
   (USB) before the laptop's own card, which is what "plug in and play"
   means. The old --connect took the first capture port in the list, which
   on this machine was the built-in mic jack while the outputs went to the
   Scarlett. */
static int pick_default(void)
{
    int best = -1, score = -1;
    for (int i = 0; i < ndev; i++) {
        int s = 0;
        if (devs[i].ncap) s += 2;
        if (devs[i].npb)  s += 2;
        if (strncmp(devs[i].name, "Built-in", 8) != 0) s += 1;
        if (s > score) { score = s; best = i; }
    }
    return best;
}

/* ---- applying ---------------------------------------------------------- */
/* Run a helper with its stdout and stderr sent to /dev/null. */
static void run_cmd(char* const argv[])
{
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid;
    if (posix_spawnp(&pid, argv[0], &fa, NULL, argv, environ) == 0) {
        int st; waitpid(pid, &st, 0);
    }
    posix_spawn_file_actions_destroy(&fa);
}

static int have_cmd(const char* name)
{
    const char* path = getenv("PATH");
    if (!path) return 0;
    char buf[1024]; snprintf(buf, sizeof buf, "%s", path);
    for (char* s = strtok(buf, ":"); s; s = strtok(NULL, ":")) {
        char f[1200]; snprintf(f, sizeof f, "%s/%s", s, name);
        if (access(f, X_OK) == 0) return 1;
    }
    return 0;
}

static void apply_buffer(void)
{
    if (have_cmd("pw-metadata")) {
        char v[16]; snprintf(v, sizeof v, "%d", cfg.buffer);
        char* argv[] = { "pw-metadata", "-n", "settings", "0", "clock.force-quantum", v, NULL };
        run_cmd(argv);
        we_forced_quantum = cfg.buffer != 0;
    } else if (c_cl && cfg.buffer) {
        jack_set_buffer_size(c_cl, (jack_nframes_t)cfg.buffer);
    }
}

static void apply_routing(void)
{
    __atomic_store_n(&rt_out_mode, cfg.out_mode, __ATOMIC_RELAXED);
    if (!c_cl) { snprintf(status_msg, sizeof status_msg, "PulseAudio: the system chooses the interface"); return; }

    jack_port_disconnect(c_cl, c_in);
    jack_port_disconnect(c_cl, c_out);
    if (c_out_r) jack_port_disconnect(c_cl, c_out_r);

    const int di = dev_index(cfg.device);
    if (di < 0) {
        snprintf(status_msg, sizeof status_msg, "%s is not connected", cfg.device[0] ? cfg.device : "No interface");
        return;
    }
    const Dev* d = &devs[di];
    const char* in  = jack_port_name(c_in);
    const char* out = jack_port_name(c_out);

    /* input */
    if (d->ncap) {
        if (cfg.in_ch == 0 || cfg.in_ch == 2) jack_connect(c_cl, d->cap[0], in);
        if ((cfg.in_ch == 1 || cfg.in_ch == 2) && d->ncap > 1) jack_connect(c_cl, d->cap[1], in);
        if (cfg.in_ch == 1 && d->ncap < 2) jack_connect(c_cl, d->cap[0], in);
    }
    /* output */
    if (d->npb) {
        const char* p0 = d->pb[0];
        const char* p1 = d->npb > 1 ? d->pb[1] : d->pb[0];
        switch (cfg.out_mode) {
        case AS_OUT_STEREO:
            jack_connect(c_cl, out, p0);
            jack_connect(c_cl, c_out_r ? jack_port_name(c_out_r) : out, p1);
            break;
        case AS_OUT_MONO_BOTH: jack_connect(c_cl, out, p0); jack_connect(c_cl, out, p1); break;
        case AS_OUT_MONO_1:    jack_connect(c_cl, out, p0); break;
        case AS_OUT_MONO_2:    jack_connect(c_cl, out, p1); break;
        }
    }
    status_msg[0] = 0;
    if (!d->ncap) snprintf(status_msg, sizeof status_msg, "This interface has no inputs");
    if (!d->npb)  snprintf(status_msg, sizeof status_msg, "This interface has no outputs");
}

/* ---- public ------------------------------------------------------------ */
void as_init(jack_client_t* client, jack_port_t* in, jack_port_t* out,
             jack_port_t* out_r, double rate)
{
    c_cl = client; c_in = in; c_out = out; c_out_r = out_r;
    if (rate > 0) c_rate = rate;
}

int as_start(int connect)
{
    const int saved = conf_load();
    scan();
    if (!saved) {
        if (!connect || !c_cl) { __atomic_store_n(&rt_out_mode, cfg.out_mode, __ATOMIC_RELAXED); return 0; }
        const int i = pick_default();
        if (i < 0) return 0;
        snprintf(cfg.device, sizeof cfg.device, "%s", devs[i].name);
        conf_save();                 /* the next launch finds the same one */
    } else if (dev_index(cfg.device) < 0 && connect) {
        const int i = pick_default();               /* saved one unplugged */
        if (i >= 0) snprintf(cfg.device, sizeof cfg.device, "%s", devs[i].name);
    }
    if (cfg.buffer) apply_buffer();
    apply_routing();
    return 1;
}

void as_shutdown(void)
{
    if (we_forced_quantum) {
        const int keep = cfg.buffer;
        cfg.buffer = 0; apply_buffer(); cfg.buffer = keep;
    }
}

/* ===================== the window ======================================== */
static Display*         x_dpy;
static Window           x_win;
static unsigned long    x_parent;
static Atom             x_del;
static cairo_surface_t* x_surf;     /* the window                          */
static cairo_surface_t* x_back;     /* off-screen frame, copied in one go  */
static unsigned         shown_blk, shown_dr = ~0u;   /* what the status shows */
static int              x_dirty;
static struct timespec  x_last;

#define W 600
#define H 360
#define ROW_Y0 86
#define ROW_H  54
#define BOX_X  168
#define BOX_W  (W - BOX_X - 28)
#define BOX_H  36
#define ARR_W  38

enum { R_DEV, R_IN, R_OUT, R_BUF, NROW };
static const char* ROW_LABEL[NROW] = { "Interface", "Input", "Output", "Buffer" };
static int hover_row = -1, hover_part = 0;   /* part: -1 left, 0 middle, 1 right */

void as_set_parent(unsigned long w) { x_parent = w; }

static void value_text(int row, char* s, size_t n)
{
    switch (row) {
    case R_DEV:
        if (!c_cl) snprintf(s, n, "System default (PulseAudio)");
        else if (!cfg.device[0]) snprintf(s, n, "None");
        else if (dev_index(cfg.device) < 0) snprintf(s, n, "%s (not connected)", cfg.device);
        else snprintf(s, n, "%s", cfg.device);
        break;
    case R_IN: {
        static const char* T[] = { "Channel 1", "Channel 2", "Channels 1 + 2" };
        snprintf(s, n, "%s", T[cfg.in_ch]);
        break; }
    case R_OUT: {
        static const char* T[] = { "Stereo  (outputs 1 + 2)", "Mono  (both outputs)",
                                   "Mono  (output 1 only)", "Mono  (output 2 only)" };
        snprintf(s, n, "%s", T[cfg.out_mode]);
        break; }
    case R_BUF:
        if (!cfg.buffer) snprintf(s, n, "System default");
        else snprintf(s, n, "%d frames  \xc2\xb7  %.1f ms", cfg.buffer, 1000.0 * cfg.buffer / c_rate);
        break;
    }
}

static int row_enabled(int r) { return c_cl || r == R_OUT || r == R_BUF; }

static void step(int row, int dir)
{
    if (!row_enabled(row)) return;
    switch (row) {
    case R_DEV: {
        scan();
        if (!ndev) return;
        int i = dev_index(cfg.device);
        i = (i < 0) ? 0 : (i + dir + ndev) % ndev;
        snprintf(cfg.device, sizeof cfg.device, "%s", devs[i].name);
        apply_routing();
        break; }
    case R_IN:  cfg.in_ch = (cfg.in_ch + dir + 3) % 3; scan(); apply_routing(); break;
    case R_OUT: cfg.out_mode = (cfg.out_mode + dir + AS_OUT_N) % AS_OUT_N; scan(); apply_routing(); break;
    case R_BUF: {
        int i = 0;
        for (int k = 0; k < NBUF; k++) if (BUFS[k] == cfg.buffer) i = k;
        i = (i + dir + NBUF) % NBUF;
        cfg.buffer = BUFS[i];
        apply_buffer();
        xruns_at_open = xruns;           /* count afresh at the new size */
        break; }
    }
    conf_save();
    x_dirty = 1;
}

static void rrect(cairo_t* cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

static void text_fit(cairo_t* cr, const char* s, double cx, double y, double maxw)
{
    char buf[300]; snprintf(buf, sizeof buf, "%s", s);
    cairo_text_extents_t te;
    cairo_text_extents(cr, buf, &te);
    size_t n = strlen(buf);
    while (te.x_advance > maxw && n > 4) {          /* ellipsise the end */
        n--;
        while (n > 0 && (buf[n] & 0xC0) == 0x80) n--;
        memcpy(buf + n, "\xe2\x80\xa6", 4);
        cairo_text_extents(cr, buf, &te);
    }
    cairo_move_to(cr, cx - te.x_advance / 2, y);
    cairo_show_text(cr, buf);
}

/* Everything is drawn into x_back and then copied to the window in one
   operation. Drawing straight onto the window showed each frame being built
   -- background first, then the rows -- and with the status refreshing that
   was a visible flicker (2026-12-04). */
static void draw(void)
{
    if (!x_surf) return;
    if (!x_back) x_back = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
    cairo_t* cr = cairo_create(x_back);
    cairo_set_source_rgb(cr, 0.086, 0.114, 0.106);          /* #161d1b */
    cairo_paint(cr);

    cairo_select_font_face(cr, "serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 24);
    cairo_set_source_rgb(cr, 0.91, 0.89, 0.86);
    cairo_move_to(cr, 28, 48);
    cairo_show_text(cr, "Audio settings");

    char v[300];
    for (int r = 0; r < NROW; r++) {
        const double y = ROW_Y0 + r * ROW_H;
        const int en = row_enabled(r);
        cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 14);
        cairo_set_source_rgb(cr, 0.60, 0.64, 0.62);
        cairo_move_to(cr, 28, y + BOX_H / 2 + 5);
        cairo_show_text(cr, ROW_LABEL[r]);

        rrect(cr, BOX_X, y, BOX_W, BOX_H, 7);
        cairo_set_source_rgb(cr, 0.059, 0.078, 0.075);
        cairo_fill_preserve(cr);
        cairo_set_source_rgb(cr, hover_row == r && en ? 0.17 : 0.15, hover_row == r && en ? 0.55 : 0.19, hover_row == r && en ? 0.45 : 0.18);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);

        /* arrows */
        for (int side = -1; side <= 1; side += 2) {
            const double ax = side < 0 ? BOX_X + ARR_W / 2 : BOX_X + BOX_W - ARR_W / 2;
            const double ay = y + BOX_H / 2;
            const int hot = en && hover_row == r && hover_part == side;
            cairo_set_source_rgba(cr, 0.91, 0.89, 0.86, !en ? 0.15 : hot ? 1.0 : 0.55);
            cairo_move_to(cr, ax - side * 4, ay - 6);
            cairo_line_to(cr, ax + side * 4, ay);
            cairo_line_to(cr, ax - side * 4, ay + 6);
            cairo_set_line_width(cr, 2);
            cairo_stroke(cr);
        }

        value_text(r, v, sizeof v);
        cairo_set_font_size(cr, 14);
        cairo_set_source_rgba(cr, 0.91, 0.89, 0.86, en ? 1.0 : 0.45);
        text_fit(cr, v, BOX_X + BOX_W / 2, y + BOX_H / 2 + 5, BOX_W - 2 * ARR_W - 12);
    }

    /* status: what is actually running, and whether it keeps up */
    const double sy = ROW_Y0 + NROW * ROW_H + 14;
    cairo_set_font_size(cr, 13);
    const unsigned blk = c_cl ? jack_get_buffer_size(c_cl) : 0;
    const unsigned dr = xruns - xruns_at_open;
    char st[200];
    if (blk) snprintf(st, sizeof st, "Running at %u frames  \xc2\xb7  %.1f ms  \xc2\xb7  %.0f kHz",
                      blk, 1000.0 * blk / c_rate, c_rate / 1000.0);
    else     snprintf(st, sizeof st, "Running through PulseAudio");
    cairo_set_source_rgb(cr, 0.60, 0.64, 0.62);
    cairo_move_to(cr, 28, sy);
    cairo_show_text(cr, st);

    snprintf(st, sizeof st, dr ? "%u dropout%s since this setting" : "No dropouts", dr, dr == 1 ? "" : "s");
    if (dr) cairo_set_source_rgb(cr, 0.89, 0.70, 0.29);      /* amber */
    else    cairo_set_source_rgb(cr, 0.50, 0.78, 0.66);      /* green */
    cairo_text_extents_t te; cairo_text_extents(cr, st, &te);
    cairo_move_to(cr, W - 28 - te.x_advance, sy);
    cairo_show_text(cr, st);

    cairo_set_source_rgb(cr, 0.45, 0.49, 0.47);
    cairo_set_font_size(cr, 12);
    cairo_move_to(cr, 28, sy + 24);
    cairo_show_text(cr, status_msg[0] ? status_msg
                                      : "Changes apply at once and are remembered. Dropouts: raise the buffer.");

    cairo_destroy(cr);
    cairo_surface_flush(x_back);

    cairo_t* wc = cairo_create(x_surf);
    cairo_set_operator(wc, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_surface(wc, x_back, 0, 0);
    cairo_paint(wc);
    cairo_destroy(wc);
    cairo_surface_flush(x_surf);
    XFlush(x_dpy);
    shown_blk = blk; shown_dr = dr;
}

void as_open(void* handle)
{
    (void)handle;
    scan();
    xruns_at_open = xruns;
    if (x_win) {                                   /* already open: raise */
        XMapRaised(x_dpy, x_win);
        XFlush(x_dpy);
        x_dirty = 1;
        return;
    }
    if (!x_dpy) x_dpy = XOpenDisplay(NULL);
    if (!x_dpy) return;
    const int scr = DefaultScreen(x_dpy);
    x_win = XCreateSimpleWindow(x_dpy, RootWindow(x_dpy, scr), 0, 0, W, H, 0,
                                BlackPixel(x_dpy, scr), BlackPixel(x_dpy, scr));
    /* No background: otherwise the server clears the window to black before
       every Expose, and that clear is itself a flash. */
    XSetWindowBackgroundPixmap(x_dpy, x_win, None);
    XSelectInput(x_dpy, x_win, ExposureMask | ButtonPressMask | PointerMotionMask |
                               LeaveWindowMask | StructureNotifyMask | KeyPressMask);
    XStoreName(x_dpy, x_win, "Wave Lab \xe2\x80\x94 Audio settings");
    XClassHint* ch = XAllocClassHint();
    if (ch) { ch->res_name = (char*)"wavelab-audio"; ch->res_class = (char*)"WaveLab";
              XSetClassHint(x_dpy, x_win, ch); XFree(ch); }
    XSizeHints* sh = XAllocSizeHints();
    if (sh) { sh->flags = PMinSize | PMaxSize; sh->min_width = sh->max_width = W;
              sh->min_height = sh->max_height = H; XSetWMNormalHints(x_dpy, x_win, sh); XFree(sh); }
    if (x_parent) XSetTransientForHint(x_dpy, x_win, (Window)x_parent);
    x_del = XInternAtom(x_dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(x_dpy, x_win, &x_del, 1);
    x_surf = cairo_xlib_surface_create(x_dpy, x_win, DefaultVisual(x_dpy, scr), W, H);
    XMapRaised(x_dpy, x_win);
    XFlush(x_dpy);
    x_dirty = 1;
}

static void close_win(void)
{
    if (x_surf) cairo_surface_destroy(x_surf);
    x_surf = NULL;
    if (x_back) cairo_surface_destroy(x_back);
    x_back = NULL;
    if (x_win) XDestroyWindow(x_dpy, x_win);
    x_win = 0;
    XFlush(x_dpy);
}

static void hit(int x, int y, int* row, int* part)
{
    *row = -1; *part = 0;
    for (int r = 0; r < NROW; r++) {
        const double ry = ROW_Y0 + r * ROW_H;
        if (y >= ry && y < ry + BOX_H && x >= BOX_X && x < BOX_X + BOX_W) {
            *row = r;
            *part = x < BOX_X + ARR_W ? -1 : x >= BOX_X + BOX_W - ARR_W ? 1 : 0;
            return;
        }
    }
}

void as_pump(void)
{
    if (!x_dpy || !x_win) return;
    while (XPending(x_dpy)) {
        XEvent e; XNextEvent(x_dpy, &e);
        switch (e.type) {
        case Expose: if (e.xexpose.count == 0) x_dirty = 1; break;
        case ClientMessage:
            if ((Atom)e.xclient.data.l[0] == x_del) { close_win(); return; }
            break;
        case KeyPress:
            if (XLookupKeysym(&e.xkey, 0) == XK_Escape) { close_win(); return; }
            break;
        case MotionNotify: {
            int r, p; hit(e.xmotion.x, e.xmotion.y, &r, &p);
            if (r != hover_row || p != hover_part) { hover_row = r; hover_part = p; x_dirty = 1; }
            break; }
        case LeaveNotify: hover_row = -1; x_dirty = 1; break;
        case ButtonPress: {
            int r, p; hit(e.xbutton.x, e.xbutton.y, &r, &p);
            if (r < 0) break;
            const unsigned b = e.xbutton.button;
            if (b == 1)      step(r, p < 0 ? -1 : 1);
            else if (b == 3) step(r, -1);
            else if (b == 4) step(r, -1);            /* wheel up   */
            else if (b == 5) step(r, 1);             /* wheel down */
            break; }
        }
    }
    /* The status line (buffer actually running, dropouts) is checked every
       ~0.4 s but REDRAWN only when one of them changed: a window that
       repaints itself for nothing is the other half of a flicker. */
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    if ((t.tv_sec - x_last.tv_sec) * 1000 + (t.tv_nsec - x_last.tv_nsec) / 1000000 > 400) {
        x_last = t;
        const unsigned blk = c_cl ? jack_get_buffer_size(c_cl) : 0;
        if (blk != shown_blk || xruns - xruns_at_open != shown_dr) x_dirty = 1;
    }
    if (x_dirty) { x_dirty = 0; draw(); }
}
