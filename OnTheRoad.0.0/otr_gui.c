/* OnTheRoad — LV2 X11 UI
 *
 * Raw Xlib + cairo, because REAPER only embeds ui:X11UI.
 *
 * Dressed as a small valve head: cream tolex, dark green control panel,
 * chrome corners. Under the skin every parameter is still a typed numeric
 * field, because this is a component-level circuit editor and a slider
 * cannot express 47 nF as distinct from 47.2 nF.
 *
 * The VOICING selector recalls four baked circuits. It writes the component
 * ports rather than being a plugin parameter of its own, so the host still
 * saves and automates the actual component values, and editing any one of
 * them simply drops the display to CUSTOM.
 */

#include <lv2/core/lv2.h>
#include <lv2/ui/ui.h>
#include <lv2/atom/atom.h>
#include <lv2/atom/util.h>
#include <lv2/urid/urid.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OTR_URI    "urn:saldev:ontheroad_v0"
#define OTR_UI_URI OTR_URI "#gui"

#define WIN_W 900
#define WIN_H_COMPACT 322        /* component plate folded away          */
#define WIN_H_FULL    556        /* plate open                           */

#define BOX_H  21
#define BTN_W  15
#define BOX_W  66
#define EDIT_MAX 24

/* green control panel */
#define GP_X 26
#define GP_Y 42
#define GP_W (WIN_W - 2 * GP_X)
#define GP_H 134
#define KNOB_Y 68                /* top of the knob bounding box         */
#define KNOB_D 52
#define TOG_Y  88

/* voicing row */
#define MODE_Y  210
#define MODE_W  130
#define MODE_X0 310

/* fold-out tab for the component plate */
#define TAB_X 380
#define TAB_Y 268
#define TAB_W 140
#define TAB_H 22

/* component plate */
#define CP_X 26
#define CP_Y 298
#define CP_W (WIN_W - 2 * CP_X)
#define CP_H 228
#define COL_X0 44
#define COL_W  206
#define ROW_Y0 328
#define ROW_H  27
#define LBL_W  84

/* scope */
#define SC_CTL_Y 500
#define SC_X 26
#define SC_Y 528
#define SC_W (WIN_W - 2 * SC_X)
#define SC_H 120
#define SCOPE_N 256

enum { K_NUM, K_TOGGLE, K_KNOB };
/* knobs and boxes are both numeric; only toggles are not */
#define IS_NUM(k) ((k) == K_NUM || (k) == K_KNOB)
enum { HIT_NONE, HIT_BOX, HIT_MINUS, HIT_PLUS };
enum { PANEL_GREEN, PANEL_PLATE, PANEL_TOLEX, PANEL_OFF };

typedef struct {
    int         port;           /* <0 selects ui->uivals[-port-1] */
    int         lx, x, y;
    int         kind, panel;
    const char* label;
    const char* unit;
    const char* on_s;
    const char* off_s;
    float       def, lo, hi, step;
} Ctl;

#define GX(i) (60 + (i) * 110)
#define CX(c) (COL_X0 + (c) * COL_W)
#define CB(c) (CX(c) + LBL_W + BTN_W)
#define CY(r) (ROW_Y0 + (r) * ROW_H)

static const Ctl CTLS[] = {
/* --- green panel: what you play with ------------------------------- */
{ 2,GX(0),GX(0),KNOB_Y,K_KNOB,  PANEL_GREEN,"TREBLE","",  NULL,NULL, 0.5f,0.f,1.f,0.01f},
{ 3,GX(1),GX(1),KNOB_Y,K_KNOB,  PANEL_GREEN,"BASS",  "",  NULL,NULL, 0.5f,0.f,1.f,0.01f},
{ 4,GX(2),GX(2),KNOB_Y,K_KNOB,  PANEL_GREEN,"MID",   "",  NULL,NULL, 0.5f,0.f,1.f,0.01f},
{ 7,GX(3),GX(3),KNOB_Y,K_KNOB,  PANEL_GREEN,"DRIVE", "",  NULL,NULL, 0.5f,0.f,1.f,0.01f},
{ 5,GX(4),GX(4),KNOB_Y,K_KNOB,  PANEL_GREEN,"VOLUME","dB",NULL,NULL,12.f,-24.f,24.f,0.5f},
{ 8, 616, 616, TOG_Y,K_TOGGLE, PANEL_GREEN,"CLIPPER", "","IN","OUT", 0.f,0.f,1.f,1.f},
{ 6, 692, 692, TOG_Y,K_TOGGLE, PANEL_GREEN,"WIDE MID","","ON","OFF", 0.f,0.f,1.f,1.f},
{ 9, 768, 768, TOG_Y,K_TOGGLE, PANEL_GREEN,"REAL IC", "","ON","OFF", 1.f,0.f,1.f,1.f},

/* --- component plate ------------------------------------------------ */
{10,CX(0),CB(0),CY(0),K_NUM,PANEL_PLATE,"R6 fdbk",  "k",  NULL,NULL,  51.f,1.f,1000.f,1.f},
{11,CX(0),CB(0),CY(1),K_NUM,PANEL_PLATE,"VR1 drive","k",  NULL,NULL, 500.f,1.f,5000.f,10.f},
{12,CX(0),CB(0),CY(2),K_NUM,PANEL_PLATE,"R5 gnd",   "k",  NULL,NULL,  4.7f,0.01f,1000.f,0.1f},
{13,CX(0),CB(0),CY(3),K_NUM,PANEL_PLATE,"C3 gnd",   "nF", NULL,NULL,  47.f,0.1f,10000.f,1.f},
{14,CX(0),CB(0),CY(4),K_NUM,PANEL_PLATE,"C4 fdbk",  "pF", NULL,NULL,  51.f,0.1f,100000.f,1.f},
{15,CX(0),CB(0),CY(5),K_NUM,PANEL_PLATE,"R8 post",  "k",  NULL,NULL,   1.f,0.001f,1000.f,0.1f},
{16,CX(0),CB(0),CY(6),K_NUM,PANEL_PLATE,"C5 post",  "nF", NULL,NULL,  47.f,0.001f,10000.f,1.f},

{17,CX(1),CB(1),CY(0),K_NUM,PANEL_PLATE,"D1/2 Is",  "nA", NULL,NULL, 2.52f,1e-6f,100000.f,0.1f},
{18,CX(1),CB(1),CY(1),K_NUM,PANEL_PLATE,"D1/2 n",   "",   NULL,NULL,1.752f,0.5f,5.f,0.01f},
{19,CX(1),CB(1),CY(3),K_NUM,PANEL_PLATE,"IC1 GBW",  "MHz",NULL,NULL,   3.f,0.01f,100.f,0.1f},
{20,CX(1),CB(1),CY(4),K_NUM,PANEL_PLATE,"IC1 slew", "V/us",NULL,NULL,  1.f,0.001f,1000.f,0.05f},
{21,CX(1),CB(1),CY(5),K_NUM,PANEL_PLATE,"IC1 rail", "V",  NULL,NULL,  3.5f,0.05f,20.f,0.1f},

{22,CX(2),CB(2),CY(0),K_NUM,PANEL_PLATE,"Treble pot","k", NULL,NULL, 250.f,1.f,5000.f,10.f},
{23,CX(2),CB(2),CY(1),K_NUM,PANEL_PLATE,"Bass pot",  "k", NULL,NULL, 250.f,1.f,5000.f,10.f},
{24,CX(2),CB(2),CY(2),K_NUM,PANEL_PLATE,"Mid pot",   "k", NULL,NULL,  10.f,0.1f,1000.f,1.f},
{25,CX(2),CB(2),CY(3),K_NUM,PANEL_PLATE,"Slope R",   "k", NULL,NULL, 100.f,1.f,5000.f,1.f},

{26,CX(3),CB(3),CY(0),K_NUM,PANEL_PLATE,"Treble C",  "pF",NULL,NULL, 250.f,1.f,100000.f,10.f},
{27,CX(3),CB(3),CY(1),K_NUM,PANEL_PLATE,"Bass C",    "nF",NULL,NULL, 100.f,0.1f,10000.f,1.f},
{28,CX(3),CB(3),CY(2),K_NUM,PANEL_PLATE,"Mid C",     "nF",NULL,NULL,  47.f,0.1f,10000.f,1.f},

/* --- scope: plumbing intact, panel disengaged (PANEL_OFF is neither
       drawn nor hit-tested, and the plugin's notify port is simply left
       unread) ------------------------------------------------------------ */
{30, 40,100,SC_CTL_Y,K_TOGGLE,PANEL_OFF,"SOURCE","",    "IN","OUT", 0.f,0.f,1.f,1.f},
{29,190,250,SC_CTL_Y,K_NUM,   PANEL_OFF,"TIME","s/pt",  NULL,NULL,  4.f,1.f,64.f,1.f},
{-1,360,430,SC_CTL_Y,K_NUM,   PANEL_OFF,"V-ZOOM","x",   NULL,NULL,  1.f,0.1f,64.f,0.5f},
{-2,545,600,SC_CTL_Y,K_TOGGLE,PANEL_OFF,"TRACE","",   "HELD","RUN", 0.f,0.f,1.f,1.f},
};
#define NCTLS   ((int)(sizeof CTLS / sizeof CTLS[0]))
#define N_PORTS 32
#define N_UIV   2

static const char* COL_TITLE[4] = {
    "TS-808 CLIPPER", "DIODES / IC1", "TONE STACK R", "TONE STACK C"
};

/* ---- baked voicings ------------------------------------------------
 * VINTAGE is the circuit as first built, before the post-clipper roll-off
 * existed: C4 at 0.1 pF and R8 at 1 ohm put both corners near 3 MHz, which
 * is the same as their not being there. Measured flat to 8 kHz, matching
 * the original. */
#define NPCOMP 19
static const int PSYM[NPCOMP] = {
    10,11,12,13,14,15,16, 17,18, 19,20,21, 22,23,24,25, 26,27,28
};
typedef struct {
    const char* name;
    const char* blurb;
    float comp[NPCOMP];
    float play[8];       /* treble bass mid level widemid drive clip realIC */
} Voicing;
static const Voicing VOICINGS[4] = {
 { "VINTAGE", "as first built \xe2\x80\x94 no post roll-off, flat to 16 kHz",
   { 51,500,4.7f,47, 0.1f,0.001f,47, 2.52f,1.752f, 3,1,3.5f, 250,250,10,100, 250,100,47 },
   { 0.5f,0.5f,0.5f, 12.0f, 0, 0.50f, 1, 1 } },
 { "STOCK 808", "the corrected TS-808 \xe2\x80\x94 720 Hz corner, +41 dB",
   { 51,500,4.7f,47, 51,1,47, 2.52f,1.752f, 3,1,3.5f, 250,250,10,100, 250,100,47 },
   { 0.5f,0.5f,0.5f, 12.0f, 0, 0.50f, 1, 1 } },
 { "BLUES DRIVE", "fatter 808 \xe2\x80\x94 329 Hz corner, +48 dB, softer knee",
   { 51,500,2.2f,220, 68,1,47, 2.52f,2.0f, 3,1,3.5f, 250,250,10,100, 250,100,47 },
   { 0.62f,0.45f,0.55f, 6.5f, 0, 0.55f, 1, 1 } },
 { "OPEN DRIVE", "full range \xe2\x80\x94 156 Hz corner, +63 dB, OPA2134 for the 4558",
   { 150,800,0.68f,1500, 33,0.68f,47, 2.52f,2.4f, 8,1,3.5f, 250,250,10,100, 250,100,47 },
   { 0.58f,0.35f,0.62f, -0.5f, 1, 0.70f, 1, 1 } },
};
/* Retained: the playing controls a full recall would write, kept for the
   moment voicings should set them again. */
__attribute__((unused))
static const int PLAY_PORT[8] = { 2, 3, 4, 5, 6, 7, 8, 9 };

typedef struct {
    LV2UI_Write_Function write;
    LV2UI_Controller     controller;
    LV2_URID_Map*        map;
    struct { LV2_URID frame, data, peak, rms, fs, dec, Float, Int, Vector,
                      Object, eventTransfer; } uris;

    Display*         dpy;
    Window           win;
    cairo_surface_t* surf;
    Pixmap           pix;
    cairo_surface_t* pixs;
    int              bw, bh, depth;
    Visual*          vis;

    float vals[N_PORTS];
    float uivals[N_UIV];

    int  hover, hover_part, mode_hover, tab_hover;
    int  show_comp;                 /* component plate folded out?        */
    LV2UI_Resize* resize;
    int  drag; float drag_v0; int drag_y, drag_moved;
    Time last_click_t; int last_click_i;
    int  sel, edit, fresh;
    char buf[EDIT_MAX + 1];
    int  len;

    float trace[SCOPE_N];
    float peak, rms, fs;
    int   dec, have_trace;

    int dirty;
} UI;

/* X errors must never be fatal: this runs inside the host's process and the
   default handler calls exit(). */
static int x_error(Display* d, XErrorEvent* e) { (void)d; (void)e; return 0; }

/* ------------------------------------------------------------------ */

static float getv(const UI* u, const Ctl* c)
{ return c->port >= 0 ? u->vals[c->port] : u->uivals[-c->port - 1]; }

static void setv(UI* u, const Ctl* c, float v)
{
    if (v < c->lo) v = c->lo;
    if (v > c->hi) v = c->hi;
    if (c->port >= 0) {
        u->vals[c->port] = v;
        u->write(u->controller, (uint32_t)c->port, sizeof(float), 0, &v);
    } else u->uivals[-c->port - 1] = v;
    u->dirty = 1;
}

static void write_port(UI* u, int port, float v)
{
    u->vals[port] = v;
    u->write(u->controller, (uint32_t)port, sizeof(float), 0, &v);
}

/* Recall changes the circuit and nothing else. The knobs are how the amp is
   being played, not part of its wiring, so they survive a voicing change --
   losing a setting you had just dialled in is worse than any convenience a
   full recall would buy. */
static void apply_voicing(UI* u, int k)
{
    const Voicing* v = &VOICINGS[k];
    for (int i = 0; i < NPCOMP; i++) write_port(u, PSYM[i], v->comp[i]);
    u->edit = -1;
    u->dirty = 1;
}

/* Which voicing the components currently are, or -1 for CUSTOM. Only the
   components count: moving Level or Drive is playing the amp, not rewiring
   it, and should not read as a different circuit. */
static int active_voicing(const UI* u)
{
    for (int k = 0; k < 4; k++) {
        int ok = 1;
        for (int i = 0; i < NPCOMP && ok; i++) {
            const float a = u->vals[PSYM[i]], b = VOICINGS[k].comp[i];
            const float tol = 1e-4f * (fabsf(b) > 1.0f ? fabsf(b) : 1.0f);
            if (fabsf(a - b) > tol) ok = 0;
        }
        if (ok) return k;
    }
    return -1;
}

static int mode_hit(int mx, int my)
{
    if (my < MODE_Y || my >= MODE_Y + 28) return -1;
    for (int k = 0; k < 4; k++) {
        const int x = MODE_X0 + k * (MODE_W + 8);
        if (mx >= x && mx < x + MODE_W) return k;
    }
    return -1;
}

static int tab_hit(int mx, int my)
{
    return mx >= TAB_X && mx < TAB_X + TAB_W && my >= TAB_Y && my < TAB_Y + TAB_H;
}

static int hit(const UI* u, int mx, int my, int* part)
{
    *part = HIT_NONE;
    for (int i = 0; i < NCTLS; i++) {
        const Ctl* c = &CTLS[i];
        if (c->panel == PANEL_OFF) continue;
        if (c->panel == PANEL_PLATE && !u->show_comp) continue;
        if (c->kind == K_KNOB) {
            /* the knob and the number under it are one target */
            if (mx >= c->x && mx < c->x + KNOB_D &&
                my >= c->y && my < c->y + KNOB_D + 22) { *part = HIT_BOX; return i; }
            continue;
        }
        if (my < c->y || my >= c->y + BOX_H) continue;
        if (mx >= c->x && mx < c->x + BOX_W) { *part = HIT_BOX; return i; }
        if (c->kind != K_NUM) continue;      /* only boxes have +/- buttons */
        if (mx >= c->x - BTN_W && mx < c->x) { *part = HIT_MINUS; return i; }
        if (mx >= c->x + BOX_W && mx < c->x + BOX_W + BTN_W) { *part = HIT_PLUS; return i; }
    }
    return -1;
}

static void fmt(char* out, size_t n, float v)
{
    if (v != 0.0f && (fabsf(v) < 1e-3f || fabsf(v) >= 1e6f)) {
        snprintf(out, n, "%g", (double)v); return;
    }
    snprintf(out, n, "%.6f", (double)v);
    char* p = out + strlen(out) - 1;
    while (p > out && *p == '0') *p-- = '\0';
    if (p > out && *p == '.') *p = '\0';
}

static void edit_start(UI* u, int i)
{
    if (!IS_NUM(CTLS[i].kind)) return;
    u->edit = i; u->sel = i; u->fresh = 1;
    fmt(u->buf, sizeof u->buf, getv(u, &CTLS[i]));
    u->len = (int)strlen(u->buf); u->dirty = 1;
}

static void edit_commit(UI* u)
{
    if (u->edit < 0) return;
    char* end = NULL;
    const double d = strtod(u->buf, &end);
    /* Unparseable text leaves the value alone; strtod would return zero and
       silently blank a component. */
    if (end != u->buf && isfinite(d)) setv(u, &CTLS[u->edit], (float)d);
    u->edit = -1; u->dirty = 1;
}

static void step_by(UI* u, int i, int dir, int coarse)
{
    const Ctl* c = &CTLS[i];
    if (!IS_NUM(c->kind)) return;
    float base = getv(u, c);
    if (u->edit == i) {
        char* e = NULL; const double d = strtod(u->buf, &e);
        if (e != u->buf && isfinite(d)) base = (float)d;
    }
    setv(u, c, base + dir * c->step * (coarse ? 10.0f : 1.0f));
    if (u->edit == i) {
        fmt(u->buf, sizeof u->buf, getv(u, c));
        u->len = (int)strlen(u->buf); u->fresh = 0;
    }
}

static void edit_key(UI* u, XKeyEvent* ke)
{
    char b[32]; KeySym ks = 0;
    const int n = XLookupString(ke, b, sizeof b - 1, &ks, NULL);
    const int coarse = (ke->state & ShiftMask) != 0;

    if (ks == XK_Up || ks == XK_Down) {
        const int t = u->edit >= 0 ? u->edit : u->sel;
        if (t >= 0) step_by(u, t, ks == XK_Up ? 1 : -1, coarse);
        return;
    }
    if (u->edit < 0) return;
    if (ks == XK_Return || ks == XK_KP_Enter) { edit_commit(u); return; }
    if (ks == XK_Escape) { u->edit = -1; u->dirty = 1; return; }
    if (ks == XK_Tab || ks == XK_ISO_Left_Tab) {
        const int from = u->edit, dir = (ks == XK_ISO_Left_Tab) ? -1 : 1;
        edit_commit(u);
        for (int k = 1; k <= NCTLS; k++) {
            const int j = ((from + dir * k) % NCTLS + NCTLS) % NCTLS;
            if (IS_NUM(CTLS[j].kind)) { edit_start(u, j); break; }
        }
        return;
    }
    if (ks == XK_BackSpace) {
        if (u->fresh) { u->len = 0; u->buf[0] = '\0'; u->fresh = 0; }
        else if (u->len > 0) u->buf[--u->len] = '\0';
        u->dirty = 1; return;
    }
    for (int i = 0; i < n; i++) {
        const char ch = b[i];
        if (!(isdigit((unsigned char)ch) || ch=='.' || ch=='-' || ch=='+'
              || ch=='e' || ch=='E')) continue;
        if (u->fresh) { u->len = 0; u->buf[0] = '\0'; u->fresh = 0; }
        if (u->len < EDIT_MAX) u->buf[u->len++] = ch;
    }
    u->buf[u->len] = '\0'; u->dirty = 1;
}

/* ---------------- skin helpers ------------------------------------- */

static void rrect(cairo_t* cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r,     r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r,     y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r,     y + r,     r, M_PI, 1.5 * M_PI);
    cairo_close_path(cr);
}

static void chrome(cairo_t* cr, double x, double y, double w, double h, double r)
{
    cairo_pattern_t* g = cairo_pattern_create_linear(x, y, x, y + h);
    cairo_pattern_add_color_stop_rgb(g, 0.00, 0.96, 0.96, 0.95);
    cairo_pattern_add_color_stop_rgb(g, 0.35, 0.72, 0.73, 0.74);
    cairo_pattern_add_color_stop_rgb(g, 0.52, 0.42, 0.44, 0.46);
    cairo_pattern_add_color_stop_rgb(g, 0.70, 0.80, 0.81, 0.82);
    cairo_pattern_add_color_stop_rgb(g, 1.00, 0.55, 0.56, 0.57);
    rrect(cr, x, y, w, h, r);
    cairo_set_source(cr, g); cairo_fill(cr);
    cairo_pattern_destroy(g);
}

/* cream vinyl with a faint regular grain, which is what tolex actually is */
static void tolex(cairo_t* cr, int WIN_H)
{
    cairo_pattern_t* g = cairo_pattern_create_linear(0, 0, 0, WIN_H);
    cairo_pattern_add_color_stop_rgb(g, 0.0, 0.925, 0.906, 0.855);
    cairo_pattern_add_color_stop_rgb(g, 0.5, 0.894, 0.871, 0.812);
    cairo_pattern_add_color_stop_rgb(g, 1.0, 0.845, 0.820, 0.760);
    cairo_set_source(cr, g); cairo_paint(cr); cairo_pattern_destroy(g);

    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 0.55, 0.52, 0.46, 0.10);
    for (int y = 3; y < WIN_H; y += 5) {
        cairo_move_to(cr, 0, y + 0.5); cairo_line_to(cr, WIN_W, y + 0.5);
    }
    for (int x = 3; x < WIN_W; x += 5) {
        cairo_move_to(cr, x + 0.5, 0); cairo_line_to(cr, x + 0.5, WIN_H);
    }
    cairo_stroke(cr);

    const int s = 34;
    const int cx[4] = { 0, WIN_W - s, 0, WIN_W - s };
    const int cy[4] = { 0, 0, WIN_H - s, WIN_H - s };
    for (int i = 0; i < 4; i++) {
        chrome(cr, cx[i], cy[i], s, s, 7);
        cairo_set_source_rgba(cr, 0.25, 0.25, 0.26, 0.55);
        cairo_set_line_width(cr, 1.0);
        rrect(cr, cx[i] + 0.5, cy[i] + 0.5, s - 1, s - 1, 7);
        cairo_stroke(cr);
    }

    const double hx = WIN_W / 2.0 - 78, hy = 5, hw = 156, hh = 21;
    chrome(cr, hx - 16, hy + 3, 18, 15, 3);
    chrome(cr, hx + hw - 2, hy + 3, 18, 15, 3);
    cairo_pattern_t* hg = cairo_pattern_create_linear(0, hy, 0, hy + hh);
    cairo_pattern_add_color_stop_rgb(hg, 0.0, 0.18, 0.17, 0.17);
    cairo_pattern_add_color_stop_rgb(hg, 0.4, 0.09, 0.09, 0.09);
    cairo_pattern_add_color_stop_rgb(hg, 1.0, 0.14, 0.13, 0.13);
    rrect(cr, hx, hy, hw, hh, 8);
    cairo_set_source(cr, hg); cairo_fill(cr); cairo_pattern_destroy(hg);
}

static void green_panel(cairo_t* cr, double x, double y, double w, double h)
{
    cairo_set_source_rgba(cr, 0, 0, 0, 0.30);
    rrect(cr, x + 2, y + 3, w, h, 6); cairo_fill(cr);

    cairo_pattern_t* g = cairo_pattern_create_linear(x, y, x, y + h);
    cairo_pattern_add_color_stop_rgb(g, 0.0, 0.075, 0.255, 0.185);
    cairo_pattern_add_color_stop_rgb(g, 0.5, 0.043, 0.180, 0.130);
    cairo_pattern_add_color_stop_rgb(g, 1.0, 0.028, 0.130, 0.096);
    rrect(cr, x, y, w, h, 6);
    cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);

    cairo_set_source_rgba(cr, 0.85, 0.90, 0.86, 0.18);
    cairo_set_line_width(cr, 1.0);
    rrect(cr, x + 0.5, y + 0.5, w - 1, h - 1, 6); cairo_stroke(cr);
}

static void jewel(cairo_t* cr, double cx, double cy, int lit)
{
    chrome(cr, cx - 13, cy - 13, 26, 26, 13);
    cairo_pattern_t* g = cairo_pattern_create_radial(cx - 3, cy - 4, 1, cx, cy, 10);
    if (lit) {
        cairo_pattern_add_color_stop_rgb(g, 0.0, 1.00, 0.80, 0.72);
        cairo_pattern_add_color_stop_rgb(g, 0.4, 0.90, 0.16, 0.12);
        cairo_pattern_add_color_stop_rgb(g, 1.0, 0.42, 0.03, 0.03);
    } else {
        cairo_pattern_add_color_stop_rgb(g, 0.0, 0.45, 0.20, 0.20);
        cairo_pattern_add_color_stop_rgb(g, 1.0, 0.18, 0.05, 0.05);
    }
    cairo_arc(cr, cx, cy, 9.5, 0, 2 * M_PI);
    cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
}

static void badge(cairo_t* cr, double x, double y, double w, double h)
{
    chrome(cr, x, y, w, h, 5);
    cairo_set_source_rgb(cr, 0.055, 0.200, 0.145);
    rrect(cr, x + 7, y + 7, w - 14, h - 14, 3); cairo_fill(cr);
    cairo_set_source_rgba(cr, 0.85, 0.90, 0.86, 0.30);
    cairo_set_line_width(cr, 1.0);
    rrect(cr, x + 7.5, y + 7.5, w - 15, h - 15, 3); cairo_stroke(cr);

    cairo_select_font_face(cr, "serif", CAIRO_FONT_SLANT_ITALIC, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 26);
    cairo_text_extents_t te; cairo_text_extents(cr, "OnTheRoad", &te);
    cairo_set_source_rgb(cr, 0.93, 0.93, 0.90);
    cairo_move_to(cr, x + (w - te.width) / 2 - te.x_bearing, y + h / 2 + 4);
    cairo_show_text(cr, "OnTheRoad");

    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 9);
    cairo_text_extents(cr, "V0.0", &te);
    cairo_set_source_rgba(cr, 0.80, 0.86, 0.82, 0.75);
    cairo_move_to(cr, x + (w - te.width) / 2 - te.x_bearing, y + h - 13);
    cairo_show_text(cr, "V0.0");
}

static void knob(cairo_t* cr, double x, double y, double d, double t, int hov)
{
    const double cx = x + d / 2, cy = y + d / 2, r = d / 2 - 3;

    cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
    cairo_arc(cr, cx + 1, cy + 3, r + 1, 0, 2 * M_PI); cairo_fill(cr);

    chrome(cr, cx - r - 2, cy - r - 2, 2 * r + 4, 2 * r + 4, r + 2);

    cairo_pattern_t* g = cairo_pattern_create_linear(cx, cy - r, cx, cy + r);
    cairo_pattern_add_color_stop_rgb(g, 0.0, 0.26, 0.26, 0.27);
    cairo_pattern_add_color_stop_rgb(g, 0.45, 0.11, 0.11, 0.12);
    cairo_pattern_add_color_stop_rgb(g, 1.0, 0.05, 0.05, 0.05);
    cairo_arc(cr, cx, cy, r, 0, 2 * M_PI);
    cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);

    if (hov) {
        cairo_set_source_rgba(cr, 1, 1, 1, 0.14);
        cairo_arc(cr, cx, cy, r, 0, 2 * M_PI); cairo_fill(cr);
    }

    /* skirt ticks at the travel limits */
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 0.86, 0.89, 0.84, 0.45);
    for (int k = 0; k <= 10; k++) {
        const double a = (-135.0 + k * 27.0) * M_PI / 180.0;
        const double s0 = r + 3, s1 = r + (k % 5 == 0 ? 7 : 5);
        cairo_move_to(cr, cx + sin(a) * s0, cy - cos(a) * s0);
        cairo_line_to(cr, cx + sin(a) * s1, cy - cos(a) * s1);
    }
    cairo_stroke(cr);

    const double ang = (-135.0 + 270.0 * t) * M_PI / 180.0;
    cairo_set_line_width(cr, 2.6);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_source_rgb(cr, 0.95, 0.94, 0.88);
    cairo_move_to(cr, cx + sin(ang) * (r * 0.30), cy - cos(ang) * (r * 0.30));
    cairo_line_to(cr, cx + sin(ang) * (r * 0.82), cy - cos(ang) * (r * 0.82));
    cairo_stroke(cr);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);

    chrome(cr, cx - 6, cy - 6, 12, 12, 6);
}

/* ---------------- widgets ------------------------------------------ */

static void draw_field(cairo_t* cr, UI* u, int i)
{
    const Ctl* c = &CTLS[i];
    const int green = (c->panel == PANEL_GREEN);
    const int on = getv(u, c) > 0.5f;
    const int editing = (u->edit == i);
    const int hov = (u->hover == i);

    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL,
                           green ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, green ? 10 : 11);
    if (green) cairo_set_source_rgb(cr, 0.87, 0.89, 0.84);
    else if (c->panel == PANEL_PLATE) cairo_set_source_rgb(cr, 0.66, 0.69, 0.66);
    else cairo_set_source_rgb(cr, 0.30, 0.29, 0.25);

    if (green) {                  /* centred over the control, like an amp */
        const double w = (c->kind == K_KNOB) ? KNOB_D : BOX_W;
        cairo_text_extents_t te; cairo_text_extents(cr, c->label, &te);
        cairo_move_to(cr, c->x + (w - te.width) / 2 - te.x_bearing, c->y - 6);
    } else cairo_move_to(cr, c->lx, c->y + 15);
    cairo_show_text(cr, c->label);

    if (c->kind == K_KNOB) {
        const float v = getv(u, c);
        knob(cr, c->x, c->y, KNOB_D, (v - c->lo) / (c->hi - c->lo),
             hov || u->drag == i);
        char txt[EDIT_MAX + 8];
        if (editing) snprintf(txt, sizeof txt, "%s", u->buf);
        else {
            char nb[EDIT_MAX + 1]; fmt(nb, sizeof nb, v);
            snprintf(txt, sizeof txt, "%s%s%s", nb, c->unit[0] ? " " : "", c->unit);
        }
        cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL,
                               CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 11);
        cairo_text_extents_t ve; cairo_text_extents(cr, txt, &ve);
        const double vx = c->x + (KNOB_D - ve.width) / 2 - ve.x_bearing;
        const double vy = c->y + KNOB_D + 16;
        if (editing) {
            cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
            rrect(cr, vx - 6, vy - 12, ve.width + 12, 16, 3); cairo_fill(cr);
            cairo_set_source_rgb(cr, 0.98, 0.82, 0.36);
        } else cairo_set_source_rgb(cr, 0.88, 0.91, 0.86);
        cairo_move_to(cr, vx, vy);
        cairo_show_text(cr, txt);
        return;
    }

    if (c->kind == K_TOGGLE) {
        chrome(cr, c->x, c->y, BOX_W, BOX_H, 4);
        cairo_set_source_rgba(cr, on ? 0.85 : 0.10, on ? 0.42 : 0.10,
                              on ? 0.10 : 0.10, on ? 0.85 : 0.55);
        rrect(cr, c->x + 2, c->y + 2, BOX_W - 4, BOX_H - 4, 3); cairo_fill(cr);
        const char* cap = on ? (c->on_s ? c->on_s : "ON") : (c->off_s ? c->off_s : "OFF");
        cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 10);
        cairo_text_extents_t ce; cairo_text_extents(cr, cap, &ce);
        cairo_set_source_rgb(cr, 0.95, 0.94, 0.90);
        cairo_move_to(cr, c->x + (BOX_W - ce.width) / 2 - ce.x_bearing, c->y + 15);
        cairo_show_text(cr, cap);
        if (hov) {
            cairo_set_source_rgba(cr, 1, 1, 1, 0.30);
            cairo_set_line_width(cr, 1.4);
            rrect(cr, c->x + 0.5, c->y + 0.5, BOX_W - 1, BOX_H - 1, 4); cairo_stroke(cr);
        }
        return;
    }

    for (int k = 0; k < 2; k++) {
        const int bx = k ? c->x + BOX_W : c->x - BTN_W;
        const int act = hov && u->hover_part == (k ? HIT_PLUS : HIT_MINUS);
        chrome(cr, bx, c->y, BTN_W, BOX_H, 3);
        if (act) { cairo_set_source_rgba(cr, 1, 1, 1, 0.35);
                   rrect(cr, bx, c->y, BTN_W, BOX_H, 3); cairo_fill(cr); }
        cairo_set_source_rgb(cr, 0.13, 0.13, 0.14);
        cairo_set_line_width(cr, 1.6);
        const double mx = bx + BTN_W / 2.0, my = c->y + BOX_H / 2.0;
        cairo_move_to(cr, mx - 3.5, my); cairo_line_to(cr, mx + 3.5, my);
        if (k) { cairo_move_to(cr, mx, my - 3.5); cairo_line_to(cr, mx, my + 3.5); }
        cairo_stroke(cr);
    }

    cairo_set_source_rgb(cr, editing ? 0.10 : 0.075, editing ? 0.11 : 0.085, 0.09);
    rrect(cr, c->x, c->y, BOX_W, BOX_H, 3); cairo_fill(cr);
    if (editing)                              cairo_set_source_rgb(cr, 0.98, 0.78, 0.30);
    else if (u->sel == i)                     cairo_set_source_rgba(cr, 0.55, 0.80, 0.62, 0.9);
    else if (hov && u->hover_part == HIT_BOX) cairo_set_source_rgba(cr, 1, 1, 1, 0.45);
    else                                      cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
    cairo_set_line_width(cr, editing ? 1.6 : 1.0);
    rrect(cr, c->x + 0.5, c->y + 0.5, BOX_W - 1, BOX_H - 1, 3); cairo_stroke(cr);

    char txt[EDIT_MAX + 1];
    if (editing) snprintf(txt, sizeof txt, "%s", u->buf);
    else         fmt(txt, sizeof txt, getv(u, c));
    cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 11.5);
    cairo_text_extents_t te; cairo_text_extents(cr, txt, &te);
    cairo_set_source_rgb(cr, editing ? 1.0 : 0.86, editing ? 0.92 : 0.90, 0.72);
    cairo_move_to(cr, c->x + BOX_W - 6 - te.width - te.x_bearing, c->y + 15);
    cairo_show_text(cr, txt);
    if (editing) {
        cairo_set_source_rgb(cr, 0.98, 0.78, 0.30);
        cairo_rectangle(cr, c->x + BOX_W - 4, c->y + 4, 1.4, BOX_H - 8); cairo_fill(cr);
    }

    if (c->unit[0]) {
        cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 9.5);
        if (green) cairo_set_source_rgba(cr, 0.85, 0.88, 0.84, 0.7);
        else if (c->panel == PANEL_PLATE) cairo_set_source_rgb(cr, 0.45, 0.48, 0.45);
        else cairo_set_source_rgba(cr, 0.30, 0.29, 0.25, 0.8);
        cairo_move_to(cr, c->x + BOX_W + BTN_W + 4, c->y + 15);
        cairo_show_text(cr, c->unit);
    }
}

/* Retained, unwired: the scope panel is disengaged but its drawing and
   its atom plumbing are kept so it can be switched back on. */
__attribute__((unused))
static void draw_scope(cairo_t* cr, UI* u)
{
    cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
    rrect(cr, SC_X + 2, SC_Y + 3, SC_W, SC_H, 5); cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.035, 0.055, 0.045);
    rrect(cr, SC_X, SC_Y, SC_W, SC_H, 5); cairo_fill(cr);

    cairo_save(cr);
    rrect(cr, SC_X, SC_Y, SC_W, SC_H, 5); cairo_clip(cr);
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgb(cr, 0.10, 0.16, 0.13);
    for (int i = 1; i < 10; i++) {
        const double x = SC_X + SC_W * i / 10.0;
        cairo_move_to(cr, x, SC_Y); cairo_line_to(cr, x, SC_Y + SC_H);
    }
    for (int i = 1; i < 6; i++) {
        const double y = SC_Y + SC_H * i / 6.0;
        cairo_move_to(cr, SC_X, y); cairo_line_to(cr, SC_X + SC_W, y);
    }
    cairo_stroke(cr);

    const double mid = SC_Y + SC_H / 2.0;
    cairo_set_source_rgb(cr, 0.18, 0.30, 0.24);
    cairo_move_to(cr, SC_X, mid); cairo_line_to(cr, SC_X + SC_W, mid); cairo_stroke(cr);

    const double zoom = u->uivals[0] > 0.01f ? u->uivals[0] : 1.0f;
    const double fsy = (SC_H / 2.0) * zoom;
    if (fsy <= SC_H / 2.0) {
        cairo_set_source_rgb(cr, 0.34, 0.16, 0.14);
        cairo_move_to(cr, SC_X, mid - fsy); cairo_line_to(cr, SC_X + SC_W, mid - fsy);
        cairo_move_to(cr, SC_X, mid + fsy); cairo_line_to(cr, SC_X + SC_W, mid + fsy);
        cairo_stroke(cr);
    }

    if (u->have_trace) {
        cairo_set_line_width(cr, 1.4);
        cairo_set_source_rgb(cr, 0.42, 0.96, 0.55);
        for (int i = 0; i < SCOPE_N; i++) {
            const double x = SC_X + (double)i * SC_W / (SCOPE_N - 1);
            const double y = mid - u->trace[i] * zoom * (SC_H / 2.0);
            if (i == 0) cairo_move_to(cr, x, y); else cairo_line_to(cr, x, y);
        }
        cairo_stroke(cr);
    } else {
        cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 12);
        cairo_set_source_rgb(cr, 0.28, 0.38, 0.32);
        cairo_move_to(cr, SC_X + 16, mid);
        cairo_show_text(cr, "no signal yet \xe2\x80\x94 play something");
    }
    cairo_restore(cr);

    char t[160];
    if (u->fs > 1.0f)
        snprintf(t, sizeof t, "peak %6.1f dB   rms %6.1f dB   window %.1f ms",
                 20.0 * log10((double)u->peak + 1e-9),
                 20.0 * log10((double)u->rms + 1e-9),
                 1000.0 * SCOPE_N * (u->dec > 0 ? u->dec : 1) / u->fs);
    else snprintf(t, sizeof t, "waiting for the plugin");
    cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 11);
    cairo_set_source_rgb(cr, u->peak >= 1.0f ? 0.98 : 0.46,
                             u->peak >= 1.0f ? 0.32 : 0.62, 0.42);
    cairo_text_extents_t te; cairo_text_extents(cr, t, &te);
    const double tx = SC_X + SC_W - 12 - te.width - te.x_bearing;
    /* the trace runs the full width, so the readout needs its own ground */
    cairo_save(cr);
    cairo_set_source_rgba(cr, 0.02, 0.04, 0.03, 0.78);
    rrect(cr, tx - 8, SC_Y + 4, te.width + 18, 20, 4);
    cairo_fill(cr);
    cairo_restore(cr);
    cairo_move_to(cr, tx, SC_Y + 18);
    cairo_show_text(cr, t);
}

static void draw(UI* u)
{
    cairo_t* cr = cairo_create(u->pixs ? u->pixs : u->surf);
    const int WIN_H = u->show_comp ? WIN_H_FULL : WIN_H_COMPACT;
    tolex(cr, WIN_H);

    green_panel(cr, GP_X, GP_Y, GP_W, GP_H);
    for (int i = 0; i < NCTLS; i++)
        if (CTLS[i].panel == PANEL_GREEN) draw_field(cr, u, i);
    jewel(cr, GP_X + GP_W - 26, TOG_Y + 10, u->vals[8] > 0.5f);

    /* etched maker line, the way an amp panel carries its name */
    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 11);
    const char* etch = "O N T H E R O A D   \xe2\x80\x94   N O D A L   D K";
    cairo_text_extents_t ee; cairo_text_extents(cr, etch, &ee);
    const double ex = GP_X + (GP_W - ee.width) / 2, ey = GP_Y + GP_H - 14;
    cairo_set_source_rgba(cr, 0.86, 0.89, 0.84, 0.80);
    cairo_move_to(cr, ex - ee.x_bearing, ey); cairo_show_text(cr, etch);
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 0.86, 0.89, 0.84, 0.35);
    cairo_move_to(cr, GP_X + 40, ey - 4);  cairo_line_to(cr, ex - 14, ey - 4);
    cairo_move_to(cr, ex + ee.width + 14, ey - 4);
    cairo_line_to(cr, GP_X + GP_W - 40, ey - 4);
    cairo_stroke(cr);

    badge(cr, GP_X, 176, 260, 68);

    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 10);
    cairo_set_source_rgb(cr, 0.29, 0.28, 0.24);
    cairo_move_to(cr, MODE_X0, MODE_Y - 12);
    cairo_show_text(cr, "VOICING");

    const int act = active_voicing(u);
    for (int k = 0; k < 4; k++) {
        const double x = MODE_X0 + k * (MODE_W + 8);
        const int sel = (act == k), hov = (u->mode_hover == k);
        chrome(cr, x, MODE_Y, MODE_W, 28, 5);
        if (sel) {
            cairo_pattern_t* g = cairo_pattern_create_linear(x, MODE_Y, x, MODE_Y + 28);
            cairo_pattern_add_color_stop_rgb(g, 0.0, 0.075, 0.290, 0.205);
            cairo_pattern_add_color_stop_rgb(g, 1.0, 0.032, 0.150, 0.108);
            rrect(cr, x + 2, MODE_Y + 2, MODE_W - 4, 24, 3);
            cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
        } else {
            cairo_set_source_rgba(cr, 0.10, 0.10, 0.10, hov ? 0.32 : 0.50);
            rrect(cr, x + 2, MODE_Y + 2, MODE_W - 4, 24, 3); cairo_fill(cr);
        }
        cairo_set_font_size(cr, 10);
        cairo_text_extents_t te; cairo_text_extents(cr, VOICINGS[k].name, &te);
        cairo_set_source_rgb(cr, sel ? 0.96 : 0.80, sel ? 0.95 : 0.80, sel ? 0.88 : 0.78);
        cairo_move_to(cr, x + (MODE_W - te.width) / 2 - te.x_bearing, MODE_Y + 18);
        cairo_show_text(cr, VOICINGS[k].name);
    }

    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_ITALIC, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 10);
    cairo_set_source_rgba(cr, 0.30, 0.29, 0.25, 0.85);
    cairo_move_to(cr, MODE_X0, MODE_Y + 44);
    cairo_show_text(cr, act >= 0 ? VOICINGS[act].blurb
                                 : "CUSTOM \xe2\x80\x94 components edited by hand");

    /* fold-out tab for the component plate */
    {
        const int hv = u->tab_hover;
        chrome(cr, TAB_X, TAB_Y, TAB_W, TAB_H, 4);
        cairo_set_source_rgba(cr, 0.10, 0.10, 0.10, hv ? 0.34 : 0.52);
        rrect(cr, TAB_X + 2, TAB_Y + 2, TAB_W - 4, TAB_H - 4, 3); cairo_fill(cr);
        cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 9.5);
        const char* cap = "COMPONENTS";
        cairo_text_extents_t te; cairo_text_extents(cr, cap, &te);
        const double tx = TAB_X + (TAB_W - te.width - 14) / 2 - te.x_bearing;
        cairo_set_source_rgb(cr, 0.86, 0.86, 0.83);
        cairo_move_to(cr, tx, TAB_Y + 15);
        cairo_show_text(cr, cap);
        /* drawn, not a glyph: the triangle characters are not in every font */
        const double ax = tx + te.width + 9, ay = TAB_Y + TAB_H / 2.0;
        if (u->show_comp) {
            cairo_move_to(cr, ax - 4, ay + 2); cairo_line_to(cr, ax + 4, ay + 2);
            cairo_line_to(cr, ax, ay - 3);
        } else {
            cairo_move_to(cr, ax - 4, ay - 2); cairo_line_to(cr, ax + 4, ay - 2);
            cairo_line_to(cr, ax, ay + 3);
        }
        cairo_close_path(cr); cairo_fill(cr);
    }

    if (u->show_comp) {
        cairo_set_source_rgba(cr, 0, 0, 0, 0.30);
        rrect(cr, CP_X + 2, CP_Y + 3, CP_W, CP_H, 6); cairo_fill(cr);
        cairo_pattern_t* pg = cairo_pattern_create_linear(0, CP_Y, 0, CP_Y + CP_H);
        cairo_pattern_add_color_stop_rgb(pg, 0.0, 0.140, 0.145, 0.150);
        cairo_pattern_add_color_stop_rgb(pg, 1.0, 0.088, 0.092, 0.096);
        rrect(cr, CP_X, CP_Y, CP_W, CP_H, 6);
        cairo_set_source(cr, pg); cairo_fill(cr); cairo_pattern_destroy(pg);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.08);
        cairo_set_line_width(cr, 1.0);
        rrect(cr, CP_X + 0.5, CP_Y + 0.5, CP_W - 1, CP_H - 1, 6); cairo_stroke(cr);

        cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 9.5);
        for (int c = 0; c < 4; c++) {
            cairo_set_source_rgb(cr, 0.50, 0.58, 0.52);
            cairo_move_to(cr, CX(c), CP_Y + 18); cairo_show_text(cr, COL_TITLE[c]);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.10);
            cairo_rectangle(cr, CX(c), CP_Y + 24, COL_W - 26, 1); cairo_fill(cr);
        }
        for (int i = 0; i < NCTLS; i++)
            if (CTLS[i].panel == PANEL_PLATE) draw_field(cr, u, i);
    }

    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 9.5);
    cairo_set_source_rgba(cr, 0.32, 0.31, 0.27, 0.9);
    const int fy = (u->show_comp ? WIN_H_FULL : WIN_H_COMPACT) - 14;
    cairo_move_to(cr, GP_X + 22, fy);
    cairo_show_text(cr, "drag a knob  \xe2\x80\xa2  double-click to type a value  "
                        "\xe2\x80\xa2  Shift drags fine  \xe2\x80\xa2  wheel steps  "
                        "\xe2\x80\xa2  right-click resets");
    {
        const char* stamp = "build " __DATE__ " " __TIME__;
        cairo_set_font_size(cr, 9);
        cairo_set_source_rgba(cr, 0.35, 0.34, 0.30, 0.75);
        cairo_text_extents_t be; cairo_text_extents(cr, stamp, &be);
        cairo_move_to(cr, WIN_W - GP_X - 22 - be.width - be.x_bearing, fy);
        cairo_show_text(cr, stamp);
    }

    cairo_destroy(cr);

    /* One blit puts the finished frame up; drawing straight to the window
       shows it being assembled, which is what flickers. */
    if (u->pixs) {
        cairo_surface_flush(u->pixs);
        cairo_t* wc = cairo_create(u->surf);
        cairo_set_source_surface(wc, u->pixs, 0, 0);
        cairo_set_operator(wc, CAIRO_OPERATOR_SOURCE);
        cairo_paint(wc); cairo_destroy(wc);
    }
    cairo_surface_flush(u->surf);
}

static void make_backbuf(UI* u, int w, int h)
{
    if (u->pixs && u->bw == w && u->bh == h) return;
    if (u->pixs) { cairo_surface_destroy(u->pixs); u->pixs = NULL; }
    if (u->pix)  { XFreePixmap(u->dpy, u->pix); u->pix = 0; }
    u->pix = XCreatePixmap(u->dpy, u->win, (unsigned)w, (unsigned)h, (unsigned)u->depth);
    if (!u->pix) return;
    u->pixs = cairo_xlib_surface_create(u->dpy, u->pix, u->vis, w, h);
    if (cairo_surface_status(u->pixs) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(u->pixs); u->pixs = NULL;
        XFreePixmap(u->dpy, u->pix); u->pix = 0; return;
    }
    u->bw = w; u->bh = h;
}

/* ------------------------------------------------------------------ */

/* Folding the plate changes the window height. Ask the host to resize and
   resize our own window too: a host that ignores the request would otherwise
   leave the plate drawn outside the visible area. */
static void toggle_components(UI* u)
{
    u->show_comp = !u->show_comp;
    const int h = u->show_comp ? WIN_H_FULL : WIN_H_COMPACT;
    if (u->resize) u->resize->ui_resize(u->resize->handle, WIN_W, h);
    XResizeWindow(u->dpy, u->win, WIN_W, (unsigned)h);
    cairo_xlib_surface_set_size(u->surf, WIN_W, h);
    make_backbuf(u, WIN_W, h);
    u->edit = -1;
    u->dirty = 1;
}

static void take_focus(UI* u)
{
    XWindowAttributes wa;
    if (XGetWindowAttributes(u->dpy, u->win, &wa) && wa.map_state == IsViewable)
        XSetInputFocus(u->dpy, u->win, RevertToParent, CurrentTime);
}

static LV2UI_Handle instantiate(
    const LV2UI_Descriptor* d, const char* plugin_uri, const char* bundle,
    LV2UI_Write_Function wf, LV2UI_Controller ctl, LV2UI_Widget* widget,
    const LV2_Feature* const* features)
{
    (void)d; (void)plugin_uri; (void)bundle;
    UI* u = (UI*)calloc(1, sizeof(UI));
    if (!u) return NULL;
    u->write = wf; u->controller = ctl;
    u->hover = -1; u->sel = -1; u->edit = -1; u->mode_hover = -1;
    u->drag = -1; u->last_click_i = -1;

    Window parent = 0; LV2UI_Resize* rz = NULL;
    for (int i = 0; features && features[i]; i++) {
        if (!strcmp(features[i]->URI, LV2_UI__parent))
            parent = (Window)(uintptr_t)features[i]->data;
        else if (!strcmp(features[i]->URI, LV2_URID__map))
            u->map = (LV2_URID_Map*)features[i]->data;
        else if (!strcmp(features[i]->URI, LV2_UI__resize))
            rz = (LV2UI_Resize*)features[i]->data;
    }
    if (!u->map) { free(u); return NULL; }
    LV2_URID_Map* m = u->map;
    u->uris.frame  = m->map(m->handle, OTR_URI "#scopeFrame");
    u->uris.data   = m->map(m->handle, OTR_URI "#scopeData");
    u->uris.peak   = m->map(m->handle, OTR_URI "#scopePeak");
    u->uris.rms    = m->map(m->handle, OTR_URI "#scopeRms");
    u->uris.fs     = m->map(m->handle, OTR_URI "#scopeFs");
    u->uris.dec    = m->map(m->handle, OTR_URI "#scopeDec");
    u->uris.Float  = m->map(m->handle, LV2_ATOM__Float);
    u->uris.Int    = m->map(m->handle, LV2_ATOM__Int);
    u->uris.Vector = m->map(m->handle, LV2_ATOM__Vector);
    u->uris.Object = m->map(m->handle, LV2_ATOM__Object);
    u->uris.eventTransfer = m->map(m->handle, LV2_ATOM__eventTransfer);

    XSetErrorHandler(x_error);
    u->dpy = XOpenDisplay(NULL);
    if (!u->dpy) { free(u); return NULL; }
    const int scr = DefaultScreen(u->dpy);
    if (!parent) parent = RootWindow(u->dpy, scr);
    u->win = XCreateSimpleWindow(u->dpy, parent, 0, 0, WIN_W, WIN_H_COMPACT, 0,
                                 BlackPixel(u->dpy, scr), BlackPixel(u->dpy, scr));
    XSelectInput(u->dpy, u->win,
                 ExposureMask | ButtonPressMask | ButtonReleaseMask |
                 PointerMotionMask | LeaveWindowMask | StructureNotifyMask |
                 KeyPressMask | FocusChangeMask);
    XMapWindow(u->dpy, u->win);
    XFlush(u->dpy);
    XSetWindowBackgroundPixmap(u->dpy, u->win, None);

    /* the window inherits the parent's visual, which need not be the screen
       default -- a 32-bit ARGB host parent would mismatch on every blit */
    XWindowAttributes wa;
    if (XGetWindowAttributes(u->dpy, u->win, &wa) && wa.visual) {
        u->vis = wa.visual; u->depth = wa.depth;
    } else { u->vis = DefaultVisual(u->dpy, scr); u->depth = DefaultDepth(u->dpy, scr); }

    u->surf = cairo_xlib_surface_create(u->dpy, u->win, u->vis, WIN_W, WIN_H_COMPACT);
    make_backbuf(u, WIN_W, WIN_H_COMPACT);

    for (int i = 0; i < NCTLS; i++) {
        const Ctl* c = &CTLS[i];
        if (c->port >= 0) u->vals[c->port] = c->def;
        else              u->uivals[-c->port - 1] = c->def;
    }
    u->resize = rz;
    if (rz) rz->ui_resize(rz->handle, WIN_W, WIN_H_COMPACT);
    *widget = (LV2UI_Widget)(uintptr_t)u->win;
    u->dirty = 1;
    return u;
}

static void cleanup(LV2UI_Handle h)
{
    UI* u = (UI*)h;
    if (!u) return;
    if (u->pixs) cairo_surface_destroy(u->pixs);
    if (u->pix)  XFreePixmap(u->dpy, u->pix);
    if (u->surf) cairo_surface_destroy(u->surf);
    if (u->dpy)  XCloseDisplay(u->dpy);
    free(u);
}

static void on_scope_frame(UI* u, const LV2_Atom_Object* o)
{
    if (u->uivals[1] > 0.5f) return;                    /* held */
    const LV2_Atom *pk=NULL,*rm=NULL,*fs=NULL,*dc=NULL,*dv=NULL;
    lv2_atom_object_get(o, u->uris.peak,&pk, u->uris.rms,&rm, u->uris.fs,&fs,
                        u->uris.dec,&dc, u->uris.data,&dv, 0);
    if (pk && pk->type == u->uris.Float) u->peak = ((const LV2_Atom_Float*)pk)->body;
    if (rm && rm->type == u->uris.Float) u->rms  = ((const LV2_Atom_Float*)rm)->body;
    if (fs && fs->type == u->uris.Float) u->fs   = ((const LV2_Atom_Float*)fs)->body;
    if (dc && dc->type == u->uris.Int)   u->dec  = ((const LV2_Atom_Int*)dc)->body;
    if (!dv || dv->type != u->uris.Vector) return;
    const LV2_Atom_Vector* v = (const LV2_Atom_Vector*)dv;
    if (v->body.child_type != u->uris.Float || v->body.child_size != sizeof(float)) return;
    if ((v->atom.size - sizeof(LV2_Atom_Vector_Body)) / sizeof(float) < SCOPE_N) return;
    memcpy(u->trace, (const float*)(v + 1), SCOPE_N * sizeof(float));
    u->have_trace = 1; u->dirty = 1;
}

static void port_event(LV2UI_Handle h, uint32_t port, uint32_t size,
                       uint32_t format, const void* buffer)
{
    UI* u = (UI*)h;
    if (format == u->uris.eventTransfer) {
        const LV2_Atom* a = (const LV2_Atom*)buffer;
        if (a->type == u->uris.Object) {
            const LV2_Atom_Object* o = (const LV2_Atom_Object*)a;
            if (o->body.otype == u->uris.frame) on_scope_frame(u, o);
        }
        return;
    }
    if (format != 0 || size != sizeof(float) || port >= N_PORTS) return;
    const float v = *(const float*)buffer;
    if (u->vals[port] == v) return;
    u->vals[port] = v;
    if (u->edit >= 0 && CTLS[u->edit].port == (int)port) return;
    u->dirty = 1;
}

static void on_press(UI* u, XButtonEvent* be)
{
    int part = HIT_NONE;
    const int i = hit(u, be->x, be->y, &part);
    /* Without this the window keeps edit state but never receives another
       keystroke once the host has taken focus away, which looks like a hang. */
    take_focus(u);

    if (i < 0) {
        if (be->button == 1 && tab_hit(be->x, be->y)) {
            edit_commit(u); toggle_components(u); return;
        }
        const int mk = mode_hit(be->x, be->y);
        if (mk >= 0 && be->button == 1) { edit_commit(u); apply_voicing(u, mk); return; }
        if (u->edit >= 0) edit_commit(u);
        return;
    }
    const Ctl* c = &CTLS[i];

    if (be->button == 4 || be->button == 5) {
        if (!IS_NUM(c->kind)) return;
        step_by(u, i, be->button == 4 ? 1 : -1, (be->state & ShiftMask) != 0);
        u->sel = i; return;
    }
    if (be->button == 3) {
        if (u->edit >= 0) edit_commit(u);
        setv(u, c, c->def); u->sel = i; return;
    }
    if (be->button != 1) return;

    if (c->kind == K_KNOB) {
        const int dbl = (u->last_click_i == i && be->time > u->last_click_t &&
                         be->time - u->last_click_t < 400);
        u->last_click_i = i; u->last_click_t = be->time;
        u->sel = i;
        if (dbl) { edit_start(u, i); return; }
        if (u->edit >= 0) edit_commit(u);
        u->drag = i; u->drag_v0 = getv(u, c); u->drag_y = be->y;
        u->drag_moved = 0;
        u->dirty = 1;
        return;
    }

    if (c->kind == K_TOGGLE) {
        if (u->edit >= 0) edit_commit(u);
        setv(u, c, getv(u, c) > 0.5f ? 0.0f : 1.0f); u->sel = i; return;
    }
    if (part == HIT_MINUS || part == HIT_PLUS) {
        if (u->edit >= 0 && u->edit != i) edit_commit(u);
        step_by(u, i, part == HIT_PLUS ? 1 : -1, (be->state & ShiftMask) != 0);
        u->sel = i; return;
    }
    if (u->edit >= 0 && u->edit != i) edit_commit(u);
    edit_start(u, i);
}

static int ui_idle(LV2UI_Handle h)
{
    UI* u = (UI*)h;
    if (!u || !u->dpy) return 0;
    while (XPending(u->dpy)) {
        XEvent e; XNextEvent(u->dpy, &e);
        switch (e.type) {
        case Expose: u->dirty = 1; break;
        case ConfigureNotify:
            cairo_xlib_surface_set_size(u->surf, e.xconfigure.width, e.xconfigure.height);
            make_backbuf(u, e.xconfigure.width, e.xconfigure.height);
            u->dirty = 1; break;
        case ButtonPress: on_press(u, &e.xbutton); break;
        case ButtonRelease:
            if (u->drag >= 0) {
                /* A drag is not half of a double-click. Without this, letting
                   go of a knob and grabbing it again inside the double-click
                   window opens the text editor instead of dragging. */
                if (u->drag_moved) u->last_click_i = -1;
                u->drag = -1; u->dirty = 1;
            }
            break;
        case MotionNotify: {
            if (u->drag >= 0) {
                const Ctl* c = &CTLS[u->drag];
                if (abs(e.xmotion.y - u->drag_y) > 2) u->drag_moved = 1;
                /* full travel over 200 px, finer with Shift held */
                const double span = (c->hi - c->lo)
                                  * ((e.xmotion.state & ShiftMask) ? 0.2 : 1.0);
                setv(u, c, u->drag_v0 + (float)((u->drag_y - e.xmotion.y) * span / 200.0));
                break;
            }
            int part = HIT_NONE;
            const int hv = hit(u, e.xmotion.x, e.xmotion.y, &part);
            const int mk = mode_hit(e.xmotion.x, e.xmotion.y);
            const int tb = tab_hit(e.xmotion.x, e.xmotion.y);
            if (hv != u->hover || part != u->hover_part || mk != u->mode_hover
                || tb != u->tab_hover) {
                u->hover = hv; u->hover_part = part; u->mode_hover = mk;
                u->tab_hover = tb; u->dirty = 1;
            }
            break;
        }
        case LeaveNotify:
            if (u->hover != -1 || u->mode_hover != -1 || u->tab_hover) {
                u->hover = -1; u->mode_hover = -1; u->tab_hover = 0; u->dirty = 1;
            }
            break;
        case FocusOut:
            /* close the editor rather than leaving a field lit that cannot
               receive the keystrokes to finish it */
            if (u->edit >= 0) { u->edit = -1; u->dirty = 1; }
            break;
        case KeyPress: edit_key(u, &e.xkey); break;
        default: break;
        }
    }
    if (u->dirty) { draw(u); u->dirty = 0; XFlush(u->dpy); }
    return 0;
}

static const LV2UI_Idle_Interface idle_iface = { ui_idle };
static const void* ui_extension_data(const char* uri)
{ return !strcmp(uri, LV2_UI__idleInterface) ? &idle_iface : NULL; }

static const LV2UI_Descriptor ui_descriptor = {
    OTR_UI_URI, instantiate, cleanup, port_event, ui_extension_data
};

LV2_SYMBOL_EXPORT
const LV2UI_Descriptor* lv2ui_descriptor(uint32_t index)
{ return index == 0 ? &ui_descriptor : NULL; }
