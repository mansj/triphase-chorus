// vst3_wrapper.cpp - VST3 wrapper for the TriPhase Chorus.
//
// SPDX-License-Identifier: MIT
//
// Built on the VST 3 interface headers only (desktop/vst3sdk/pluginterfaces,
// Steinberg, MIT licence since VST 3.8). The SDK's helper libraries ("base",
// "public.sdk") are not used because on macOS they need CoreFoundation, and
// this file must cross-compile from any OS. It is a standard two-class VST3:
//   Processor  (IComponent + IAudioProcessor): owns the DSP object, the very
//              same mpc::Plugin subclass the MPC, VST2 and AU builds use;
//   Controller (IEditController): parameter descriptions and values for
//              automation, synced from the processor state through
//              setComponentState(); createView() opens the SX-240 style panel
//              (desktop/ui_panel.h, drawn by desktop/ui_canvas.h, hosted by desktop/ui_mac.h).
// Parameter IDs are the parameter indices; the state chunk is the SDK's own
// (mpc::Plugin::internalSaveState), so presets saved in any format match.
//
// Validated with Steinberg's VST3 validator (public.sdk/samples/vst-hosting/validator).

#ifndef TRIPHASE_PLUGIN_CPP_INCLUDED
#define TRIPHASE_PLUGIN_CPP_INCLUDED
#include "../src/TriPhaseChorus.cpp"
#endif

#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstunits.h"
#include "pluginterfaces/vst/vstspeaker.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"

#include "ui_panel.h"
#if defined(__APPLE__)
#include "ui_mac.h"
#elif defined(_WIN32)
#include "ui_win.h"
#endif

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace tpv3 {

using namespace Steinberg;
using namespace Steinberg::Vst;

// Class IDs (random, permanent: changing them would break saved projects).
static const TUID kProcessorUID  = INLINE_UID(0x1f0b3afb, 0x0f7e488e, 0x85585a8b, 0x063dc650);
static const TUID kControllerUID = INLINE_UID(0xd504b1fb, 0x684f4667, 0xb292b2a6, 0x96dd5864);

static const char* kVendor = "Proxi";
static const char* kName = "TriPhase Chorus";
static const char* kVersion = "1.0.1";

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------
static void copy8(char8* dst, size_t n, const char* src) { mpc::copyString(dst, n, src); }
static void copy16(char16* dst, size_t n, const char* src)
{
    size_t i = 0;
    for (; src != nullptr && src[i] != '\0' && i + 1 < n; ++i) dst[i] = (char16)(unsigned char)src[i];
    dst[i] = 0;
}
static std::string from16(const char16* s)
{
    std::string out;
    for (size_t i = 0; s != nullptr && s[i] != 0 && i < 256; ++i) out.push_back(s[i] < 128 ? (char)s[i] : '?');
    return out;
}
static bool readAll(IBStream* s, std::vector<uint8_t>& out)
{
    out.clear();
    if (s == nullptr) return false;
    uint8_t buf[4096];
    for (int guard = 0; guard < 4096; ++guard)
    {
        int32 got = 0;
        if (s->read(buf, (int32)sizeof(buf), &got) != kResultOk) break;
        if (got <= 0) break;
        out.insert(out.end(), buf, buf + got);
    }
    return !out.empty();
}

template <class Self>
struct RefCounted
{
    std::atomic<int32> refs{1};
    uint32 add() { return (uint32)++refs; }
    uint32 rel(Self* self) { const int32 r = --refs; if (r == 0) delete self; return (uint32)r; }
};

// ---------------------------------------------------------------------------
// Processor
// ---------------------------------------------------------------------------
class Processor : public IComponent, public IAudioProcessor, public IProcessContextRequirements
{
public:
    Processor() = default;
    virtual ~Processor() { delete plugin_; }

    // FUnknown
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (obj == nullptr) return kInvalidArgument;
        if (FUnknownPrivate::iidEqual(iid, FUnknown_iid) || FUnknownPrivate::iidEqual(iid, IPluginBase_iid) ||
            FUnknownPrivate::iidEqual(iid, IComponent_iid))
        { addRef(); *obj = static_cast<IComponent*>(this); return kResultOk; }
        if (FUnknownPrivate::iidEqual(iid, IAudioProcessor_iid)) { addRef(); *obj = static_cast<IAudioProcessor*>(this); return kResultOk; }
        if (FUnknownPrivate::iidEqual(iid, IProcessContextRequirements_iid)) { addRef(); *obj = static_cast<IProcessContextRequirements*>(this); return kResultOk; }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return rc_.add(); }
    uint32 PLUGIN_API release() override { return rc_.rel(this); }

    // IPluginBase
    tresult PLUGIN_API initialize(FUnknown* /*context*/) override
    {
        if (plugin_ != nullptr) return kResultFalse;   // already initialized
        plugin_ = new TriPhaseChorus();
        inArr_ = SpeakerArr::kStereo; outArr_ = SpeakerArr::kStereo;
        return kResultOk;
    }
    tresult PLUGIN_API terminate() override
    {
        delete plugin_; plugin_ = nullptr;
        active_ = false;
        return kResultOk;
    }

    // IComponent
    tresult PLUGIN_API getControllerClassId(TUID classId) override { std::memcpy(classId, kControllerUID, sizeof(TUID)); return kResultOk; }
    tresult PLUGIN_API setIoMode(IoMode /*mode*/) override { return kResultOk; }
    int32 PLUGIN_API getBusCount(MediaType type, BusDirection /*dir*/) override { return type == kAudio ? 1 : 0; }
    tresult PLUGIN_API getBusInfo(MediaType type, BusDirection dir, int32 index, BusInfo& bus) override
    {
        if (type != kAudio || index != 0) return kInvalidArgument;
        bus.mediaType = kAudio;
        bus.direction = dir;
        bus.channelCount = SpeakerArr::getChannelCount(dir == kInput ? inArr_ : outArr_);
        copy16(bus.name, 128, dir == kInput ? "Input" : "Output");
        bus.busType = kMain;
        bus.flags = BusInfo::kDefaultActive;
        return kResultOk;
    }
    tresult PLUGIN_API getRoutingInfo(RoutingInfo& /*in*/, RoutingInfo& /*out*/) override { return kNotImplemented; }
    tresult PLUGIN_API activateBus(MediaType type, BusDirection /*dir*/, int32 index, TBool /*state*/) override
    {
        return (type == kAudio && index == 0) ? kResultOk : kInvalidArgument;
    }
    tresult PLUGIN_API setActive(TBool state) override
    {
        if (plugin_ == nullptr) return kNotInitialized;
        if (state && !active_)
        {
            plugin_->internalSetSampleRate(sampleRate_);
            plugin_->internalSetBlockSize(maxBlock_);
            plugin_->internalResume();   // prepare() + reset()
            scratch_.assign((size_t)maxBlock_, 0.0f);
        }
        active_ = state != 0;
        return kResultOk;
    }
    tresult PLUGIN_API setState(IBStream* state) override
    {
        if (plugin_ == nullptr) return kNotInitialized;
        std::vector<uint8_t> data;
        if (!readAll(state, data)) return kResultFalse;
        return plugin_->internalLoadState(data.data(), data.size()) ? kResultOk : kResultFalse;
    }
    tresult PLUGIN_API getState(IBStream* state) override
    {
        if (plugin_ == nullptr) return kNotInitialized;
        if (state == nullptr) return kInvalidArgument;
        const std::vector<uint8_t>& st = plugin_->internalSaveState();
        int32 written = 0;
        return state->write(const_cast<uint8_t*>(st.data()), (int32)st.size(), &written) == kResultOk ? kResultOk : kResultFalse;
    }

    // IAudioProcessor
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement* inputs, int32 numIns, SpeakerArrangement* outputs, int32 numOuts) override
    {
        if (numIns != 1 || numOuts != 1 || inputs == nullptr || outputs == nullptr) return kResultFalse;
        const SpeakerArrangement in = inputs[0], out = outputs[0];
        const bool ok = (in == SpeakerArr::kMono && out == SpeakerArr::kMono) ||
                        (in == SpeakerArr::kMono && out == SpeakerArr::kStereo) ||   // the SX-240 way: mono in, stereo out
                        (in == SpeakerArr::kStereo && out == SpeakerArr::kStereo);
        if (!ok || active_) return kResultFalse;
        inArr_ = in; outArr_ = out;
        return kResultTrue;
    }
    tresult PLUGIN_API getBusArrangement(BusDirection dir, int32 index, SpeakerArrangement& arr) override
    {
        if (index != 0) return kInvalidArgument;
        arr = dir == kInput ? inArr_ : outArr_;
        return kResultOk;
    }
    tresult PLUGIN_API canProcessSampleSize(int32 size) override { return size == kSample32 ? kResultTrue : kResultFalse; }
    uint32 PLUGIN_API getLatencySamples() override { return 0; }
    tresult PLUGIN_API setupProcessing(ProcessSetup& setup) override
    {
        if (setup.symbolicSampleSize != kSample32) return kResultFalse;
        if (setup.sampleRate > 0.0) sampleRate_ = setup.sampleRate;
        if (setup.maxSamplesPerBlock > 0) maxBlock_ = setup.maxSamplesPerBlock;
        return kResultOk;
    }
    tresult PLUGIN_API setProcessing(TBool /*state*/) override { return kResultOk; }
    tresult PLUGIN_API process(ProcessData& data) override
    {
        if (plugin_ == nullptr) return kNotInitialized;

        // Parameter changes: apply the last value of each queue for this block.
        if (IParameterChanges* changes = data.inputParameterChanges)
        {
            const int32 n = changes->getParameterCount();
            for (int32 i = 0; i < n; ++i)
            {
                IParamValueQueue* q = changes->getParameterData(i);
                if (q == nullptr) continue;
                const int32 points = q->getPointCount();
                int32 offset = 0; ParamValue value = 0.0;
                if (points > 0 && q->getPoint(points - 1, offset, value) == kResultOk)
                {
                    const ParamID id = q->getParameterId();
                    if ((int32)id < plugin_->numParams()) plugin_->setNormalised((int)id, (float)value);
                }
            }
        }

        if (data.numSamples <= 0 || data.numOutputs < 1 || data.outputs == nullptr) return kResultOk;   // parameter flush
        if (data.symbolicSampleSize != kSample32) return kResultFalse;
        AudioBusBuffers& outBus = data.outputs[0];
        if (outBus.numChannels < 1 || outBus.channelBuffers32 == nullptr) return kResultOk;
        float** outs = outBus.channelBuffers32;
        const int32 outCh = outBus.numChannels >= 2 ? 2 : 1;

        const float* ins[2] = {nullptr, nullptr};
        if (data.numInputs >= 1 && data.inputs != nullptr && data.inputs[0].numChannels >= 1 && data.inputs[0].channelBuffers32 != nullptr)
        {
            ins[0] = data.inputs[0].channelBuffers32[0];
            ins[1] = data.inputs[0].numChannels >= 2 ? data.inputs[0].channelBuffers32[1] : ins[0];
        }
        if (ins[0] == nullptr)   // no input: process silence
        {
            for (int32 c = 0; c < outBus.numChannels; ++c) std::memset(outs[c], 0, sizeof(float) * (size_t)data.numSamples);
            ins[0] = ins[1] = outs[0];
        }

        // Process in chunks no larger than the scratch buffer.
        if ((int32)scratch_.size() < 1) scratch_.assign(4096, 0.0f);
        const int32 chunk = (int32)scratch_.size();
        for (int32 pos = 0; pos < data.numSamples; pos += chunk)
        {
            const int32 n = data.numSamples - pos < chunk ? data.numSamples - pos : chunk;
            float* pin[2] = {const_cast<float*>(ins[0]) + pos, const_cast<float*>(ins[1]) + pos};
            if (outCh == 1)
            {
                float* pout[2] = {outs[0] + pos, scratch_.data()};
                plugin_->internalProcess(pin, pout, (int)n);
                for (int32 i = 0; i < n; ++i) outs[0][pos + i] = 0.5f * (outs[0][pos + i] + scratch_[(size_t)i]);
            }
            else
            {
                float* pout[2] = {outs[0] + pos, outs[1] + pos};
                plugin_->internalProcess(pin, pout, (int)n);
            }
        }
        for (int32 c = 2; c < outBus.numChannels; ++c) std::memset(outs[c], 0, sizeof(float) * (size_t)data.numSamples);
        outBus.silenceFlags = 0;
        return kResultOk;
    }
    uint32 PLUGIN_API getTailSamples() override { return (uint32)(sampleRate_ * 0.2); }

    // IProcessContextRequirements: we need nothing from the host's transport.
    uint32 PLUGIN_API getProcessContextRequirements() override { return 0; }

private:
    RefCounted<Processor> rc_;
    TriPhaseChorus* plugin_ = nullptr;
    SpeakerArrangement inArr_ = SpeakerArr::kStereo, outArr_ = SpeakerArr::kStereo;
    double sampleRate_ = 44100.0;
    int32 maxBlock_ = 1024;
    bool active_ = false;
    std::vector<float> scratch_;
};

// ---------------------------------------------------------------------------
// Controller
// ---------------------------------------------------------------------------
class Controller;
inline IPlugView* createEditor(Controller* c);

class Controller : public IEditController
{
public:
    Controller() = default;
    virtual ~Controller() { delete meta_; if (handler_) handler_->release(); }

    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (obj == nullptr) return kInvalidArgument;
        if (FUnknownPrivate::iidEqual(iid, FUnknown_iid) || FUnknownPrivate::iidEqual(iid, IPluginBase_iid) ||
            FUnknownPrivate::iidEqual(iid, IEditController_iid))
        { addRef(); *obj = static_cast<IEditController*>(this); return kResultOk; }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return rc_.add(); }
    uint32 PLUGIN_API release() override { return rc_.rel(this); }

    tresult PLUGIN_API initialize(FUnknown* /*context*/) override
    {
        if (meta_ != nullptr) return kResultFalse;
        meta_ = new TriPhaseChorus();   // parameter descriptions and current values (no audio)
        return kResultOk;
    }
    tresult PLUGIN_API terminate() override
    {
        delete meta_; meta_ = nullptr;
        if (handler_) { handler_->release(); handler_ = nullptr; }
        return kResultOk;
    }

    tresult PLUGIN_API setComponentState(IBStream* state) override
    {
        if (meta_ == nullptr) return kNotInitialized;
        std::vector<uint8_t> data;
        if (!readAll(state, data)) return kResultFalse;
        return meta_->internalLoadState(data.data(), data.size()) ? kResultOk : kResultFalse;
    }
    tresult PLUGIN_API setState(IBStream* /*state*/) override { return kResultOk; }   // no controller-only state
    tresult PLUGIN_API getState(IBStream* /*state*/) override { return kResultOk; }

    int32 PLUGIN_API getParameterCount() override { return meta_ ? meta_->numParams() : 0; }
    tresult PLUGIN_API getParameterInfo(int32 index, ParameterInfo& info) override
    {
        if (meta_ == nullptr || index < 0 || index >= meta_->numParams()) return kInvalidArgument;
        const mpc::Param& p = meta_->param(index);
        info.id = (ParamID)index;
        copy16(info.title, 128, p.name.c_str());
        copy16(info.shortTitle, 128, p.name.c_str());
        copy16(info.units, 128, p.unit.c_str());
        switch (p.kind)
        {
            case mpc::Param::Kind::Bool:   info.stepCount = 1; break;
            case mpc::Param::Kind::Choice: info.stepCount = (int32)p.choices.size() - 1; break;
            case mpc::Param::Kind::Int:    info.stepCount = (int32)(p.max - p.min); break;
            default:                       info.stepCount = 0; break;
        }
        info.defaultNormalizedValue = p.toNormalised(p.def);
        info.unitId = kRootUnitId;
        info.flags = ParameterInfo::kCanAutomate | (p.kind == mpc::Param::Kind::Choice ? ParameterInfo::kIsList : 0);
        return kResultOk;
    }
    tresult PLUGIN_API getParamStringByValue(ParamID id, ParamValue value, String128 string) override
    {
        if (meta_ == nullptr || (int32)id >= meta_->numParams() || string == nullptr) return kInvalidArgument;
        const mpc::Param& p = meta_->param((int)id);
        const float plain = p.toPlain((float)value);
        std::string text;
        if (!meta_->formatValue((int)id, plain, text)) text = p.display(plain);
        copy16(string, 128, text.c_str());
        return kResultOk;
    }
    tresult PLUGIN_API getParamValueByString(ParamID id, TChar* string, ParamValue& value) override
    {
        if (meta_ == nullptr || (int32)id >= meta_->numParams() || string == nullptr) return kInvalidArgument;
        const mpc::Param& p = meta_->param((int)id);
        const std::string s = from16(string);
        for (size_t c = 0; c < p.choices.size(); ++c)
            if (p.choices[c] == s) { value = p.toNormalised((float)c); return kResultOk; }
        if (p.kind == mpc::Param::Kind::Bool && (s == "On" || s == "Off")) { value = s == "On" ? 1.0 : 0.0; return kResultOk; }
        char* end = nullptr;
        const double v = std::strtod(s.c_str(), &end);
        if (end == s.c_str()) return kResultFalse;
        value = p.toNormalised((float)v);
        return kResultOk;
    }
    ParamValue PLUGIN_API normalizedParamToPlain(ParamID id, ParamValue value) override
    {
        if (meta_ == nullptr || (int32)id >= meta_->numParams()) return value;
        return meta_->param((int)id).toPlain((float)value);
    }
    ParamValue PLUGIN_API plainParamToNormalized(ParamID id, ParamValue plain) override
    {
        if (meta_ == nullptr || (int32)id >= meta_->numParams()) return plain;
        return meta_->param((int)id).toNormalised((float)plain);
    }
    ParamValue PLUGIN_API getParamNormalized(ParamID id) override
    {
        if (meta_ == nullptr || (int32)id >= meta_->numParams()) return 0.0;
        return meta_->getNormalised((int)id);
    }
    tresult PLUGIN_API setParamNormalized(ParamID id, ParamValue value) override
    {
        if (meta_ == nullptr || (int32)id >= meta_->numParams()) return kInvalidArgument;
        meta_->setNormalised((int)id, (float)value);
        return kResultOk;
    }
    tresult PLUGIN_API setComponentHandler(IComponentHandler* handler) override
    {
        if (handler == handler_) return kResultOk;
        if (handler_) handler_->release();
        handler_ = handler;
        if (handler_) handler_->addRef();
        return kResultOk;
    }
    // The SX-240 style panel (desktop/ui_panel.h); on other systems the host's generic editor.
    IPlugView* PLUGIN_API createView(FIDString name) override
    {
        if (meta_ == nullptr || name == nullptr || std::strcmp(name, ViewType::kEditor) != 0) return nullptr;
        return createEditor(this);
    }

    // --- used by the editor ---------------------------------------------------
    TriPhaseChorus* meta() { return meta_; }
    void uiBeginEdit(int id) { if (handler_) handler_->beginEdit((ParamID)id); }
    void uiPerformEdit(int id, float v)
    {
        if (meta_ == nullptr) return;
        meta_->setNormalised(id, v);
        if (handler_) handler_->performEdit((ParamID)id, meta_->getNormalised(id));
    }
    void uiEndEdit(int id) { if (handler_) handler_->endEdit((ParamID)id); }
    void uiLoadProgram(int index)
    {
        if (meta_ == nullptr) return;
        meta_->setProgram(index);
        for (int k = 0; k < meta_->numParams(); ++k)
        {
            uiBeginEdit(k);
            if (handler_) handler_->performEdit((ParamID)k, meta_->getNormalised(k));
            uiEndEdit(k);
        }
    }

private:
    RefCounted<Controller> rc_;
    TriPhaseChorus* meta_ = nullptr;
    IComponentHandler* handler_ = nullptr;
};

// ---------------------------------------------------------------------------
// Editor: tpui::Panel in a native view (macOS NSView)
// ---------------------------------------------------------------------------
class ControllerHost : public tpui::ParamHost
{
public:
    explicit ControllerHost(Controller* c) : c_(c) {}
    int numParams() override { return c_->meta()->numParams(); }
    const char* paramName(int i) override { return c_->meta()->param(i).name.c_str(); }
    const char* paramUnit(int i) override { return c_->meta()->param(i).unit.c_str(); }
    int paramSteps(int i) override
    {
        const mpc::Param& p = c_->meta()->param(i);
        return p.kind == mpc::Param::Kind::Bool ? 1 : p.kind == mpc::Param::Kind::Choice ? (int)p.choices.size() - 1 : 0;
    }
    float defaultNorm(int i) override { const mpc::Param& p = c_->meta()->param(i); return p.toNormalised(p.def); }
    float getNorm(int i) override { return c_->meta()->getNormalised(i); }
    std::string valueText(int i, float norm) override
    {
        const mpc::Param& p = c_->meta()->param(i);
        const float plain = p.toPlain(norm);
        std::string s;
        if (!c_->meta()->formatValue(i, plain, s)) s = p.display(plain);
        return s;
    }
    void beginEdit(int i) override { c_->uiBeginEdit(i); }
    void performEdit(int i, float v) override { c_->uiPerformEdit(i, v); }
    void endEdit(int i) override { c_->uiEndEdit(i); }
    int numPrograms() override { return c_->meta()->numPrograms(); }
    std::string programName(int i) override { return c_->meta()->programName(i); }
    void loadProgram(int i) override { c_->uiLoadProgram(i); }
private:
    Controller* c_;
};

#if defined(__APPLE__)
typedef tpui::mac::NativeView NativeEditor;
#define TP_HAS_EDITOR 1
#elif defined(_WIN32)
typedef tpui::win::NativeView NativeEditor;
#define TP_HAS_EDITOR 1
#endif

class EditorView : public IPlugView, public IPlugViewContentScaleSupport
{
public:
    explicit EditorView(Controller* c) : controller_(c), host_(c) { controller_->addRef(); }
    virtual ~EditorView()
    {
#if defined(TP_HAS_EDITOR)
        delete native_;
#endif
        controller_->release();
    }
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (obj == nullptr) return kInvalidArgument;
        if (FUnknownPrivate::iidEqual(iid, FUnknown_iid) || FUnknownPrivate::iidEqual(iid, IPlugView_iid))
        { addRef(); *obj = static_cast<IPlugView*>(this); return kResultOk; }
        if (FUnknownPrivate::iidEqual(iid, IPlugViewContentScaleSupport_iid))
        { addRef(); *obj = static_cast<IPlugViewContentScaleSupport*>(this); return kResultOk; }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return rc_.add(); }
    uint32 PLUGIN_API release() override { return rc_.rel(this); }

    // macOS: an NSView (the system scales it). Windows: an HWND, sized in pixels
    // at the display scale the host reports through setContentScaleFactor().
    tresult PLUGIN_API isPlatformTypeSupported(FIDString type) override
    {
        if (type == nullptr) return kResultFalse;
#if defined(__APPLE__)
        return std::strcmp(type, kPlatformTypeNSView) == 0 ? kResultTrue : kResultFalse;
#elif defined(_WIN32)
        return std::strcmp(type, kPlatformTypeHWND) == 0 ? kResultTrue : kResultFalse;
#else
        return kResultFalse;
#endif
    }
    tresult PLUGIN_API attached(void* parent, FIDString type) override
    {
        if (isPlatformTypeSupported(type) != kResultTrue) return kResultFalse;
#if defined(TP_HAS_EDITOR)
        if (native_ != nullptr) return kResultFalse;
        native_ = new NativeEditor(&host_);
#if defined(_WIN32)
        const bool ok = native_->attach(parent, scale_);
#else
        const bool ok = native_->attach(parent);
#endif
        if (!ok) { delete native_; native_ = nullptr; return kResultFalse; }
        return kResultOk;
#else
        (void)parent; return kResultFalse;
#endif
    }
    tresult PLUGIN_API removed() override
    {
#if defined(TP_HAS_EDITOR)
        delete native_; native_ = nullptr;
#endif
        return kResultOk;
    }
    tresult PLUGIN_API onWheel(float) override { return kResultFalse; }
    tresult PLUGIN_API onKeyDown(char16, int16, int16) override { return kResultFalse; }
    tresult PLUGIN_API onKeyUp(char16, int16, int16) override { return kResultFalse; }
    tresult PLUGIN_API getSize(ViewRect* size) override
    {
        if (size == nullptr) return kInvalidArgument;
        *size = ViewRect(0, 0, width(), height());
        return kResultOk;
    }
    tresult PLUGIN_API onSize(ViewRect*) override { return kResultOk; }
    tresult PLUGIN_API onFocus(TBool) override { return kResultOk; }
    tresult PLUGIN_API setFrame(IPlugFrame* frame) override { frame_ = frame; return kResultOk; }   // not owned
    tresult PLUGIN_API canResize() override { return kResultFalse; }
    tresult PLUGIN_API checkSizeConstraint(ViewRect* rect) override
    {
        if (rect == nullptr) return kInvalidArgument;
        rect->right = rect->left + width();
        rect->bottom = rect->top + height();
        return kResultTrue;
    }

    // IPlugViewContentScaleSupport (Windows hosts; macOS scales views itself)
    tresult PLUGIN_API setContentScaleFactor(ScaleFactor factor) override
    {
#if defined(_WIN32)
        const float f = factor < 0.5f ? 0.5f : (factor > 4.0f ? 4.0f : factor);
        if (std::fabs(f - scale_) < 1e-3f) return kResultOk;
        scale_ = f;
        if (native_ != nullptr) native_->setScale(scale_);
        if (frame_ != nullptr) { ViewRect r(0, 0, width(), height()); frame_->resizeView(this, &r); }
        return kResultOk;
#else
        (void)factor; return kResultFalse;
#endif
    }

private:
    int32 width() const { return (int32)std::lround(tpui::Panel::kW * scale_); }
    int32 height() const { return (int32)std::lround(tpui::Panel::kH * scale_); }

    RefCounted<EditorView> rc_;
    Controller* controller_;
    ControllerHost host_;
    IPlugFrame* frame_ = nullptr;
    float scale_ = 1.0f;
#if defined(TP_HAS_EDITOR)
    NativeEditor* native_ = nullptr;
#endif
};

inline IPlugView* createEditor(Controller* c)
{
#if defined(TP_HAS_EDITOR)
    return new EditorView(c);
#else
    (void)c;
    return nullptr;   // no native embedding on this system: the host shows its generic editor
#endif
}

// ---------------------------------------------------------------------------
// Factory
// ---------------------------------------------------------------------------
class Factory : public IPluginFactory3
{
public:
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (obj == nullptr) return kInvalidArgument;
        if (FUnknownPrivate::iidEqual(iid, FUnknown_iid) || FUnknownPrivate::iidEqual(iid, IPluginFactory_iid) ||
            FUnknownPrivate::iidEqual(iid, IPluginFactory2_iid) || FUnknownPrivate::iidEqual(iid, IPluginFactory3_iid))
        { *obj = static_cast<IPluginFactory3*>(this); return kResultOk; }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }    // static object
    uint32 PLUGIN_API release() override { return 1; }

    tresult PLUGIN_API getFactoryInfo(PFactoryInfo* info) override
    {
        if (info == nullptr) return kInvalidArgument;
        *info = PFactoryInfo();
        copy8(info->vendor, sizeof(info->vendor), kVendor);
        copy8(info->url, sizeof(info->url), "");
        copy8(info->email, sizeof(info->email), "");
        info->flags = PFactoryInfo::kUnicode;
        return kResultOk;
    }
    int32 PLUGIN_API countClasses() override { return 2; }
    tresult PLUGIN_API getClassInfo(int32 index, PClassInfo* info) override
    {
        if (info == nullptr || index < 0 || index > 1) return kInvalidArgument;
        *info = PClassInfo();
        std::memcpy(info->cid, index == 0 ? kProcessorUID : kControllerUID, sizeof(TUID));
        info->cardinality = PClassInfo::kManyInstances;
        copy8(info->category, sizeof(info->category), index == 0 ? kVstAudioEffectClass : kVstComponentControllerClass);
        copy8(info->name, sizeof(info->name), index == 0 ? kName : "TriPhase Chorus Controller");
        return kResultOk;
    }
    tresult PLUGIN_API createInstance(FIDString cid, FIDString iid, void** obj) override
    {
        if (obj == nullptr) return kInvalidArgument;
        *obj = nullptr;
        FUnknown* inst = nullptr;
        if (FUnknownPrivate::iidEqual(cid, kProcessorUID)) inst = static_cast<IComponent*>(new Processor());
        else if (FUnknownPrivate::iidEqual(cid, kControllerUID)) inst = static_cast<IEditController*>(new Controller());
        else return kNoInterface;
        const tresult r = inst->queryInterface(iid, obj);
        inst->release();   // the caller holds the reference from queryInterface (if it succeeded)
        return r;
    }
    tresult PLUGIN_API getClassInfo2(int32 index, PClassInfo2* info) override
    {
        if (info == nullptr || index < 0 || index > 1) return kInvalidArgument;
        *info = PClassInfo2();
        std::memcpy(info->cid, index == 0 ? kProcessorUID : kControllerUID, sizeof(TUID));
        info->cardinality = PClassInfo::kManyInstances;
        copy8(info->category, sizeof(info->category), index == 0 ? kVstAudioEffectClass : kVstComponentControllerClass);
        copy8(info->name, sizeof(info->name), index == 0 ? kName : "TriPhase Chorus Controller");
        info->classFlags = index == 0 ? (uint32)kDistributable : 0u;
        copy8(info->subCategories, sizeof(info->subCategories), index == 0 ? PlugType::kFxModulation : "");
        copy8(info->vendor, sizeof(info->vendor), kVendor);
        copy8(info->version, sizeof(info->version), kVersion);
        copy8(info->sdkVersion, sizeof(info->sdkVersion), kVstVersionString);
        return kResultOk;
    }
    tresult PLUGIN_API getClassInfoUnicode(int32 index, PClassInfoW* info) override
    {
        if (info == nullptr || index < 0 || index > 1) return kInvalidArgument;
        *info = PClassInfoW();
        std::memcpy(info->cid, index == 0 ? kProcessorUID : kControllerUID, sizeof(TUID));
        info->cardinality = PClassInfo::kManyInstances;
        copy8(info->category, sizeof(info->category), index == 0 ? kVstAudioEffectClass : kVstComponentControllerClass);
        copy16(info->name, 64, index == 0 ? kName : "TriPhase Chorus Controller");
        info->classFlags = index == 0 ? (uint32)kDistributable : 0u;
        copy8(info->subCategories, sizeof(info->subCategories), index == 0 ? PlugType::kFxModulation : "");
        copy16(info->vendor, 64, kVendor);
        copy16(info->version, 64, kVersion);
        copy16(info->sdkVersion, 64, kVstVersionString);
        return kResultOk;
    }
    tresult PLUGIN_API setHostContext(FUnknown* /*context*/) override { return kResultOk; }
};

static Factory gFactory;

} // namespace tpv3

// ---------------------------------------------------------------------------
// Module entry points
// ---------------------------------------------------------------------------
extern "C" {
MPC_EXPORT Steinberg::IPluginFactory* PLUGIN_API GetPluginFactory() { return &tpv3::gFactory; }
#if defined(__APPLE__)
MPC_EXPORT bool bundleEntry(void*) { return true; }
MPC_EXPORT bool bundleExit(void) { return true; }
#elif defined(_WIN32)
MPC_EXPORT bool InitDll() { return true; }
MPC_EXPORT bool ExitDll() { return true; }
#else
MPC_EXPORT bool ModuleEntry(void*) { return true; }
MPC_EXPORT bool ModuleExit(void) { return true; }
#endif
}
