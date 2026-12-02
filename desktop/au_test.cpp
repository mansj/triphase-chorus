// au_test.cpp - exercises the AU wrapper on any OS (no macOS needed).
//
// SPDX-License-Identifier: MIT
//
// Compiles au_wrapper.cpp with AUW_TEST_SHIM, supplies a small mock
// CoreFoundation (reference counted, with leak tracking) and plays the role of
// a host, following the checks Apple's auval performs: properties, parameter
// round trips, presets, ClassInfo save/restore, channel configurations,
// several frame sizes and sample rates, render errors, bypass, notifications.
//
//   c++ -std=c++17 -DAUW_TEST_SHIM -fsanitize=address,undefined -I../../../framework -I../src au_test.cpp -o au_test
#define AUW_TEST_SHIM 1
#include "au_wrapper.cpp"

#include <cmath>
#include <cstdio>
#include <map>
#include <string>

using namespace auw;

// ---------------------------------------------------------------------------
// Mock CoreFoundation
// ---------------------------------------------------------------------------
namespace mock {
enum { kDict = 1, kData, kNumber, kString, kArray };
struct Obj
{
    int type; int rc = 1;
    std::string s; int32_t n = 0; std::vector<uint8_t> d;
    std::vector<std::pair<const void*, const void*>> dict; bool retains = false;
    std::vector<const void*> arr;
};
static int live = 0;
static Obj* make(int t) { ++live; Obj* o = new Obj(); o->type = t; return o; }
static Obj* O(const void* p) { return const_cast<Obj*>(static_cast<const Obj*>(p)); }
static void release(const void* p);
static const void* retain(const void* p) { O(p)->rc++; return p; }
static void release(const void* p)
{
    Obj* o = O(p);
    if (--o->rc > 0) return;
    if (o->type == kDict && o->retains) for (auto& kv : o->dict) { release(kv.first); release(kv.second); }
    if (o->type == kArray && o->retains) for (const void* v : o->arr) release(v);
    --live; delete o;
}
static CFStringRef strCreate(CFAllocatorRef, const char* s, UInt32) { Obj* o = make(kString); o->s = s; return o; }
static Boolean strGet(CFStringRef p, char* buf, CFIndex n, UInt32)
{
    const std::string& s = O(p)->s;
    if ((CFIndex)s.size() + 1 > n) return 0;
    std::memcpy(buf, s.c_str(), s.size() + 1); return 1;
}
static CFTypeID typeOf(CFTypeRef p) { return (CFTypeID)O(p)->type; }
static CFTypeID dictT() { return kDict; } static CFTypeID dataT() { return kData; }
static CFTypeID numT() { return kNumber; } static CFTypeID strT() { return kString; }
static CFMutableDictionaryRef dictCreate(CFAllocatorRef, CFIndex, const void* k, const void* v)
{ Obj* o = make(kDict); o->retains = k != nullptr && v != nullptr; return o; }
static void dictSet(CFMutableDictionaryRef d, const void* k, const void* v)
{
    Obj* o = O(d);
    for (auto& kv : o->dict)
        if (O(kv.first)->s == O(k)->s) { if (o->retains) { retain(v); release(kv.second); } kv.second = v; return; }
    if (o->retains) { retain(k); retain(v); }
    o->dict.push_back({k, v});
}
static const void* dictGet(CFDictionaryRef d, const void* k)
{
    for (auto& kv : O(d)->dict) if (O(kv.first)->s == O(k)->s) return kv.second;
    return nullptr;
}
static CFNumberRef numCreate(CFAllocatorRef, CFIndex, const void* v) { Obj* o = make(kNumber); std::memcpy(&o->n, v, 4); return o; }
static Boolean numGet(CFNumberRef p, CFIndex, void* v) { std::memcpy(v, &O(p)->n, 4); return 1; }
static CFDataRef dataCreate(CFAllocatorRef, const uint8_t* b, CFIndex n) { Obj* o = make(kData); o->d.assign(b, b + n); return o; }
static const uint8_t* dataPtr(CFDataRef p) { return O(p)->d.data(); }
static CFIndex dataLen(CFDataRef p) { return (CFIndex)O(p)->d.size(); }
static CFMutableArrayRef arrCreate(CFAllocatorRef, CFIndex, const void* cb) { Obj* o = make(kArray); o->retains = cb != nullptr; return o; }
static void arrAppend(CFMutableArrayRef a, const void* v) { if (O(a)->retains) retain(v); O(a)->arr.push_back(v); }
static int notifyCount = 0;
static OSStatus paramNotify(void*, void*, const AudioUnitParameter*) { ++notifyCount; return noErr; }
static int dummy[3];
} // namespace mock

bool auw::loadCF(CF& cf)
{
    using namespace mock;
    cf.StringCreateWithCString = strCreate; cf.StringGetCString = strGet; cf.Release = release; cf.Retain = retain;
    cf.GetTypeID = typeOf; cf.DictionaryGetTypeID = dictT; cf.DataGetTypeID = dataT; cf.NumberGetTypeID = numT;
    cf.StringGetTypeID = strT; cf.DictionaryCreateMutable = dictCreate; cf.DictionarySetValue = dictSet;
    cf.DictionaryGetValue = dictGet; cf.NumberCreate = numCreate; cf.NumberGetValue = numGet; cf.DataCreate = dataCreate;
    cf.DataGetBytePtr = dataPtr; cf.DataGetLength = dataLen; cf.ArrayCreateMutable = arrCreate; cf.ArrayAppendValue = arrAppend;
    cf.dictKeyCallBacks = &dummy[0]; cf.dictValueCallBacks = &dummy[1]; cf.arrayCallBacks = &dummy[2];
    cf.AUParameterListenerNotify = paramNotify;
    return true;
}

// ---------------------------------------------------------------------------
// Host side
// ---------------------------------------------------------------------------
static int failures = 0, checks = 0;
#define CHECK(cond, ...) do { ++checks; if (!(cond)) { ++failures; std::printf("FAIL %s:%d  ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

typedef OSStatus (*InitFn)(void*);
typedef OSStatus (*GetInfoFn)(void*, UInt32, UInt32, UInt32, UInt32*, Boolean*);
typedef OSStatus (*GetPropFn)(void*, UInt32, UInt32, UInt32, void*, UInt32*);
typedef OSStatus (*SetPropFn)(void*, UInt32, UInt32, UInt32, const void*, UInt32);
typedef OSStatus (*GetParamFn)(void*, UInt32, UInt32, UInt32, float*);
typedef OSStatus (*SetParamFn)(void*, UInt32, UInt32, UInt32, float, UInt32);
typedef OSStatus (*SchedFn)(void*, const AudioUnitParameterEvent*, UInt32);
typedef OSStatus (*RenderFn)(void*, UInt32*, const AudioTimeStamp*, UInt32, UInt32, AudioBufferList*);
typedef OSStatus (*ResetFn)(void*, UInt32, UInt32);
typedef OSStatus (*ListenFn)(void*, UInt32, AudioUnitPropertyListenerProc, void*);
typedef OSStatus (*NotifyFn)(void*, AURenderCallback, void*);

struct Host
{
    AudioComponentPlugInInterface* au = nullptr;
    InitFn init, uninit; GetInfoFn info; GetPropFn get; SetPropFn set; GetParamFn getp; SetParamFn setp;
    SchedFn sched; RenderFn render; ResetFn reset; ListenFn listen, unlisten; NotifyFn addNotify, removeNotify;
    template <typename T> T L(SInt16 s) { return reinterpret_cast<T>(au->Lookup(s)); }
    void bind()
    {
        init = L<InitFn>(0x01); uninit = L<InitFn>(0x02); info = L<GetInfoFn>(0x03); get = L<GetPropFn>(0x04);
        set = L<SetPropFn>(0x05); getp = L<GetParamFn>(0x06); setp = L<SetParamFn>(0x07); reset = L<ResetFn>(0x09);
        listen = L<ListenFn>(0x0A); render = L<RenderFn>(0x0E); addNotify = L<NotifyFn>(0x0F);
        removeNotify = L<NotifyFn>(0x10); sched = L<SchedFn>(0x11);
        unlisten = reinterpret_cast<ListenFn>(au->Lookup(0x12));
    }
    template <typename T> OSStatus getT(UInt32 id, UInt32 scope, UInt32 elem, T& v) { UInt32 sz = sizeof(T); return get(au, id, scope, elem, &v, &sz); }
    template <typename T> OSStatus setT(UInt32 id, UInt32 scope, UInt32 elem, const T& v) { return set(au, id, scope, elem, &v, sizeof(T)); }
};

// Input source: a sine per channel.
static double gPhase = 0.0;
static OSStatus inputProc(void*, UInt32*, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* io)
{
    for (UInt32 c = 0; c < io->mNumberBuffers; ++c)
    {
        float* p = static_cast<float*>(io->mBuffers[c].mData);
        for (UInt32 i = 0; i < frames; ++i) p[i] = (float)(0.3 * std::sin(gPhase + i * 0.05 + c));
    }
    gPhase += frames * 0.05;
    return noErr;
}
static int preCount = 0, postCount = 0, listenCount = 0;
static OSStatus notifyProc(void*, UInt32* flags, const AudioTimeStamp*, UInt32, UInt32, AudioBufferList*)
{
    if (*flags & kRender_PreRender) ++preCount;
    if (*flags & kRender_PostRender) ++postCount;
    return noErr;
}
static void listenerProc(void*, AudioUnit, UInt32, UInt32, UInt32) { ++listenCount; }

static bool renderBlock(Host& h, UInt32 outCh, UInt32 frames, bool nullBuffers, float* rmsOut = nullptr, OSStatus* err = nullptr)
{
    std::vector<float> store(outCh * frames, 0.0f);
    std::vector<uint8_t> listMem(sizeof(AudioBufferList) + sizeof(AudioBuffer) * 2);
    AudioBufferList* list = reinterpret_cast<AudioBufferList*>(listMem.data());
    list->mNumberBuffers = outCh;
    for (UInt32 c = 0; c < outCh; ++c)
    {
        list->mBuffers[c].mNumberChannels = 1;
        list->mBuffers[c].mDataByteSize = frames * 4;
        list->mBuffers[c].mData = nullBuffers ? nullptr : store.data() + c * frames;
    }
    AudioTimeStamp ts{}; ts.mSampleTime = gPhase; ts.mFlags = 1;
    UInt32 flags = 0;
    const OSStatus r = h.render(h.au, &flags, &ts, 0, frames, list);
    if (err) *err = r;
    if (r != noErr) return false;
    double acc = 0; bool finite = true;
    for (UInt32 c = 0; c < outCh; ++c)
    {
        const float* p = static_cast<const float*>(list->mBuffers[c].mData);
        if (p == nullptr) return false;
        for (UInt32 i = 0; i < frames; ++i) { if (!std::isfinite(p[i])) finite = false; acc += (double)p[i] * p[i]; }
    }
    if (rmsOut) *rmsOut = (float)std::sqrt(acc / (outCh * frames));
    return finite;
}

static void setFormat(Host& h, double sr, UInt32 in, UInt32 out)
{
    AudioStreamBasicDescription fi = canonical(sr, in), fo = canonical(sr, out);
    CHECK(h.setT(kProp_StreamFormat, kScopeInput, 0, fi) == noErr, "set input format %u ch", in);
    CHECK(h.setT(kProp_StreamFormat, kScopeOutput, 0, fo) == noErr, "set output format %u ch", out);
}

int main()
{
    {
        Host h;
        h.au = static_cast<AudioComponentPlugInInterface*>(TriPhaseChorusAUFactory(nullptr));
        CHECK(h.au && h.au->Open && h.au->Close && h.au->Lookup, "factory interface");
        CHECK(h.au->Open(h.au, (AudioComponentInstance)0x1234) == noErr, "Open");
        h.bind();
        CHECK(h.init && h.uninit && h.info && h.get && h.set && h.getp && h.setp && h.render && h.reset && h.sched, "required selectors");
        CHECK(h.au->Lookup(0x7777) == nullptr, "unknown selector -> null");

        // --- default formats ---------------------------------------------------
        for (UInt32 sc : {kScopeInput, kScopeOutput})
        {
            AudioStreamBasicDescription f{};
            CHECK(h.getT(kProp_StreamFormat, sc, 0, f) == noErr, "get stream format");
            CHECK(f.mChannelsPerFrame == 2 && f.mSampleRate == 44100.0 && f.mFormatID == kAudioFormatLinearPCM &&
                  f.mFormatFlags == (kFmtFloat | kFmtPacked | kFmtNonInterleaved) && f.mBitsPerChannel == 32, "default format canonical");
            UInt32 n = 0; CHECK(h.getT(kProp_ElementCount, sc, 0, n) == noErr && n == 1, "element count");
        }
        AudioStreamBasicDescription f{};
        CHECK(h.getT(kProp_StreamFormat, kScopeGlobal, 0, f) == kAudioUnitErr_InvalidScope, "format on global scope rejected");
        CHECK(h.getT(kProp_StreamFormat, kScopeInput, 1, f) == kAudioUnitErr_InvalidElement, "format on element 1 rejected");

        // --- required / recommended properties ---------------------------------
        UInt32 maxf = 0; CHECK(h.getT(kProp_MaximumFramesPerSlice, kScopeGlobal, 0, maxf) == noErr && maxf == 1156, "max frames default");
        Float64 lat = -1, tail = -1;
        CHECK(h.getT(kProp_Latency, kScopeGlobal, 0, lat) == noErr && lat == 0.0, "latency");
        CHECK(h.getT(kProp_TailTime, kScopeGlobal, 0, tail) == noErr && tail > 0.0, "tail");
        OSStatus lre = 1; CHECK(h.getT(kProp_LastRenderError, kScopeGlobal, 0, lre) == noErr && lre == noErr, "last render error");
        UInt32 byp = 9; CHECK(h.getT(kProp_BypassEffect, kScopeGlobal, 0, byp) == noErr && byp == 0, "bypass default");
        UInt32 sz = 0; Boolean wr = 0;
        CHECK(h.info(h.au, kProp_SupportedNumChannels, kScopeGlobal, 0, &sz, &wr) == noErr && sz == 3 * sizeof(AUChannelInfo) && !wr, "channel info size");
        AUChannelInfo ci[3] = {};
        UInt32 cisz = sizeof(ci);
        CHECK(h.get(h.au, kProp_SupportedNumChannels, kScopeGlobal, 0, ci, &cisz) == noErr && ci[0].inChannels == 1 && ci[1].outChannels == 2 && ci[2].inChannels == 2, "channel configs");
        CHECK(h.info(h.au, 9999, kScopeGlobal, 0, &sz, &wr) == kAudioUnitErr_InvalidProperty && sz == 0, "unknown property");
        CHECK(h.info(h.au, kProp_ClassInfo, kScopeGlobal, 0, &sz, &wr) == noErr && sz == sizeof(void*) && wr, "class info info");
        UInt32 probe = 0;
        CHECK(h.get(h.au, kProp_TailTime, kScopeGlobal, 0, nullptr, &probe) == noErr && probe == sizeof(Float64), "size probe with null data");

        // --- parameters ----------------------------------------------------------
        CHECK(h.info(h.au, kProp_ParameterList, kScopeGlobal, 0, &sz, &wr) == noErr && sz == 11 * 4, "parameter list size %u", sz);
        UInt32 ids[11]; UInt32 idsz = sizeof(ids);
        CHECK(h.get(h.au, kProp_ParameterList, kScopeGlobal, 0, ids, &idsz) == noErr && idsz == sizeof(ids), "parameter list");
        CHECK(h.info(h.au, kProp_ParameterList, kScopeInput, 0, &sz, &wr) == noErr && sz == 0, "empty list on input scope");
        for (UInt32 k = 0; k < 11; ++k)
        {
            AudioUnitParameterInfo pi{};
            CHECK(h.getT(kProp_ParameterInfo, kScopeGlobal, ids[k], pi) == noErr, "param info %u", k);
            CHECK(pi.minValue <= pi.defaultValue && pi.defaultValue <= pi.maxValue, "param %u default in range", k);
            CHECK((pi.flags & kFlag_IsReadable) && (pi.flags & kFlag_IsWritable), "param %u r/w", k);
            CHECK(pi.cfNameString != nullptr && std::strlen(pi.name) > 0, "param %u name", k);
            if (pi.flags & kFlag_CFNameRelease) mock::release(pi.cfNameString);
            float v = 0;
            CHECK(h.getp(h.au, ids[k], kScopeGlobal, 0, &v) == noErr && v >= pi.minValue && v <= pi.maxValue, "param %u value in range", k);
            for (float t : {pi.minValue, pi.maxValue, pi.defaultValue})
            {
                CHECK(h.setp(h.au, ids[k], kScopeGlobal, 0, t, 0) == noErr, "set param %u", k);
                float back = -1; h.getp(h.au, ids[k], kScopeGlobal, 0, &back);
                CHECK(back == t, "param %u round trip %g -> %g", k, t, back);
            }
            // string <-> value
            AudioUnitParameterStringFromValue sv{ids[k], &pi.defaultValue, nullptr};
            CHECK(h.getT(kProp_ParameterStringFromValue, kScopeGlobal, 0, sv) == noErr && sv.outString != nullptr, "string from value %u", k);
            if (sv.outString)
            {
                AudioUnitParameterValueFromString vs{ids[k], sv.outString, -12345.0f};
                CHECK(h.getT(kProp_ParameterValueFromString, kScopeGlobal, 0, vs) == noErr, "value from string %u (%s)", k, mock::O(sv.outString)->s.c_str());
                CHECK(std::fabs(vs.outValue - pi.defaultValue) <= 0.02f * (1.0f + std::fabs(pi.defaultValue)), "value from string %u: %g vs %g", k, vs.outValue, pi.defaultValue);
                mock::release(sv.outString);
            }
        }
        AudioUnitParameterInfo bad{};
        CHECK(h.getT(kProp_ParameterInfo, kScopeGlobal, 99, bad) == kAudioUnitErr_InvalidParameter, "bad parameter id");
        float dummy;
        CHECK(h.getp(h.au, 99, kScopeGlobal, 0, &dummy) == kAudioUnitErr_InvalidParameter, "get bad parameter");
        CHECK(h.setp(h.au, 2, kScopeGlobal, 0, 1e9f, 0) == noErr, "set out of range");
        h.getp(h.au, 2, kScopeGlobal, 0, &dummy); CHECK(dummy == 200.0f, "clamped to max (%g)", dummy);
        h.setp(h.au, 2, kScopeGlobal, 0, 100.0f, 0);

        // --- presets -------------------------------------------------------------
        CFArrayRef presets = nullptr;
        CHECK(h.getT(kProp_FactoryPresets, kScopeGlobal, 0, presets) == noErr && presets, "factory presets");
        const mock::Obj* pa = mock::O(presets);
        CHECK(pa->arr.size() == 8, "8 presets (%zu)", pa->arr.size());
        const AUPreset* p3 = static_cast<const AUPreset*>(pa->arr[3]);
        CHECK(p3->presetNumber == 3 && mock::O(p3->presetName)->s == "Wide Strings", "preset 3 name");
        int listenBefore = listenCount;
        CHECK(h.listen(h.au, kProp_PresentPreset, listenerProc, nullptr) == noErr, "add listener");
        AUPreset sel{3, nullptr};
        int notesBefore = mock::notifyCount;
        CHECK(h.setT(kProp_PresentPreset, kScopeGlobal, 0, sel) == noErr, "select preset 3");
        CHECK(listenCount == listenBefore + 1, "preset listener fired");
        CHECK(mock::notifyCount == notesBefore + 11, "parameter listeners notified");
        float width = 0; h.getp(h.au, 6, kScopeGlobal, 0, &width);
        CHECK(width == 150.0f, "preset applied (width %g)", width);
        AUPreset cur{}; CHECK(h.getT(kProp_PresentPreset, kScopeGlobal, 0, cur) == noErr && cur.presetNumber == 3, "present preset");
        if (cur.presetName) mock::release(cur.presetName);
        mock::release(presets);
        sel.presetNumber = 42; CHECK(h.setT(kProp_PresentPreset, kScopeGlobal, 0, sel) != noErr, "bad preset rejected");

        // --- ClassInfo save / restore -------------------------------------------
        h.setp(h.au, 2, kScopeGlobal, 0, 37.0f, 0);   // depth
        h.setp(h.au, 3, kScopeGlobal, 0, 0.7313f, 0); // rate (logarithmic: must still restore bit-exact)
        h.setp(h.au, 5, kScopeGlobal, 0, 2.3456f, 0); // delay (logarithmic)
        CFTypeRef state = nullptr;
        CHECK(h.getT(kProp_ClassInfo, kScopeGlobal, 0, state) == noErr && state, "save state");
        h.setp(h.au, 2, kScopeGlobal, 0, 180.0f, 0);
        CHECK(h.setT(kProp_ClassInfo, kScopeGlobal, 0, state) == noErr, "restore state");
        float depth = 0, rate = 0, delay = 0;
        h.getp(h.au, 2, kScopeGlobal, 0, &depth); h.getp(h.au, 3, kScopeGlobal, 0, &rate); h.getp(h.au, 5, kScopeGlobal, 0, &delay);
        CHECK(depth == 37.0f && rate == 0.7313f && delay == 2.3456f, "restored bit-exact: depth %.9g rate %.9g delay %.9g", depth, rate, delay);
        // tampered subtype must be refused
        {
            mock::Obj* d = mock::O(state);
            for (auto& kv : d->dict) if (mock::O(kv.first)->s == "subtype") mock::O(kv.second)->n = 1;
            CHECK(h.setT(kProp_ClassInfo, kScopeGlobal, 0, state) == kAudioUnitErr_InvalidPropertyValue, "foreign state refused");
        }
        mock::release(state);

        // --- rendering -------------------------------------------------------------
        h.addNotify(h.au, notifyProc, nullptr);
        float rms = 0; OSStatus err = 0;
        CHECK(!renderBlock(h, 2, 64, false, nullptr, &err) && err == kAudioUnitErr_Uninitialized, "render before init fails");
        AURenderCallbackStruct cb{inputProc, nullptr};
        CHECK(h.setT(kProp_SetRenderCallback, kScopeInput, 0, cb) == noErr, "set render callback");

        struct Cfg { UInt32 in, out; } cfgs[] = {{1, 1}, {1, 2}, {2, 2}};
        for (double sr : {44100.0, 48000.0, 96000.0, 192000.0})
            for (const Cfg& c : cfgs)
            {
                setFormat(h, sr, c.in, c.out);
                CHECK(h.init(h.au) == noErr, "initialize %g Hz %u-%u", sr, c.in, c.out);
                for (UInt32 n : {64u, 137u, 512u, 1156u})
                {
                    bool ok = renderBlock(h, c.out, n, false, &rms, &err);
                    CHECK(ok, "render %u frames %g Hz %u-%u (err %d)", n, sr, c.in, c.out, (int)err);
                }
                for (int b = 0; b < 40; ++b) renderBlock(h, c.out, 512, (b & 1) != 0, &rms, &err);   // also AU-provided buffers
                CHECK(rms > 0.01f, "audible output %g Hz %u-%u (rms %g)", sr, c.in, c.out, rms);
                CHECK(!renderBlock(h, c.out, 2000, false, nullptr, &err) && err == kAudioUnitErr_TooManyFramesToProcess, "too many frames");
                AudioStreamBasicDescription other = canonical(sr == 44100.0 ? 48000.0 : 44100.0, c.out);
                CHECK(h.setT(kProp_StreamFormat, kScopeOutput, 0, other) == kAudioUnitErr_PropertyNotWritable, "format change while initialized refused");
                UInt32 mf = 4096; CHECK(h.setT(kProp_MaximumFramesPerSlice, kScopeGlobal, 0, mf) == kAudioUnitErr_Initialized, "max frames while initialized refused");
                CHECK(h.uninit(h.au) == noErr, "uninitialize");
            }
        CHECK(preCount > 0 && preCount == postCount, "render notifications (%d / %d)", preCount, postCount);
        OSStatus lastErr = 0; h.getT(kProp_LastRenderError, kScopeGlobal, 0, lastErr);
        CHECK(lastErr == kAudioUnitErr_TooManyFramesToProcess, "last render error recorded (%d)", (int)lastErr);

        // unsupported channel configuration
        setFormat(h, 44100.0, 2, 1);
        CHECK(h.init(h.au) == kAudioUnitErr_FormatNotSupported, "2-1 refused");
        AudioStreamBasicDescription six = canonical(44100.0, 6);
        CHECK(h.setT(kProp_StreamFormat, kScopeOutput, 0, six) == kAudioUnitErr_FormatNotSupported, "6 channels refused");
        AudioStreamBasicDescription inter = canonical(44100.0, 2); inter.mFormatFlags &= ~kFmtNonInterleaved;
        CHECK(h.setT(kProp_StreamFormat, kScopeOutput, 0, inter) == kAudioUnitErr_FormatNotSupported, "interleaved refused");

        // bypass passes the input through unchanged
        setFormat(h, 44100.0, 2, 2);
        UInt32 bigger = 2048; CHECK(h.setT(kProp_MaximumFramesPerSlice, kScopeGlobal, 0, bigger) == noErr, "max frames settable");
        CHECK(h.init(h.au) == noErr, "init 2-2");
        UInt32 on = 1; h.setT(kProp_BypassEffect, kScopeGlobal, 0, on);
        {
            std::vector<float> store(2 * 256);
            std::vector<uint8_t> lm(sizeof(AudioBufferList) + sizeof(AudioBuffer) * 2);
            AudioBufferList* l = reinterpret_cast<AudioBufferList*>(lm.data());
            l->mNumberBuffers = 2;
            for (int c = 0; c < 2; ++c) { l->mBuffers[c].mNumberChannels = 1; l->mBuffers[c].mDataByteSize = 256 * 4; l->mBuffers[c].mData = store.data() + c * 256; }
            AudioTimeStamp ts{}; UInt32 fl = 0;
            const double ph = gPhase;
            CHECK(h.render(h.au, &fl, &ts, 0, 256, l) == noErr, "bypass render");
            CHECK(std::fabs(store[10] - (float)(0.3 * std::sin(ph + 10 * 0.05))) < 1e-6f, "bypass is transparent");
        }
        UInt32 off = 0; h.setT(kProp_BypassEffect, kScopeGlobal, 0, off);
        CHECK(renderBlock(h, 2, 2048, false, &rms, &err), "render 2048 after bypass");

        // scheduled parameters, reset, removal of the callback
        AudioUnitParameterEvent ev{}; ev.scope = kScopeGlobal; ev.parameter = 1; ev.eventType = 1; ev.eventValues.immediate.value = 50.0f;
        CHECK(h.sched(h.au, &ev, 1) == noErr, "schedule parameters");
        float mix = 0; h.getp(h.au, 1, kScopeGlobal, 0, &mix); CHECK(mix == 50.0f, "scheduled value applied");
        CHECK(h.reset(h.au, kScopeGlobal, 0) == noErr, "reset");
        CHECK(renderBlock(h, 2, 512, false, &rms, &err), "render after reset");
        CHECK(h.set(h.au, kProp_SetRenderCallback, kScopeInput, 0, nullptr, 0) == noErr, "remove callback");
        CHECK(!renderBlock(h, 2, 64, false, nullptr, &err) && err == kAudioUnitErr_NoConnection, "no input -> NoConnection");
        // --- the editor's adapter (AU custom view) -----------------------------------
        Instance* inst = nullptr; UInt32 isz = sizeof(inst);
        CHECK(h.get(h.au, kProp_TPInstance, kScopeGlobal, 0, &inst, &isz) == noErr && inst == reinterpret_cast<Instance*>(h.au) &&
              inst->magic == Instance::kMagic, "private instance property");
        UInt32 csz = 0; Boolean cw = 0;
        CHECK(h.info(h.au, kProp_CocoaUI, kScopeGlobal, 0, &csz, &cw) == kAudioUnitErr_InvalidProperty, "no CocoaUI without the view factory build");
        {
            AUViewHost vh(inst);
            CHECK(inst->views.size() == 1, "view host registered");
            tpui::Panel panel(&vh);
            CHECK(panel.update(), "panel renders through the AU host");
            float r0 = 0; h.getp(h.au, 3, kScopeGlobal, 0, &r0);
            panel.mouseDown(634 + 58 + 20, 62 + 12, false, false); panel.mouseDrag(0, 74 - 50, false); panel.mouseUp();
            float r1 = 0; h.getp(h.au, 3, kScopeGlobal, 0, &r1);
            CHECK(r1 > r0 * 1.5f, "panel drag changes the AU parameter (%g -> %g)", r0, r1);
            panel.mouseDown(634 + 58 + 20, 62 + 12, true, false);
            h.getp(h.au, 3, kScopeGlobal, 0, &r1);
            CHECK(std::fabs(r1 - 0.658f) < 1e-3f, "panel double-click resets the AU parameter (%g)", r1);
            int lc = listenCount;
            panel.mouseDown(222 + 4 * 31.5f + 10, 196 + 20, false, false); panel.mouseUp();   // program 5: Slow Swirl
            float d = 0; h.getp(h.au, 2, kScopeGlobal, 0, &d);
            AUPreset pp{}; h.getT(kProp_PresentPreset, kScopeGlobal, 0, pp);
            CHECK(d == 160.0f && pp.presetNumber == 4 && listenCount == lc + 1, "panel program button sets the AU preset (depth %g, preset %d)", d, (int)pp.presetNumber);
            if (pp.presetName) mock::release(pp.presetName);
            CHECK(panel.update() || true, "re-render after preset");
        }
        CHECK(inst->views.empty(), "view host unregistered");
        AUViewHost* orphan = new AUViewHost(inst);   // an editor left open while the AU closes

        h.removeNotify(h.au, notifyProc, nullptr);
        h.uninit(h.au);
        CHECK(h.au->Close(h.au) == noErr, "Close");
        CHECK(orphan->in == nullptr, "open editor detached on Close");
        {
            tpui::Panel late(orphan);
            late.mouseDown(634 + 20, 62 + 12, false, false); late.mouseDrag(0, 30, false); late.mouseUp();
            CHECK(late.update() || true, "inert editor is safe");
        }
        delete orphan;
    }
    CHECK(mock::live == 0, "no leaked CF objects (%d live)", mock::live);
    std::printf("%s: %d checks, %d failures\n", failures ? "FAIL" : "PASS", checks, failures);
    return failures ? 1 : 0;
}
