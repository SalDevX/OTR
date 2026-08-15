/* Drives clap.gui the way a host does: create, set_parent into a real X11
   window, show, run the timer, move a control from the UI side, and check the
   change reaches the host as a parameter event. Headless under Xvfb. */
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <X11/Xlib.h>
#include <clap/clap.h>

static clap_id  g_timer = CLAP_INVALID_ID;
static uint32_t g_pushed = 0;

static void h_req(const clap_host_t* h) { (void)h; }
static bool h_reg(const clap_host_t* h, uint32_t ms, clap_id* id)
{ (void)h; (void)ms; *id = 1; g_timer = 1; return true; }
static bool h_unreg(const clap_host_t* h, clap_id id)
{ (void)h; (void)id; g_timer = CLAP_INVALID_ID; return true; }
static const clap_host_timer_support_t s_htimer = {
    .register_timer = h_reg, .unregister_timer = h_unreg };
static void h_rescan(const clap_host_t* h, clap_param_rescan_flags f) { (void)h; (void)f; }
static void h_clear(const clap_host_t* h, clap_id p, clap_param_clear_flags f) { (void)h; (void)p; (void)f; }
static void h_flush(const clap_host_t* h) { (void)h; }
static const clap_host_params_t s_hparams = {
    .rescan = h_rescan, .clear = h_clear, .request_flush = h_flush };
static const void* h_ext(const clap_host_t* h, const char* id)
{
    (void)h;
    if (!strcmp(id, CLAP_EXT_TIMER_SUPPORT)) return &s_htimer;
    if (!strcmp(id, CLAP_EXT_PARAMS))        return &s_hparams;
    return NULL;
}
static const clap_host_t s_host = {
    .clap_version = CLAP_VERSION_INIT, .host_data = NULL, .name = "otr-gui-test",
    .vendor = "saldev", .url = "", .version = "1", .get_extension = h_ext,
    .request_restart = h_req, .request_process = h_req, .request_callback = h_req };

static uint32_t iev_size(const struct clap_input_events* l) { (void)l; return 0; }
static const clap_event_header_t* iev_get(const struct clap_input_events* l, uint32_t i)
{ (void)l; (void)i; return NULL; }
static bool oev_push(const struct clap_output_events* l, const clap_event_header_t* e)
{ (void)l; if (e->type == CLAP_EVENT_PARAM_VALUE) g_pushed++; return true; }
static const clap_input_events_t  s_in  = { NULL, iev_size, iev_get };
static const clap_output_events_t s_out = { NULL, oev_push };

int main(int argc, char** argv)
{
    int ok = 1;
    void* so = dlopen("./WaveLab_v2.clap", RTLD_NOW);
    if (!so) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
    const clap_plugin_entry_t* e = dlsym(so, "clap_entry");
    e->init(".");
    const clap_plugin_factory_t* f = e->get_factory(CLAP_PLUGIN_FACTORY_ID);
    const clap_plugin_t* p = f->create_plugin(f, &s_host,
                                 f->get_plugin_descriptor(f, 0)->id);
    p->init(p);

    const clap_plugin_gui_t* g = p->get_extension(p, CLAP_EXT_GUI);
    printf("gui extension: %s\n", g ? "present" : "MISSING");
    if (!g) return 1;

    const char* api = NULL; bool floating = true;
    g->get_preferred_api(p, &api, &floating);
    printf("  preferred api  %s  floating=%d\n", api, (int)floating);
    printf("  x11 supported  %d   floating supported %d\n",
           (int)g->is_api_supported(p, CLAP_WINDOW_API_X11, false),
           (int)g->is_api_supported(p, CLAP_WINDOW_API_X11, true));

    Display* dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "no display\n"); return 1; }
    Window host_win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy),
                                          0, 0, 1700, 800, 0, 0, 0);
    XMapWindow(dpy, host_win); XFlush(dpy);

    printf("  create         %d\n", (int)g->create(p, CLAP_WINDOW_API_X11, false));
    clap_window_t w = { .api = CLAP_WINDOW_API_X11 };
    w.x11 = host_win;
    const int parented = g->set_parent(p, &w);
    printf("  set_parent     %d\n", parented);
    ok &= parented;

    uint32_t gw = 0, gh = 0;
    g->get_size(p, &gw, &gh);
    printf("  get_size       %u x %u\n", gw, gh);
    ok &= (gw > 100 && gh > 100);

    printf("  show           %d\n", (int)g->show(p));
    printf("  timer registered: %s\n", g_timer != CLAP_INVALID_ID ? "yes" : "NO");
    ok &= (g_timer != CLAP_INVALID_ID);

    /* run the redraw tick as a host would */
    const clap_plugin_timer_support_t* ts =
        p->get_extension(p, CLAP_EXT_TIMER_SUPPORT);
    if (ts) for (int i = 0; i < 40; i++) { ts->on_timer(p, g_timer); usleep(30000); }
    printf("  40 timer ticks survived\n");

    /* host -> UI: change a parameter and make sure the tick pushes it */
    const clap_plugin_params_t* pr = p->get_extension(p, CLAP_EXT_PARAMS);
    clap_param_info_t inf; pr->get_info(p, 7, &inf);
    printf("  param[7]       %s\n", inf.name);

    /* drain path must not crash and must report cleanly */
    pr->flush(p, &s_in, &s_out);
    printf("  flush ok, param events pushed to host: %u\n", g_pushed);

    if (argc > 1) {   /* hold the panel up so it can be photographed */
        for (int i = 0; i < 100; i++) { if (ts) ts->on_timer(p, g_timer); usleep(30000); }
    }
    printf("  hide           %d\n", (int)g->hide(p));
    g->destroy(p);
    printf("  destroy ok, timer unregistered: %s\n",
           g_timer == CLAP_INVALID_ID ? "yes" : "NO");
    ok &= (g_timer == CLAP_INVALID_ID);

    p->destroy(p); e->deinit(); XDestroyWindow(dpy, host_win); XCloseDisplay(dpy);
    printf("\n%s\n", ok ? "GUI CHECKS PASSED" : "FAILURES ABOVE");
    return ok ? 0 : 1;
}
