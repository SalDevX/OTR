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

#include <math.h>

#include <cairo/cairo.h>

#include <clap/clap.h>

#include "otr_view.h"
#include "otr_gui_core.h"

/* ---- the view -------------------------------------------------------- */

/* Zoom limits. Below ~0.45 the 8pt legends stop being readable at all, and
   above 2.0 the buffers get large enough to matter (a 2x panel is already
   3344x1452 and 19 MB) for no gain on any display that exists. */
#define OTR_ZOOM_MIN 0.45
#define OTR_ZOOM_MAX 2.00

@interface OtrPanelView : NSView
{
@public
    OtrCore*         core;
    cairo_surface_t* surf;      /* image surface, sized in PIXELS  */
    cairo_t*         cr;
    uint32_t         logical_w, logical_h;   /* the panel's design size */
    double           backing;   /* 1.0, or 2.0 on Retina */
    double           zoom;      /* user/host size; 1.0 = designed size */
    int              settingFrame;   /* re-entry guard for applyFrame */
    NSTrackingArea*  tracking;

    /* Resize grip. dragging is set only while the grip itself is held, so a
       drag that begins on a knob can never turn into a resize. */
    int              dragging;
    NSPoint          dragOrigin;     /* window coords where the drag began */
    double           dragZoom0;      /* zoom at that moment */
    OtrViewResizeFn  resizeFn;
    void*            resizeUd;
    int              gripHot;        /* pointer is near the corner */
}
- (void)rebuildSurface;
- (double)pointScale;           /* points per logical unit  = zoom */
- (double)clampZoom:(double)z;
@end

@implementation OtrPanelView

/* Top-left origin, so mouse coordinates arrive in the same frame of reference
   the panel has always used under X11 and no call site has to be adjusted. */
- (BOOL)isFlipped            { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
/* Without this the first click on the panel is eaten by the host bringing its
   window forward, which reads as a knob that ignores you. */
- (BOOL)acceptsFirstMouse:(NSEvent*)e { (void)e; return YES; }

/* Grip size in POINTS, so it stays the same physical size at every zoom --
   a grip that shrank with the panel would be hardest to grab exactly when the
   panel is smallest and you most want to enlarge it. */
#define OTR_GRIP_PT 16.0

- (double)pointScale { return self->zoom > 0.0 ? self->zoom : 1.0; }

- (BOOL)inGrip:(NSPoint)viewPt
{
    /* viewPt is in POINTS (pre-division), matching self.bounds. */
    const CGFloat w = self.bounds.size.width, h = self.bounds.size.height;
    return (viewPt.x >= w - OTR_GRIP_PT && viewPt.y >= h - OTR_GRIP_PT);
}

/* Three diagonal strokes in the bottom-right corner, drawn by the VIEW over
   the finished panel rather than by the drawing core -- this is a macOS-only
   affordance and the shared panel must stay byte-identical on Linux, where
   the host negotiates size properly and no grip is wanted. */
- (void)drawGrip
{
    const CGFloat w = self.bounds.size.width, h = self.bounds.size.height;
    /* Engraved rather than a single colour: the panel's bottom-right corner is
       pale tolex on this skin and near-black on others, and a plain white grip
       at any sensible alpha disappeared completely against the cream. A dark
       stroke with a light one offset a point below it reads on both, which is
       why every OS draws its own grips this way. */
    for (int pass = 0; pass < 2; pass++) {
        NSBezierPath* pth = [NSBezierPath bezierPath];
        const CGFloat off = pass ? 0.0 : 1.0;
        for (int i = 1; i <= 3; i++) {
            const CGFloat d = (CGFloat)i * 4.5 + 1.0;
            [pth moveToPoint:NSMakePoint(w - d + off, h - 2.0 + off)];
            [pth lineToPoint:NSMakePoint(w - 2.0 + off, h - d + off)];
        }
        [pth setLineWidth:1.2];
        if (pass) [[NSColor colorWithCalibratedWhite:1.00 alpha:0.75] set];
        else      [[NSColor colorWithCalibratedWhite:0.00 alpha:0.55] set];
        [pth stroke];
    }
}

/* Every zoom goes through here, from any direction: auto-fit, a restored
   session, a drag, or a host calling set_size. Besides the usable range it
   clamps to what the SCREEN can actually show, and that last part is not
   belt-and-braces -- it is what makes the AU behave.
 *
 * clap-wrapper's AUv2 view sizes itself from get_size(), calls set_parent(),
 * and then calls set_size() again with the size it captured BEFORE parenting:
 *
 *     size = get_size();                  // 1672x726, no view exists yet
 *     [super initWithFrame:size];
 *     gui->set_parent(...);               // auto-fit happens here -> 0.837
 *     gui->set_size(plugin, size.width, size.height);   // stale 1672x726
 *
 * so the auto-fit was computed correctly and then immediately overwritten,
 * and the panel went back to being wider than the display. The CLAP and VST3
 * views never make that call, which is exactly why the AU alone did not
 * resize. Refusing a size the screen cannot show makes the stale call a
 * no-op instead of a regression, and is the honest rule regardless: there is
 * no display on which presenting a panel larger than the screen is right. */
- (double)clampZoom:(double)z
{
    if (!(z > 0.0)) return [self pointScale];          /* also catches NaN */
    if (z < OTR_ZOOM_MIN) z = OTR_ZOOM_MIN;
    if (z > OTR_ZOOM_MAX) z = OTR_ZOOM_MAX;

    NSScreen* scr = self.window ? self.window.screen : [NSScreen mainScreen];
    if (scr) {
        const NSRect vis = scr.visibleFrame;
        /* Margins for the host's own window chrome -- an FX window is a title
           bar and a toolbar wrapped around us, not a bare panel. */
        if (vis.size.width > 41.0 && self->logical_w) {
            const double f = (vis.size.width - 40.0) / (double)self->logical_w;
            if (z > f) z = f;
        }
        if (vis.size.height > 81.0 && self->logical_h) {
            const double f = (vis.size.height - 80.0) / (double)self->logical_h;
            if (z > f) z = f;
        }
    }
    return z < OTR_ZOOM_MIN ? OTR_ZOOM_MIN : z;
}

- (void)rebuildSurface
{
    if (self->cr)   { cairo_destroy(self->cr); self->cr = NULL; }
    if (self->surf) { cairo_surface_destroy(self->surf); self->surf = NULL; }
    if (!self->core) return;

    /* THE one place the two scales are combined. The core renders at device
       resolution, so it is told zoom * backing and nothing else in the program
       has to think about Retina again. */
    const double dev = [self pointScale] * (self->backing > 0 ? self->backing : 1.0);
    otr_core_set_scale(self->core, dev);

    /* Ask the core how big that made it rather than recomputing the product
       here. It rounds up, and a destination one pixel short of the source
       crops the last row -- which at fractional zoom is a visible dark edge
       along the bottom of the panel. */
    uint32_t pw = 0, ph = 0;
    otr_core_pixel_size(self->core, &pw, &ph);
    if (pw == 0 || ph == 0) return;

    /* RGB24 rather than ARGB32: the panel is opaque, and skipping the alpha
       channel avoids premultiplication entirely on the way to CGImage. */
    self->surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, (int)pw, (int)ph);
    self->cr   = cairo_create(self->surf);
    /* No cairo_scale here any more: the core now renders at full device
       resolution, so this is a 1:1 receiver. Scaling it as well would draw
       the panel twice as large and was exactly the bug that made the macOS
       panel a blurry 2x upscale of a 1672x726 bitmap. */
}

/* Frame in POINTS, derived from the zoom. Everything else follows this. */
- (void)applyFrame
{
    const double z = [self pointScale];
    NSRect f = self.frame;
    f.size.width  = (CGFloat)(self->logical_w * z);
    f.size.height = (CGFloat)(self->logical_h * z);
    self->settingFrame = 1;
    [self setFrame:f];
    self->settingFrame = 0;
    [self rebuildSurface];
    [self setNeedsDisplay:YES];
}

/* A host may resize the view directly instead of going through clap.gui --
   AppKit autoresizing does it without asking anyone. Follow it: derive the
   zoom back out of the width we were given, so the panel fills the container
   rather than sitting at its old size inside a new one. Width leads because
   the panel is far wider than it is tall and width always runs out first.
   The guard keeps applyFrame's own setFrame: from coming back round. */
- (void)setFrameSize:(NSSize)newSize
{
    if (self->settingFrame || !self->core || self->logical_w == 0 ||
        newSize.width < 1.0) {
        [super setFrameSize:newSize];
        return;
    }

    /* Width leads and the height is derived, never accepted: the panel is an
       absolute-coordinate layout and a host that stretches one axis -- which
       an autoresizing mask will do without asking anyone -- would otherwise
       leave the frame a different shape from the pixels drawn into it, and
       drawRect would scale the blit to fit and skew the whole panel. */
    const double z = [self clampZoom:(newSize.width / (double)self->logical_w)];
    self->settingFrame = 1;
    [super setFrameSize:NSMakeSize((CGFloat)(self->logical_w * z),
                                   (CGFloat)(self->logical_h * z))];
    self->settingFrame = 0;

    if (fabs(z - [self pointScale]) < 1e-6) return;
    self->zoom = z;
    [self rebuildSurface];
    [self setNeedsDisplay:YES];
}

- (void)viewDidMoveToWindow
{
    [super viewDidMoveToWindow];
    if (self.window) [self watchAncestors];
}

- (void)viewDidChangeBackingProperties
{
    [super viewDidChangeBackingProperties];
    const double s = self.window ? self.window.backingScaleFactor : 1.0;
    if (s != self->backing) {
        self->backing = s;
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

    /* Only when the pointer is near it, or while it is being dragged. A
       permanent grip is clutter on an amplifier panel -- the whole point of
       the photographic skin is that it looks like hardware, and hardware does
       not have a resize corner. Hidden until wanted, it costs nothing to look
       at and is still found by anyone who tries the corner. */
    if (self->resizeFn && (self->gripHot || self->dragging)) [self drawGrip];
}

/* ---- input ----------------------------------------------------------- */

/* Event point -> LOGICAL panel coordinates. The core hit-tests against the
   panel's design coordinates, which is the whole reason none of the drawing
   or hit-testing code below had to learn about zoom: it is undone here, once,
   at the boundary. Forget this division and the knobs still turn -- just not
   the ones under the pointer, which reads as a panel that ignores you. */
- (NSPoint)ptFor:(NSEvent*)e
{
    const NSPoint p = [self convertPoint:[e locationInWindow] fromView:nil];
    const double z = [self pointScale];
    return NSMakePoint(p.x / z, p.y / z);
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
    /* The grip is checked in POINTS, before ptFor: divides by the zoom, and
       it is checked FIRST so a press there never reaches the panel. */
    if (self->resizeFn) {
        const NSPoint raw = [self convertPoint:[e locationInWindow] fromView:nil];
        if ([self inGrip:raw]) {
            if (e.clickCount >= 2) {          /* double-click: back to fitted */
                const double z = [self clampZoom:OTR_ZOOM_MAX];
                self->zoom = z;
                [self applyFrame];
                self->resizeFn(self->resizeUd,
                               (uint32_t)(self->logical_w * z + 0.5),
                               (uint32_t)(self->logical_h * z + 0.5));
                return;
            }
            self->dragging   = 1;
            self->dragOrigin = [e locationInWindow];
            self->dragZoom0  = [self pointScale];
            return;
        }
    }
    const NSPoint p = [self ptFor:e];
    otr_core_mouse_down(self->core, p.x, p.y, 1, (int)e.clickCount,
                        (e.modifierFlags & NSEventModifierFlagShift) ? 1 : 0);
    [self setNeedsDisplay:YES];
}
- (void)rightMouseDown:(NSEvent*)e
{
    const NSPoint p = [self ptFor:e];
    otr_core_mouse_down(self->core, p.x, p.y, 3, (int)e.clickCount,
                        (e.modifierFlags & NSEventModifierFlagShift) ? 1 : 0);
    [self setNeedsDisplay:YES];
}
- (void)mouseUp:(NSEvent*)e
{
    if (self->dragging) { self->dragging = 0; return; }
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
    if (self->dragging) {
        /* Width leads, as everywhere else, and the zoom is taken from the
           TOTAL travel since the press rather than accumulated per event --
           accumulating drifts, and the drift is worst during exactly the slow
           careful drag someone makes when they are trying to land on a size. */
        const NSPoint now = [e locationInWindow];
        const double dx = now.x - self->dragOrigin.x;
        const double want = (double)self->logical_w * self->dragZoom0 + dx;
        const double z = [self clampZoom:(want / (double)self->logical_w)];
        if (fabs(z - [self pointScale]) > 1e-6) {
            self->zoom = z;
            [self applyFrame];
            /* Ask the host for the room. In the AU this is the whole
               mechanism; in CLAP and VST3 it is merely the tidy way to keep
               the window and the panel agreeing after a plugin-side change. */
            if (self->resizeFn)
                self->resizeFn(self->resizeUd,
                               (uint32_t)(self->logical_w * z + 0.5),
                               (uint32_t)(self->logical_h * z + 0.5));
        }
        return;
    }
    const NSPoint p = [self ptFor:e];
    otr_core_mouse_move(self->core, p.x, p.y, otr_buttons_held(e),
                        (e.modifierFlags & NSEventModifierFlagShift) ? 1 : 0);
    [self setNeedsDisplay:YES];
}
- (void)rightMouseDragged:(NSEvent*)e { [self mouseDragged:e]; }
- (void)mouseMoved:(NSEvent*)e
{
    if (self->resizeFn) {
        const NSPoint raw = [self convertPoint:[e locationInWindow] fromView:nil];
        /* A generous approach zone so the grip appears before the pointer is
           on top of it -- fading in only once you are already inside a 16pt
           square would be a hint that arrives too late to be a hint. */
        const CGFloat vw = self.bounds.size.width, vh = self.bounds.size.height;
        const int hot = (raw.x >= vw - 3.0 * OTR_GRIP_PT &&
                         raw.y >= vh - 3.0 * OTR_GRIP_PT);
        if (hot != self->gripHot) {
            self->gripHot = hot;
            [self setNeedsDisplay:YES];
        }
        if ([self inGrip:raw]) { [[NSCursor crosshairCursor] set]; return; }
        [[NSCursor arrowCursor] set];
    }
    const NSPoint p = [self ptFor:e];
    otr_core_mouse_move(self->core, p.x, p.y, 0,
                        (e.modifierFlags & NSEventModifierFlagShift) ? 1 : 0);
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
/* Subscribe to the ancestors' size changes. Not a diagnostic: on REAPER/macOS
   this is the ONLY notice the panel gets that the user is resizing the host
   window, because SWELL sizes its child views explicitly and no autoresizing
   mask is ever consulted. See ancestorResized: below.

   Re-registers from scratch every time, because a view that is re-parented --
   which a host does freely when it re-docks or floats a window -- would
   otherwise accumulate a subscription per move and handle each resize several
   times over. */
- (void)watchAncestors
{
    NSNotificationCenter* nc = [NSNotificationCenter defaultCenter];
    [nc removeObserver:self name:NSViewFrameDidChangeNotification object:nil];

    NSView* v = self;
    for (int i = 0; i < 3 && v; i++) {
        v = [v superview];
        if (!v) break;
        [v setPostsFrameChangedNotifications:YES];
        [nc addObserver:self selector:@selector(ancestorResized:)
                   name:NSViewFrameDidChangeNotification object:v];
    }
}

/* Take a container size and fit the panel into it, preserving the aspect --
   whichever dimension runs out first decides. Host-initiated, so it
   deliberately does NOT call resizeFn: the host already has the size it wants,
   and telling it again turns a resize into a feedback loop fighting the drag. */
- (void)fitToContainer:(NSSize)sz
{
    if (!self->core || !self->logical_w || !self->logical_h) return;
    if (sz.width < 1.0 || sz.height < 1.0) return;

    double z = sz.width / (double)self->logical_w;
    const double zh = sz.height / (double)self->logical_h;
    if (zh < z) z = zh;
    z = [self clampZoom:z];
    if (fabs(z - [self pointScale]) < 1e-4) return;

    self->zoom = z;
    [self applyFrame];
}

/* An ancestor changed size. This is how the panel follows a host window drag,
   and it exists because the obvious mechanism does not work here.
 *
 * REAPER on macOS is SWELL, its own Win32 compatibility layer: the views above
 * us are REAPERSwell_hwnd objects emulating HWNDs, sized by explicit calls, so
 * the autoresizing mask clap-wrapper sets on its view is never consulted.
 * Measured during a real drag:
 *
 *     ANCESTOR REAPERSwell_hwnd -> 1627x792   (ours 1400x608)
 *     ANCESTOR REAPERSwell_hwnd -> 1388x763   (ours 1400x608)
 *
 * -- the host resizing continuously while the wrapper's view, and so ours,
 * never moved. The host IS reporting the drag; it was being reported one level
 * above where anything was listening. AUv2 having no resize protocol is true
 * and turned out not to matter: the view hierarchy says it anyway. */
- (void)ancestorResized:(NSNotification*)n
{
    NSView* src = [n object];
    NSView* sup = [self superview];
    if (!sup || self->dragging) return;      /* our own grip drag wins */

    if (src == sup) {                        /* CLAP/VST3: parent follows */
        [self fitToContainer:sup.bounds.size];
        return;
    }
    /* Only the container that directly holds our superview is meaningful --
       higher ancestors include the window frame and its chrome, whose size is
       not the room we were given. */
    if ([sup superview] != src) return;

    /* Never drive a window's content view. Its size belongs to the window and
       AppKit maintains it; the inert view this is written for is a plugin
       wrapper sitting inside a host's container, never the content view
       itself. Without this the rule reaches one level too far the moment the
       hierarchy is shallower than REAPER's -- as it is in the render test,
       where the parent IS the content view. */
    if (sup.window && sup == sup.window.contentView) {
        [self fitToContainer:sup.bounds.size];
        return;
    }

    /* The AU case. Our superview is clap-wrapper's view and it is inert: the
       host resized around it and it did not follow. Nothing else will move it,
       so move it, and clap-wrapper's own setFrame: hook then reports the new
       size back through clap.gui, which is exactly the path it was written
       for and never got to take. */
    const NSSize want = src.bounds.size;
    if (fabs(sup.frame.size.width  - want.width)  > 1.0 ||
        fabs(sup.frame.size.height - want.height) > 1.0) {
        NSRect f = sup.frame;
        f.size = want;
        f.origin = NSMakePoint(0, 0);
        [sup setFrame:f];
    }
    [self fitToContainer:want];
}

- (void)mouseExited:(NSEvent*)e
{
    (void)e;
    if (self->gripHot) { self->gripHot = 0; [self setNeedsDisplay:YES]; }
}

/* NSNotificationCenter does not retain its observers, so a view that dies
   while still subscribed leaves it holding a freed pointer -- and the next
   host window resize sends a message to it. Nothing about that failure points
   back here, which is why it is worth being explicit about. */
- (void)dealloc
{
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    if (self->tracking) {
        [self removeTrackingArea:self->tracking];
        [self->tracking release];
        self->tracking = nil;
    }
    [super dealloc];
}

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
             options:(NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
                      NSTrackingActiveInKeyWindow |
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
    NSTimer*      tick;          /* only when the host provides no timer */
};

const char* otr_view_api(void) { return CLAP_WINDOW_API_COCOA; }

/* Largest zoom at which logical w x h fits avail_w x avail_h, clamped. A zero
   available dimension is "unconstrained" rather than "no room", because that
   is what a host that has not sized its container yet reports, and treating
   it as no room would collapse the panel to its minimum. */
static double otr_view_zoom_to_fit_px(uint32_t lw, uint32_t lh,
                                      uint32_t avail_w, uint32_t avail_h)
{
    double z = OTR_ZOOM_MAX;
    if (avail_w > 0 && lw > 0) { const double f = (double)avail_w / (double)lw; if (f < z) z = f; }
    if (avail_h > 0 && lh > 0) { const double f = (double)avail_h / (double)lh; if (f < z) z = f; }
    if (z > OTR_ZOOM_MAX) z = OTR_ZOOM_MAX;
    if (z < OTR_ZOOM_MIN) z = OTR_ZOOM_MIN;
    return z;
}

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
    pv->backing   = parentView.window ? parentView.window.backingScaleFactor : 1.0;
    pv->zoom      = 1.0;

    /* AUTO-FIT, against the container the host actually handed over and the
       screen behind it -- not against the OS display-scaling preference,
       which says nothing about how much room this particular window got.
       REAPER opens its FX window at 1024 points wide on a 15" MacBook, so a
       1672-point panel arrives already clipped by a third; the host is not
       going to grow its window for us, so the panel shrinks to what it was
       given. A container of zero means the host has not sized it yet, in
       which case the screen is the only constraint worth applying. */
    const NSRect pb = parentView.bounds;
    NSScreen* scr = parentView.window ? parentView.window.screen : [NSScreen mainScreen];
    const NSRect vis = scr ? scr.visibleFrame : NSMakeRect(0, 0, 0, 0);

    (void)vis;
    double fit = otr_view_zoom_to_fit_px(w, h,
        (uint32_t)(pb.size.width  > 1 ? pb.size.width  : 0),
        (uint32_t)(pb.size.height > 1 ? pb.size.height : 0));
    /* clampZoom applies the screen limit, so the margins live in exactly one
       place and the auto-fit cannot disagree with what a later set_size gets. */
    pv->zoom = 1.0;
    fit = [pv clampZoom:fit];
    pv->zoom = fit;

    [pv setFrameSize:NSMakeSize((CGFloat)(w * fit), (CGFloat)(h * fit))];
    [pv rebuildSurface];

    /* Follow the container. The AU wrapper gives ITS view a sizable mask so it
       tracks the host window, but that stops at its own frame -- without a
       mask of our own the panel would sit at a fixed size inside a container
       that grows and shrinks around it. setFrameSize: above re-derives the
       zoom and re-imposes the aspect, so the stretch a mask would normally
       cause is corrected on the way through. */
    [pv setAutoresizingMask:(NSViewWidthSizable | NSViewHeightSizable)];

    [parentView addSubview:pv];
    v->view = pv;
    return v;
}

void otr_view_destroy(OtrView* v)
{
    if (!v) return;
    otr_view_stop_tick(v);
    if (v->view) {
        [[NSNotificationCenter defaultCenter] removeObserver:v->view];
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
    if (!v || !v->view || !v->core) return;
    /* The core's clock: spin-button auto-repeat and the bank LED's flash.
       Nothing on macOS called it, so both were frozen here. */
    otr_core_tick(v->core);
    if (otr_core_dirty(v->core))
        [v->view setNeedsDisplay:YES];
}

void otr_view_size(OtrView* v, uint32_t* w, uint32_t* h)
{
    /* The core answers this with or without an instance, so there is no second
       copy of the panel's dimensions to fall out of step. There was one, and it
       did: 1680x724 against a real 1672x726, which opened the window 8px wide
       and 2px short of the panel it was framing. */
    otr_core_size(v ? v->core : NULL, w, h);

    /* Then the zoom, because what the host wants is the size of the window it
       has to provide, not the size the panel was drawn at. */
    if (v && v->view) {
        const double z = [v->view pointScale];
        *w = (uint32_t)((double)*w * z + 0.5);
        *h = (uint32_t)((double)*h * z + 0.5);
    }
}

void otr_view_set_zoom(OtrView* v, double zoom)
{
    if (!v || !v->view) return;
    zoom = [v->view clampZoom:zoom];
    if (fabs(zoom - v->view->zoom) < 1e-9) return;
    v->view->zoom = zoom;
    [v->view applyFrame];
}

double otr_view_get_zoom(OtrView* v)
{
    return (v && v->view) ? [v->view pointScale] : 1.0;
}

void otr_view_start_tick(OtrView* v, unsigned ms, OtrViewTickFn fn, void* userdata)
{
    if (!v || !fn || !ms) return;
    otr_view_stop_tick(v);

    /* NSRunLoopCommonModes, not the default mode. A timer in the default mode
       stops during modal tracking -- which includes dragging the window and
       holding a menu open -- so the meters would freeze for exactly as long as
       the user was interacting with the window and then jump. */
    v->tick = [NSTimer timerWithTimeInterval:(double)ms / 1000.0
                                     repeats:YES
                                       block:^(NSTimer* t) {
                                           (void)t;
                                           fn(userdata);
                                       }];
    [[NSRunLoop mainRunLoop] addTimer:v->tick forMode:NSRunLoopCommonModes];
}

void otr_view_stop_tick(OtrView* v)
{
    if (!v || !v->tick) return;
    /* Invalidate, or it keeps firing into a plugin that has been destroyed --
       the run loop holds the timer, not us. */
    [v->tick invalidate];
    v->tick = nil;
}

void otr_view_set_resize_fn(OtrView* v, OtrViewResizeFn fn, void* userdata)
{
    if (!v || !v->view) return;
    v->view->resizeFn = fn;
    v->view->resizeUd = userdata;
    /* The grip only draws when there is somewhere for it to report to, so a
       host that cannot follow does not get an affordance that does nothing. */
    [v->view setNeedsDisplay:YES];
}

double otr_view_zoom_to_fit(OtrView* v, uint32_t w, uint32_t h)
{
    uint32_t lw = 0, lh = 0;
    otr_core_size(v ? v->core : NULL, &lw, &lh);
    return otr_view_zoom_to_fit_px(lw, lh, w, h);
}

void otr_view_show(OtrView* v, int visible)
{
    if (v && v->view) [v->view setHidden:(visible ? NO : YES)];
}
