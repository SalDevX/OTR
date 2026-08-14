/* The macOS backing for otr_view.h: an NSView the host embeds, with the panel
 * drawn into it by cairo.
 *
 * NOT YET BUILT ANYWHERE. It is excluded from CMakeLists.txt until
 * otr_gui_core.h is implemented, because there is nothing for it to draw yet.
 * Written first, and separately, because everything in this file is macOS
 * knowledge that is easy to get subtly wrong and worth reviewing on its own:
 * pixel formats, the flipped coordinate system, Retina backing scale, and who
 * owns the view when a host tears the window down.
 *
 * HOW THE PIXELS GET THERE. cairo draws into an ordinary IMAGE surface and the
 * result is handed to Core Graphics as a CGImage each drawRect.
 *
 * The alternative is cairo's quartz backend, drawing straight into the view's
 * CGContext. It is rejected on purpose: it would mean building cairo with the
 * quartz backend enabled, and cairo has to be linked STATICALLY here anyway --
 * macOS ships neither cairo nor pixman, and a customer's Mac has no Homebrew.
 * The image backend is the one configuration of cairo that always builds, has
 * no system dependencies, and produces byte-identical output to the Linux
 * build, which matters when the two panels are meant to look the same.
 *
 * The copy this costs is one blit of a 1672x726 buffer, only when something
 * actually changed, at a rate the panel's own repaint budget already caps at
 * 30 Hz. That is not where this plugin's time goes.
 */
#import <Cocoa/Cocoa.h>

#include <cairo/cairo.h>

#include <clap/clap.h>

#include "otr_view.h"
#include "otr_gui_core.h"

/* ---- the view -------------------------------------------------------- */

@interface OtrPanelView : NSView
{
@public
    OtrCore*         core;
    cairo_surface_t* surf;      /* image surface, sized in PIXELS  */
    cairo_t*         cr;
    uint32_t         logical_w, logical_h;   /* in POINTS */
    double           scale;     /* backing scale: 1.0, or 2.0 on Retina */
    NSTrackingArea*  tracking;
}
- (void)rebuildSurface;
@end

@implementation OtrPanelView

/* Top-left origin, so mouse coordinates arrive in the same frame of reference
   the panel has always used under X11 and no call site has to be adjusted. */
- (BOOL)isFlipped            { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
/* Without this the first click on the panel is eaten by the host bringing its
   window forward, which reads as a knob that ignores you. */
- (BOOL)acceptsFirstMouse:(NSEvent*)e { (void)e; return YES; }

- (void)rebuildSurface
{
    if (self->cr)   { cairo_destroy(self->cr); self->cr = NULL; }
    if (self->surf) { cairo_surface_destroy(self->surf); self->surf = NULL; }

    const int pw = (int)(self->logical_w * self->scale);
    const int ph = (int)(self->logical_h * self->scale);
    if (pw <= 0 || ph <= 0) return;

    /* RGB24 rather than ARGB32: the panel is opaque, and skipping the alpha
       channel avoids premultiplication entirely on the way to CGImage. */
    self->surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, pw, ph);
    self->cr   = cairo_create(self->surf);
    /* The core draws in POINTS and knows nothing about Retina. */
    cairo_scale(self->cr, self->scale, self->scale);
}

- (void)viewDidChangeBackingProperties
{
    [super viewDidChangeBackingProperties];
    const double s = self.window ? self.window.backingScaleFactor : 1.0;
    if (s != self->scale) {
        self->scale = s;
        [self rebuildSurface];
        [self setNeedsDisplay:YES];
    }
}

- (void)drawRect:(NSRect)dirty
{
    (void)dirty;
    if (!self->core || !self->cr || !self->surf) return;

    otr_core_draw(self->core, self->cr);
    cairo_surface_flush(self->surf);

    const int pw     = cairo_image_surface_get_width(self->surf);
    const int ph     = cairo_image_surface_get_height(self->surf);
    const int stride = cairo_image_surface_get_stride(self->surf);
    unsigned char* data = cairo_image_surface_get_data(self->surf);
    if (!data) return;

    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGDataProviderRef prov =
        CGDataProviderCreateWithData(NULL, data, (size_t)stride * (size_t)ph, NULL);

    /* cairo's RGB24 is a native-endian 32-bit word per pixel, which on every
       Mac this ships to means the bytes are B,G,R,x. That is exactly
       NoneSkipFirst + ByteOrder32Little; getting this pair wrong is the
       classic "why is my UI blue" bug. */
    CGImageRef img = CGImageCreate((size_t)pw, (size_t)ph, 8, 32, (size_t)stride,
                                   cs,
                                   kCGImageAlphaNoneSkipFirst |
                                       kCGBitmapByteOrder32Little,
                                   prov, NULL, false, kCGRenderingIntentDefault);
    if (img) {
        /* The view is flipped, so the CTM is upside down as far as a CGImage
           is concerned. Flip it back just for the blit. */
        CGContextSaveGState(ctx);
        CGContextTranslateCTM(ctx, 0, self.bounds.size.height);
        CGContextScaleCTM(ctx, 1.0, -1.0);
        CGContextSetInterpolationQuality(ctx, kCGInterpolationNone);
        CGContextDrawImage(ctx,
            CGRectMake(0, 0, self.bounds.size.width, self.bounds.size.height),
            img);
        CGContextRestoreGState(ctx);
        CGImageRelease(img);
    }
    CGDataProviderRelease(prov);
    CGColorSpaceRelease(cs);
}

/* ---- input ----------------------------------------------------------- */

- (NSPoint)ptFor:(NSEvent*)e
{
    return [self convertPoint:[e locationInWindow] fromView:nil];
}

static int otr_buttons_held(NSEvent* e)
{
    (void)e;
    const NSUInteger m = [NSEvent pressedMouseButtons];
    int b = 0;
    if (m & (1 << 0)) b |= 1;
    if (m & (1 << 1)) b |= 2;   /* right */
    if (m & (1 << 2)) b |= 4;
    return b;
}

- (void)mouseDown:(NSEvent*)e
{
    const NSPoint p = [self ptFor:e];
    otr_core_mouse_down(self->core, p.x, p.y, 1, (int)e.clickCount);
    [self setNeedsDisplay:YES];
}
- (void)rightMouseDown:(NSEvent*)e
{
    const NSPoint p = [self ptFor:e];
    otr_core_mouse_down(self->core, p.x, p.y, 3, (int)e.clickCount);
    [self setNeedsDisplay:YES];
}
- (void)mouseUp:(NSEvent*)e
{
    const NSPoint p = [self ptFor:e];
    otr_core_mouse_up(self->core, p.x, p.y, 1);
    [self setNeedsDisplay:YES];
}
- (void)rightMouseUp:(NSEvent*)e
{
    const NSPoint p = [self ptFor:e];
    otr_core_mouse_up(self->core, p.x, p.y, 3);
    [self setNeedsDisplay:YES];
}
- (void)mouseDragged:(NSEvent*)e
{
    const NSPoint p = [self ptFor:e];
    otr_core_mouse_move(self->core, p.x, p.y, otr_buttons_held(e));
    [self setNeedsDisplay:YES];
}
- (void)rightMouseDragged:(NSEvent*)e { [self mouseDragged:e]; }
- (void)mouseMoved:(NSEvent*)e
{
    const NSPoint p = [self ptFor:e];
    otr_core_mouse_move(self->core, p.x, p.y, 0);
    /* Hover highlights only; the core decides whether that is worth a repaint,
       and the panel's own partial-redraw path keeps it cheap. */
    if (otr_core_dirty(self->core)) [self setNeedsDisplay:YES];
}
- (void)scrollWheel:(NSEvent*)e
{
    const NSPoint p = [self ptFor:e];
    otr_core_scroll(self->core, p.x, p.y, e.scrollingDeltaX, e.scrollingDeltaY);
    [self setNeedsDisplay:YES];
}
- (void)keyDown:(NSEvent*)e
{
    otr_core_key(self->core, [[e characters] UTF8String], (int)e.keyCode,
                 (e.modifierFlags & NSEventModifierFlagShift) ? 1 : 0);
    [self setNeedsDisplay:YES];
}

/* Hover needs a tracking area, and it has to be rebuilt whenever the view is
   resized or re-parented or the cursor silently stops being reported. */
- (void)updateTrackingAreas
{
    [super updateTrackingAreas];
    if (self->tracking) {
        [self removeTrackingArea:self->tracking];
        [self->tracking release];      /* alloc'd below; no ARC in this file */
        self->tracking = nil;
    }
    self->tracking = [[NSTrackingArea alloc]
        initWithRect:self.bounds
             options:(NSTrackingMouseMoved | NSTrackingActiveInKeyWindow |
                      NSTrackingInVisibleRect)
               owner:self
            userInfo:nil];
    [self addTrackingArea:self->tracking];
}

@end

/* ---- otr_view.h ------------------------------------------------------ */

struct OtrView {
    OtrPanelView* view;
    OtrCore*      core;
};

const char* otr_view_api(void) { return CLAP_WINDOW_API_COCOA; }

OtrView* otr_view_create(uintptr_t parent, const char* bundle,
                         OtrViewParamFn on_param, void* userdata)
{
    NSView* parentView = (__bridge NSView*)(void*)parent;
    if (!parentView) return NULL;

    OtrView* v = calloc(1, sizeof *v);
    if (!v) return NULL;

    v->core = otr_core_create(bundle, on_param, userdata);
    if (!v->core) { free(v); return NULL; }

    uint32_t w = 0, h = 0;
    otr_core_size(v->core, &w, &h);

    OtrPanelView* pv = [[OtrPanelView alloc]
        initWithFrame:NSMakeRect(0, 0, (CGFloat)w, (CGFloat)h)];
    pv->core      = v->core;
    pv->logical_w = w;
    pv->logical_h = h;
    pv->scale     = parentView.window ? parentView.window.backingScaleFactor : 1.0;
    [pv rebuildSurface];

    [parentView addSubview:pv];
    v->view = pv;
    return v;
}

void otr_view_destroy(OtrView* v)
{
    if (!v) return;
    if (v->view) {
        [v->view removeFromSuperview];
        if (v->view->cr)   cairo_destroy(v->view->cr);
        if (v->view->surf) cairo_surface_destroy(v->view->surf);
        v->view->core = NULL;      /* the core outlives the view by one line */
        [v->view release];
    }
    if (v->core) otr_core_destroy(v->core);
    free(v);
}

void otr_view_set_value(OtrView* v, uint32_t port, float value)
{
    if (!v || !v->core) return;
    otr_core_set_value(v->core, port, value);
}

void otr_view_idle(OtrView* v)
{
    /* Cocoa runs its own event loop, so unlike X11 there is nothing to pump
       here -- the timer's only job is to turn a value change into a repaint. */
    if (v && v->view && v->core && otr_core_dirty(v->core))
        [v->view setNeedsDisplay:YES];
}

void otr_view_size(OtrView* v, uint32_t* w, uint32_t* h)
{
    /* The core answers this with or without an instance, so there is no second
       copy of the panel's dimensions to fall out of step. There was one, and it
       did: 1680x724 against a real 1672x726, which opened the window 8px wide
       and 2px short of the panel it was framing. */
    otr_core_size(v ? v->core : NULL, w, h);
}

void otr_view_show(OtrView* v, int visible)
{
    if (v && v->view) [v->view setHidden:(visible ? NO : YES)];
}
