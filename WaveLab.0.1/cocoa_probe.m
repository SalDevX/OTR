/* cocoa_probe -- does REAPER on macOS actually embed an LV2 ui:CocoaUI?
 *
 * WHY THIS EXISTS BEFORE THE REAL PORT. A whole Gtk3UI was once written for
 * this plugin and REAPER silently ignored it: on Linux it embeds ui:X11UI and
 * nothing else, and it does not say so, it just shows the generic panel. That
 * cost a rewrite. macOS is the same gamble with a different UI type, so this
 * answers it for the price of an afternoon instead of a week.
 *
 * It deliberately proves BOTH directions of the host handshake:
 *
 *   host -> UI   port_event() paints the live Drive value as a bar
 *   UI -> host   a click writes Drive back, so the DSP must audibly change
 *
 * If the panel appears and dragging changes the sound, the full port is worth
 * doing. If REAPER shows its generic sliders instead, it does not embed
 * CocoaUI and no amount of drawing code would have helped.
 *
 * NOT the real GUI, and not a starting point for it -- it draws with Core
 * Graphics, whereas the real port keeps the 762 existing cairo calls. This is
 * a load-bearing question answered with as little code as possible.
 *
 * BUILD (universal, both architectures):
 *
 *   clang -O2 -Wall -dynamiclib -ObjC \
 *         -arch x86_64 -arch arm64 \
 *         -I include \
 *         cocoa_probe.m -o WaveLab_v1_cocoa.dylib \
 *         -framework Cocoa
 *
 * Then regenerate the TTL so the bundle declares it:
 *
 *   python3 mkmacos_ttl.py --cocoa WaveLab_v1_cocoa.dylib <outdir>
 */
#import <Cocoa/Cocoa.h>

#include <lv2/core/lv2.h>
#include <lv2/ui/ui.h>

#define OTR_URI      "urn:saldev:otrwavelab_v1"
/* One canonical macOS UI URI, shared by this probe and the real
   port that replaces it. Guessing it from the binary NAME was a
   bug: the TTL said #cocoa while the binary exported #cocoaprobe,
   and the host would simply not have found the UI. */
#define OTR_PROBE_UI OTR_URI "#cocoa"

#define P_DRIVE 7           /* the Drive pot: 0..1, and audible immediately */

@interface OTRProbeView : NSView
@property (nonatomic, assign) float drive;
@property (nonatomic, assign) BOOL  gotPortEvent;
@property (nonatomic, assign) LV2UI_Write_Function write;
@property (nonatomic, assign) LV2UI_Controller controller;
@end

@implementation OTRProbeView

/* Top-left origin, matching every other bit of drawing code in this project. */
- (BOOL)isFlipped { return YES; }

- (void)drawRect:(NSRect)dirty
{
    (void)dirty;
    const NSRect b = self.bounds;

    [[NSColor colorWithCalibratedRed:0.07 green:0.08 blue:0.07 alpha:1.0] setFill];
    NSRectFill(b);

    /* An unmistakable frame: if this is on screen, the host embedded an
       NSView handed to it by an LV2 plugin, which is the whole question. */
    [[NSColor colorWithCalibratedRed:0.90 green:0.70 blue:0.15 alpha:1.0] setStroke];
    NSBezierPath* frame = [NSBezierPath bezierPathWithRect:
        NSInsetRect(b, 6.0, 6.0)];
    [frame setLineWidth:3.0];
    [frame stroke];

    NSMutableParagraphStyle* ps =
        [[[NSParagraphStyle defaultParagraphStyle] mutableCopy] autorelease];
    [ps setAlignment:NSTextAlignmentCenter];
    NSDictionary* attr = @{
        NSFontAttributeName: [NSFont monospacedSystemFontOfSize:13.0
                                                         weight:NSFontWeightRegular],
        NSForegroundColorAttributeName: [NSColor colorWithCalibratedRed:0.80
                                                                 green:0.84
                                                                  blue:0.80
                                                                 alpha:1.0],
        NSParagraphStyleAttributeName: ps
    };
    NSString* msg = [NSString stringWithFormat:
        @"CocoaUI embedded\n\n"
         "Drive %.2f  (%@)\n\n"
         "click left/right to set Drive\n"
         "the sound must change",
        self.drive,
        self.gotPortEvent ? @"from host" : @"no port_event yet"];
    [msg drawInRect:NSInsetRect(b, 20.0, 24.0) withAttributes:attr];

    /* Live value as a bar, so a host->UI update is visible at a glance. */
    const CGFloat bw = b.size.width - 60.0;
    NSRect track = NSMakeRect(30.0, b.size.height - 54.0, bw, 14.0);
    [[NSColor colorWithCalibratedRed:0.15 green:0.16 blue:0.15 alpha:1.0] setFill];
    NSRectFill(track);
    NSRect fill = track;
    fill.size.width = bw * (self.drive < 0.0f ? 0.0f :
                            (self.drive > 1.0f ? 1.0f : self.drive));
    [[NSColor colorWithCalibratedRed:0.25 green:0.75 blue:0.30 alpha:1.0] setFill];
    NSRectFill(fill);
}

/* UI -> host. If the sound changes, the write path works. */
- (void)mouseDown:(NSEvent*)e
{
    const NSPoint p = [self convertPoint:[e locationInWindow] fromView:nil];
    float v = (float)(p.x / (self.bounds.size.width > 1.0 ?
                             self.bounds.size.width : 1.0));
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    self.drive = v;
    if (self.write) {
        self.write(self.controller, (uint32_t)P_DRIVE, sizeof(float), 0, &v);
    }
    [self setNeedsDisplay:YES];
}

@end

/* ---- LV2 UI descriptor ---------------------------------------------- */

typedef struct { OTRProbeView* view; } Probe;

static LV2UI_Handle probe_instantiate(const LV2UI_Descriptor* d,
                                      const char* plugin_uri,
                                      const char* bundle_path,
                                      LV2UI_Write_Function write,
                                      LV2UI_Controller controller,
                                      LV2UI_Widget* widget,
                                      const LV2_Feature* const* features)
{
    (void)d; (void)plugin_uri; (void)bundle_path; (void)features;

    Probe* p = (Probe*)calloc(1, sizeof(Probe));
    if (!p) return NULL;

    OTRProbeView* v = [[OTRProbeView alloc]
        initWithFrame:NSMakeRect(0.0, 0.0, 420.0, 200.0)];
    v.write      = write;
    v.controller = controller;
    v.drive      = 0.5f;              /* the plugin's own default */
    p->view      = v;

    /* For ui:CocoaUI the widget IS the NSView. The host retains and parents
       it; ui:parent is not required the way it is for X11. */
    *widget = (LV2UI_Widget)v;
    return (LV2UI_Handle)p;
}

static void probe_cleanup(LV2UI_Handle h)
{
    Probe* p = (Probe*)h;
    if (!p) return;
    [p->view release];
    free(p);
}

/* host -> UI */
static void probe_port_event(LV2UI_Handle h, uint32_t port, uint32_t size,
                             uint32_t format, const void* buffer)
{
    Probe* p = (Probe*)h;
    if (!p || format != 0 || size != sizeof(float)) return;
    if (port == (uint32_t)P_DRIVE) {
        p->view.drive = *(const float*)buffer;
        p->view.gotPortEvent = YES;
        [p->view setNeedsDisplay:YES];
    }
}

static const void* probe_extension_data(const char* uri)
{
    (void)uri;
    return NULL;        /* no idle interface: Cocoa drives its own run loop */
}

static const LV2UI_Descriptor probe_descriptor = {
    OTR_PROBE_UI,
    probe_instantiate,
    probe_cleanup,
    probe_port_event,
    probe_extension_data
};

LV2_SYMBOL_EXPORT
const LV2UI_Descriptor* lv2ui_descriptor(uint32_t index)
{
    return index == 0 ? &probe_descriptor : NULL;
}
