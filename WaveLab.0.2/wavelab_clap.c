/* Wave Lab 0.2 as a CLAP.
 *
 * This exists so clap-wrapper can project one plugin into VST3, AUv2 and AUv3.
 * The DSP is not touched and not duplicated.
 *
 * HOW IT REUSES THE DSP, AND WHY THAT IS NOT A HACK.
 *
 * wavelab.c already exposes exactly the interface a wrapper wants -- create,
 * point at a parameter, run a block, destroy -- and it exposes it as a plain C
 * vtable, which is all an LV2_Descriptor is. So this file asks that vtable for
 * the DSP and drives it directly. No LV2 host is involved, no LV2 runtime, and
 * the audio path is bit-identical to the shipping Linux plugin BY CONSTRUCTION
 * rather than by careful reimplementation.
 *
 * That matters more than tidiness. The alternative -- lifting the DSP into a
 * new core header and rewriting both wrappers on top of it -- is the right
 * stage 2, but it edits 1394 lines of working, measured audio code to gain
 * nothing a user can hear, and this project has a standing rule that the
 * master voice does not move without a null test. Doing it this way means
 * stage 1 cannot change the sound at all.
 *
 * The one cost is that the CLAP build still compiles the LV2 headers. They are
 * header-only, so this is a build-time include path, not a runtime dependency.
 *
 * PARAMETER IDS come from clap_params.inc, generated from the TTL. They are
 * hashes of the port symbol and they are permanent -- read the header of
 * mkclap_params.py before touching any of it.
 *
 * BUILD
 *   cc -O3 -fPIC -Wall -Wextra -mavx2 -mfma -I<clap>/include -I<lv2> \
 *      -shared wavelab_clap.c wavelab.c -o WaveLab_v2.clap -lm
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>        /* strcasecmp(), for typed enum labels */
#include <sys/stat.h>       /* macOS bundle-layout probe in otr_entry_init() */
#include <dlfcn.h>          /* dladdr(), to find our own bundle in the standalone */

#include <clap/clap.h>
#include <lv2/core/lv2.h>

#include "otr_view.h"

#include "ports.inc"
#include "clap_params.inc"

#define OTR_CLAP_ID "org.saldev.wavelab.v1"

/* Defined further down with the rest of the GUI, but needed by process() and
   by destroy(), which both come first. */
typedef struct Otr Otr;
static void gui_drain_to_host(Otr* o, const clap_output_events_t* out);

/* The plugin's own directory, captured in the entry point below because that
   is the only place CLAP offers it, and needed up here because the GUI loads
   its skin from it. */
static char s_bundle[1024];
static void gui_destroy(const clap_plugin_t* p);

/* wavelab.c's own entry point. Its instantiate/run/etc. are static, reached
   only through this table -- which is precisely the abstraction wanted here. */
const LV2_Descriptor* lv2_descriptor(uint32_t index);

/* ---- instance ------------------------------------------------------- */

struct Otr {
    clap_plugin_t         plugin;
    const clap_host_t*    host;

    const LV2_Descriptor* dsp;
    LV2_Handle            h;
    double                fs;
    int                   active;

    /* One float per LV2 port. The DSP holds pointers INTO this array, so a
       parameter change is a single store and needs no plumbing per block. */
    float                 ctl[N_PORTDEFS];

    /* ---- GUI ---------------------------------------------------------
     * The view is created and destroyed on the main thread and never touched
     * from audio. Values travel between the two as plain floats in ctl[]. */
    OtrView*              view;
    int                   view_shown;
    clap_id               timer;
    float                 seen[N_PORTDEFS];   /* last value pushed to the UI */

    /* User gestures, main thread -> audio thread. A single-producer,
       single-consumer ring: the GUI writes, process()/flush drains into the
       host's event queue so automation and undo see the move. Power of two so
       the wrap is a mask, and oversized on purpose -- dropping a knob movement
       because a buffer filled would be a bug the user reports as "it stuck". */
    struct { uint32_t port; float v; } q[256];
    unsigned              q_w, q_r;

    /* Zoom restored from a saved session, 0 when there is none. Kept here
       rather than in the view because state is loaded long before any window
       exists, and it has to survive until set_parent can apply it. */
    float                 zoom_saved;
};

/* PORTS[] rows of the two ports process() handles specially, found by
   symbol so a reordered ports.inc cannot silently break them. -1 = absent. */
static int s_ix_out_r = -1, s_ix_width = -1;
static int port_row(const char* sym)
{
    for (int i = 0; i < N_PORTDEFS; i++)
        if (!strcmp(PORTS[i].sym, sym)) return i;
    return -1;
}

static const OtrParam* param_by_id(clap_id id)
{
    for (int i = 0; i < OTR_NPARAMS; i++)
        if (OTR_PARAMS[i].id == (uint32_t)id) return &OTR_PARAMS[i];
    return NULL;
}

/* ---- clap.params ---------------------------------------------------- */

static uint32_t pr_count(const clap_plugin_t* p)
{
    (void)p;
    return (uint32_t)OTR_NPARAMS;
}

static bool pr_get_info(const clap_plugin_t* p, uint32_t idx,
                        clap_param_info_t* out)
{
    (void)p;
    if (idx >= (uint32_t)OTR_NPARAMS) return false;
    const OtrParam* q = &OTR_PARAMS[idx];
    memset(out, 0, sizeof *out);
    out->id            = q->id;
    out->flags         = q->flags;
    out->cookie        = (void*)q;      /* saves a lookup in the event path */
    out->min_value     = q->min;
    out->max_value     = q->max;
    out->default_value = q->def;
    snprintf(out->name,   sizeof out->name,   "%s", q->name);
    snprintf(out->module, sizeof out->module, "%s", q->module);
    return true;
}

static bool pr_get_value(const clap_plugin_t* p, clap_id id, double* out)
{
    Otr* o = p->plugin_data;
    const OtrParam* q = param_by_id(id);
    if (!q) return false;
    /* Readouts are written by the audio thread and read here on the main
       thread. A 32-bit aligned float cannot tear on any target this ships to,
       and a meter that is one block stale is not a correctness problem. If
       this ever grows into something a host AUTOMATES, it needs a real
       lock-free hand-off rather than this note. */
    *out = (double)o->ctl[q->port];
    return true;
}

static bool pr_value_to_text(const clap_plugin_t* p, clap_id id, double v,
                             char* buf, uint32_t size)
{
    (void)p;
    const OtrParam* q = param_by_id(id);
    if (!q) return false;
    const long i = lround(v);
    if (q->labels && i >= 0 && i < q->nlabels)
        snprintf(buf, size, "%s", q->labels[i]);
    else if (q->flags & CLAP_PARAM_IS_STEPPED)
        snprintf(buf, size, "%ld%s%s", i, *q->unit ? " " : "", q->unit);
    else
        /* Three decimals is more than any of these need and it makes the
           readout hard to scan. Give the small ranges (0..1 pots) the
           resolution, the large ones (kohm, turns, volts) legibility. */
        snprintf(buf, size, "%.*f%s%s", (q->max - q->min) <= 5.0 ? 3 : 1,
                 v, *q->unit ? " " : "", q->unit);
    return true;
}

static bool pr_text_to_value(const clap_plugin_t* p, clap_id id,
                             const char* text, double* out)
{
    const OtrParam* q = param_by_id(id);
    if (!q) return false;
    (void)p;

    /* An enum round-trips through its own label: the host hands back whatever
       value_to_text printed, and "Ribbon" is not a number. Match before the
       numeric parse, case-insensitively, so typing is forgiving. */
    while (*text == ' ') text++;
    for (int i = 0; i < q->nlabels; i++)
        if (!strcasecmp(text, q->labels[i])) { *out = i; return true; }

    char* end = NULL;
    const double v = strtod(text, &end);
    if (end == text) return false;      /* not a number and not a label */
    /* strtod stops at the unit suffix, so "100 k" and "12 dB" both parse. */
    *out = v;
    return true;
}

static void apply_param(Otr* o, clap_id id, double v, const void* cookie)
{
    const OtrParam* q = cookie ? (const OtrParam*)cookie : param_by_id(id);
    if (!q) return;
    if (q->flags & CLAP_PARAM_IS_READONLY) return;   /* the DSP owns these */
    if (v < q->min) v = q->min;
    if (v > q->max) v = q->max;
    o->ctl[q->port] = (float)v;
}

static void pr_flush(const clap_plugin_t* p, const clap_input_events_t* in,
                     const clap_output_events_t* out)
{
    Otr* o = p->plugin_data;
    gui_drain_to_host(o, out);
    const uint32_t n = in->size(in);
    for (uint32_t i = 0; i < n; i++) {
        const clap_event_header_t* h = in->get(in, i);
        if (h->space_id == CLAP_CORE_EVENT_SPACE_ID &&
            h->type == CLAP_EVENT_PARAM_VALUE) {
            const clap_event_param_value_t* e =
                (const clap_event_param_value_t*)h;
            apply_param(o, e->param_id, e->value, e->cookie);
        }
    }
}

static const clap_plugin_params_t s_params = {
    .count         = pr_count,
    .get_info      = pr_get_info,
    .get_value     = pr_get_value,
    .value_to_text = pr_value_to_text,
    .text_to_value = pr_text_to_value,
    .flush         = pr_flush,
};

/* ---- clap.audio-ports ----------------------------------------------- */

static uint32_t ap_count(const clap_plugin_t* p, bool is_input)
{
    (void)p; (void)is_input;
    return 1;
}

static bool ap_get(const clap_plugin_t* p, uint32_t index, bool is_input,
                   clap_audio_port_info_t* info)
{
    (void)p;
    if (index != 0) return false;
    memset(info, 0, sizeof *info);
    info->id            = is_input ? 0 : 1;
    /* Mono in, stereo out: the amp is one circuit and stays mono until the
       microphones, which are where the stereo appears (out = mic mix L,
       out_r = mic mix R; see Mic Width). Until 2026-12-03 this said 1 out,
       and every DAW format got the LEFT channel alone -- at the default
       width not the fitted mono blend the cabinets were voiced with. */
    info->channel_count = is_input ? 1 : 2;
    info->flags         = CLAP_AUDIO_PORT_IS_MAIN;
    info->port_type     = is_input ? CLAP_PORT_MONO : CLAP_PORT_STEREO;
    info->in_place_pair = CLAP_INVALID_ID;
    snprintf(info->name, sizeof info->name, "%s", is_input ? "In" : "Out");
    return true;
}

static const clap_plugin_audio_ports_t s_audio_ports = {
    .count = ap_count,
    .get   = ap_get,
};

/* ---- clap.state ------------------------------------------------------ */

/* id/value pairs, not an array of floats in port order. A future version that
   adds or removes a port must still open today's sessions, and only the id
   survives that -- which is the same reason the ids are hashes in the first
   place. Unknown ids on load are skipped, not fatal. */
#define OTR_STATE_MAGIC 0x4F545231u      /* "OTR1" */

static bool st_save(const clap_plugin_t* p, const clap_ostream_t* os)
{
    Otr* o = p->plugin_data;
    uint32_t hdr[3] = { OTR_STATE_MAGIC, 1u, 0u };
    uint32_t n = 0;
    for (int i = 0; i < OTR_NPARAMS; i++)
        if (!(OTR_PARAMS[i].flags & CLAP_PARAM_IS_READONLY)) n++;
    hdr[2] = n;
    if (os->write(os, hdr, sizeof hdr) != (int64_t)sizeof hdr) return false;
    for (int i = 0; i < OTR_NPARAMS; i++) {
        const OtrParam* q = &OTR_PARAMS[i];
        if (q->flags & CLAP_PARAM_IS_READONLY) continue;
        struct { uint32_t id; float v; } rec = { q->id, o->ctl[q->port] };
        if (os->write(os, &rec, sizeof rec) != (int64_t)sizeof rec) return false;
    }

    /* The panel zoom, appended AFTER the count the header declares, so it is
       invisible to anything that reads only what it was promised. That keeps
       the format compatible both ways -- an older build stops at the last
       parameter and never sees this, and this build treats its absence as
       "no preference" and auto-fits. Cheaper and safer than a version bump,
       which would have made every existing session unreadable. */
    const float z = o->view ? (float)otr_view_get_zoom(o->view) : o->zoom_saved;
    if (z > 0.0f) os->write(os, &z, sizeof z);
    return true;
}

static bool st_load(const clap_plugin_t* p, const clap_istream_t* is)
{
    Otr* o = p->plugin_data;
    uint32_t hdr[3];
    if (is->read(is, hdr, sizeof hdr) != (int64_t)sizeof hdr) return false;
    if (hdr[0] != OTR_STATE_MAGIC || hdr[1] != 1u) return false;
    for (uint32_t i = 0; i < hdr[2]; i++) {
        struct { uint32_t id; float v; } rec;
        if (is->read(is, &rec, sizeof rec) != (int64_t)sizeof rec) return false;
        apply_param(o, rec.id, (double)rec.v, NULL);   /* unknown ids ignored */
    }

    /* Optional trailing zoom. Absent in every state written before this
       existed, so a short read here is the normal case and must not fail the
       load -- it just means "no preference, auto-fit". */
    float z = 0.0f;
    if (is->read(is, &z, sizeof z) == (int64_t)sizeof z && z > 0.0f)
        o->zoom_saved = z;
    return true;
}

static const clap_plugin_state_t s_state = { .save = st_save, .load = st_load };


/* ---- clap.gui --------------------------------------------------------
 *
 * Implemented once, here, and it lands in every format: clap-wrapper turns
 * this same extension into VST3's IPlugView (detail/vst3/plugview.cpp) and
 * into the AU's AUCocoaUIBase (detail/auv2/wrappedview.asinclude.mm). What is
 * platform-specific lives behind otr_view.h and nothing here needs an #ifdef.
 */

/* UI -> host. Called on the main thread by the view when the user moves a
   control. The value is applied immediately so the sound follows the knob,
   and queued so the host also learns about it -- without the queue the move
   would be inaudible to automation, undo and project save. */
static void gui_param_from_user(void* ud, uint32_t port, float value)
{
    Otr* o = (Otr*)ud;
    if (port >= (uint32_t)N_PORTDEFS) return;
    o->ctl[port] = value;
    o->seen[port] = value;          /* do not echo it straight back at the UI */

    const unsigned w = o->q_w;
    if ((unsigned)(w - o->q_r) < (sizeof o->q / sizeof o->q[0])) {
        o->q[w % (sizeof o->q / sizeof o->q[0])].port = port;
        o->q[w % (sizeof o->q / sizeof o->q[0])].v    = value;
        __atomic_store_n(&o->q_w, w + 1, __ATOMIC_RELEASE);
    }
    if (o->host) {
        const clap_host_params_t* hp =
            o->host->get_extension(o->host, CLAP_EXT_PARAMS);
        if (hp && hp->request_flush) hp->request_flush(o->host);
    }
}

/* Drains that queue into the host's event stream. Called from process() and
   from params.flush(), which are the only two places CLAP allows it. */
static void gui_drain_to_host(Otr* o, const clap_output_events_t* out)
{
    if (!out) return;
    const unsigned w = __atomic_load_n(&o->q_w, __ATOMIC_ACQUIRE);
    const unsigned cap = (unsigned)(sizeof o->q / sizeof o->q[0]);
    while (o->q_r != w) {
        const unsigned i = o->q_r % cap;
        const OtrParam* q = NULL;
        for (int k = 0; k < OTR_NPARAMS; k++)
            if (OTR_PARAMS[k].port == (int)o->q[i].port) { q = &OTR_PARAMS[k]; break; }
        if (q) {
            clap_event_param_value_t e;
            memset(&e, 0, sizeof e);
            e.header.size     = sizeof e;
            e.header.time     = 0;
            e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            e.header.type     = CLAP_EVENT_PARAM_VALUE;
            e.param_id   = q->id;
            e.note_id    = -1;
            e.port_index = -1;
            e.channel    = -1;
            e.key        = -1;
            e.value      = (double)o->q[i].v;
            out->try_push(out, &e.header);
        }
        o->q_r++;
    }
}

/* The redraw tick. CLAP has no idle callback, so the host timer extension is
   the supported way to get one; 30 ms is the cap the GUI's own meter path
   already enforces, so asking for less would only be thrown away. */
#define OTR_GUI_TIMER_MS 30

/* One tick of the panel, whoever is driving the clock. */
static void gui_tick(Otr* o)
{
    if (!o->view) return;

    /* Host -> UI by polling rather than by pushing from the audio thread.
       Parameter events arrive in process(), and calling into a GUI from there
       would be a thread-safety bug; the readouts change every block anyway, so
       something has to sweep them. Only what actually moved is sent. */
    for (int i = 0; i < N_PORTDEFS; i++) {
        if (PORTS[i].type != 'C') continue;
        if (o->ctl[i] != o->seen[i]) {
            o->seen[i] = o->ctl[i];
            otr_view_set_value(o->view, (uint32_t)PORTS[i].idx, o->ctl[i]);
        }
    }
    otr_view_idle(o->view);
}

static void gui_on_timer(const clap_plugin_t* p, clap_id id)
{
    Otr* o = p->plugin_data;
    if (id != o->timer) return;
    gui_tick(o);
}

/* The same tick, called by the view's own timer when the host has none. */
static void gui_tick_from_view(void* userdata) { gui_tick((Otr*)userdata); }

static const clap_plugin_timer_support_t s_timer = { .on_timer = gui_on_timer };

static bool gui_is_api_supported(const clap_plugin_t* p, const char* api,
                                 bool is_floating)
{
    (void)p;
    return !is_floating && !strcmp(api, otr_view_api());
}

static bool gui_get_preferred_api(const clap_plugin_t* p, const char** api,
                                  bool* is_floating)
{
    (void)p;
    *api = otr_view_api();
    *is_floating = false;
    return true;
}

static bool gui_create(const clap_plugin_t* p, const char* api, bool is_floating)
{
    /* Deliberately does nothing but validate. The view cannot exist before
       set_parent(), because the window it embeds into is what creates it. */
    return gui_is_api_supported(p, api, is_floating);
}

static void gui_destroy(const clap_plugin_t* p)
{
    Otr* o = p->plugin_data;
    if (o->timer != CLAP_INVALID_ID && o->host) {
        const clap_host_timer_support_t* ht =
            o->host->get_extension(o->host, CLAP_EXT_TIMER_SUPPORT);
        if (ht && ht->unregister_timer) ht->unregister_timer(o->host, o->timer);
        o->timer = CLAP_INVALID_ID;
    }
    if (o->view) {
        otr_view_stop_tick(o->view);
        otr_view_destroy(o->view);
        o->view = NULL;
    }
    o->view_shown = 0;
}

/* The view has resized itself and wants the host window to match. This is the
   only resize path an Audio Unit has: AUv2 defines no way for a host to offer
   a drag, so REAPER sizes the AU's view once at creation and never again, and
   without this the panel is fixed no matter how correctly it follows its
   container. clap-wrapper turns it into [nsview setFrame:] for the AU, into
   IPlugFrame::resizeView for VST3, and CLAP hosts handle it natively. */
static void gui_resize_from_view(void* userdata, uint32_t w, uint32_t h)
{
    Otr* o = (Otr*)userdata;
    if (!o || !o->host) return;
    const clap_host_gui_t* hg = o->host->get_extension(o->host, CLAP_EXT_GUI);
    if (hg && hg->request_resize) hg->request_resize(o->host, w, h);
}

static bool gui_set_parent(const clap_plugin_t* p, const clap_window_t* win)
{
    Otr* o = p->plugin_data;
    if (!win) return false;
    if (o->view) return true;                 /* already parented */

    uintptr_t handle = 0;
#if defined(__APPLE__)
    handle = (uintptr_t)win->cocoa;
#elif defined(_WIN32)
    handle = (uintptr_t)win->win32;
#else
    handle = (uintptr_t)win->x11;
#endif
    o->view = otr_view_create(handle, s_bundle, gui_param_from_user, o);
    if (!o->view) return false;

    /* Everything the DSP currently holds, so the panel opens showing the
       session rather than the defaults. */
    for (int i = 0; i < N_PORTDEFS; i++) {
        if (PORTS[i].type != 'C') continue;
        o->seen[i] = o->ctl[i];
        otr_view_set_value(o->view, (uint32_t)PORTS[i].idx, o->ctl[i]);
    }

    /* A remembered zoom wins over auto-fit: the user chose it. Auto-fit is the
       fallback for a panel that has never been sized on this machine. */
    if (o->zoom_saved > 0.0f) otr_view_set_zoom(o->view, o->zoom_saved);

    /* Let the view ask for room. Only wired when the host can actually act on
       it -- with no clap.gui host extension the grip would resize the panel
       inside a window that never follows, which is worse than no grip. */
    {
        const clap_host_gui_t* hg = o->host
            ? o->host->get_extension(o->host, CLAP_EXT_GUI) : NULL;
        if (hg && hg->request_resize)
            otr_view_set_resize_fn(o->view, gui_resize_from_view, o);
    }

    /* Tell the host the size we settled on, if it differs from the one it
       built the window at. Without this the auto-fit shrinks the VIEW inside a
       container still sized for the full panel, which looks like a small panel
       marooned in a large empty window -- and on the host that started all
       this, a container too small, still clipping. request_resize is the only
       way a plugin gets to initiate this; the host may decline, which is
       fine, the panel is already drawn to fit what it was given. */
    if (o->host) {
        uint32_t vw = 0, vh = 0;
        otr_view_size(o->view, &vw, &vh);
        const clap_host_gui_t* hg = o->host->get_extension(o->host, CLAP_EXT_GUI);
        if (hg && hg->request_resize && vw && vh) hg->request_resize(o->host, vw, vh);
    }

    /* Ask the host for a clock, and run our own if it will not give one.
     *
     * clap-wrapper's AUv2 register_timer is `return false;` outright, and its
     * standalone returns false everywhere except Linux/X11. Without a fallback
     * the panel simply has no clock in those two: nothing that travels
     * host -> UI ever arrives, so the IN and OUT meters sit frozen and host
     * automation never moves a control, while every knob still works under the
     * mouse because that repaints from its own handler. It reads as "the
     * meters are broken in the AU" and is really "there are no ticks here".
     *
     * The host's timer is preferred when it exists, so the two never race. */
    int have_timer = 0;
    if (o->host) {
        const clap_host_timer_support_t* ht =
            o->host->get_extension(o->host, CLAP_EXT_TIMER_SUPPORT);
        if (ht && ht->register_timer)
            have_timer = ht->register_timer(o->host, OTR_GUI_TIMER_MS, &o->timer);
    }
    if (!have_timer) {
        o->timer = CLAP_INVALID_ID;
        otr_view_start_tick(o->view, OTR_GUI_TIMER_MS, gui_tick_from_view, o);
    }
    return true;
}

static bool gui_get_size(const clap_plugin_t* p, uint32_t* w, uint32_t* h)
{
    Otr* o = p->plugin_data;
    /* otr_view_size() answers with the panel's true size for a NULL view too,
       so there is ONE set of dimensions rather than a second copy here that
       can drift. It already had: this returned 1680x724 while the panel is
       1672x726, and hosts call get_size BEFORE set_parent to size the window
       they are about to hand over -- so the panel opened 8px too wide with its
       bottom 2px cut off. Rendering it is what showed that; the numbers look
       equally plausible in the source. */
    otr_view_size(o->view, w, h);

    /* No view yet, but a session remembered a size: answer at that zoom, so
       the host builds the right window first time instead of building the
       wrong one and being corrected by request_resize a moment later. */
    if (!o->view && o->zoom_saved > 0.0f) {
        *w = (uint32_t)((double)*w * o->zoom_saved + 0.5);
        *h = (uint32_t)((double)*h * o->zoom_saved + 0.5);
    }
    return true;
}

/* Resizable, but only along its own diagonal. The panel is a photograph of an
   amplifier laid out in absolute coordinates, so letting a host stretch one
   axis would misplace every knob -- but refusing to resize at all does not
   make a host give you more room, it only means you never learn you had less.
   REAPER opens its FX window 1024 points wide on a 15" MacBook and simply
   clipped the right-hand third of this panel, Master and Balance included,
   for as long as this returned false. */
static bool gui_can_resize(const clap_plugin_t* p) { (void)p; return true; }

static bool gui_get_resize_hints(const clap_plugin_t* p,
                                 clap_gui_resize_hints_t* hints)
{
    Otr* o = p->plugin_data;
    uint32_t w = 0, h = 0;
    otr_view_size(o->view, &w, &h);
    memset(hints, 0, sizeof *hints);
    hints->can_resize_horizontally = true;
    hints->can_resize_vertically   = true;
    /* The aspect the host must preserve, in the panel's own terms. Given this,
       a well-behaved host constrains the drag itself and adjust_size below
       only has to tidy up the rounding. */
    hints->preserve_aspect_ratio   = true;
    hints->aspect_ratio_width      = w ? w : 1672;
    hints->aspect_ratio_height     = h ? h : 726;
    return true;
}

/* What the plugin would actually do with the size the user is dragging out.
   Width is authoritative and the height follows, because the panel is much
   wider than it is tall: on every screen it is width that runs out first. */
static bool gui_adjust_size(const clap_plugin_t* p, uint32_t* w, uint32_t* h)
{
    Otr* o = p->plugin_data;
    uint32_t lw = 0, lh = 0;
    otr_view_size(NULL, &lw, &lh);          /* the DESIGNED size, unzoomed */
    if (!lw || !lh) return false;

    const double z = otr_view_zoom_to_fit(o->view, *w, 0);
    *w = (uint32_t)((double)lw * z + 0.5);
    *h = (uint32_t)((double)lh * z + 0.5);
    return true;
}

/* macOS is a logical-pixel window API, so per clap/ext/gui.h the host must not
   call this at all -- and clap-wrapper's AUv2 and VST3 views honour that.
   Returning false is the documented way to say "I work it out myself", which
   is exactly what the view does from backingScaleFactor. */
static bool gui_set_scale(const clap_plugin_t* p, double s) { (void)p; (void)s; return false; }

static bool gui_set_size(const clap_plugin_t* p, uint32_t w, uint32_t h)
{
    Otr* o = p->plugin_data;
    if (!o->view) return false;
    (void)h;                    /* width leads; the aspect fixes the height */
    otr_view_set_zoom(o->view, otr_view_zoom_to_fit(o->view, w, 0));
    return true;
}

static bool gui_show(const clap_plugin_t* p)
{
    Otr* o = p->plugin_data;
    if (!o->view) return false;
    otr_view_show(o->view, 1); o->view_shown = 1;
    return true;
}

static bool gui_hide(const clap_plugin_t* p)
{
    Otr* o = p->plugin_data;
    if (!o->view) return false;
    otr_view_show(o->view, 0); o->view_shown = 0;
    return true;
}

static bool gui_set_transient(const clap_plugin_t* p, const clap_window_t* w)
{ (void)p; (void)w; return false; }
static void gui_suggest_title(const clap_plugin_t* p, const char* t)
{ (void)p; (void)t; }

static const clap_plugin_gui_t s_gui = {
    .is_api_supported  = gui_is_api_supported,
    .get_preferred_api = gui_get_preferred_api,
    .create            = gui_create,
    .destroy           = gui_destroy,
    .set_scale         = gui_set_scale,
    .get_size          = gui_get_size,
    .can_resize        = gui_can_resize,
    .get_resize_hints  = gui_get_resize_hints,
    .adjust_size       = gui_adjust_size,
    .set_size          = gui_set_size,
    .set_parent        = gui_set_parent,
    .set_transient     = gui_set_transient,
    .suggest_title     = gui_suggest_title,
    .show              = gui_show,
    .hide              = gui_hide,
};

/* ---- the plugin ------------------------------------------------------ */

static bool otr_init(const struct clap_plugin* p) { (void)p; return true; }

static void otr_destroy(const struct clap_plugin* p)
{
    Otr* o = p->plugin_data;
    gui_destroy(p);
    if (o->h && o->dsp && o->dsp->cleanup) o->dsp->cleanup(o->h);
    free(o);
}

static bool otr_activate(const struct clap_plugin* p, double fs,
                         uint32_t min_frames, uint32_t max_frames)
{
    Otr* o = p->plugin_data;
    (void)min_frames; (void)max_frames;

    if (o->h) { o->dsp->cleanup(o->h); o->h = NULL; }
    o->fs = fs;
    o->h  = o->dsp->instantiate(o->dsp, fs, ".", NULL);
    if (!o->h) return false;

    /* Hand the DSP a pointer to every control slot once. Audio buffers are
       re-pointed each process() because the host owns those. */
    for (int i = 0; i < N_PORTDEFS; i++)
        if (PORTS[i].type == 'C')
            o->dsp->connect_port(o->h, (uint32_t)PORTS[i].idx, &o->ctl[i]);
        else if (PORTS[i].type == 'M')
            o->dsp->connect_port(o->h, (uint32_t)PORTS[i].idx, NULL);

    if (o->dsp->activate) o->dsp->activate(o->h);
    o->active = 1;
    return true;
}

static void otr_deactivate(const struct clap_plugin* p)
{
    Otr* o = p->plugin_data;
    if (o->h && o->dsp->deactivate) o->dsp->deactivate(o->h);
    o->active = 0;
}

static bool otr_start_processing(const struct clap_plugin* p) { (void)p; return true; }
static void otr_stop_processing(const struct clap_plugin* p) { (void)p; }

static void otr_reset(const struct clap_plugin* p)
{
    Otr* o = p->plugin_data;
    if (!o->h) return;
    /* Re-instantiate rather than zero the state by hand: switching topology
       with stale inductor current and capacitor history is a documented way to
       get a transient out of this DSP. A fresh instance cannot have any. */
    float saved[N_PORTDEFS];
    memcpy(saved, o->ctl, sizeof saved);
    otr_activate(p, o->fs, 0, 0);
    memcpy(o->ctl, saved, sizeof saved);
}

static clap_process_status otr_process(const struct clap_plugin* p,
                                       const clap_process_t* pr)
{
    Otr* o = p->plugin_data;
    if (!o->h) return CLAP_PROCESS_ERROR;

    /* Parameter events are applied at block start, which is exactly the
       granularity the LV2 build has always had: a control port carries one
       value per run(). Sample-accurate automation would mean splitting the
       block, and that would make this build behave differently from the one
       every measurement in doc/ was taken on. Parity first. */
    if (pr->in_events) pr_flush(p, pr->in_events, pr->out_events);

    if (pr->audio_inputs_count < 1 || pr->audio_outputs_count < 1)
        return CLAP_PROCESS_ERROR;
    const clap_audio_buffer_t* ob = &pr->audio_outputs[0];
    const float* in    = pr->audio_inputs[0].data32[0];
    float*       out   = ob->data32[0];
    float*       out_r = ob->channel_count > 1 ? ob->data32[1] : NULL;
    if (!in || !out) return CLAP_PROCESS_ERROR;

    o->dsp->connect_port(o->h, 0, (void*)in);
    o->dsp->connect_port(o->h, 1, out);
    if (s_ix_out_r >= 0)
        o->dsp->connect_port(o->h, (uint32_t)PORTS[s_ix_out_r].idx, out_r);

    /* A host that takes ONE output channel gets the fitted mono blend: width
       0, where left and right are both the blend every cabinet curve was
       voiced with. The DSP's width input is pointed at a constant zero for
       the block rather than ctl[] being written, so the panel's knob still
       shows what the user set and nothing flickers. */
    if (s_ix_width >= 0) {
        static const float zero = 0.0f;
        o->dsp->connect_port(o->h, (uint32_t)PORTS[s_ix_width].idx,
                             out_r ? (void*)&o->ctl[s_ix_width] : (void*)&zero);
    }
    o->dsp->run(o->h, pr->frames_count);

    return CLAP_PROCESS_CONTINUE;
}

static const void* otr_get_extension(const struct clap_plugin* p, const char* id)
{
    (void)p;
    if (!strcmp(id, CLAP_EXT_PARAMS))      return &s_params;
    if (!strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &s_audio_ports;
    if (!strcmp(id, CLAP_EXT_STATE))       return &s_state;
    if (!strcmp(id, CLAP_EXT_GUI))         return &s_gui;
    if (!strcmp(id, CLAP_EXT_TIMER_SUPPORT)) return &s_timer;
    return NULL;
}

static void otr_on_main_thread(const struct clap_plugin* p) { (void)p; }

static const char* s_features[] = {
    CLAP_PLUGIN_FEATURE_AUDIO_EFFECT,
    CLAP_PLUGIN_FEATURE_DISTORTION,
    CLAP_PLUGIN_FEATURE_MONO,
    NULL
};

static const clap_plugin_descriptor_t s_descriptor = {
    .clap_version = CLAP_VERSION_INIT,
    .id           = OTR_CLAP_ID,
    /* The LV2 of the same DSP is called "On The Road Wave Lab 0.2" too, and
       an FX browser showing both is unusable when they read identically.
       The suffix is COSMETIC -- .id above is the identity that saved
       projects and automation lanes key on, and it does not move. */
#if defined(__APPLE__)
    /* No LV2 on macOS to tell it apart from, and this name is what Logic,
       Pro Tools and every other macOS host show for the AU, VST3 and AAX
       too: clap-wrapper and wavelab_aax.cpp take it from here. */
    .name         = "On The Road Wave Lab 0.2",
#else
    .name         = "On The Road Wave Lab 0.2 CLAP",
#endif
    .vendor       = "saldev",
    .url          = "",
    .manual_url   = "",
    .support_url  = "",
    .version      = "0.2",
    .description  = "Nodal DK guitar amp: TS-808 clipper, 12AX7 preamp, "
                    "push-pull power stage into a hysteretic transformer, "
                    "speaker and cabinet.",
    .features     = s_features,
};

/* ---- factory and entry ---------------------------------------------- */

static uint32_t f_count(const clap_plugin_factory_t* f) { (void)f; return 1; }

static const clap_plugin_descriptor_t* f_get_desc(
    const clap_plugin_factory_t* f, uint32_t index)
{
    (void)f;
    return index == 0 ? &s_descriptor : NULL;
}

static const clap_plugin_t* f_create(const clap_plugin_factory_t* f,
                                     const clap_host_t* host, const char* id)
{
    (void)f;
    if (!clap_version_is_compatible(host->clap_version)) return NULL;
    if (strcmp(id, s_descriptor.id)) return NULL;

    Otr* o = calloc(1, sizeof *o);
    if (!o) return NULL;
    o->host  = host;
    o->timer = CLAP_INVALID_ID;
    o->dsp   = lv2_descriptor(0);
    if (!o->dsp) { free(o); return NULL; }

    for (int i = 0; i < N_PORTDEFS; i++) o->ctl[i] = PORTS[i].def;
    s_ix_out_r = port_row("out_r");
    s_ix_width = port_row("mic_width");

    o->plugin.desc             = &s_descriptor;
    o->plugin.plugin_data      = o;
    o->plugin.init             = otr_init;
    o->plugin.destroy          = otr_destroy;
    o->plugin.activate         = otr_activate;
    o->plugin.deactivate       = otr_deactivate;
    o->plugin.start_processing = otr_start_processing;
    o->plugin.stop_processing  = otr_stop_processing;
    o->plugin.reset            = otr_reset;
    o->plugin.process          = otr_process;
    o->plugin.get_extension    = otr_get_extension;
    o->plugin.on_main_thread   = otr_on_main_thread;
    return &o->plugin;
}

static const clap_plugin_factory_t s_factory = {
    .get_plugin_count      = f_count,
    .get_plugin_descriptor = f_get_desc,
    .create_plugin         = f_create,
};

/* Not static, and not named clap_entry: the clap-first CMake build compiles
   this file into a STATIC LIBRARY and supplies the exported clap_entry symbol
   from its own one-line entry source, so it can control the export attributes
   per platform and per format. See wavelab_clap_entry.c. */
bool otr_entry_init(const char* path)
{
    if (path) snprintf(s_bundle, sizeof s_bundle, "%s", path);
#if defined(__APPLE__)
    /* CLAP hands over the bundle ROOT, and the panel looks for skin/ directly
       inside whatever it is given -- which is what an LV2 bundle, a plain
       directory, is. A macOS bundle is not that shape: loose resources at the
       root are not merely unconventional, codesign refuses to seal them. So if
       this is a real bundle, step down into Contents/Resources, where the skin
       is installed. If it is not, s_bundle is left exactly as it arrived and
       the Linux layout keeps working. */
    struct stat st;
    int resolved = 0;
    if (path && *path) {
        char res[sizeof s_bundle];
        const int n = snprintf(res, sizeof res, "%s/Contents/Resources", path);
        if (n > 0 && (size_t)n < sizeof res &&
            stat(res, &st) == 0 && S_ISDIR(st.st_mode)) {
            memcpy(s_bundle, res, (size_t)n + 1);
            resolved = 1;
        }
    }

    /* The STANDALONE never gets a usable path. clap-wrapper's app calls
       entry->init(argv[0]) where argv[0] is the literal
           const char *argv[2] = {OUTPUT_NAME, 0};
       -- the product NAME, not a directory. Nothing can be found relative to
       that, so the skin would silently not load and the app alone would come
       up with drawn tolex while all three plugin formats looked right.
       Ask the dynamic linker where this very function lives instead: that is
       inside the .app (or the .clap), and Contents/Resources is two levels up
       from Contents/MacOS. */
    if (!resolved) {
        Dl_info info;
        if (dladdr((const void*)&otr_entry_init, &info) && info.dli_fname) {
            char buf[sizeof s_bundle];
            const int n = snprintf(buf, sizeof buf, "%s", info.dli_fname);
            if (n > 0 && (size_t)n < sizeof buf) {
                /* .../Contents/MacOS/<binary> -> .../Contents/Resources */
                char* slash = strrchr(buf, '/');            /* drop binary */
                if (slash) *slash = 0;
                slash = strrchr(buf, '/');                  /* drop MacOS  */
                if (slash) {
                    *slash = 0;
                    char res[sizeof s_bundle];
                    const int m = snprintf(res, sizeof res, "%s/Resources", buf);
                    if (m > 0 && (size_t)m < sizeof res &&
                        stat(res, &st) == 0 && S_ISDIR(st.st_mode))
                        memcpy(s_bundle, res, (size_t)m + 1);
                }
            }
        }
    }
#endif
    return true;
}
void otr_entry_deinit(void) {}

const void* otr_entry_get_factory(const char* id)
{
    return strcmp(id, CLAP_PLUGIN_FACTORY_ID) ? NULL : &s_factory;
}

/* Building this file directly -- the plain cc line in the header above, which
   is what claptest.c drives -- still wants the symbol here. The CMake build
   defines OTR_CLAP_EXTERNAL_ENTRY so there is exactly one definition. */
#ifndef OTR_CLAP_EXTERNAL_ENTRY
CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
    .clap_version = CLAP_VERSION_INIT,
    .init         = otr_entry_init,
    .deinit       = otr_entry_deinit,
    .get_factory  = otr_entry_get_factory,
};
#endif
