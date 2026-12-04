/* The drawing half of the panel, with no window system in it.
 *
 * WHY THIS EXISTS, and why it did not exist a commit ago.
 *
 * On Linux, otr_view_x11.c gets the whole GUI for free: wavelab_gui.c already
 * creates an X11 window and already exports an LV2UI vtable, so the CLAP view
 * just drives it. macOS gets nothing from that. wavelab_gui.c calls
 * XCreateSimpleWindow, pumps XNextEvent, and builds its cairo surfaces with
 * cairo_xlib_surface_create -- none of which exist on a Mac.
 *
 * What IS portable is the part that matters: 762 cairo calls that draw knobs,
 * tolex, the mic room and the response curve into a cairo_t, plus the hit
 * testing and drag logic behind them. Measured against roughly 27 X11 calls
 * and 3 surface creations. This header is the line between those two sets.
 *
 * STATUS: declared, not yet implemented. Extracting it from wavelab_gui.c is
 * the next piece of work and is deliberately NOT bundled with the Cocoa shell
 * below it -- that shell can be reviewed and compiled on its own, and the
 * extraction is a refactor of working, hand-tuned drawing code that deserves
 * its own change and its own before/after screenshots. Until it lands,
 * WAVELAB_GUI_SOURCES stays empty on APPLE and the Mac builds keep showing the
 * host's generic panel, which works today.
 *
 * THE EXTRACTION, concretely. In wavelab_gui.c:
 *   - UI struct: keep every field except dpy, win, pix, vis, and the two
 *     cairo_xlib surfaces. Those five are the whole X11 surface area.
 *   - draw(), draw_meter(), draw_partial() already take or build a cairo_t.
 *     They become otr_core_draw(core, cairo_t*, what).
 *   - the XNextEvent switch becomes otr_core_mouse/_key/_scroll, which is
 *     what the Cocoa shell already calls below.
 *   - instantiate()/cleanup() split into otr_core_create/destroy (portable)
 *     and the window creation that stays behind in otr_view_x11.c.
 * Once it exists, otr_view_x11.c should move onto it too, so there is one
 * drawing path rather than two that can drift.
 */
#ifndef OTR_GUI_CORE_H
#define OTR_GUI_CORE_H

#include <stdint.h>
#include <cairo/cairo.h>

typedef struct OtrCore OtrCore;

/* Same callback the view layer already speaks: LV2 port index and value. */
typedef void (*OtrCoreParamFn)(void* userdata, uint32_t port, float value);

OtrCore* otr_core_create(const char* bundle, OtrCoreParamFn on_param,
                         void* userdata);
void     otr_core_destroy(OtrCore*);

/* Fixed logical size of the panel, in points. The panel is one size always, so
   the core argument is ignored and NULL is explicitly allowed -- callers need
   the dimensions before there is a core to ask, and every hardcoded second copy
   of these numbers has drifted at least once.
   This is the size the HOST is told about and it never changes with scale. */
void     otr_core_size(OtrCore*, uint32_t* w, uint32_t* h);

/* Rendering scale, in device pixels per logical unit. It carries the user's
   zoom and the display's backing factor multiplied together, because they are
   the same quantity: a panel at 60% zoom on a 2x Retina display renders at
   1.2, and nothing downstream needs to know how that number was arrived at.
   Setting it reallocates every surface and drops every cache, so it is a
   main-thread call to make when the size changes, not per frame. */
void     otr_core_set_scale(OtrCore*, double);
double   otr_core_scale(OtrCore*);

/* Size of the buffer otr_core_draw() renders into: the logical size times the
   scale, rounded up. This is what a view must allocate to receive a frame
   1:1, and it is the reason otr_core_size() must NOT be used for that. */
void     otr_core_pixel_size(OtrCore*, uint32_t* w, uint32_t* h);

/* Host -> UI. */
void     otr_core_set_value(OtrCore*, uint32_t port, float value);

/* True when something has changed and a repaint is owed. The shell polls this
   rather than being pushed at, so the 30 Hz meter cap that the panel already
   enforces keeps working exactly as it does under X11. */
int      otr_core_dirty(OtrCore*);

/* Draw the whole panel into cr, whose user space is already in points -- the
   shell handles Retina by scaling the context, so this never sees pixels. */
void     otr_core_draw(OtrCore*, cairo_t* cr);

/* Input, in points, top-left origin. button: 1 left, 2 middle, 3 right.
   shift: 1 while Shift is held -- Shift+Click stores a preset bank and
   Shift+drag is the fine adjust, as under X11. */
void     otr_core_mouse_down(OtrCore*, double x, double y, int button, int clicks,
                             int shift);
void     otr_core_mouse_up(OtrCore*, double x, double y, int button);
void     otr_core_mouse_move(OtrCore*, double x, double y, int buttons_held,
                             int shift);
void     otr_core_scroll(OtrCore*, double x, double y, double dx, double dy);
void     otr_core_key(OtrCore*, const char* utf8, int keycode, int shift);

/* Call periodically -- anything from 30 Hz up. Drives the spin buttons'
   auto-repeat, which is time-based rather than call-based, so the rate you
   call this at changes only how smooth the run is, never how far it goes.
   Without it a held + or - steps once and stops. */
void     otr_core_tick(OtrCore*);

#endif
