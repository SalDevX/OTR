/* core_render_test -- render the panel headlessly, at any scale, to a PNG.
 *
 * The drawing core has no window system under it, so on Linux it can be
 * rendered with nothing but cairo. That makes it the cheap half of the macOS
 * render check in cocoa_render_test.m, and it is what proves the scale work
 * did not disturb the panel:
 *
 *     ./core_render_test 1.0 s1.png      # must be byte-identical to the
 *                                        # same render before the change
 *     ./core_render_test 1.22 s122.png   # REAPER's window on a Retina Mac
 *     ./core_render_test 2.0  s2.png
 *
 * BUILD:
 *   cc -O2 -Wall -DOTR_GUI_CORE=1 core_render_test.c wavelab_gui.c \
 *      $(pkg-config --cflags --libs cairo) -o core_render_test -lm
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cairo/cairo.h>

#include "otr_gui_core.h"

static void on_param(void* ud, uint32_t port, float v)
{
    (void)ud; (void)port; (void)v;
}

int main(int argc, char** argv)
{
    const double scale  = argc > 1 ? atof(argv[1]) : 1.0;
    const char*  out    = argc > 2 ? argv[2] : "panel.png";
    const char*  bundle = argc > 3 ? argv[3] : ".";

    OtrCore* c = otr_core_create(bundle, on_param, NULL);
    if (!c) { fprintf(stderr, "otr_core_create failed\n"); return 2; }

    if (scale != 1.0) otr_core_set_scale(c, scale);

    uint32_t lw = 0, lh = 0, pw = 0, ph = 0;
    otr_core_size(c, &lw, &lh);
    otr_core_pixel_size(c, &pw, &ph);
    printf("  logical %ux%u   scale %.4f   pixels %ux%u\n",
           lw, lh, otr_core_scale(c), pw, ph);

    /* Exactly the pixel size the core reports: a destination even one pixel
       off would silently crop or letterbox, which is the mistake this test
       exists to catch in the view layers. */
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
                                                    (int)pw, (int)ph);
    cairo_t* cr = cairo_create(s);

    /* Twice: the first frame takes the full-redraw path and builds every
       cache, the second exercises the blit path against those caches. A scale
       bug that only shows on a cached frame would otherwise slip through. */
    otr_core_draw(c, cr);
    otr_core_draw(c, cr);

    cairo_destroy(cr);
    if (cairo_surface_write_to_png(s, out) != CAIRO_STATUS_SUCCESS) {
        fprintf(stderr, "could not write %s\n", out);
        return 2;
    }
    cairo_surface_destroy(s);
    otr_core_destroy(c);
    printf("  wrote %s\n", out);
    return 0;
}
