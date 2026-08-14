/* The X11 backing for otr_view.h.
 *
 * It does not draw anything. It drives wavelab_gui.c -- the existing LV2 UI,
 * unchanged -- through the LV2UI_Descriptor vtable that file already exports.
 *
 * WHY, rather than porting the drawing into a new shell. That GUI is 3087
 * lines of hand-tuned cairo with a repaint budget that took real work to get
 * right: a 30 Hz cap on the meter rectangle, partial redraws per control, a
 * cached tolex background, and a documented history of a repainting UI being
 * mistaken for a DSP fault. Reproducing that behind a new front end would risk
 * all of it to gain nothing visible. An LV2UI_Descriptor is a plain C vtable
 * and asks for exactly what a CLAP gui needs: a parent window, a way to push
 * values in, a callback for values coming out, and an idle tick.
 *
 * The LV2-ness is a calling convention here, not a dependency: no LV2 host
 * exists in this process, and the plugin being driven is a CLAP.
 */
#include <stdlib.h>
#include <string.h>

#include <X11/Xlib.h>

#include <clap/clap.h>
#include <lv2/core/lv2.h>
#include <lv2/ui/ui.h>
#include <lv2/urid/urid.h>

#include "otr_view.h"

const LV2UI_Descriptor* lv2ui_descriptor(uint32_t index);

/* ---- the URID map the UI insists on ---------------------------------
 * wavelab_gui.c bails out of instantiate() if urid:map is absent, because the
 * scope arrives as an atom. Nothing else in this process needs URIDs, so this
 * is a private string table rather than anything shared: intern on first sight,
 * hand back a small integer, never free. There are seven URIs in practice. */
#define OTR_URID_MAX 64
typedef struct {
    char*    uri[OTR_URID_MAX];
    uint32_t n;
} UridTable;

static LV2_URID urid_map(LV2_URID_Map_Handle h, const char* uri)
{
    UridTable* t = (UridTable*)h;
    for (uint32_t i = 0; i < t->n; i++)
        if (!strcmp(t->uri[i], uri)) return i + 1;      /* 0 is "not a URID" */
    if (t->n >= OTR_URID_MAX) return 0;
    t->uri[t->n] = strdup(uri);
    if (!t->uri[t->n]) return 0;
    return ++t->n;
}

/* ---- view ------------------------------------------------------------ */

struct OtrView {
    const LV2UI_Descriptor* d;
    LV2UI_Handle            h;
    const LV2UI_Idle_Interface* idle;

    Display*        dpy;        /* OUR connection, for map/unmap and geometry */
    Window          win;        /* the widget the UI handed back              */

    UridTable       urids;
    LV2_URID_Map    map;
    LV2_Feature     f_parent, f_map;
    const LV2_Feature* features[3];

    OtrViewParamFn  on_param;
    void*           userdata;
};

const char* otr_view_api(void) { return CLAP_WINDOW_API_X11; }

/* UI -> host. The LV2 UI calls this when the user moves a control; we hand it
   straight up to the CLAP side, which owns the port -> parameter id mapping. */
static void view_write(LV2UI_Controller c, uint32_t port, uint32_t size,
                       uint32_t protocol, const void* buffer)
{
    OtrView* v = (OtrView*)c;
    if (!v || !v->on_param) return;
    if (protocol != 0 || size != sizeof(float)) return;   /* controls only */
    v->on_param(v->userdata, port, *(const float*)buffer);
}

OtrView* otr_view_create(uintptr_t parent, const char* bundle,
                         OtrViewParamFn on_param, void* userdata)
{
    OtrView* v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->on_param = on_param;
    v->userdata = userdata;

    v->d = lv2ui_descriptor(0);
    if (!v->d) { free(v); return NULL; }

    v->map.handle = &v->urids;
    v->map.map    = urid_map;

    v->f_parent.URI  = LV2_UI__parent;
    v->f_parent.data = (void*)(uintptr_t)parent;
    v->f_map.URI     = LV2_URID__map;
    v->f_map.data    = &v->map;
    v->features[0] = &v->f_parent;
    v->features[1] = &v->f_map;
    v->features[2] = NULL;

    LV2UI_Widget widget = NULL;
    v->h = v->d->instantiate(v->d, "urn:saldev:otrwavelab_v1",
                             bundle ? bundle : ".", view_write,
                             (LV2UI_Controller)v, &widget, v->features);
    if (!v->h) { free(v); return NULL; }
    v->win = (Window)(uintptr_t)widget;

    if (v->d->extension_data)
        v->idle = (const LV2UI_Idle_Interface*)
                      v->d->extension_data(LV2_UI__idleInterface);

    /* A second connection to the same display, used only for map/unmap and
       geometry. The UI owns its own and pumps its own events on it; sharing
       one Display between two event loops is how X clients deadlock. */
    v->dpy = XOpenDisplay(NULL);
    return v;
}

void otr_view_destroy(OtrView* v)
{
    if (!v) return;
    if (v->h && v->d && v->d->cleanup) v->d->cleanup(v->h);
    if (v->dpy) XCloseDisplay(v->dpy);
    for (uint32_t i = 0; i < v->urids.n; i++) free(v->urids.uri[i]);
    free(v);
}

void otr_view_set_value(OtrView* v, uint32_t port, float value)
{
    if (v && v->h && v->d && v->d->port_event)
        v->d->port_event(v->h, port, sizeof(float), 0, &value);
}

void otr_view_idle(OtrView* v)
{
    if (v && v->idle && v->idle->idle) v->idle->idle(v->h);
}

void otr_view_size(OtrView* v, uint32_t* w, uint32_t* h)
{
    /* Asked of the window rather than duplicating WIN_W/win_h() here: the GUI
       has changed its own height before and a second copy of that number would
       be one more thing to keep in step. */
    *w = 800; *h = 500;
    if (!v || !v->dpy || !v->win) return;
    XWindowAttributes wa;
    if (XGetWindowAttributes(v->dpy, v->win, &wa)) {
        *w = (uint32_t)wa.width;
        *h = (uint32_t)wa.height;
    }
}

void otr_view_show(OtrView* v, int visible)
{
    if (!v || !v->dpy || !v->win) return;
    if (visible) XMapWindow(v->dpy, v->win);
    else         XUnmapWindow(v->dpy, v->win);
    XFlush(v->dpy);
}

/* ---- zoom: declined, deliberately -----------------------------------
 *
 * This shell does not drive the drawing core at all -- it runs the existing
 * LV2 X11 panel through its own vtable, unchanged, which is the entire reason
 * the Linux GUI was not disturbed to gain a macOS one. That panel owns its
 * window and renders at 1:1, so there is no scale here to set.
 *
 * Reporting 1.0 rather than refusing outright is what keeps wavelab_clap.c
 * free of platform #ifdefs: it asks for a zoom, is told the panel is at its
 * designed size, and correctly concludes there is nothing to negotiate.
 * If X11 ever needs this, the honest fix is to move this shell onto
 * otr_gui_core.h as the header has always said it should, not to bolt a
 * second scaling path onto the LV2 UI.
 */
void otr_view_set_zoom(OtrView* v, double zoom) { (void)v; (void)zoom; }

double otr_view_get_zoom(OtrView* v) { (void)v; return 1.0; }

double otr_view_zoom_to_fit(OtrView* v, uint32_t w, uint32_t h)
{
    (void)v; (void)w; (void)h;
    return 1.0;
}

/* No grip on X11: the host negotiates size properly here through clap.gui, so
   there is nothing for the plugin to ask for and nothing to draw. */
void otr_view_set_resize_fn(OtrView* v, OtrViewResizeFn fn, void* userdata)
{
    (void)v; (void)fn; (void)userdata;
}

/* No fallback tick on X11. The Linux CLAP host implements clap.timer-support,
   and the X11 standalone routes it through its own event loop, so a second
   clock here would only race the first. */
void otr_view_start_tick(OtrView* v, unsigned ms, OtrViewTickFn fn, void* ud)
{
    (void)v; (void)ms; (void)fn; (void)ud;
}
void otr_view_stop_tick(OtrView* v) { (void)v; }
