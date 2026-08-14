/* The one thing that is genuinely per-platform about the GUI.
 *
 * Measured before any of this was written: wavelab_gui.c is 762 cairo drawing
 * calls and about 27 X11 calls. The drawing is portable and stays; only window
 * creation, embedding and the event pump are not. This header is that seam, and
 * it is deliberately tiny -- everything above it (the CLAP gui extension, the
 * parameter round trip, the redraw timer) is written once in wavelab_clap.c and
 * never needs a platform #ifdef.
 *
 * Implementations:
 *   otr_view_x11.c    Linux. Drives the existing LV2 UI through its vtable,
 *                     with ZERO changes to wavelab_gui.c -- the same approach
 *                     wavelab_clap.c takes to the DSP, and for the same reason:
 *                     the thing that already works must not be disturbed to
 *                     gain a second front end.
 *   otr_view_cocoa.m  macOS. Not written yet. It needs an NSView and a cairo
 *                     surface over its CGContext, plus cairo and pixman
 *                     statically linked, because macOS ships neither.
 */
#ifndef OTR_VIEW_H
#define OTR_VIEW_H

#include <stdint.h>

typedef struct OtrView OtrView;

/* Called when the USER moves something. Always on the main thread, never from
   audio. `port` is the LV2 port index, which is what the GUI speaks; the CLAP
   side maps it to a permanent parameter id. */
typedef void (*OtrViewParamFn)(void* userdata, uint32_t port, float value);

/* Which clap_window API this build embeds into: CLAP_WINDOW_API_X11 or
   CLAP_WINDOW_API_COCOA. */
const char* otr_view_api(void);

/* `parent` is the platform handle out of clap_window_t: an X11 Window cast to
   uintptr_t, or an NSView*. `bundle` is the plugin's own directory, used to
   find the photographic skin; absent parts fall back to procedural drawing. */
OtrView* otr_view_create(uintptr_t parent, const char* bundle,
                         OtrViewParamFn on_param, void* userdata);
void     otr_view_destroy(OtrView*);

/* Host -> UI. Sent for control values and for the DSP's readouts. */
void     otr_view_set_value(OtrView*, uint32_t port, float value);

/* Pumps events and repaints. Driven by the CLAP host's timer, since CLAP has
   no idle callback of its own. */
void     otr_view_idle(OtrView*);

/* Current size in the units the windowing API embeds in -- logical points on
   Cocoa, physical pixels on X11 -- which is what the host wants for its
   window. It is the panel's logical size times the zoom, NOT the size of the
   buffer the core renders into. */
void     otr_view_size(OtrView*, uint32_t* w, uint32_t* h);
void     otr_view_show(OtrView*, int visible);

/* ---- zoom -----------------------------------------------------------
 *
 * One number, 1.0 = the panel at its designed 1672x726. The display's own
 * backing factor is NOT part of it: the view multiplies the two together
 * before handing the result to the core, so a caller never has to know
 * whether it is talking to a Retina display.
 *
 * This exists because the panel is bigger than the window some hosts give it.
 * REAPER on a 15" MacBook opens its FX window at 1024 points wide, and a
 * fixed 1672-point panel is simply clipped -- the right-hand third, Master
 * and Balance included, is unreachable. Refusing to resize does not make a
 * host give you more room; it only means you never find out you had less.
 */
void     otr_view_set_zoom(OtrView*, double zoom);
double   otr_view_get_zoom(OtrView*);

/* The view asking to be given a different amount of room, in the same units
   otr_view_size() reports. This is the ONLY way an Audio Unit can be resized.
 *
 * VST3 has IPlugView::canResize and CLAP has clap.gui can_resize, so in those
 * two the host offers a drag and the plugin answers. AUv2 has no such
 * protocol -- there is nothing for a host to honour, so REAPER sizes the view
 * once when it creates it and never again, and the panel is stuck however
 * correctly it follows its container. The direction that does work is the
 * plugin resizing itself and the host following, which is why the macOS view
 * grows its own resize grip and calls this.
 *
 * Setting it is optional; a view with no callback simply keeps its grip
 * inert rather than resizing inside a window that will not follow. */
typedef void (*OtrViewResizeFn)(void* userdata, uint32_t w, uint32_t h);
void     otr_view_set_resize_fn(OtrView*, OtrViewResizeFn, void* userdata);

/* ---- the repaint tick, when the host will not provide one -----------
 *
 * CLAP has no idle callback; the supported way to get one is the host's
 * clap.timer-support extension. Two of the four hosts this ships into simply
 * decline it -- in clap-wrapper, AUv2's register_timer is `return false;`
 * outright, and the standalone's is `return false` everywhere except Linux/X11.
 *
 * Nothing about that is visible while using the panel, because every knob
 * repaints from its own mouse handler. What stops is everything travelling the
 * other way: the IN and OUT meters sit frozen, and host automation never moves
 * a control. It reads as "the meters are broken in the AU" and is really "this
 * plugin has no clock in the AU".
 *
 * So the view can run its own. Only started when the host refuses, so where
 * clap.timer-support exists it stays the single source of ticks rather than
 * two clocks racing to repaint the same panel. */
typedef void (*OtrViewTickFn)(void* userdata);
void     otr_view_start_tick(OtrView*, unsigned ms, OtrViewTickFn, void* userdata);
void     otr_view_stop_tick(OtrView*);

/* Largest zoom at which the panel fits `w` x `h` of container, clamped to the
   range the panel stays usable in. Pass 0 for a dimension not to constrain.
   Returns the zoom without applying it, so a caller can negotiate a size with
   the host before committing to one. */
double   otr_view_zoom_to_fit(OtrView*, uint32_t w, uint32_t h);

#endif
