// probe.h - load the installed VST3 the way a DAW does, and report each step.
//
// SPDX-License-Identifier: MIT
//
// Used by the Windows installer (setup_win.cpp) after installing: it runs this
// in a separate process (so a crash cannot take the installer down) and shows
// the result, so a problem on someone else's PC can be diagnosed from a photo
// of the window. The same code runs on Linux against the Linux build of the
// plugin (probe_test.cpp), which is how it is tested.
//
// VST3 steps: module entry, factory and class info, the processor's whole life
// (initialize, buses, setupProcessing, activate, process audio, state), the
// controller (parameters, component state), and on Windows the editor
// (createView, attach to a hidden window, remove). runVst2() does the same
// for the VST2 entry point (open, process, chunk, editor, close).

#pragma once
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivsthostapplication.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/vstspeaker.h"
#include "mpc_vst2_abi.h"   // VST2 structures (framework/, MIT)

#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace tpprobe {

using namespace Steinberg;
using namespace Steinberg::Vst;

using Out = void (*)(const char* line);

inline void say(Out out, const char* fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    out(buf);
}

inline std::string narrow(const char16* s, int max)
{
    std::string r;
    for (int i = 0; i < max && s[i] != 0; ++i) r += (s[i] < 128) ? (char)s[i] : '?';
    return r;
}
inline std::string fixed(const char8* s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n] != 0) ++n;
    return std::string(s, n);
}

// --- minimal host objects (stack-allocated, so reference counts are fake) ------
template <class I, const TUID& kIID>
struct Simple : I
{
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(iid, FUnknown_iid) || FUnknownPrivate::iidEqual(iid, kIID)) { *obj = this; return kResultOk; }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
};

struct HostApp : Simple<IHostApplication, IHostApplication_iid>
{
    tresult PLUGIN_API getName(String128 name) override
    {
        const char* n = "TriPhase Chorus Setup check";
        int i = 0;
        for (; n[i] != 0 && i < 127; ++i) name[i] = (char16)n[i];
        name[i] = 0;
        return kResultOk;
    }
    tresult PLUGIN_API createInstance(TUID, TUID, void** obj) override { *obj = nullptr; return kResultFalse; }
};

struct Handler : Simple<IComponentHandler, IComponentHandler_iid>
{
    tresult PLUGIN_API beginEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API performEdit(ParamID, ParamValue) override { return kResultOk; }
    tresult PLUGIN_API endEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API restartComponent(int32) override { return kResultOk; }
};

struct Frame : Simple<IPlugFrame, IPlugFrame_iid>
{
    tresult PLUGIN_API resizeView(IPlugView* view, ViewRect* r) override { return view != nullptr && r != nullptr ? view->onSize(r) : kInvalidArgument; }
};

struct MemStream : Simple<IBStream, IBStream_iid>
{
    std::vector<uint8> data;
    int64 pos = 0;
    tresult PLUGIN_API read(void* buffer, int32 n, int32* numRead) override
    {
        const int64 avail = (int64)data.size() - pos;
        const int32 k = (int32)(n < avail ? n : (avail > 0 ? avail : 0));
        if (k > 0) std::memcpy(buffer, data.data() + pos, (size_t)k);
        pos += k;
        if (numRead != nullptr) *numRead = k;
        return kResultOk;
    }
    tresult PLUGIN_API write(void* buffer, int32 n, int32* numWritten) override
    {
        if (n < 0) return kInvalidArgument;
        if ((size_t)(pos + n) > data.size()) data.resize((size_t)(pos + n));
        std::memcpy(data.data() + pos, buffer, (size_t)n);
        pos += n;
        if (numWritten != nullptr) *numWritten = n;
        return kResultOk;
    }
    tresult PLUGIN_API seek(int64 p, int32 mode, int64* result) override
    {
        const int64 base = mode == kIBSeekSet ? 0 : mode == kIBSeekCur ? pos : (int64)data.size();
        if (base + p < 0) return kInvalidArgument;
        pos = base + p;
        if (result != nullptr) *result = pos;
        return kResultOk;
    }
    tresult PLUGIN_API tell(int64* p) override { if (p != nullptr) *p = pos; return kResultOk; }
};

template <class T>
struct Ptr   // releases on scope exit
{
    T* p = nullptr;
    ~Ptr() { if (p != nullptr) p->release(); }
    T* operator->() const { return p; }
    void** out() { return reinterpret_cast<void**>(&p); }
};

// Platform hooks for the editor test (Windows: a hidden window; elsewhere: skipped).
struct EditorTarget
{
    virtual ~EditorTarget() {}
    virtual const char* platform() = 0;
    virtual void* parent() = 0;
    virtual void pump(int ms) = 0;   // run the message loop for a while
};

// Runs every step; returns 0 when all passed, else the number of the failing step.
inline int run(IPluginFactory* factory, Out out, EditorTarget* editor)
{
    int step = 0;
#define TP_STEP(name) say(out, "step %d: %s", ++step, name)
#define TP_FAIL(...) do { say(out, "FAIL: " __VA_ARGS__); return step; } while (0)

    TP_STEP("factory");
    if (factory == nullptr) TP_FAIL("GetPluginFactory returned nothing");
    PFactoryInfo fi;
    if (factory->getFactoryInfo(&fi) != kResultOk) TP_FAIL("getFactoryInfo");
    say(out, "  vendor '%s', %d classes", fixed(fi.vendor, sizeof(fi.vendor)).c_str(), (int)factory->countClasses());

    TUID procId = {0}, ctrlId = {0};
    bool haveProc = false;
    Ptr<IPluginFactory2> f2;
    factory->queryInterface(IPluginFactory2_iid, f2.out());
    for (int32 i = 0; i < factory->countClasses(); ++i)
    {
        PClassInfo ci;
        if (factory->getClassInfo(i, &ci) != kResultOk) TP_FAIL("getClassInfo(%d)", (int)i);
        std::string extra;
        PClassInfo2 c2;
        if (f2.p != nullptr && f2->getClassInfo2(i, &c2) == kResultOk)
            extra = " [" + fixed(c2.subCategories, sizeof(c2.subCategories)) + "] v" + fixed(c2.version, sizeof(c2.version)) + " sdk " + fixed(c2.sdkVersion, sizeof(c2.sdkVersion));
        say(out, "  class %d: '%s' (%s)%s", (int)i, fixed(ci.name, sizeof(ci.name)).c_str(), fixed(ci.category, sizeof(ci.category)).c_str(), extra.c_str());
        if (!haveProc && std::strcmp(ci.category, kVstAudioEffectClass) == 0) { std::memcpy(procId, ci.cid, sizeof(TUID)); haveProc = true; }
    }
    if (!haveProc) TP_FAIL("no audio effect class");

    HostApp host;
    TP_STEP("processor");
    Ptr<IComponent> comp;
    if (factory->createInstance(procId, IComponent_iid, comp.out()) != kResultOk || comp.p == nullptr) TP_FAIL("createInstance(processor)");
    if (comp->initialize(&host) != kResultOk) TP_FAIL("IComponent::initialize");
    const int32 nIn = comp->getBusCount(kAudio, Steinberg::Vst::kInput), nOut = comp->getBusCount(kAudio, Steinberg::Vst::kOutput);
    say(out, "  audio buses: %d in, %d out", (int)nIn, (int)nOut);
    if (nOut < 1) TP_FAIL("no audio output bus");
    for (int32 b = 0; b < nIn; ++b) comp->activateBus(kAudio, Steinberg::Vst::kInput, b, true);
    for (int32 b = 0; b < nOut; ++b) comp->activateBus(kAudio, Steinberg::Vst::kOutput, b, true);
    if (comp->getControllerClassId(ctrlId) != kResultOk) TP_FAIL("getControllerClassId");

    Ptr<IAudioProcessor> proc;
    if (comp->queryInterface(IAudioProcessor_iid, proc.out()) != kResultOk || proc.p == nullptr) TP_FAIL("no IAudioProcessor");
    SpeakerArrangement st = SpeakerArr::kStereo;
    if (proc->setBusArrangements(&st, nIn > 0 ? 1 : 0, &st, 1) != kResultTrue) say(out, "  note: stereo arrangement refused");
    if (proc->canProcessSampleSize(kSample32) != kResultTrue) TP_FAIL("32-bit float not supported");
    ProcessSetup setup{kRealtime, kSample32, 512, 48000.0};
    if (proc->setupProcessing(setup) != kResultOk) TP_FAIL("setupProcessing");
    if (comp->setActive(true) != kResultOk) TP_FAIL("setActive(true)");
    proc->setProcessing(true);

    TP_STEP("audio");
    const int frames = 512, blocks = 200;   // ~2.1 s at 48 kHz
    std::vector<float> inL(frames), inR(frames), outL(frames), outR(frames);
    float* ins[2] = {inL.data(), inR.data()};
    float* outs[2] = {outL.data(), outR.data()};
    AudioBusBuffers ib, ob;
    ib.numChannels = 2; ib.silenceFlags = 0; ib.channelBuffers32 = ins;
    ob.numChannels = 2; ob.silenceFlags = 0; ob.channelBuffers32 = outs;
    ProcessContext ctx{};
    ctx.sampleRate = 48000.0;
    ctx.tempo = 120.0;
    ctx.state = ProcessContext::kTempoValid;
    ProcessData pd;
    pd.processMode = kRealtime; pd.symbolicSampleSize = kSample32; pd.numSamples = frames;
    pd.numInputs = nIn > 0 ? 1 : 0; pd.numOutputs = 1; pd.inputs = nIn > 0 ? &ib : nullptr; pd.outputs = &ob;
    pd.processContext = &ctx;
    double peak = 0.0, diff = 0.0;
    bool finite = true;
    const auto t0 = std::chrono::steady_clock::now();
    for (int b = 0; b < blocks; ++b)
    {
        for (int i = 0; i < frames; ++i)
        {
            const double t = (double)(b * frames + i) / 48000.0;
            inL[i] = inR[i] = (float)(0.25 * std::sin(2.0 * 3.141592653589793 * 220.0 * t));
        }
        if (proc->process(pd) != kResultOk) TP_FAIL("process() returned an error in block %d", b);
        for (int i = 0; i < frames; ++i)
        {
            if (!std::isfinite(outL[i]) || !std::isfinite(outR[i])) finite = false;
            peak = std::fmax(peak, std::fmax(std::fabs(outL[i]), std::fabs(outR[i])));
            if (b > blocks / 2) diff = std::fmax(diff, std::fabs(outL[i] - outR[i]));
        }
        ctx.projectTimeSamples += frames;
    }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!finite) TP_FAIL("audio output is not a number (NaN/inf)");
    if (peak < 1e-4) TP_FAIL("audio output is silent");
    say(out, "  2.1 s of audio: peak %.2f, stereo spread %.3f, %.1f%% of one CPU core", peak, diff, 100.0 * secs / (blocks * frames / 48000.0));
    proc->setProcessing(false);
    comp->setActive(false);

    TP_STEP("state");
    MemStream state;
    if (comp->getState(&state) != kResultOk || state.data.empty()) TP_FAIL("getState");
    state.pos = 0;
    if (comp->setState(&state) != kResultOk) TP_FAIL("setState");
    say(out, "  state: %d bytes, restored", (int)state.data.size());

    TP_STEP("controller");
    Ptr<IEditController> ctrl;
    if (factory->createInstance(ctrlId, IEditController_iid, ctrl.out()) != kResultOk || ctrl.p == nullptr) TP_FAIL("createInstance(controller)");
    if (ctrl->initialize(&host) != kResultOk) TP_FAIL("IEditController::initialize");
    Handler handler;
    ctrl->setComponentHandler(&handler);
    state.pos = 0;
    if (ctrl->setComponentState(&state) != kResultOk) TP_FAIL("setComponentState");
    const int32 np = ctrl->getParameterCount();
    std::string names;
    for (int32 i = 0; i < np; ++i)
    {
        ParameterInfo pi;
        if (ctrl->getParameterInfo(i, pi) != kResultOk) TP_FAIL("getParameterInfo(%d)", (int)i);
        if (i < 4) names += (i ? ", " : "") + narrow(pi.title, 128);
    }
    say(out, "  %d parameters (%s, ...)", (int)np, names.c_str());

    TP_STEP("editor");
    {
        Ptr<IPlugView> view;
        view.p = ctrl->createView(ViewType::kEditor);
        if (view.p == nullptr) say(out, "  no editor on this system (the DAW shows its own sliders)");
        else
        {
            ViewRect r;
            view->getSize(&r);
            say(out, "  editor size %dx%d", (int)r.getWidth(), (int)r.getHeight());
            if (editor != nullptr)
            {
                if (view->isPlatformTypeSupported(editor->platform()) != kResultTrue) TP_FAIL("editor does not support %s", editor->platform());
                Frame frame;
                view->setFrame(&frame);
                if (view->attached(editor->parent(), editor->platform()) != kResultOk) TP_FAIL("editor could not open its window");
                editor->pump(400);
                view->removed();
                view->setFrame(nullptr);
                say(out, "  editor window opened and closed");
            }
        }
    }
    ctrl->setComponentHandler(nullptr);
    ctrl->terminate();
    comp->terminate();
    say(out, "OK: all %d steps passed", step);
    return 0;
#undef TP_STEP
#undef TP_FAIL
}


// --- VST2 --------------------------------------------------------------------
inline VstIntPtr vst2Host(AEffect*, VstInt32 opcode, VstInt32, VstIntPtr, void*, float)
{
    switch (opcode)
    {
        case audioMasterVersion: return 2400;
        case audioMasterBeginEdit: case audioMasterEndEdit: case audioMasterUpdateDisplay: return 1;
        default: return 0;
    }
}

inline int runVst2(AEffect* (*mainFn)(audioMasterCallback), Out out, EditorTarget* editor)
{
    int step = 0;
#define TP_STEP(name) say(out, "step %d: %s", ++step, name)
#define TP_FAIL(...) do { say(out, "FAIL: " __VA_ARGS__); return step; } while (0)
    TP_STEP("VSTPluginMain");
    if (mainFn == nullptr) TP_FAIL("no VSTPluginMain");
    AEffect* e = mainFn(&vst2Host);
    if (e == nullptr || e->magic != kEffectMagic) TP_FAIL("VSTPluginMain returned no effect");
    e->dispatcher(e, effOpen, 0, 0, nullptr, 0.0f);
    char name[256] = {0}, vendor[256] = {0};
    e->dispatcher(e, effGetEffectName, 0, 0, name, 0.0f);
    e->dispatcher(e, effGetVendorString, 0, 0, vendor, 0.0f);
    say(out, "  '%s' by '%s', %d parameters, %d programs, %d in / %d out%s", name, vendor, (int)e->numParams, (int)e->numPrograms,
        (int)e->numInputs, (int)e->numOutputs, (e->flags & effFlagsHasEditor) ? ", has editor" : "");

    TP_STEP("audio");
    e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, 48000.0f);
    e->dispatcher(e, effSetBlockSize, 0, 512, nullptr, 0.0f);
    e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0.0f);
    e->dispatcher(e, effStartProcess, 0, 0, nullptr, 0.0f);
    const int frames = 512, blocks = 200;
    std::vector<float> inL(frames), inR(frames), outL(frames), outR(frames);
    float* ins[2] = {inL.data(), inR.data()};
    float* outs[2] = {outL.data(), outR.data()};
    double peak = 0.0;
    bool finite = true;
    for (int b = 0; b < blocks; ++b)
    {
        for (int i = 0; i < frames; ++i)
            inL[i] = inR[i] = (float)(0.25 * std::sin(2.0 * 3.141592653589793 * 220.0 * (double)(b * frames + i) / 48000.0));
        e->processReplacing(e, ins, outs, frames);
        for (int i = 0; i < frames; ++i)
        {
            if (!std::isfinite(outL[i]) || !std::isfinite(outR[i])) finite = false;
            peak = std::fmax(peak, std::fmax(std::fabs(outL[i]), std::fabs(outR[i])));
        }
    }
    if (!finite) TP_FAIL("audio output is not a number (NaN/inf)");
    if (peak < 1e-4) TP_FAIL("audio output is silent");
    say(out, "  2.1 s of audio: peak %.2f", peak);

    TP_STEP("state");
    void* chunk = nullptr;
    const VstIntPtr n = e->dispatcher(e, effGetChunk, 0, 0, &chunk, 0.0f);
    if (n <= 0 || chunk == nullptr) TP_FAIL("effGetChunk");
    std::vector<uint8_t> saved(static_cast<uint8_t*>(chunk), static_cast<uint8_t*>(chunk) + n);
    if (e->dispatcher(e, effSetChunk, 0, (VstIntPtr)saved.size(), saved.data(), 0.0f) != 1) TP_FAIL("effSetChunk");
    say(out, "  state: %d bytes, restored", (int)n);

    TP_STEP("editor");
    if ((e->flags & effFlagsHasEditor) == 0) say(out, "  no editor (the DAW shows its own sliders)");
    else
    {
        ERect* r = nullptr;
        if (e->dispatcher(e, effEditGetRect, 0, 0, &r, 0.0f) == 0 || r == nullptr) TP_FAIL("effEditGetRect");
        say(out, "  editor size %dx%d", r->right - r->left, r->bottom - r->top);
        if (editor != nullptr)
        {
            if (e->dispatcher(e, effEditOpen, 0, 0, editor->parent(), 0.0f) == 0) TP_FAIL("editor could not open its window");
            editor->pump(400);
            e->dispatcher(e, effEditClose, 0, 0, nullptr, 0.0f);
            say(out, "  editor window opened and closed");
        }
    }
    e->dispatcher(e, effStopProcess, 0, 0, nullptr, 0.0f);
    e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0.0f);
    e->dispatcher(e, effClose, 0, 0, nullptr, 0.0f);
    say(out, "OK: all %d steps passed", step);
    return 0;
#undef TP_STEP
#undef TP_FAIL
}

} // namespace tpprobe
