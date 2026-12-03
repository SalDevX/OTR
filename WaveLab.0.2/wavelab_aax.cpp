/* Wave Lab 0.1 as an AAX plug-in, for Pro Tools.
 *
 * clap-wrapper projects the CLAP into VST3, AUv2 and the standalone, but it has
 * no AAX target. This file is that missing projection, written the same way:
 * it HOSTS the CLAP plug-in that wavelab_clap.c defines -- the same static
 * library, the same object code -- and translates between it and Avid's API.
 * The DSP, the parameters, the panel and the skin are not duplicated, so the
 * AAX sounds like the other four formats by construction.
 *
 * WHAT MAPS TO WHAT
 *
 *   AAX                                   CLAP (wavelab_clap.c)
 *   ------------------------------------  ---------------------------------------
 *   one Effect, two components:           one plug-in, mono in, mono or stereo out
 *     WlbM  mono   -> mono                one output channel: the CLAP makes its
 *                                         own mono mix (0.2: the fitted blend)
 *     WlbS  mono   -> stereo              both channels of a stereo CLAP; a mono
 *                                         CLAP's one channel, copied to both
 *   AAX_CParameter "p<id in hex>"         clap.params, one per writable param
 *   Master Bypass                         input copied to output, CLAP not run
 *   native process proc                   clap_plugin.process
 *   default control chunk                 the AAX parameters ARE the state
 *   AAX_CEffectGUI, NSView / HWND         clap.gui, cocoa / win32
 *
 * IDENTITY. kManufacturer, kProduct, the two plug-in ids and the parameter id
 * strings are written into every Pro Tools session that uses this plug-in. Like
 * the AU's Wlb1/Sldv and the CLAP parameter ids they are derived from, they are
 * PERMANENT: change one and every session that used it loses the plug-in or its
 * automation.
 *
 * STATE. Pro Tools' default chunk stores every AAX parameter by id, and every
 * writable CLAP parameter is an AAX parameter, so that IS the plug-in's state.
 * It also gives the compare light and Pro Tools presets for free. Not stored:
 * the panel zoom, which CLAP's own state carries in the other formats -- the
 * panel auto-fits instead.
 *
 * THREADS
 *   main / wakeup thread : EffectInit, parameter updates, TimerWakeup, the GUI
 *   audio thread         : the process proc, and through it clap process()
 * Values cross with no locks: Pro Tools -> CLAP as one atomic value + dirty
 * flag per parameter, swept at block start (the block granularity every
 * format of this plug-in already has); CLAP -> Pro Tools, i.e. a knob moved in
 * the panel, through a single-producer single-consumer ring drained in
 * TimerWakeup, where Pro Tools may be told.
 */
#include "AAX.h"
#include "AAX_CEffectGUI.h"
#include "AAX_CEffectParameters.h"
#include "AAX_CBinaryDisplayDelegate.h"
#include "AAX_CBinaryTaperDelegate.h"
#include "AAX_CLinearTaperDelegate.h"
#include "AAX_CLogTaperDelegate.h"
#include "AAX_CNumberDisplayDelegate.h"
#include "AAX_ICollection.h"
#include "AAX_IComponentDescriptor.h"
#include "AAX_IController.h"
#include "AAX_IEffectDescriptor.h"
#include "AAX_IPropertyMap.h"
#include "AAX_IViewContainer.h"
#include "AAX_Exception.h"

#include <clap/clap.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

/* wavelab_clap.c's entry, compiled into wavelab-impl. Not clap_entry itself:
   that symbol belongs to the .clap, and nothing here is one. */
extern "C" {
bool        otr_entry_init(const char* path);
const void* otr_entry_get_factory(const char* id);
}

namespace {

/* ---- identity: permanent, see the header -------------------------------- */
const AAX_CTypeID   kManufacturer = 'Sldv';
const AAX_CTypeID   kProduct      = 'Wlb1';
const AAX_CTypeID   kPlugInMono   = 'WlbM';
const AAX_CTypeID   kPlugInStereo = 'WlbS';
const AAX_CEffectID kEffectID     = "org.saldev.wavelab.v1";
const char* const   kClapID       = "org.saldev.wavelab.v1";

/* The CLAP is activated for at most this many frames per process() call, and
   longer AAX buffers are run through it in slices of this size. The DSP itself
   takes any block length; this bounds only the scratch buffer below. */
constexpr uint32_t kMaxBlock = 4096;

/* A stepped CLAP parameter with more steps than this is continuous in Pro
   Tools. The AAX Validator rejects 19901 steps; the SDK documents no number,
   and 128 is the resolution Pro Tools gives a continuous control anyway. */
constexpr uint32_t kMaxDiscreteSteps = 128;

/* Frames of quiet, in TimerWakeup ticks (~30 ms each), after which a knob the
   user was turning in OUR panel is released in Pro Tools. Releasing after
   every single value would make Touch-mode automation snap back between them. */
constexpr int kReleaseTicks = 10;

/* ---- the algorithm context ----------------------------------------------
 *
 * Pro Tools calls the process proc with one of these per instance. Native
 * only, so no alignment pragmas: they matter for TI DSP, which this is not. */
class OtrAAX;
struct OtrContext {
    float**   in;          /* audio in, one channel                          */
    float**   out;         /* audio out, one or two channels                 */
    int32_t*  frames;      /* this call's buffer length                      */
    OtrAAX**  self;        /* private data: the instance, set in ResetFieldData */
};
enum : AAX_CFieldIndex {
    kFieldIn     = AAX_FIELD_INDEX(OtrContext, in),
    kFieldOut    = AAX_FIELD_INDEX(OtrContext, out),
    kFieldFrames = AAX_FIELD_INDEX(OtrContext, frames),
    kFieldSelf   = AAX_FIELD_INDEX(OtrContext, self),
};

/* wavelab_clap.c's entry wants calling once per process before its factory is
   used. Passing no path makes it find its skin from where this binary lives:
   <bundle>.aaxplugin/Contents/MacOS/<binary> -> Contents/Resources. */
void entry_init_once()
{
    static std::once_flag once;
    std::call_once(once, [] { otr_entry_init(nullptr); });
}

/* The plug-in's full name, from the CLAP descriptor: the one place every
   format takes it from, so Pro Tools says what Logic says. */
const char* clap_name()
{
    entry_init_once();
    auto* fac = static_cast<const clap_plugin_factory_t*>(
        otr_entry_get_factory(CLAP_PLUGIN_FACTORY_ID));
    const clap_plugin_descriptor_t* d =
        fac ? fac->get_plugin_descriptor(fac, 0) : nullptr;
    return d && d->name && *d->name ? d->name : "On The Road Wave Lab";
}

class OtrGUI;

/* ===================================================================== */
/*  The data model: hosts the CLAP and owns the parameters               */
/* ===================================================================== */
class OtrAAX : public AAX_CEffectParameters {
public:
    static AAX_CEffectParameters* AAX_CALLBACK Create() { return new OtrAAX; }

    OtrAAX();
    ~OtrAAX() AAX_OVERRIDE;

    AAX_Result EffectInit() AAX_OVERRIDE;
    AAX_Result UpdateParameterNormalizedValue(AAX_CParamID id, double v,
                                              AAX_EUpdateSource src) AAX_OVERRIDE;
    AAX_Result ResetFieldData(AAX_CFieldIndex field, void* data,
                              uint32_t size) const AAX_OVERRIDE;
    AAX_Result TimerWakeup() AAX_OVERRIDE;

    /* audio thread */
    void render(const float* in, float* const* outs, int nOut, int32_t frames);

    /* main thread, for the GUI */
    const clap_plugin_t*     plugin() const { return plug_; }
    const clap_plugin_gui_t* gui()    const { return gui_; }
    void attachGUI(OtrGUI* g) { guiOwner_ = g; }

private:
    struct Param {
        clap_id     id;
        double      min, max;
        bool        stepped;
        char        aaxId[16];
        std::atomic<double> value{0.0};    /* Pro Tools -> CLAP              */
        std::atomic<bool>   dirty{false};
        std::atomic<double> echo{NAN};     /* last value WE sent Pro Tools   */
        int         touchTicks = 0;        /* main thread only               */
    };
    Param* paramByAAXId(AAX_CParamID id);

    /* CLAP -> Pro Tools ring: values the panel produced, out of process(). */
    struct Ev { uint32_t param; double value; };
    Ev                    ring_[1024];
    std::atomic<uint32_t> ringW_{0}, ringR_{0};

    /* CLAP host side */
    clap_host_t                 host_;
    const clap_plugin_t*        plug_   = nullptr;
    const clap_plugin_params_t* params_ = nullptr;
    const clap_plugin_gui_t*    gui_    = nullptr;
    int                         clapOutChannels_ = 1;   /* main output port */
    OtrGUI*                     guiOwner_ = nullptr;
    bool                        active_  = false;
    bool                        started_ = false;   /* audio thread only */

    std::vector<std::unique_ptr<Param>>   prm_;
    std::unordered_map<clap_id, uint32_t> byClapId_;   /* read-only after init */
    std::atomic<bool>                     bypass_{false};

    std::vector<clap_event_param_value_t> inEvents_;   /* audio thread scratch */
    uint32_t                              nInEvents_ = 0;
    std::vector<float>                    scratch_;

    static const void* host_get_extension(const clap_host_t*, const char*);
    static void host_noop(const clap_host_t*) {}
    static uint32_t in_size(const clap_input_events_t*);
    static const clap_event_header_t* in_get(const clap_input_events_t*, uint32_t);
    static bool out_push(const clap_output_events_t*, const clap_event_header_t*);

    friend class OtrGUI;
public:
    bool requestResize(uint32_t w, uint32_t h);
};

/* ===================================================================== */
/*  The GUI: the CLAP's own panel, in Pro Tools' view                    */
/* ===================================================================== */
class OtrGUI : public AAX_CEffectGUI {
public:
    static AAX_IEffectGUI* AAX_CALLBACK Create() { return new OtrGUI; }
    ~OtrGUI() AAX_OVERRIDE { closeView(); }

    AAX_Result GetViewSize(AAX_Point* size) const AAX_OVERRIDE
    {
        const OtrAAX* m = model();
        uint32_t w = 0, h = 0;
        if (m && m->gui() && m->gui()->get_size(m->plugin(), &w, &h) && w && h) {
            size->horz = (float)w;
            size->vert = (float)h;
        }
        return AAX_SUCCESS;
    }

    /* The panel resized itself (its grip, or auto-fit at open) and wants the
       Pro Tools window to follow. */
    bool resizeTo(uint32_t w, uint32_t h)
    {
        AAX_IViewContainer* vc = GetViewContainer();
        if (!vc) return false;
        AAX_Point p((float)h, (float)w);
        return vc->SetViewSize(p) == AAX_SUCCESS;
    }

protected:
    void CreateViewContents() AAX_OVERRIDE {}

    void CreateViewContainer() AAX_OVERRIDE
    {
        OtrAAX* m = model();
        if (!m || !m->gui() || open_) return;

        clap_window_t win;
        std::memset(&win, 0, sizeof win);
        switch (GetViewContainerType()) {
        case AAX_eViewContainer_Type_NSView:
            win.api   = CLAP_WINDOW_API_COCOA;
            win.cocoa = GetViewContainerPtr();
            break;
        case AAX_eViewContainer_Type_HWND:
            win.api   = CLAP_WINDOW_API_WIN32;
            win.win32 = GetViewContainerPtr();
            break;
        default:
            return;                 /* nothing the panel can draw into */
        }
        const clap_plugin_t*     p = m->plugin();
        const clap_plugin_gui_t* g = m->gui();
        if (!win.ptr || !g->is_api_supported(p, win.api, false)) return;
        if (!g->create(p, win.api, false)) return;
        m->attachGUI(this);         /* before set_parent: it may ask to resize */
        if (!g->set_parent(p, &win)) {
            m->attachGUI(nullptr);
            g->destroy(p);
            return;
        }
        g->show(p);
        open_ = true;
    }

    void DeleteViewContainer() AAX_OVERRIDE { closeView(); }

private:
    OtrAAX* model()
    {
        return dynamic_cast<OtrAAX*>(GetEffectParameters());
    }
    const OtrAAX* model() const
    {
        return dynamic_cast<const OtrAAX*>(GetEffectParameters());
    }
    void closeView()
    {
        if (!open_) return;
        open_ = false;
        if (OtrAAX* m = model()) {
            m->gui()->hide(m->plugin());
            m->gui()->destroy(m->plugin());
            m->attachGUI(nullptr);
        }
    }
    bool open_ = false;
};

/* ---- OtrAAX: the CLAP host ------------------------------------------- */

OtrAAX::OtrAAX()
{
    std::memset(&host_, 0, sizeof host_);
    host_.clap_version     = CLAP_VERSION_INIT;
    host_.host_data        = this;
    host_.name             = "Pro Tools (AAX)";
    host_.vendor           = "saldev";
    host_.url              = "";
    host_.version          = "0.1";
    host_.get_extension    = host_get_extension;
    host_.request_restart  = host_noop;
    host_.request_process  = host_noop;     /* Pro Tools runs us continuously */
    host_.request_callback = host_noop;     /* on_main_thread is a no-op      */
}

OtrAAX::~OtrAAX()
{
    if (plug_) {
        /* stop_processing belongs on the audio thread, which has stopped
           calling us by now; wavelab_clap.c's is a no-op either way. */
        if (active_) plug_->deactivate(plug_);
        plug_->destroy(plug_);
        plug_ = nullptr;
    }
}

/* What the CLAP may ask of its host. No timer-support: without it the panel
   runs its own clock, which is the path the AU has always used, rather than
   depending on how often Pro Tools wakes a GUI. */
const void* OtrAAX::host_get_extension(const clap_host_t*, const char* id)
{
    static const clap_host_params_t hostParams = {
        /* rescan        */ [](const clap_host_t*, clap_param_rescan_flags) {},
        /* clear         */ [](const clap_host_t*, clap_id, clap_param_clear_flags) {},
        /* request_flush */ [](const clap_host_t*) {},   /* process() drains it */
    };
    static const clap_host_gui_t gui = {
        /* resize_hints_changed */ [](const clap_host_t*) {},
        /* request_resize */ [](const clap_host_t* h, uint32_t w, uint32_t ht) {
            return static_cast<OtrAAX*>(h->host_data)->requestResize(w, ht);
        },
        /* request_show */ [](const clap_host_t*) { return false; },
        /* request_hide */ [](const clap_host_t*) { return false; },
        /* closed       */ [](const clap_host_t*, bool) {},
    };
    if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &hostParams;
    if (!std::strcmp(id, CLAP_EXT_GUI))    return &gui;
    return nullptr;
}

bool OtrAAX::requestResize(uint32_t w, uint32_t h)
{
    return guiOwner_ && guiOwner_->resizeTo(w, h);
}

/* ---- parameters --------------------------------------------------------- */

AAX_Result OtrAAX::EffectInit()
{
    entry_init_once();
    auto* fac = static_cast<const clap_plugin_factory_t*>(
        otr_entry_get_factory(CLAP_PLUGIN_FACTORY_ID));
    if (!fac) return AAX_ERROR_NULL_OBJECT;
    plug_ = fac->create_plugin(fac, &host_, kClapID);
    if (!plug_) return AAX_ERROR_NULL_OBJECT;
    if (!plug_->init(plug_)) return AAX_ERROR_NOT_INITIALIZED;

    params_ = static_cast<const clap_plugin_params_t*>(
        plug_->get_extension(plug_, CLAP_EXT_PARAMS));
    gui_ = static_cast<const clap_plugin_gui_t*>(
        plug_->get_extension(plug_, CLAP_EXT_GUI));
    if (auto* ap = static_cast<const clap_plugin_audio_ports_t*>(
            plug_->get_extension(plug_, CLAP_EXT_AUDIO_PORTS))) {
        clap_audio_port_info_t pi;
        if (ap->count(plug_, false) > 0 && ap->get(plug_, 0, false, &pi))
            clapOutChannels_ = std::max(1, std::min(2, (int)pi.channel_count));
    }

    /* Master Bypass: the AAX convention, and what CanBypass refers to. */
    {
        auto* p = new AAX_CParameter<bool>(
            cDefaultMasterBypassID, AAX_CString("Master Bypass"), false,
            AAX_CBinaryTaperDelegate<bool>(),
            AAX_CBinaryDisplayDelegate<bool>("bypass", "on"), true);
        p->SetNumberOfSteps(2);
        p->SetType(AAX_eParameterType_Discrete);
        mParameterManager.AddParameter(p);
    }

    const uint32_t n = params_ ? params_->count(plug_) : 0;
    for (uint32_t i = 0; i < n; i++) {
        clap_param_info_t info;
        if (!params_->get_info(plug_, i, &info)) continue;
        /* Read-only readouts (meters, the solver counter) are the DSP's to
           write. Pro Tools could only offer them as automatable controls, and
           the panel reads them straight from the plug-in anyway. */
        if (info.flags & (CLAP_PARAM_IS_READONLY | CLAP_PARAM_IS_HIDDEN)) continue;

        std::unique_ptr<Param> q(new Param);
        q->id      = info.id;
        q->min     = info.min_value;
        q->max     = info.max_value;
        q->stepped = (info.flags & CLAP_PARAM_IS_STEPPED) != 0;
        /* PERMANENT: the CLAP id, which is itself a permanent hash of the
           parameter's symbol. 9 characters, inside every Pro Tools limit. */
        std::snprintf(q->aaxId, sizeof q->aaxId, "p%08X", (unsigned)info.id);
        double v = info.default_value;
        params_->get_value(plug_, info.id, &v);
        q->value.store(v);

        const bool automatable = (info.flags & CLAP_PARAM_IS_AUTOMATABLE) != 0;
        const float lo = (float)info.min_value, hi = (float)info.max_value;
        const float def = (float)info.default_value;
        /* Component values spanning decades (1e-6 .. 1e5 nA, 0.1 .. 1e5 pF):
           on a linear taper every useful setting would sit in the bottom
           pixel of a Pro Tools fader. */
        const bool decades = lo > 0.0f && hi / lo >= 100.0f;
        const uint32_t steps = q->stepped ? (uint32_t)std::lround(hi - lo) + 1 : 0;
        AAX_IParameter* p;
        if (q->stepped && steps <= kMaxDiscreteSteps) {
            p = new AAX_CParameter<float>(
                q->aaxId, AAX_CString(info.name), def,
                AAX_CLinearTaperDelegate<float>(lo, hi),
                AAX_CNumberDisplayDelegate<float, 0>(), automatable);
            p->SetNumberOfSteps(steps);
            p->SetType(AAX_eParameterType_Discrete);
        } else if (q->stepped) {
            /* Whole numbers over a range too wide to be discrete in Pro Tools
               ("Primary Turns", 100..20000, failed the AAX Validator with
               "Number of parameter steps exceeds limit"): continuous there,
               still rounded on the way in (UpdateParameterNormalizedValue). */
            if (decades)
                p = new AAX_CParameter<float>(
                    q->aaxId, AAX_CString(info.name), def,
                    AAX_CLogTaperDelegate<float>(lo, hi),
                    AAX_CNumberDisplayDelegate<float, 0>(), automatable);
            else
                p = new AAX_CParameter<float>(
                    q->aaxId, AAX_CString(info.name), def,
                    AAX_CLinearTaperDelegate<float>(lo, hi),
                    AAX_CNumberDisplayDelegate<float, 0>(), automatable);
            p->SetType(AAX_eParameterType_Continuous);
        } else if (decades) {
            p = new AAX_CParameter<float>(
                q->aaxId, AAX_CString(info.name), def,
                AAX_CLogTaperDelegate<float>(lo, hi),
                AAX_CNumberDisplayDelegate<float, 3>(), automatable);
            p->SetType(AAX_eParameterType_Continuous);
        } else {
            p = new AAX_CParameter<float>(
                q->aaxId, AAX_CString(info.name), def,
                AAX_CLinearTaperDelegate<float>(lo, hi),
                AAX_CNumberDisplayDelegate<float, 3>(), automatable);
            p->SetType(AAX_eParameterType_Continuous);
        }
        mParameterManager.AddParameter(p);
        byClapId_[info.id] = (uint32_t)prm_.size();
        prm_.push_back(std::move(q));
    }
    inEvents_.resize(prm_.size());
    scratch_.resize(kMaxBlock);

    AAX_CSampleRate sr = 48000.0f;
    if (Controller()) Controller()->GetSampleRate(&sr);
    active_ = plug_->activate(plug_, (double)sr, 1, kMaxBlock);
    return active_ ? AAX_SUCCESS : AAX_ERROR_NOT_INITIALIZED;
}

OtrAAX::Param* OtrAAX::paramByAAXId(AAX_CParamID id)
{
    if (!id || id[0] != 'p') return nullptr;
    char* end = nullptr;
    const unsigned long v = std::strtoul(id + 1, &end, 16);
    if (end == id + 1 || *end) return nullptr;
    auto it = byClapId_.find((clap_id)v);
    return it == byClapId_.end() ? nullptr : prm_[it->second].get();
}

/* Pro Tools changed a value: automation, a control surface, the generic
   panel, a preset, a session load -- or the echo of our own panel's move. */
AAX_Result OtrAAX::UpdateParameterNormalizedValue(AAX_CParamID id, double v,
                                                  AAX_EUpdateSource src)
{
    const AAX_Result r = AAX_CEffectParameters::UpdateParameterNormalizedValue(id, v, src);
    if (r != AAX_SUCCESS) return r;

    if (AAX::IsParameterIDEqual(id, cDefaultMasterBypassID)) {
        bypass_.store(v >= 0.5);
        return r;
    }
    Param* q = paramByAAXId(id);
    const AAX_IParameter* ap = mParameterManager.GetParameterByID(id);
    float f;
    if (!q || !ap || !ap->GetValueAsFloat(&f)) return r;

    double plain = f;
    if (q->stepped) plain = std::round(plain);
    q->value.store(plain);

    /* The echo of a move made in OUR panel: the plug-in already has it, and
       sending it back would yank a knob still being dragged to where it was a
       few blocks ago. The taper round trip is not exact, hence the tolerance. */
    const double e = q->echo.load();
    if (!std::isnan(e) && std::fabs(e - plain) <= 1e-5 * (q->max - q->min)) {
        q->echo.store(NAN);
        return r;
    }
    q->dirty.store(true, std::memory_order_release);
    return r;
}

/* Fills the private-data field: how the process proc finds this instance. */
AAX_Result OtrAAX::ResetFieldData(AAX_CFieldIndex field, void* data,
                                  uint32_t size) const
{
    if (field == kFieldSelf && size == sizeof(OtrAAX*)) {
        *static_cast<OtrAAX**>(data) = const_cast<OtrAAX*>(this);
        return AAX_SUCCESS;
    }
    return AAX_CEffectParameters::ResetFieldData(field, data, size);
}

/* Moves made in the panel reach Pro Tools here, so they are automated,
   undoable and saved. Touch on the first value, release after a pause. */
AAX_Result OtrAAX::TimerWakeup()
{
    const uint32_t cap = sizeof ring_ / sizeof ring_[0];
    const uint32_t w = ringW_.load(std::memory_order_acquire);
    uint32_t r = ringR_.load(std::memory_order_relaxed);
    for (; r != w; r++) {
        const Ev& ev = ring_[r % cap];
        Param& q = *prm_[ev.param];
        AAX_IParameter* ap = mParameterManager.GetParameterByID(q.aaxId);
        if (!ap) continue;
        if (q.touchTicks == 0) ap->Touch();
        q.touchTicks = kReleaseTicks;
        q.echo.store(ev.value);
        ap->SetValueWithFloat((float)ev.value);
    }
    ringR_.store(r, std::memory_order_release);

    for (auto& qp : prm_) {
        if (qp->touchTicks > 0 && --qp->touchTicks == 0) {
            if (AAX_IParameter* ap = mParameterManager.GetParameterByID(qp->aaxId))
                ap->Release();
        }
    }
    return AAX_CEffectParameters::TimerWakeup();
}

/* ---- audio -------------------------------------------------------------- */

uint32_t OtrAAX::in_size(const clap_input_events_t* l)
{
    return static_cast<const OtrAAX*>(l->ctx)->nInEvents_;
}

const clap_event_header_t* OtrAAX::in_get(const clap_input_events_t* l, uint32_t i)
{
    const OtrAAX* s = static_cast<const OtrAAX*>(l->ctx);
    return i < s->nInEvents_ ? &s->inEvents_[i].header : nullptr;
}

/* The CLAP reporting a value its panel set. Audio thread: into the ring and
   out. A full ring drops the value -- the next move resends the position, and
   the plug-in itself already has it, so only automation would miss a step. */
bool OtrAAX::out_push(const clap_output_events_t* l, const clap_event_header_t* h)
{
    OtrAAX* s = static_cast<OtrAAX*>(l->ctx);
    if (h->space_id != CLAP_CORE_EVENT_SPACE_ID || h->type != CLAP_EVENT_PARAM_VALUE)
        return true;
    const auto* e = reinterpret_cast<const clap_event_param_value_t*>(h);
    auto it = s->byClapId_.find(e->param_id);
    if (it == s->byClapId_.end()) return true;
    const uint32_t cap = sizeof s->ring_ / sizeof s->ring_[0];
    const uint32_t w = s->ringW_.load(std::memory_order_relaxed);
    if (w - s->ringR_.load(std::memory_order_acquire) >= cap) return false;
    s->ring_[w % cap] = Ev{it->second, e->value};
    s->ringW_.store(w + 1, std::memory_order_release);
    return true;
}

void OtrAAX::render(const float* in, float* const* outs, int nOut, int32_t frames)
{
    if (frames <= 0) return;
    if (!active_ || bypass_.load(std::memory_order_relaxed)) {
        for (int c = 0; c < nOut; c++)
            if (outs[c] != in) std::memmove(outs[c], in, sizeof(float) * (size_t)frames);
        return;
    }
    if (!started_) started_ = plug_->start_processing(plug_);

    /* Pro Tools' changes since the last block, applied at its start. */
    nInEvents_ = 0;
    for (uint32_t i = 0; i < prm_.size(); i++) {
        Param& q = *prm_[i];
        if (!q.dirty.exchange(false, std::memory_order_acq_rel)) continue;
        clap_event_param_value_t& e = inEvents_[nInEvents_++];
        std::memset(&e, 0, sizeof e);
        e.header.size     = sizeof e;
        e.header.time     = 0;
        e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        e.header.type     = CLAP_EVENT_PARAM_VALUE;
        e.param_id   = q.id;
        e.note_id    = -1;
        e.port_index = -1;
        e.channel    = -1;
        e.key        = -1;
        e.value      = q.value.load(std::memory_order_relaxed);
    }
    const clap_input_events_t  inEv  = { this, in_size, in_get };
    const clap_output_events_t outEv = { this, out_push };
    static const clap_input_events_t noEvents = {
        nullptr, [](const clap_input_events_t*) -> uint32_t { return 0; },
        [](const clap_input_events_t*, uint32_t) -> const clap_event_header_t* { return nullptr; },
    };

    /* As many output channels as both sides have: a stereo CLAP in the
       mono -> stereo component gets two, and in mono -> mono gets one (the
       plug-in then makes its own mono mix); a mono CLAP always gets one,
       copied to the other side below. */
    const int nc = std::min(nOut, clapOutChannels_);

    for (int32_t off = 0; off < frames; off += (int32_t)kMaxBlock) {
        const uint32_t n = (uint32_t)std::min<int32_t>(frames - off, (int32_t)kMaxBlock);
        float* src = const_cast<float*>(in + off);
        float* dst[2] = { outs[0] + off, nc > 1 ? outs[1] + off : nullptr };
        /* In place is not something the DSP promises, so never give it. */
        if (src == dst[0] || src == dst[1]) {
            std::memcpy(scratch_.data(), src, sizeof(float) * n);
            src = scratch_.data();
        }
        clap_audio_buffer_t ib = {};
        ib.data32 = &src;  ib.channel_count = 1;
        clap_audio_buffer_t ob = {};
        ob.data32 = dst;   ob.channel_count = (uint32_t)nc;

        clap_process_t pr = {};
        pr.steady_time         = -1;
        pr.frames_count        = n;
        pr.transport           = nullptr;
        pr.audio_inputs        = &ib;
        pr.audio_outputs       = &ob;
        pr.audio_inputs_count  = 1;
        pr.audio_outputs_count = 1;
        pr.in_events           = off == 0 ? &inEv : &noEvents;
        pr.out_events          = &outEv;
        if (plug_->process(plug_, &pr) == CLAP_PROCESS_ERROR)
            for (int c = 0; c < nc; c++)                /* silence, not garbage */
                std::memset(dst[c], 0, sizeof(float) * n);
    }
    for (int c = nc; c < nOut; c++)
        std::memcpy(outs[c], outs[0], sizeof(float) * (size_t)frames);
}

template <int NOUT>
void AAX_CALLBACK ProcessProc(OtrContext* const begin[], const void* end)
{
    for (OtrContext* const* walk = begin; walk < end; ++walk) {
        OtrContext* c = *walk;
        OtrAAX* self = c->self ? *c->self : nullptr;
        const int32_t n = *c->frames;
        if (self) {
            self->render(c->in[0], c->out, NOUT, n);
        } else {
            for (int k = 0; k < NOUT; k++)
                if (c->out[k] != c->in[0])
                    std::memmove(c->out[k], c->in[0], sizeof(float) * (size_t)n);
        }
    }
}

/* ---- description ------------------------------------------------------- */

void DescribeComponent(AAX_IEffectDescriptor* effect, AAX_CTypeID plugInID,
                       AAX_EStemFormat outStem, const void* proc)
{
    AAX_CheckedResult err;
    AAX_IComponentDescriptor* c = effect->NewComponentDescriptor();
    if (!c) err = AAX_ERROR_NULL_OBJECT;
    err = c->AddAudioIn(kFieldIn);
    err = c->AddAudioOut(kFieldOut);
    err = c->AddAudioBufferLength(kFieldFrames);
    err = c->AddPrivateData(kFieldSelf, sizeof(OtrAAX*),
                            AAX_ePrivateDataOptions_DefaultOptions);

    AAX_IPropertyMap* p = c->NewPropertyMap();
    if (!p) err = AAX_ERROR_NULL_OBJECT;
    err = p->AddProperty(AAX_eProperty_ManufacturerID,   kManufacturer);
    err = p->AddProperty(AAX_eProperty_ProductID,        kProduct);
    err = p->AddProperty(AAX_eProperty_PlugInID_Native,  plugInID);
    err = p->AddProperty(AAX_eProperty_CanBypass,        true);
    err = p->AddProperty(AAX_eProperty_InputStemFormat,  AAX_eStemFormat_Mono);
    err = p->AddProperty(AAX_eProperty_OutputStemFormat, outStem);
    err = p->AddPointerProperty(AAX_eProperty_NativeProcessProc, proc);
    err = c->AddProcessProc(p);
    err = effect->AddComponent(c);
}

AAX_Result DescribeEffect(AAX_IEffectDescriptor* d)
{
    AAX_CheckedResult err;
    /* Longest first; Pro Tools picks the longest that fits the space. */
    err = d->AddName(clap_name());
    err = d->AddName("OTR Wave Lab");
    err = d->AddName("Wave Lab");
    err = d->AddName("WvLb");
    err = d->AddCategory(AAX_ePlugInCategory_Harmonic);   /* amp simulators */
    /* Control-surface layout, generated by mkaax_pages.py from the same
       parameter table; installed in Contents/Resources by CMakeLists.txt. */
    err = d->AddResourceInfo(AAX_eResourceType_PageTable, "WaveLabPages.xml");

    DescribeComponent(d, kPlugInMono, AAX_eStemFormat_Mono,
                      reinterpret_cast<const void*>(&ProcessProc<1>));
    DescribeComponent(d, kPlugInStereo, AAX_eStemFormat_Stereo,
                      reinterpret_cast<const void*>(&ProcessProc<2>));

    err = d->AddProcPtr(reinterpret_cast<void*>(&OtrAAX::Create),
                        kAAX_ProcPtrID_Create_EffectParameters);
    err = d->AddProcPtr(reinterpret_cast<void*>(&OtrGUI::Create),
                        kAAX_ProcPtrID_Create_EffectGUI);
    return err;
}

} // namespace

/* The one symbol the SDK's AAX_Exports.cpp calls into. */
AAX_Result GetEffectDescriptions(AAX_ICollection* collection)
{
    AAX_CheckedResult err;
    AAX_IEffectDescriptor* d = collection->NewDescriptor();
    if (!d) return AAX_ERROR_NULL_OBJECT;
    AAX_SWALLOW_MULT(
        err = DescribeEffect(d);
        err = collection->AddEffect(kEffectID, d);
    );
    err = collection->SetManufacturerName("saldev");
    err = collection->AddPackageName(clap_name());
    err = collection->AddPackageName("Wave Lab");
    err = collection->AddPackageName("WvLb");
    err = collection->SetPackageVersion(1);
    return err;
}
