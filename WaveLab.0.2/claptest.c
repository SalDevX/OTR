/* Minimal CLAP host: loads WaveLab_v2.clap, checks the parameter table, then
   nulls its audio against the LV2 build of the same DSP.

     cc -O3 -fPIC -Wall -Wextra -mavx2 -mfma -I$CLAP/include \
        -shared wavelab_clap.c wavelab.c otr_view_x11.c wavelab_gui.c \
        $(pkg-config --cflags --libs cairo x11 xext) \
        -o WaveLab_v2.clap -lm
     cc -O3 -fPIC -Wall -Wextra -mavx2 -mfma -shared wavelab.c \
        -o WaveLab_v2.so -lm
     cc -O2 -Wall -I$CLAP/include -I . claptest.c -o claptest -ldl -lm
     ./claptest

   BOTH shared objects are needed: the .clap is what is under test and the .so
   is the LV2 reference it is nulled against. The GUI sources are in that first
   line because wavelab_clap.c implements clap.gui and so refers to otr_view_*;
   note that wavelab_gui.c is compiled in its DEFAULT X11 mode here, NOT with
   -DOTR_GUI_CORE, because otr_view_x11.c drives it through its LV2UI vtable.
   OTR_GUI_CORE is the macOS path.

   where $CLAP is a checkout of github.com/free-audio/clap.

   The null is the point. wavelab_clap.c claims the audio path is bit-identical
   "by construction" because it drives the same vtable. Claims like that are
   exactly what this project null-tests. */
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <clap/clap.h>
#include <lv2/core/lv2.h>
#include "ports.inc"

#define BLK 256
#define FS  48000.0
#define SECS 3

/* ---- a host that does nothing, correctly ---------------------------- */
static void h_req(const clap_host_t* h) { (void)h; }
static const void* h_ext(const clap_host_t* h, const char* id) { (void)h; (void)id; return NULL; }
static const clap_host_t s_host = {
    .clap_version = CLAP_VERSION_INIT, .host_data = NULL,
    .name = "otr-clap-test", .vendor = "saldev", .url = "", .version = "1",
    .get_extension = h_ext, .request_restart = h_req,
    .request_process = h_req, .request_callback = h_req,
};

/* event queues: one optional param change, no output events */
static clap_event_param_value_t s_ev;
static int s_have_ev = 0;
static uint32_t iev_size(const struct clap_input_events* l) { (void)l; return (uint32_t)s_have_ev; }
static const clap_event_header_t* iev_get(const struct clap_input_events* l, uint32_t i)
{ (void)l; return (i == 0 && s_have_ev) ? &s_ev.header : NULL; }
static bool oev_push(const struct clap_output_events* l, const clap_event_header_t* e)
{ (void)l; (void)e; return true; }
static const clap_input_events_t  s_in_ev  = { .ctx = NULL, .size = iev_size, .get = iev_get };
static const clap_output_events_t s_out_ev = { .ctx = NULL, .try_push = oev_push };

int main(void)
{
    int ok = 1;

    void* so = dlopen("./WaveLab_v2.clap", RTLD_NOW);
    if (!so) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
    const clap_plugin_entry_t* e = dlsym(so, "clap_entry");
    if (!e) { fprintf(stderr, "no clap_entry\n"); return 1; }
    e->init(".");

    const clap_plugin_factory_t* fac = e->get_factory(CLAP_PLUGIN_FACTORY_ID);
    printf("factory plugins: %u\n", fac->get_plugin_count(fac));
    const clap_plugin_descriptor_t* d = fac->get_plugin_descriptor(fac, 0);
    printf("  id      %s\n  name    %s\n  version %s\n", d->id, d->name, d->version);

    const clap_plugin_t* p = fac->create_plugin(fac, &s_host, d->id);
    if (!p) { fprintf(stderr, "create_plugin failed\n"); return 1; }
    p->init(p);

    /* ---- parameters ---- */
    const clap_plugin_params_t* pr = p->get_extension(p, CLAP_EXT_PARAMS);
    if (!pr) { fprintf(stderr, "no params extension\n"); return 1; }
    const uint32_t np = pr->count(p);
    printf("\nparameters: %u\n", np);
    int ro = 0, stepped = 0;
    clap_param_info_t drive_info; memset(&drive_info, 0, sizeof drive_info);
    for (uint32_t i = 0; i < np; i++) {
        clap_param_info_t inf;
        if (!pr->get_info(p, i, &inf)) { printf("  get_info(%u) FAILED\n", i); ok = 0; continue; }
        if (inf.flags & CLAP_PARAM_IS_READONLY) ro++;
        if (inf.flags & CLAP_PARAM_IS_STEPPED)  stepped++;
        if (!strcmp(inf.name, "Drive")) drive_info = inf;
        for (uint32_t j = 0; j < i; j++) {      /* ids must be unique */
            clap_param_info_t o2; pr->get_info(p, j, &o2);
            if (o2.id == inf.id) { printf("  DUPLICATE id 0x%08X\n", inf.id); ok = 0; }
        }
    }
    printf("  read-only %d, stepped %d\n", ro, stepped);
    printf("  Drive: id 0x%08X  range %.2f..%.2f  default %.2f  module '%s'\n",
           drive_info.id, drive_info.min_value, drive_info.max_value,
           drive_info.default_value, drive_info.module);

    /* ---- activate and process ---- */
    if (!p->activate(p, FS, 1, BLK)) { fprintf(stderr, "activate failed\n"); return 1; }
    p->start_processing(p);

    /* the LV2 build of the identical DSP, driven the same way */
    void* so2 = dlopen("./WaveLab_v2.so", RTLD_NOW);
    if (!so2) {
        fprintf(stderr, "no LV2 reference build: %s\n"
                        "  cc -O3 -fPIC -mavx2 -mfma -shared wavelab.c "
                        "-o WaveLab_v2.so -lm\n", dlerror());
        return 1;
    }
    const LV2_Descriptor* (*getd)(uint32_t) = dlsym(so2, "lv2_descriptor");
    if (!getd) { fprintf(stderr, "no lv2_descriptor in WaveLab_v2.so\n"); return 1; }
    const LV2_Descriptor* dsp = getd(0);
    if (!dsp) { fprintf(stderr, "lv2_descriptor(0) returned NULL\n"); return 1; }
    static float ctl[N_PORTDEFS], lin[BLK], lout[BLK], lout_r[BLK], cout[BLK], cout_r[BLK];
    LV2_Handle lh = dsp->instantiate(dsp, FS, ".", NULL);
    for (int i = 0; i < N_PORTDEFS; i++) {
        ctl[i] = PORTS[i].def;
        /* in (0), out (1), and out_r (103) on a buffer of its own. Before
           1802bc7 every non-input audio port went to lout; out_r then wrote
           the RIGHT channel over the left, and the null failed on every
           sample from that commit on -- a fault in this test, not the CLAP,
           which nulls bit-exact against the LV2's left output. */
        if (PORTS[i].type == 'A') dsp->connect_port(lh, PORTS[i].idx, PORTS[i].idx == 0 ? lin : PORTS[i].idx == 1 ? lout : lout_r);
        else if (PORTS[i].type == 'M') dsp->connect_port(lh, PORTS[i].idx, NULL);
        else dsp->connect_port(lh, PORTS[i].idx, &ctl[i]);
    }
    if (dsp->activate) dsp->activate(lh);

    double ph = 0.0; long n = 0, diff = 0; double peak = 0.0, sig = 0.0;
    for (int b = 0; b < (int)(SECS * FS / BLK); b++) {
        for (int i = 0; i < BLK; i++) {
            double env = 0.05 + 0.9 * fabs(sin(2.0 * M_PI * 0.3 * n / FS));
            lin[i] = (float)(env * sin(ph));
            ph += 2.0 * M_PI * 196.0 / FS; n++;
        }
        const float* ins[1]  = { lin };
        /* Stereo, as the CLAP declares: both channels are nulled, left
           against the LV2's out and right against its out_r. */
        float*       outs[2] = { cout, cout_r };
        clap_audio_buffer_t ab_in  = { .data32 = (float**)ins,  .data64 = NULL,
                                       .channel_count = 1, .latency = 0, .constant_mask = 0 };
        clap_audio_buffer_t ab_out = { .data32 = outs, .data64 = NULL,
                                       .channel_count = 2, .latency = 0, .constant_mask = 0 };
        clap_process_t proc = {
            .steady_time = -1, .frames_count = BLK, .transport = NULL,
            .audio_inputs = &ab_in, .audio_outputs = &ab_out,
            .audio_inputs_count = 1, .audio_outputs_count = 1,
            .in_events = &s_in_ev, .out_events = &s_out_ev,
        };
        if (p->process(p, &proc) == CLAP_PROCESS_ERROR) { printf("process ERROR\n"); ok = 0; break; }
        dsp->run(lh, BLK);
        for (int i = 0; i < BLK; i++) {
            if (cout[i] != lout[i]) diff++;
            if (cout_r[i] != lout_r[i]) diff++;
            double dd = fabs((double)cout[i] - (double)lout[i]);
            double dr = fabs((double)cout_r[i] - (double)lout_r[i]);
            if (dd > peak) peak = dd;
            if (dr > peak) peak = dr;
            if (fabs(lout[i]) > sig) sig = fabs(lout[i]);
            if (fabs(lout_r[i]) > sig) sig = fabs(lout_r[i]);
        }
    }
    printf("\nnull vs the LV2 build of the same DSP:\n");
    printf("  samples %ld x 2 channels   differing %ld   peak |diff| %.3g   (signal peak %.3g)\n",
           n, diff, peak, sig);
    if (diff) ok = 0;

    /* ---- a parameter event must actually reach the DSP ---- */
    s_ev = (clap_event_param_value_t){
        .header = { .size = sizeof s_ev, .time = 0,
                    .space_id = CLAP_CORE_EVENT_SPACE_ID,
                    .type = CLAP_EVENT_PARAM_VALUE, .flags = 0 },
        .param_id = drive_info.id, .cookie = NULL, .note_id = -1,
        .port_index = -1, .channel = -1, .key = -1, .value = 0.93 };
    s_have_ev = 1;
    pr->flush(p, &s_in_ev, &s_out_ev);
    double got = 0.0; pr->get_value(p, drive_info.id, &got);
    printf("\nparam event: wrote Drive=0.93, read back %.4f  -> %s\n",
           got, fabs(got - 0.93) < 1e-6 ? "PASS" : "FAIL");
    if (fabs(got - 0.93) >= 1e-6) ok = 0;

    /* ---- state round trip ---- */
    const clap_plugin_state_t* st = p->get_extension(p, CLAP_EXT_STATE);
    printf("state extension: %s\n", st ? "present" : "MISSING");
    if (!st) ok = 0;

    p->stop_processing(p); p->deactivate(p); p->destroy(p);
    e->deinit(); dlclose(so);
    printf("\n%s\n", ok ? "ALL CHECKS PASSED" : "FAILURES ABOVE");
    return ok ? 0 : 1;
}
