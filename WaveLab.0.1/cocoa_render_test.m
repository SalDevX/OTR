/* cocoa_render_test -- load the built .clap and photograph its panel.
 *
 * WHY. The macOS GUI cannot be checked by reading code and it cannot be
 * checked by loading the plugin in a DAW over ssh. Everything upstream of the
 * pixels can be perfect -- cairo linked, the view created, the timer running --
 * and the panel can still come up blank, or black, or with every knob at zero.
 * That last one actually happened on Linux: a URID of 0 collided with the
 * control-port format code and the whole panel drew at zero. It was found by
 * LOOKING at a render, not by reading the source, which had no visible defect.
 *
 * So this drives the real artifact through the real host handshake --
 * dlopen -> clap_entry -> factory -> clap.gui -> set_parent -> draw -- and
 * writes what the NSView actually produced to a PNG.
 *
 * It also proves two things nothing else here can:
 *   - the SKIN loads, which exercises otr_entry_init()'s bundle-path mapping
 *     into Contents/Resources;
 *   - TEXT renders, which is the whole reason the quartz FONT backend has to
 *     be compiled in. Without it cairo_show_text draws nothing at all and
 *     fails silently -- every label and number would simply be absent.
 *
 * MUST RUN IN THE GUI SESSION. An ssh session is a Background launchd session
 * with no window server, and AppKit drawing there gets you nothing:
 *
 *   sudo launchctl asuser $(id -u) ./cocoa_render_test <bundle.clap> out.png
 *
 * BUILD:
 *   clang -O2 -ObjC -I sdkbundle/clap/include \
 *         cocoa_render_test.m -o cocoa_render_test -framework Cocoa
 */
#import <Cocoa/Cocoa.h>

#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <clap/clap.h>

static void host_noop(const clap_host_t* h) { (void)h; }

/* A host that CAN give the plugin room. The grip is only wired when this
   exists, so without it the resize path is never exercised at all. */
static uint32_t g_req_w, g_req_h; static int g_req_n;
static bool host_request_resize(const clap_host_t* h, uint32_t w, uint32_t ht)
{
    (void)h; g_req_w = w; g_req_h = ht; g_req_n++;
    return true;
}
static bool host_res_true(const clap_host_t* h) { (void)h; return true; }
static void host_gui_closed(const clap_host_t* h, bool d) { (void)h; (void)d; }
static const clap_host_gui_t s_host_gui = {
    .resize_hints_changed = host_noop,
    .request_resize       = host_request_resize,
    .request_show         = host_res_true,
    .request_hide         = host_res_true,
    .closed               = host_gui_closed,
};

/* The smallest host that satisfies the handshake. Every extension request is
   declined: the panel must come up without timer support, without params
   flushing, without anything optional, because that is the weakest host it
   will ever meet and it should degrade to "draws correctly, does not tick". */
static const void* host_get_ext(const clap_host_t* h, const char* id)
{
    (void)h;
    if (!strcmp(id, CLAP_EXT_GUI)) return &s_host_gui;
    return NULL;
}

static const clap_host_t s_host = {
    .clap_version    = CLAP_VERSION_INIT,
    .host_data       = NULL,
    .name            = "cocoa_render_test",
    .vendor          = "saldev",
    .url             = "",
    .version         = "1.0",
    .get_extension   = host_get_ext,
    .request_restart = host_noop,
    .request_process = host_noop,
    .request_callback= host_noop,
};

/* An empty event list, which is all process() needs here. */
static uint32_t ev_size(const clap_input_events_t* l) { (void)l; return 0; }
static const clap_event_header_t* ev_get(const clap_input_events_t* l, uint32_t i)
{ (void)l; (void)i; return NULL; }
static bool ev_push(const clap_output_events_t* l, const clap_event_header_t* e)
{ (void)l; (void)e; return true; }

/* A cheap fingerprint of what the panel currently looks like. */
static unsigned long render_hash(NSView* pv)
{
    NSBitmapImageRep* rep = [pv bitmapImageRepForCachingDisplayInRect:pv.bounds];
    if (!rep) return 0;
    [pv cacheDisplayInRect:pv.bounds toBitmapImageRep:rep];
    const unsigned char* b = [rep bitmapData];
    const NSInteger n = [rep bytesPerRow] * [rep pixelsHigh];
    unsigned long h = 1469598103934665603UL;          /* FNV-1a */
    for (NSInteger i = 0; i < n; i += 7) { h ^= b[i]; h *= 1099511628211UL; }
    return h;
}

#define DIE(...) do { fprintf(stderr, "FAIL: " __VA_ARGS__); return 2; } while (0)

int main(int argc, char** argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <plugin.clap> <out.png>\n", argv[0]);
        return 1;
    }
    const char* bundle_path = argv[1];
    const char* out_path    = argv[2];

    @autoreleasepool {
        /* Required before any AppKit drawing, even off-screen. */
        [NSApplication sharedApplication];

        NSBundle* nb = [NSBundle bundleWithPath:
                          [NSString stringWithUTF8String:bundle_path]];
        if (!nb || ![nb executablePath]) DIE("not a bundle: %s\n", bundle_path);

        void* h = dlopen([[nb executablePath] UTF8String], RTLD_LOCAL | RTLD_NOW);
        if (!h) DIE("dlopen: %s\n", dlerror());

        const clap_plugin_entry_t* e = dlsym(h, "clap_entry");
        if (!e) DIE("no clap_entry symbol\n");

        /* The bundle ROOT, exactly as a real host passes it -- this is what
           otr_entry_init() maps into Contents/Resources to find the skin. */
        if (!e->init(bundle_path)) DIE("entry init returned false\n");

        const clap_plugin_factory_t* f = e->get_factory(CLAP_PLUGIN_FACTORY_ID);
        if (!f || f->get_plugin_count(f) == 0) DIE("no plugin factory\n");

        const clap_plugin_descriptor_t* d = f->get_plugin_descriptor(f, 0);
        const clap_plugin_t* p = f->create_plugin(f, &s_host, d->id);
        if (!p) DIE("create_plugin\n");
        if (!p->init(p)) DIE("plugin init\n");
        printf("  plugin      %s\n", d->name);

        const clap_plugin_gui_t* g = p->get_extension(p, CLAP_EXT_GUI);
        if (!g) DIE("plugin exports NO clap.gui -- this build has no GUI\n");

        if (!g->is_api_supported(p, CLAP_WINDOW_API_COCOA, false))
            DIE("cocoa window api not supported\n");
        if (!g->create(p, CLAP_WINDOW_API_COCOA, false)) DIE("gui create\n");

        uint32_t w = 0, ht = 0;
        g->get_size(p, &w, &ht);
        printf("  size        %ux%u\n", w, ht);

        NSRect r = NSMakeRect(0, 0, (CGFloat)w, (CGFloat)ht);
        NSWindow* win = [[NSWindow alloc]
            initWithContentRect:r
                      styleMask:NSWindowStyleMaskBorderless
                        backing:NSBackingStoreBuffered
                          defer:NO];
        NSView* parent = [[NSView alloc] initWithFrame:r];
        [win setContentView:parent];

        clap_window_t cw;
        memset(&cw, 0, sizeof cw);
        cw.api   = CLAP_WINDOW_API_COCOA;
        cw.cocoa = (__bridge void*)parent;
        if (!g->set_parent(p, &cw)) DIE("gui set_parent\n");
        g->show(p);

        NSArray<NSView*>* subs = [parent subviews];
        if ([subs count] == 0) DIE("set_parent added no subview\n");
        NSView* pv = [subs objectAtIndex:0];
        printf("  view        %s %.0fx%.0f\n", [[pv className] UTF8String],
               pv.bounds.size.width, pv.bounds.size.height);

        /* Replay clap-wrapper's AUv2 sequence, which is the ONE host path that
           broke resizing: it calls set_size after set_parent with the size it
           captured before parenting, so a plugin that auto-fits gets its fit
           thrown away. Only the AU does this -- the CLAP and VST3 views do
           not -- which is why the bug looked format-specific. If the panel
           does not hold its fitted size through this, the AU is broken again
           however well the other two behave. */
        const double fitted_w = pv.bounds.size.width;
        g->set_size(p, w, ht);              /* w,ht are the PRE-parent size */
        const double after_w = pv.bounds.size.width;
        printf("  AU replay   set_size(%u,%u) after fit -> %.0fx%.0f\n",
               w, ht, after_w, pv.bounds.size.height);
        if (fabs(after_w - fitted_w) > 1.0)
            DIE("stale set_size resized the panel: %.0f -> %.0f "
                "(the AU would open oversized)\n", fitted_w, after_w);

        /* And the converse: a size the screen CAN take must still be honoured,
           or "resizable" would just mean "always fitted" and the clamp would
           have replaced one stuck size with another. */
        g->set_size(p, 1200, 0);
        printf("  resize down set_size(1200) -> %.0fx%.0f\n",
               pv.bounds.size.width, pv.bounds.size.height);
        if (fabs(pv.bounds.size.width - 1200.0) > 2.0)
            DIE("set_size(1200) did not take: got %.0f\n", pv.bounds.size.width);
        g->set_size(p, w, ht);                    /* back to the fitted size */

        /* Does the panel FOLLOW its container? This is the half we own: the
           host resizes the wrapper's view, AppKit autoresizes ours inside it,
           and setFrameSize: has to turn that into a new zoom. Note AppKit
           uses setFrameSize:/setFrameOrigin: for autoresizing and never
           setFrame:, so an override of the wrong one is silently dead code. */
        g->set_size(p, w, ht);                    /* back to the fitted size */
        {
            const double before = pv.bounds.size.width;
            NSSize ps = parent.frame.size;
            [parent setFrameSize:NSMakeSize(ps.width * 0.75, ps.height * 0.75)];
            const double after = pv.bounds.size.width;
            printf("  container   %.0f -> %.0f  panel %.0f -> %.0f  %s\n",
                   ps.width, ps.width * 0.75, before, after,
                   fabs(after - before) > 1.0 ? "FOLLOWED" : "DID NOT FOLLOW");
        }
        g->set_size(p, w, ht);

        /* THE GRIP. Synthesised events straight into the view, because this is
           the only resize an Audio Unit has and "it compiles" is not evidence
           that a corner drag does anything. Grabs the bottom-right corner and
           drags 200 points left; the panel must shrink and the host must be
           asked for the smaller size. */
        g->set_size(p, w, ht);
        {
            const NSRect vb = pv.bounds;
            const NSPoint gripView = NSMakePoint(vb.size.width - 6.0,
                                                 vb.size.height - 6.0);
            const NSPoint gripWin  = [pv convertPoint:gripView toView:nil];
            const double before = pv.bounds.size.width;
            g_req_n = 0;

            NSEvent* down = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
                location:gripWin modifierFlags:0 timestamp:0
                windowNumber:[win windowNumber] context:nil
                eventNumber:0 clickCount:1 pressure:1.0];
            NSEvent* drag = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDragged
                location:NSMakePoint(gripWin.x - 200.0, gripWin.y)
                modifierFlags:0 timestamp:0
                windowNumber:[win windowNumber] context:nil
                eventNumber:0 clickCount:1 pressure:1.0];
            NSEvent* up = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
                location:NSMakePoint(gripWin.x - 200.0, gripWin.y)
                modifierFlags:0 timestamp:0
                windowNumber:[win windowNumber] context:nil
                eventNumber:0 clickCount:1 pressure:1.0];
            [pv mouseDown:down]; [pv mouseDragged:drag]; [pv mouseUp:up];

            const double after = pv.bounds.size.width;
            printf("  grip drag   panel %.0f -> %.0f, host asked %ux%u (%d time%s)\n",
                   before, after, g_req_w, g_req_h, g_req_n,
                   g_req_n == 1 ? "" : "s");
            if (after >= before - 1.0)
                DIE("grip drag did not resize the panel (%.0f -> %.0f)\n",
                    before, after);
            if (g_req_n == 0)
                DIE("panel resized but never asked the host for the room -- "
                    "in an AU the window would not follow\n");
            if (g_req_w != (uint32_t)(after + 0.5))
                DIE("asked host for %u but panel is %.0f\n", g_req_w, after);

            /* And a press that is NOT on the grip must still reach the panel,
               or the grip would have quietly eaten clicks on the controls
               nearest the corner. */
            const NSPoint midWin = [pv convertPoint:NSMakePoint(vb.size.width / 2,
                                                                vb.size.height / 2)
                                             toView:nil];
            NSEvent* mid = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
                location:midWin modifierFlags:0 timestamp:0
                windowNumber:[win windowNumber] context:nil
                eventNumber:0 clickCount:1 pressure:1.0];
            const double w0 = pv.bounds.size.width;
            [pv mouseDown:mid];
            [pv mouseDragged:drag];
            [pv mouseUp:up];
            if (fabs(pv.bounds.size.width - w0) > 1.0)
                DIE("a drag starting on the PANEL resized it -- the grip is "
                    "swallowing ordinary clicks\n");
            printf("  grip guard  drag from panel centre did not resize: ok\n");
        }
        g->set_size(p, w, ht);

        /* THE METERS. The one thing that only ever travels host -> UI, so it is
           the only thing that stops when the panel has no clock -- which is
           exactly what happens in the AU and the standalone, where
           clap-wrapper's register_timer is `return false;`. Knobs keep working
           there because they repaint from their own mouse handler, so the
           symptom arrives as "the meters are broken" rather than "there are no
           ticks".

           This host declines clap.timer-support too (host_get_ext returns only
           CLAP_EXT_GUI), which makes it precisely the case that was broken: if
           the fallback tick is not running, nothing below changes a pixel. */
        {
            const unsigned long before = render_hash(pv);

            enum { NB = 512 };
            static float inbuf[NB], outbuf[NB];
            float* inp[1]  = { inbuf };
            float* outp[1] = { outbuf };
            clap_audio_buffer_t ab_in, ab_out;
            memset(&ab_in, 0, sizeof ab_in); memset(&ab_out, 0, sizeof ab_out);
            ab_in.data32  = inp;  ab_in.channel_count  = 1;
            ab_out.data32 = outp; ab_out.channel_count = 1;

            clap_input_events_t  ine  = { .ctx = NULL, .size = ev_size, .get = ev_get };
            clap_output_events_t oute = { .ctx = NULL, .try_push = ev_push };

            clap_process_t pr;
            memset(&pr, 0, sizeof pr);
            pr.frames_count       = NB;
            pr.audio_inputs       = &ab_in;   pr.audio_inputs_count  = 1;
            pr.audio_outputs      = &ab_out;  pr.audio_outputs_count = 1;
            pr.in_events          = &ine;     pr.out_events          = &oute;

            if (!p->activate(p, 48000.0, 1, NB)) DIE("activate\n");
            p->start_processing(p);
            for (int blk = 0; blk < 40; blk++) {
                for (int i = 0; i < NB; i++)
                    inbuf[i] = 0.8f * sinf(2.0f * (float)M_PI * 220.0f *
                                           (float)(blk * NB + i) / 48000.0f);
                p->process(p, &pr);
            }
            p->stop_processing(p);

            /* Let the tick run. 0.4s against a 30 ms period is a dozen or so
               firings -- generous, because a test that fails on timing rather
               than on behaviour is worse than no test. */
            [[NSRunLoop currentRunLoop]
                runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.4]];

            const unsigned long after = render_hash(pv);
            printf("  meters      panel %s after 40 blocks of audio\n",
                   before == after ? "UNCHANGED" : "updated");
            if (before == after)
                DIE("the panel never changed after audio -- nothing is driving "
                    "host->UI updates, so the meters are frozen (and host "
                    "automation would not move a knob either)\n");
            p->deactivate(p);
        }

        /* Force the panel through its real drawRect: and keep what came out. */
        NSBitmapImageRep* rep = [pv bitmapImageRepForCachingDisplayInRect:pv.bounds];
        if (!rep) DIE("no bitmap rep\n");
        [pv cacheDisplayInRect:pv.bounds toBitmapImageRep:rep];

        NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG
                                        properties:@{}];
        if (!png || ![png writeToFile:[NSString stringWithUTF8String:out_path]
                           atomically:YES])
            DIE("could not write %s\n", out_path);

        /* A panel that is one flat colour is the classic failure -- a blank
           surface, or a blit with the wrong pixel format. Counting distinct
           colours turns "it wrote a file" into "it drew something". */
        NSUInteger distinct = 0;
        {
            unsigned seen[4096];
            memset(seen, 0, sizeof seen);
            const NSInteger bw = [rep pixelsWide], bh = [rep pixelsHigh];
            for (NSInteger y = 0; y < bh; y += 4)
                for (NSInteger x = 0; x < bw; x += 4) {
                    NSUInteger px[4] = {0,0,0,0};
                    [rep getPixel:px atX:x y:y];
                    const unsigned k = (unsigned)(((px[0] >> 4) << 8) |
                                                  ((px[1] >> 4) << 4) |
                                                   (px[2] >> 4)) & 4095u;
                    if (!seen[k]) { seen[k] = 1; distinct++; }
                }
        }
        printf("  wrote       %s (%ld bytes, %lu distinct colours)\n",
               out_path, (long)[png length], (unsigned long)distinct);

        if (distinct < 8) DIE("panel is essentially blank (%lu colours)\n",
                              (unsigned long)distinct);

        g->destroy(p);
        p->destroy(p);
        e->deinit();
        printf("PASS\n");
    }
    return 0;
}
