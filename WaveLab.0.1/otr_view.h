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

void     otr_view_size(OtrView*, uint32_t* w, uint32_t* h);
void     otr_view_show(OtrView*, int visible);

#endif
