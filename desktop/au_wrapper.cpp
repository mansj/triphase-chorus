// au_wrapper.cpp - Audio Unit (AU v2, 'aufx') wrapper for the TriPhase Chorus.
//
// SPDX-License-Identifier: MIT
//
// A clean-room implementation of the Audio Unit v2 component interface, in the
// same spirit as the SDK's clean-room VST2 ABI (framework/mpc_vst2_abi.h):
//   * no Apple headers: the few types and constants an effect needs are
//     declared below; their values were checked against Apple's AudioToolbox /
//     CoreAudioTypes headers (via generated bindings) and Apple's open-source
//     AudioUnitSDK (Apache-2.0) was used as the reference for behaviour;
//   * CoreFoundation and AudioToolbox functions are looked up at load time with
//     dlsym, so the binary links only libSystem and can be cross-compiled.
//
// The DSP object is the very same mpc::Plugin subclass the MPC and VST2 builds
// use (TriPhaseChorus); this file only translates the AU protocol to it.
//
// Component: type 'aufx', subtype 'PgND', manufacturer 'Prxi'
// Factory:   TriPhaseChorusAUFactory  (named in the bundle's Info.plist)
// Editor:    the SX-240 style panel (ui_panel.h). With TP_AU_COCOA_VIEW (the
//            .component build) the AU offers kAudioUnitProperty_CocoaUI; the
//            Objective-C factory (au_cocoa_view.m) calls tp_au_create_view(),
//            which finds this instance through a private property.

#ifndef TRIPHASE_PLUGIN_CPP_INCLUDED
#define TRIPHASE_PLUGIN_CPP_INCLUDED
#include "../src/TriPhaseChorus.cpp"   // the plugin class (also provides VSTPluginMain)
#endif

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#if !defined(AUW_TEST_SHIM)
  #include <dlfcn.h>
#endif
#include "ui_panel.h"
#if defined(__APPLE__) && defined(TP_AU_COCOA_VIEW)
  #include "ui_mac.h"
#endif

namespace auw {

// ---------------------------------------------------------------------------
// Types (layouts as in CoreAudioTypes.h / AUComponent.h / AudioUnitProperties.h)
// ---------------------------------------------------------------------------
typedef int32_t  OSStatus;
typedef uint32_t UInt32;
typedef int32_t  SInt32;
typedef int16_t  SInt16;
typedef uint8_t  Boolean;
typedef double   Float64;
typedef const void* CFTypeRef;
typedef const void* CFStringRef;
typedef const void* CFDictionaryRef;
typedef void*       CFMutableDictionaryRef;
typedef const void* CFDataRef;
typedef const void* CFNumberRef;
typedef const void* CFArrayRef;
typedef void*       CFMutableArrayRef;
typedef const void* CFAllocatorRef;
typedef long        CFIndex;
typedef unsigned long CFTypeID;
typedef void*       AudioComponentInstance;   // opaque
typedef AudioComponentInstance AudioUnit;

struct AudioComponentDescription { UInt32 componentType, componentSubType, componentManufacturer, componentFlags, componentFlagsMask; };
typedef OSStatus (*AudioComponentMethod)(void* self, ...);
struct AudioComponentPlugInInterface
{
    OSStatus (*Open)(void* self, AudioComponentInstance instance);
    OSStatus (*Close)(void* self);
    AudioComponentMethod (*Lookup)(SInt16 selector);
    void* reserved;
};

struct SMPTETime { SInt16 mSubframes, mSubframeDivisor; UInt32 mCounter, mType, mFlags; SInt16 mHours, mMinutes, mSeconds, mFrames; };
struct AudioTimeStamp { Float64 mSampleTime; uint64_t mHostTime; Float64 mRateScalar; uint64_t mWordClockTime; SMPTETime mSMPTETime; UInt32 mFlags, mReserved; };
struct AudioBuffer { UInt32 mNumberChannels; UInt32 mDataByteSize; void* mData; };
struct AudioBufferList { UInt32 mNumberBuffers; AudioBuffer mBuffers[1]; };
struct AudioStreamBasicDescription
{
    Float64 mSampleRate; UInt32 mFormatID, mFormatFlags, mBytesPerPacket, mFramesPerPacket,
    mBytesPerFrame, mChannelsPerFrame, mBitsPerChannel, mReserved;
};
typedef OSStatus (*AURenderCallback)(void* inRefCon, UInt32* ioActionFlags, const AudioTimeStamp* inTimeStamp,
                                     UInt32 inBusNumber, UInt32 inNumberFrames, AudioBufferList* ioData);
struct AURenderCallbackStruct { AURenderCallback inputProc; void* inputProcRefCon; };
typedef void (*AudioUnitPropertyListenerProc)(void* inRefCon, AudioUnit inUnit, UInt32 inID, UInt32 inScope, UInt32 inElement);
struct AudioUnitConnection { AudioUnit sourceAudioUnit; UInt32 sourceOutputNumber; UInt32 destInputNumber; };
struct AUChannelInfo { SInt16 inChannels, outChannels; };
struct AUPreset { SInt32 presetNumber; CFStringRef presetName; };
struct AudioUnitParameterInfo
{
    char name[52]; CFStringRef unitName; UInt32 clumpID; CFStringRef cfNameString;
    UInt32 unit; float minValue, maxValue, defaultValue; UInt32 flags;
};
struct AudioUnitParameterStringFromValue { UInt32 inParamID; const float* inValue; CFStringRef outString; };
struct AudioUnitParameterValueFromString { UInt32 inParamID; CFStringRef inString; float outValue; };
struct AudioUnitParameterEvent
{
    UInt32 scope, element, parameter, eventType;   // eventType: 1 immediate, 2 ramped
    union {
        struct { SInt32 startBufferOffset; UInt32 durationInFrames; float startValue, endValue; } ramp;
        struct { UInt32 bufferOffset; float value; } immediate;
    } eventValues;
};
struct AudioUnitParameter { AudioUnit mAudioUnit; UInt32 mParameterID, mScope, mElement; };
struct AudioUnitProperty { AudioUnit mAudioUnit; UInt32 mPropertyID, mScope, mElement; };
struct AudioUnitEvent
{
    UInt32 mEventType;   // 0 value change, 1 begin gesture, 2 end gesture, 3 property change
    union { AudioUnitParameter mParameter; AudioUnitProperty mProperty; } mArgument;
};
struct AudioUnitCocoaViewInfo { const void* mCocoaAUViewBundleLocation; CFStringRef mCocoaAUViewClass[1]; };

// ---------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------
enum : OSStatus
{
    noErr = 0,
    kAudio_ParamError = -50,
    kAudioUnitErr_InvalidProperty = -10879,
    kAudioUnitErr_InvalidParameter = -10878,
    kAudioUnitErr_InvalidElement = -10877,
    kAudioUnitErr_NoConnection = -10876,
    kAudioUnitErr_FailedInitialization = -10875,
    kAudioUnitErr_TooManyFramesToProcess = -10874,
    kAudioUnitErr_FormatNotSupported = -10868,
    kAudioUnitErr_Uninitialized = -10867,
    kAudioUnitErr_InvalidScope = -10866,
    kAudioUnitErr_PropertyNotWritable = -10865,
    kAudioUnitErr_InvalidPropertyValue = -10851,
    kAudioUnitErr_Initialized = -10849,
};
enum : SInt16
{
    kInitializeSelect = 0x0001, kUninitializeSelect = 0x0002, kGetPropertyInfoSelect = 0x0003,
    kGetPropertySelect = 0x0004, kSetPropertySelect = 0x0005, kGetParameterSelect = 0x0006,
    kSetParameterSelect = 0x0007, kResetSelect = 0x0009, kAddPropertyListenerSelect = 0x000A,
    kRemovePropertyListenerSelect = 0x000B, kRenderSelect = 0x000E, kAddRenderNotifySelect = 0x000F,
    kRemoveRenderNotifySelect = 0x0010, kScheduleParametersSelect = 0x0011,
    kRemovePropertyListenerWithUserDataSelect = 0x0012,
};
enum : UInt32
{
    kScopeGlobal = 0, kScopeInput = 1, kScopeOutput = 2,

    kProp_ClassInfo = 0, kProp_MakeConnection = 1, kProp_SampleRate = 2, kProp_ParameterList = 3,
    kProp_ParameterInfo = 4, kProp_StreamFormat = 8, kProp_ElementCount = 11, kProp_Latency = 12,
    kProp_SupportedNumChannels = 13, kProp_MaximumFramesPerSlice = 14, kProp_ParameterValueStrings = 16,
    kProp_TailTime = 20, kProp_BypassEffect = 21, kProp_LastRenderError = 22, kProp_SetRenderCallback = 23,
    kProp_FactoryPresets = 24, kProp_InPlaceProcessing = 29, kProp_ParameterStringFromValue = 33,
    kProp_PresentPreset = 36, kProp_ParameterValueFromString = 38, kProp_CocoaUI = 31,
    kProp_TPInstance = 64101,   // private: the Instance* (for our own view, same process only)
    kEventBeginGesture = 1, kEventEndGesture = 2,

    kFlag_CFNameRelease = 1u << 4, kFlag_ValuesHaveStrings = 1u << 21, kFlag_DisplayLogarithmic = 1u << 22,
    kFlag_HasCFNameString = 1u << 27, kFlag_IsReadable = 1u << 30, kFlag_IsWritable = 1u << 31,

    kUnit_Generic = 0, kUnit_Indexed = 1, kUnit_Boolean = 2, kUnit_Percent = 3, kUnit_Hertz = 8,
    kUnit_Decibels = 13, kUnit_Milliseconds = 24,

    kRender_PreRender = 1u << 2, kRender_PostRender = 1u << 3, kRender_OutputIsSilence = 1u << 4,
    kRender_PostRenderError = 1u << 8,

    kAudioFormatLinearPCM = 0x6c70636d,   // 'lpcm'
    kFmtFloat = 1u << 0, kFmtBigEndian = 1u << 1, kFmtPacked = 1u << 3, kFmtNonInterleaved = 1u << 5,

    kCFStringEncodingUTF8 = 0x08000100,
    kCFNumberSInt32Type = 3,
};

constexpr UInt32 fourcc(const char* s) { return ((UInt32)(uint8_t)s[0] << 24) | ((UInt32)(uint8_t)s[1] << 16) | ((UInt32)(uint8_t)s[2] << 8) | (UInt32)(uint8_t)s[3]; }
constexpr UInt32 kType = fourcc("aufx"), kSubType = fourcc("PgND"), kManufacturer = fourcc("Prxi");
constexpr UInt32 kDefaultMaxFrames = 1156;   // Apple's AUBase default
// Mono, mono -> stereo (the SX-240 ensemble itself is mono in, stereo out), stereo.
constexpr int kNumChannelConfigs = 3;
constexpr AUChannelInfo kChannelConfigs[kNumChannelConfigs] = { {1, 1}, {1, 2}, {2, 2} };
constexpr Float64 kTailSeconds = 0.2;

// ---------------------------------------------------------------------------
// CoreFoundation / AudioToolbox, resolved at load time
// ---------------------------------------------------------------------------
struct CF
{
    CFStringRef (*StringCreateWithCString)(CFAllocatorRef, const char*, UInt32) = nullptr;
    Boolean (*StringGetCString)(CFStringRef, char*, CFIndex, UInt32) = nullptr;
    void (*Release)(CFTypeRef) = nullptr;
    CFTypeRef (*Retain)(CFTypeRef) = nullptr;
    CFTypeID (*GetTypeID)(CFTypeRef) = nullptr;
    CFTypeID (*DictionaryGetTypeID)() = nullptr;
    CFTypeID (*DataGetTypeID)() = nullptr;
    CFTypeID (*NumberGetTypeID)() = nullptr;
    CFTypeID (*StringGetTypeID)() = nullptr;
    CFMutableDictionaryRef (*DictionaryCreateMutable)(CFAllocatorRef, CFIndex, const void*, const void*) = nullptr;
    void (*DictionarySetValue)(CFMutableDictionaryRef, const void*, const void*) = nullptr;
    const void* (*DictionaryGetValue)(CFDictionaryRef, const void*) = nullptr;
    CFNumberRef (*NumberCreate)(CFAllocatorRef, CFIndex, const void*) = nullptr;
    Boolean (*NumberGetValue)(CFNumberRef, CFIndex, void*) = nullptr;
    CFDataRef (*DataCreate)(CFAllocatorRef, const uint8_t*, CFIndex) = nullptr;
    const uint8_t* (*DataGetBytePtr)(CFDataRef) = nullptr;
    CFIndex (*DataGetLength)(CFDataRef) = nullptr;
    CFMutableArrayRef (*ArrayCreateMutable)(CFAllocatorRef, CFIndex, const void*) = nullptr;
    void (*ArrayAppendValue)(CFMutableArrayRef, const void*) = nullptr;
    const void* dictKeyCallBacks = nullptr;     // &kCFTypeDictionaryKeyCallBacks
    const void* dictValueCallBacks = nullptr;   // &kCFTypeDictionaryValueCallBacks
    const void* arrayCallBacks = nullptr;       // &kCFTypeArrayCallBacks
    // AudioToolbox (optional)
    OSStatus (*AudioUnitRender)(AudioUnit, UInt32*, const AudioTimeStamp*, UInt32, UInt32, AudioBufferList*) = nullptr;
    OSStatus (*AUParameterListenerNotify)(void*, void*, const AudioUnitParameter*) = nullptr;
    OSStatus (*AUParameterSet)(void*, void*, const AudioUnitParameter*, float, UInt32) = nullptr;
    OSStatus (*AUEventListenerNotify)(void*, void*, const AudioUnitEvent*) = nullptr;
    OSStatus (*AudioUnitGetProperty)(AudioUnit, UInt32, UInt32, UInt32, void*, UInt32*) = nullptr;
    const void* (*URLCreateFromFileSystemRepresentation)(CFAllocatorRef, const uint8_t*, CFIndex, Boolean) = nullptr;
    bool ok = false;
};

#if defined(AUW_TEST_SHIM)
bool loadCF(CF& cf);   // provided by the test harness
#else
template <typename T> static void sym(void* lib, const char* name, T& fn) { fn = reinterpret_cast<T>(dlsym(lib, name)); }
static bool loadCF(CF& cf)
{
    void* lib = dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", RTLD_LAZY | RTLD_LOCAL);
    if (lib == nullptr) return false;
    sym(lib, "CFStringCreateWithCString", cf.StringCreateWithCString);
    sym(lib, "CFStringGetCString", cf.StringGetCString);
    sym(lib, "CFRelease", cf.Release);
    sym(lib, "CFRetain", cf.Retain);
    sym(lib, "CFGetTypeID", cf.GetTypeID);
    sym(lib, "CFDictionaryGetTypeID", cf.DictionaryGetTypeID);
    sym(lib, "CFDataGetTypeID", cf.DataGetTypeID);
    sym(lib, "CFNumberGetTypeID", cf.NumberGetTypeID);
    sym(lib, "CFStringGetTypeID", cf.StringGetTypeID);
    sym(lib, "CFDictionaryCreateMutable", cf.DictionaryCreateMutable);
    sym(lib, "CFDictionarySetValue", cf.DictionarySetValue);
    sym(lib, "CFDictionaryGetValue", cf.DictionaryGetValue);
    sym(lib, "CFNumberCreate", cf.NumberCreate);
    sym(lib, "CFNumberGetValue", cf.NumberGetValue);
    sym(lib, "CFDataCreate", cf.DataCreate);
    sym(lib, "CFDataGetBytePtr", cf.DataGetBytePtr);
    sym(lib, "CFDataGetLength", cf.DataGetLength);
    sym(lib, "CFArrayCreateMutable", cf.ArrayCreateMutable);
    sym(lib, "CFArrayAppendValue", cf.ArrayAppendValue);
    sym(lib, "CFURLCreateFromFileSystemRepresentation", cf.URLCreateFromFileSystemRepresentation);
    cf.dictKeyCallBacks = dlsym(lib, "kCFTypeDictionaryKeyCallBacks");
    cf.dictValueCallBacks = dlsym(lib, "kCFTypeDictionaryValueCallBacks");
    cf.arrayCallBacks = dlsym(lib, "kCFTypeArrayCallBacks");
    void* at = dlopen("/System/Library/Frameworks/AudioToolbox.framework/AudioToolbox", RTLD_LAZY | RTLD_LOCAL);
    if (at != nullptr)
    {
        sym(at, "AudioUnitRender", cf.AudioUnitRender);
        sym(at, "AUParameterListenerNotify", cf.AUParameterListenerNotify);
        sym(at, "AUParameterSet", cf.AUParameterSet);
        sym(at, "AUEventListenerNotify", cf.AUEventListenerNotify);
        sym(at, "AudioUnitGetProperty", cf.AudioUnitGetProperty);
    }
    return cf.StringCreateWithCString && cf.StringGetCString && cf.Release && cf.Retain && cf.GetTypeID &&
           cf.DictionaryGetTypeID && cf.DataGetTypeID && cf.NumberGetTypeID && cf.StringGetTypeID &&
           cf.DictionaryCreateMutable && cf.DictionarySetValue && cf.DictionaryGetValue && cf.NumberCreate &&
           cf.NumberGetValue && cf.DataCreate && cf.DataGetBytePtr && cf.DataGetLength && cf.ArrayCreateMutable &&
           cf.ArrayAppendValue && cf.dictKeyCallBacks && cf.dictValueCallBacks && cf.arrayCallBacks;
}
#endif

static CF& cfLib()
{
    static CF cf;
    static bool tried = false;
    if (!tried) { tried = true; cf.ok = loadCF(cf); }
    return cf;
}

// ---------------------------------------------------------------------------
// The instance. The interface struct must be the first member: the host calls
// every method with `self` = the pointer the factory returned.
// ---------------------------------------------------------------------------
struct AUViewHost;

struct Instance
{
    AudioComponentPlugInInterface iface;
    static constexpr uint32_t kMagic = 0x54504348u;   // 'TPCH': checked by tp_au_create_view
    uint32_t magic = kMagic;
    std::vector<AUViewHost*> views;                    // open editors (detached on Close)
    AudioComponentInstance component = nullptr;
    TriPhaseChorus* plugin = nullptr;
    CF* cf = nullptr;

    Float64 sampleRate = 44100.0;
    UInt32 maxFrames = kDefaultMaxFrames;
    UInt32 channels[3] = {0, 2, 2};       // per scope: input, output (index 1, 2)
    bool initialized = false;
    std::atomic<bool> bypass{false};
    std::atomic<bool> resetRequested{false};
    OSStatus lastRenderError = noErr;

    AURenderCallbackStruct inputCallback{nullptr, nullptr};
    AudioUnitConnection connection{nullptr, 0, 0};

    // buffers (allocated in Initialize)
    std::vector<float> inStore, outStore;
    std::vector<uint8_t> inListStore;

    struct Listener { UInt32 id; AudioUnitPropertyListenerProc proc; void* user; };
    std::vector<Listener> listeners;
    struct Notify { AURenderCallback proc; void* user; };
    std::vector<Notify> notifies;

    std::vector<float> plain;             // last parameter values (exact round trip)
    std::vector<AUPreset> factory;        // factory presets (names owned here)
    AUPreset current{0, nullptr};         // present preset (name owned here)

    // ---- helpers ----------------------------------------------------------
    CFStringRef str(const char* s) const { return cf->StringCreateWithCString(nullptr, s, kCFStringEncodingUTF8); }
    void setCurrent(SInt32 number, CFStringRef nameRetained)
    {
        if (current.presetName != nullptr) cf->Release(current.presetName);
        current.presetNumber = number;
        current.presetName = nameRetained;
    }
    void refreshPlain()
    {
        for (int i = 0; i < plugin->numParams(); ++i) plain[(size_t)i] = plugin->get(i);
    }
    // After a state restore, report the exact values that were saved (hosts and
    // auval compare them bit for bit). Parses the SDK state chunk:
    // "MPCP" | u32 version | u32 n | { u8 idLen, id, f32 plain, [f32 normalised if version >= 2] }*
    void exactPlainFromChunk(const uint8_t* d, size_t n)
    {
        auto u32 = [&](size_t at) { uint32_t v = 0; for (int i = 0; i < 4; ++i) v |= (uint32_t)d[at + (size_t)i] << (8 * i); return v; };
        if (d == nullptr || n < 12 || std::memcmp(d, "MPCP", 4) != 0) return;
        const uint32_t version = u32(4), count = u32(8);
        size_t pos = 12;
        for (uint32_t k = 0; k < count; ++k)
        {
            if (pos >= n) return;
            const size_t idLen = d[pos++];
            const size_t need = idLen + 4 + (version >= 2 ? 4 : 0);
            if (pos + need > n) return;
            const std::string id(reinterpret_cast<const char*>(d + pos), idLen);
            uint32_t bits = u32(pos + idLen); float v; std::memcpy(&v, &bits, 4);
            pos += need;
            for (int i = 0; i < plugin->numParams(); ++i)
                if (plugin->param(i).id == id)
                {
                    const mpc::Param& p = plugin->param(i);
                    if (std::fabs(plugin->get(i) - v) <= 1e-4f * (1.0f + std::fabs(v))) plain[(size_t)i] = clampParamValue(p, v);
                    break;
                }
        }
    }
    static float clampParamValue(const mpc::Param& p, float v)
    {
        if (v != v) v = p.def;
        if (v < p.min) v = p.min;
        if (v > p.max) v = p.max;
        if (p.kind != mpc::Param::Kind::Float) v = std::round(v);
        return v;
    }
    void notifyParameters()
    {
        if (cf->AUParameterListenerNotify == nullptr) return;
        for (int i = 0; i < plugin->numParams(); ++i)
        {
            AudioUnitParameter p{component, (UInt32)i, kScopeGlobal, 0};
            cf->AUParameterListenerNotify(nullptr, nullptr, &p);
        }
    }
    void propertyChanged(UInt32 id, UInt32 scope, UInt32 element)
    {
        for (const Listener& l : listeners)
            if (l.id == id) l.proc(l.user, component, id, scope, element);
    }
    void loadProgram(int n)
    {
        plugin->setProgram(n);
        refreshPlain();
        notifyParameters();
    }
};

static inline Instance* I(void* self) { return reinterpret_cast<Instance*>(self); }

// ---------------------------------------------------------------------------
// Parameters
// ---------------------------------------------------------------------------
static UInt32 unitFor(const mpc::Param& p)
{
    if (p.kind == mpc::Param::Kind::Bool) return kUnit_Boolean;
    if (p.kind == mpc::Param::Kind::Choice) return kUnit_Indexed;
    if (p.unit == "dB") return kUnit_Decibels;
    if (p.unit == "%") return kUnit_Percent;
    if (p.unit == "Hz") return kUnit_Hertz;
    if (p.unit == "ms") return kUnit_Milliseconds;
    return kUnit_Generic;
}

static float clampParam(const mpc::Param& p, float v) { return Instance::clampParamValue(p, v); }

// ---------------------------------------------------------------------------
// ClassInfo (state save / restore)
// ---------------------------------------------------------------------------
static CFDictionaryRef saveState(Instance* in)
{
    CF& cf = *in->cf;
    CFMutableDictionaryRef d = cf.DictionaryCreateMutable(nullptr, 0, cf.dictKeyCallBacks, cf.dictValueCallBacks);
    auto putNum = [&](const char* key, SInt32 v)
    {
        CFStringRef k = in->str(key);
        CFNumberRef n = cf.NumberCreate(nullptr, kCFNumberSInt32Type, &v);
        cf.DictionarySetValue(d, k, n);
        cf.Release(n); cf.Release(k);
    };
    putNum("version", 0);
    putNum("type", (SInt32)kType);
    putNum("subtype", (SInt32)kSubType);
    putNum("manufacturer", (SInt32)kManufacturer);
    const std::vector<uint8_t>& st = in->plugin->internalSaveState();   // the SDK's own state chunk
    CFDataRef data = cf.DataCreate(nullptr, st.data(), (CFIndex)st.size());
    CFStringRef kData = in->str("data");
    cf.DictionarySetValue(d, kData, data);
    cf.Release(data); cf.Release(kData);
    CFStringRef kName = in->str("name");
    CFStringRef name = in->current.presetName != nullptr ? (CFStringRef)cf.Retain(in->current.presetName) : in->str("Untitled");
    cf.DictionarySetValue(d, kName, name);
    cf.Release(name); cf.Release(kName);
    return d;
}

static bool dictNum(Instance* in, CFDictionaryRef d, const char* key, SInt32& out)
{
    CF& cf = *in->cf;
    CFStringRef k = in->str(key);
    CFTypeRef v = cf.DictionaryGetValue(d, k);
    cf.Release(k);
    if (v == nullptr || cf.GetTypeID(v) != cf.NumberGetTypeID()) return false;
    return cf.NumberGetValue(v, kCFNumberSInt32Type, &out) != 0;
}

static OSStatus restoreState(Instance* in, CFTypeRef plist)
{
    CF& cf = *in->cf;
    if (plist == nullptr || cf.GetTypeID(plist) != cf.DictionaryGetTypeID()) return kAudioUnitErr_InvalidPropertyValue;
    SInt32 version = -1, sub = 0, manu = 0;
    if (!dictNum(in, plist, "version", version) || version != 0) return kAudioUnitErr_InvalidPropertyValue;
    if (!dictNum(in, plist, "subtype", sub) || (UInt32)sub != kSubType) return kAudioUnitErr_InvalidPropertyValue;
    if (!dictNum(in, plist, "manufacturer", manu) || (UInt32)manu != kManufacturer) return kAudioUnitErr_InvalidPropertyValue;
    CFStringRef kData = in->str("data");
    CFTypeRef data = cf.DictionaryGetValue(plist, kData);
    cf.Release(kData);
    bool loaded = false;
    if (data != nullptr && cf.GetTypeID(data) == cf.DataGetTypeID())
        loaded = in->plugin->internalLoadState(cf.DataGetBytePtr(data), (size_t)cf.DataGetLength(data));
    CFStringRef kName = in->str("name");
    CFTypeRef name = cf.DictionaryGetValue(plist, kName);
    cf.Release(kName);
    if (name != nullptr && cf.GetTypeID(name) == cf.StringGetTypeID()) in->setCurrent(-1, (CFStringRef)cf.Retain(name));
    in->refreshPlain();
    if (loaded) in->exactPlainFromChunk(cf.DataGetBytePtr(data), (size_t)cf.DataGetLength(data));
    in->notifyParameters();
    in->propertyChanged(kProp_PresentPreset, kScopeGlobal, 0);
    return noErr;
}

// ---------------------------------------------------------------------------
// Stream formats
// ---------------------------------------------------------------------------
static AudioStreamBasicDescription canonical(Float64 sr, UInt32 ch)
{
    AudioStreamBasicDescription f{};
    f.mSampleRate = sr; f.mFormatID = kAudioFormatLinearPCM;
    f.mFormatFlags = kFmtFloat | kFmtPacked | kFmtNonInterleaved;
    f.mBytesPerPacket = 4; f.mFramesPerPacket = 1; f.mBytesPerFrame = 4;
    f.mChannelsPerFrame = ch; f.mBitsPerChannel = 32;
    return f;
}
static bool validFormat(const AudioStreamBasicDescription& f)
{
    return f.mFormatID == kAudioFormatLinearPCM && (f.mFormatFlags & kFmtFloat) && !(f.mFormatFlags & kFmtBigEndian) &&
           (f.mFormatFlags & kFmtNonInterleaved) && f.mBitsPerChannel == 32 && f.mBytesPerFrame == 4 &&
           f.mFramesPerPacket == 1 && f.mBytesPerPacket == 4 && (f.mChannelsPerFrame == 1 || f.mChannelsPerFrame == 2) &&
           f.mSampleRate > 0.0 && f.mSampleRate < 1.0e6;
}
static bool sameFormat(const AudioStreamBasicDescription& a, const AudioStreamBasicDescription& b)
{
    return a.mSampleRate == b.mSampleRate && a.mChannelsPerFrame == b.mChannelsPerFrame && a.mFormatID == b.mFormatID &&
           (a.mFormatFlags & ~kFmtPacked) == (b.mFormatFlags & ~kFmtPacked) && a.mBitsPerChannel == b.mBitsPerChannel;
}

// ---------------------------------------------------------------------------
// Property info: size, writability, and scope/element validation
// ---------------------------------------------------------------------------
static OSStatus propertyInfo(Instance* in, UInt32 id, UInt32 scope, UInt32 elem, UInt32& size, bool& writable)
{
    size = 0; writable = false;
    const bool global = scope == kScopeGlobal;
    const bool io = scope == kScopeInput || scope == kScopeOutput;
    switch (id)
    {
        case kProp_ClassInfo:            if (!global) return kAudioUnitErr_InvalidScope; size = sizeof(CFTypeRef); writable = true; return noErr;
        case kProp_MakeConnection:       if (scope != kScopeInput) return kAudioUnitErr_InvalidScope; if (elem != 0) return kAudioUnitErr_InvalidElement;
                                         size = sizeof(AudioUnitConnection); writable = true; return noErr;
        case kProp_SampleRate:           if (!io) return kAudioUnitErr_InvalidScope; if (elem != 0) return kAudioUnitErr_InvalidElement;
                                         size = sizeof(Float64); writable = true; return noErr;
        case kProp_ParameterList:        size = global ? (UInt32)(sizeof(UInt32) * (size_t)in->plugin->numParams()) : 0; return noErr;
        case kProp_ParameterInfo:        if (!global) return kAudioUnitErr_InvalidScope;
                                         if ((int)elem >= in->plugin->numParams()) return kAudioUnitErr_InvalidParameter;
                                         size = sizeof(AudioUnitParameterInfo); return noErr;
        case kProp_StreamFormat:         if (!io) return kAudioUnitErr_InvalidScope; if (elem != 0) return kAudioUnitErr_InvalidElement;
                                         size = sizeof(AudioStreamBasicDescription); writable = true; return noErr;
        case kProp_ElementCount:         size = sizeof(UInt32); return noErr;
        case kProp_Latency:              if (!global) return kAudioUnitErr_InvalidScope; size = sizeof(Float64); return noErr;
        case kProp_SupportedNumChannels: if (!global) return kAudioUnitErr_InvalidScope; size = kNumChannelConfigs * sizeof(AUChannelInfo); return noErr;
        case kProp_MaximumFramesPerSlice:if (!global) return kAudioUnitErr_InvalidScope; size = sizeof(UInt32); writable = true; return noErr;
        case kProp_ParameterValueStrings:
        {
            if (!global) return kAudioUnitErr_InvalidScope;
            if ((int)elem >= in->plugin->numParams()) return kAudioUnitErr_InvalidParameter;
            if (in->plugin->param((int)elem).kind != mpc::Param::Kind::Choice) return kAudioUnitErr_InvalidProperty;
            size = sizeof(CFArrayRef); return noErr;
        }
        case kProp_TailTime:             if (!global) return kAudioUnitErr_InvalidScope; size = sizeof(Float64); return noErr;
        case kProp_BypassEffect:         if (!global) return kAudioUnitErr_InvalidScope; size = sizeof(UInt32); writable = true; return noErr;
        case kProp_LastRenderError:      if (!global) return kAudioUnitErr_InvalidScope; size = sizeof(OSStatus); return noErr;
        case kProp_SetRenderCallback:    if (scope != kScopeInput) return kAudioUnitErr_InvalidScope; if (elem != 0) return kAudioUnitErr_InvalidElement;
                                         size = sizeof(AURenderCallbackStruct); writable = true; return noErr;
        case kProp_FactoryPresets:       if (!global) return kAudioUnitErr_InvalidScope; size = sizeof(CFArrayRef); return noErr;
        case kProp_InPlaceProcessing:    if (!global) return kAudioUnitErr_InvalidScope; size = sizeof(UInt32); writable = true; return noErr;
        case kProp_ParameterStringFromValue: if (!global) return kAudioUnitErr_InvalidScope; size = sizeof(AudioUnitParameterStringFromValue); return noErr;
        case kProp_ParameterValueFromString: if (!global) return kAudioUnitErr_InvalidScope; size = sizeof(AudioUnitParameterValueFromString); return noErr;
        case kProp_PresentPreset:        if (!global) return kAudioUnitErr_InvalidScope; size = sizeof(AUPreset); writable = true; return noErr;
        case kProp_TPInstance:           if (!global) return kAudioUnitErr_InvalidScope; size = sizeof(void*); return noErr;
#if defined(TP_AU_COCOA_VIEW)
        case kProp_CocoaUI:
            if (!global) return kAudioUnitErr_InvalidScope;
            if (in->cf->URLCreateFromFileSystemRepresentation == nullptr) return kAudioUnitErr_InvalidProperty;
            size = sizeof(AudioUnitCocoaViewInfo); return noErr;
#endif
        default: return kAudioUnitErr_InvalidProperty;
    }
}

#if defined(TP_AU_COCOA_VIEW)
// The .component bundle that contains this binary (.../X.component/Contents/MacOS/exe).
static std::string bundlePath()
{
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&bundlePath), &info) == 0 || info.dli_fname == nullptr) return std::string();
    std::string p = info.dli_fname;
    for (int i = 0; i < 3; ++i)
    {
        const size_t slash = p.find_last_of('/');
        if (slash == std::string::npos) return std::string();
        p.erase(slash);
    }
    return p;
}
#endif

static OSStatus getProperty(Instance* in, UInt32 id, UInt32 scope, UInt32 elem, void* out)
{
    CF& cf = *in->cf;
    TriPhaseChorus* pl = in->plugin;
    switch (id)
    {
        case kProp_ClassInfo: *static_cast<CFTypeRef*>(out) = saveState(in); return noErr;
        case kProp_MakeConnection: *static_cast<AudioUnitConnection*>(out) = in->connection; return noErr;
        case kProp_SampleRate: *static_cast<Float64*>(out) = in->sampleRate; return noErr;
        case kProp_ParameterList:
            if (scope == kScopeGlobal)
                for (int i = 0; i < pl->numParams(); ++i) static_cast<UInt32*>(out)[i] = (UInt32)i;
            return noErr;
        case kProp_ParameterInfo:
        {
            const mpc::Param& p = pl->param((int)elem);
            AudioUnitParameterInfo* info = static_cast<AudioUnitParameterInfo*>(out);
            std::memset(info, 0, sizeof(*info));
            mpc::copyString(info->name, sizeof(info->name), p.name.c_str());
            info->cfNameString = in->str(p.name.c_str());
            info->unit = unitFor(p);
            info->minValue = p.min; info->maxValue = p.max; info->defaultValue = clampParam(p, p.def);
            info->flags = kFlag_IsReadable | kFlag_IsWritable | kFlag_HasCFNameString | kFlag_CFNameRelease;
            if (p.kind == mpc::Param::Kind::Choice) info->flags |= kFlag_ValuesHaveStrings;
            if (p.kind == mpc::Param::Kind::Float && p.logarithmic) info->flags |= kFlag_DisplayLogarithmic;
            return noErr;
        }
        case kProp_StreamFormat:
            *static_cast<AudioStreamBasicDescription*>(out) = canonical(in->sampleRate, in->channels[scope]);
            return noErr;
        case kProp_ElementCount: *static_cast<UInt32*>(out) = 1; return noErr;
        case kProp_Latency: *static_cast<Float64*>(out) = 0.0; return noErr;
        case kProp_SupportedNumChannels:
        {
            AUChannelInfo* c = static_cast<AUChannelInfo*>(out);
            for (int i = 0; i < kNumChannelConfigs; ++i) c[i] = kChannelConfigs[i];
            return noErr;
        }
        case kProp_MaximumFramesPerSlice: *static_cast<UInt32*>(out) = in->maxFrames; return noErr;
        case kProp_ParameterValueStrings:
        {
            const mpc::Param& p = pl->param((int)elem);
            CFMutableArrayRef a = cf.ArrayCreateMutable(nullptr, (CFIndex)p.choices.size(), cf.arrayCallBacks);
            for (const std::string& c : p.choices) { CFStringRef s = in->str(c.c_str()); cf.ArrayAppendValue(a, s); cf.Release(s); }
            *static_cast<CFArrayRef*>(out) = a;
            return noErr;
        }
        case kProp_TailTime: *static_cast<Float64*>(out) = kTailSeconds; return noErr;
        case kProp_BypassEffect: *static_cast<UInt32*>(out) = in->bypass.load() ? 1u : 0u; return noErr;
        case kProp_LastRenderError: *static_cast<OSStatus*>(out) = in->lastRenderError; in->lastRenderError = noErr; return noErr;
        case kProp_SetRenderCallback: *static_cast<AURenderCallbackStruct*>(out) = in->inputCallback; return noErr;
        case kProp_FactoryPresets:
        {
            // An array of AUPreset pointers (no CF callbacks); the presets stay owned by the AU.
            CFMutableArrayRef a = cf.ArrayCreateMutable(nullptr, (CFIndex)in->factory.size(), nullptr);
            for (AUPreset& p : in->factory) cf.ArrayAppendValue(a, &p);
            *static_cast<CFArrayRef*>(out) = a;
            return noErr;
        }
        case kProp_InPlaceProcessing: *static_cast<UInt32*>(out) = 1; return noErr;
        case kProp_ParameterStringFromValue:
        {
            AudioUnitParameterStringFromValue* s = static_cast<AudioUnitParameterStringFromValue*>(out);
            if ((int)s->inParamID >= pl->numParams()) return kAudioUnitErr_InvalidParameter;
            const mpc::Param& p = pl->param((int)s->inParamID);
            const float v = s->inValue != nullptr ? *s->inValue : in->plain[(size_t)s->inParamID];
            std::string text;
            if (!pl->formatValue((int)s->inParamID, clampParam(p, v), text)) text = p.display(clampParam(p, v));
            s->outString = in->str(text.c_str());
            return noErr;
        }
        case kProp_ParameterValueFromString:
        {
            AudioUnitParameterValueFromString* s = static_cast<AudioUnitParameterValueFromString*>(out);
            if ((int)s->inParamID >= pl->numParams() || s->inString == nullptr) return kAudioUnitErr_InvalidParameter;
            const mpc::Param& p = pl->param((int)s->inParamID);
            char buf[128] = {0};
            if (!cf.StringGetCString(s->inString, buf, sizeof(buf), kCFStringEncodingUTF8)) return kAudioUnitErr_InvalidPropertyValue;
            for (size_t c = 0; c < p.choices.size(); ++c)
                if (p.choices[c] == buf) { s->outValue = (float)c; return noErr; }
            if (p.kind == mpc::Param::Kind::Bool)
            {
                if (std::strcmp(buf, "On") == 0) { s->outValue = 1.0f; return noErr; }
                if (std::strcmp(buf, "Off") == 0) { s->outValue = 0.0f; return noErr; }
            }
            char* end = nullptr;
            const double v = std::strtod(buf, &end);
            if (end == buf) return kAudioUnitErr_InvalidPropertyValue;
            s->outValue = clampParam(p, (float)v);
            return noErr;
        }
        case kProp_PresentPreset:
        {
            AUPreset* p = static_cast<AUPreset*>(out);
            *p = in->current;
            if (p->presetName != nullptr) cf.Retain(p->presetName);   // the caller releases it
            return noErr;
        }
        case kProp_TPInstance: *static_cast<Instance**>(out) = in; return noErr;
#if defined(TP_AU_COCOA_VIEW)
        case kProp_CocoaUI:
        {
            // Bundle + class of the view factory (au_cocoa_view.m). The host releases both.
            const std::string path = bundlePath();
            if (path.empty()) return kAudioUnitErr_InvalidProperty;
            AudioUnitCocoaViewInfo* v = static_cast<AudioUnitCocoaViewInfo*>(out);
            v->mCocoaAUViewBundleLocation = cf.URLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const uint8_t*>(path.c_str()), (CFIndex)path.size(), 1);
            v->mCocoaAUViewClass[0] = in->str("TPChorusProxiAUViewFactory");
            return v->mCocoaAUViewBundleLocation != nullptr ? noErr : kAudioUnitErr_InvalidProperty;
        }
#endif
        default: return kAudioUnitErr_InvalidProperty;
    }
}

static OSStatus setProperty(Instance* in, UInt32 id, UInt32 scope, UInt32 elem, const void* data, UInt32 size)
{
    UInt32 need = 0; bool writable = false;
    OSStatus r = propertyInfo(in, id, scope, elem, need, writable);
    if (r != noErr) return r;
    if (!writable) return kAudioUnitErr_PropertyNotWritable;
    if (size < need) return kAudio_ParamError;
    switch (id)
    {
        case kProp_ClassInfo: return restoreState(in, *static_cast<const CFTypeRef*>(data));
        case kProp_MakeConnection:
        {
            const AudioUnitConnection& c = *static_cast<const AudioUnitConnection*>(data);
            in->connection = c;
            if (c.sourceAudioUnit != nullptr) in->inputCallback = AURenderCallbackStruct{nullptr, nullptr};
            in->propertyChanged(kProp_MakeConnection, scope, elem);
            return noErr;
        }
        case kProp_SampleRate:
        {
            const Float64 sr = *static_cast<const Float64*>(data);
            if (!(sr > 0.0 && sr < 1.0e6)) return kAudioUnitErr_InvalidPropertyValue;
            if (sr == in->sampleRate) return noErr;
            if (in->initialized) return kAudioUnitErr_PropertyNotWritable;
            in->sampleRate = sr;
            in->propertyChanged(kProp_StreamFormat, kScopeInput, 0);
            in->propertyChanged(kProp_StreamFormat, kScopeOutput, 0);
            return noErr;
        }
        case kProp_StreamFormat:
        {
            const AudioStreamBasicDescription& f = *static_cast<const AudioStreamBasicDescription*>(data);
            if (!validFormat(f)) return kAudioUnitErr_FormatNotSupported;
            if (sameFormat(f, canonical(in->sampleRate, in->channels[scope]))) return noErr;
            if (in->initialized) return kAudioUnitErr_PropertyNotWritable;
            in->sampleRate = f.mSampleRate;
            in->channels[scope] = f.mChannelsPerFrame;
            in->propertyChanged(kProp_StreamFormat, scope, 0);
            return noErr;
        }
        case kProp_MaximumFramesPerSlice:
        {
            const UInt32 n = *static_cast<const UInt32*>(data);
            if (n == in->maxFrames) return noErr;
            if (n == 0 || n > 65536) return kAudioUnitErr_InvalidPropertyValue;
            if (in->initialized) return kAudioUnitErr_Initialized;
            in->maxFrames = n;
            in->propertyChanged(kProp_MaximumFramesPerSlice, kScopeGlobal, 0);
            return noErr;
        }
        case kProp_BypassEffect:
        {
            const bool b = *static_cast<const UInt32*>(data) != 0;
            const bool was = in->bypass.exchange(b);
            if (was && !b) in->resetRequested.store(true);   // coming back: start from clean state
            if (was != b) in->propertyChanged(kProp_BypassEffect, kScopeGlobal, 0);
            return noErr;
        }
        case kProp_SetRenderCallback:
        {
            in->inputCallback = *static_cast<const AURenderCallbackStruct*>(data);
            if (in->inputCallback.inputProc != nullptr) in->connection = AudioUnitConnection{nullptr, 0, 0};
            in->propertyChanged(kProp_SetRenderCallback, scope, elem);
            return noErr;
        }
        case kProp_InPlaceProcessing: return noErr;   // always fine for us
        case kProp_PresentPreset:
        {
            const AUPreset& p = *static_cast<const AUPreset*>(data);
            if (p.presetNumber >= 0)
            {
                if (p.presetNumber >= (SInt32)in->factory.size()) return kAudioUnitErr_InvalidPropertyValue;
                in->loadProgram(p.presetNumber);
                in->setCurrent(p.presetNumber, (CFStringRef)in->cf->Retain(in->factory[(size_t)p.presetNumber].presetName));
            }
            else
            {
                if (p.presetName == nullptr) return kAudioUnitErr_InvalidPropertyValue;
                in->setCurrent(p.presetNumber, (CFStringRef)in->cf->Retain(p.presetName));
            }
            in->propertyChanged(kProp_PresentPreset, kScopeGlobal, 0);
            return noErr;
        }
        default: return kAudioUnitErr_InvalidProperty;
    }
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------
static OSStatus renderImpl(Instance* in, UInt32* ioFlags, const AudioTimeStamp* ts, UInt32 bus, UInt32 frames, AudioBufferList* io)
{
    if (!in->initialized) return kAudioUnitErr_Uninitialized;
    if (bus != 0) return kAudioUnitErr_InvalidElement;
    if (frames > in->maxFrames) return kAudioUnitErr_TooManyFramesToProcess;
    if (io == nullptr || ts == nullptr) return kAudio_ParamError;
    const UInt32 inCh = in->channels[kScopeInput], outCh = in->channels[kScopeOutput];
    if (io->mNumberBuffers != outCh) return kAudio_ParamError;
    UInt32 flags = ioFlags != nullptr ? *ioFlags : 0;

    for (const Instance::Notify& n : in->notifies) { UInt32 f = flags | kRender_PreRender; n.proc(n.user, &f, ts, bus, frames, io); }

    // Pull the input into our own buffers (the source may substitute its own pointers).
    AudioBufferList* inList = reinterpret_cast<AudioBufferList*>(in->inListStore.data());
    inList->mNumberBuffers = inCh;
    for (UInt32 c = 0; c < inCh; ++c)
    {
        inList->mBuffers[c].mNumberChannels = 1;
        inList->mBuffers[c].mDataByteSize = frames * sizeof(float);
        inList->mBuffers[c].mData = in->inStore.data() + (size_t)c * in->maxFrames;
    }
    UInt32 pullFlags = 0;
    OSStatus r;
    if (in->inputCallback.inputProc != nullptr)
        r = in->inputCallback.inputProc(in->inputCallback.inputProcRefCon, &pullFlags, ts, 0, frames, inList);
    else if (in->connection.sourceAudioUnit != nullptr && in->cf->AudioUnitRender != nullptr)
        r = in->cf->AudioUnitRender(in->connection.sourceAudioUnit, &pullFlags, ts, in->connection.sourceOutputNumber, frames, inList);
    else
        r = kAudioUnitErr_NoConnection;

    if (r == noErr)
    {
        const float* src[2];
        float* dst[2];
        for (UInt32 c = 0; c < 2; ++c)
        {
            const UInt32 ci = c < inCh ? c : 0, co = c < outCh ? c : 0;
            src[c] = static_cast<const float*>(inList->mBuffers[ci].mData);
            if (io->mBuffers[co].mData == nullptr)   // host asks us to provide the output buffers
            {
                io->mBuffers[co].mData = in->outStore.data() + (size_t)co * in->maxFrames;
                io->mBuffers[co].mNumberChannels = 1;
            }
            io->mBuffers[co].mDataByteSize = frames * sizeof(float);
            dst[c] = static_cast<float*>(io->mBuffers[co].mData);
        }
        if (src[0] == nullptr || src[1] == nullptr) r = kAudioUnitErr_NoConnection;
        else if (in->bypass.load())
        {
            for (UInt32 c = 0; c < outCh; ++c)
                if (dst[c] != src[c]) std::memmove(dst[c], src[c], frames * sizeof(float));
        }
        else
        {
            if (in->resetRequested.exchange(false)) in->plugin->reset();
            float* pin[2] = {const_cast<float*>(src[0]), const_cast<float*>(src[1])};
            if (outCh == 1)
            {
                // mono: process into scratch (the plugin's second output), keep the average
                float* scratch = in->outStore.data() + (size_t)1 * in->maxFrames;
                float* pout[2] = {dst[0], scratch};
                if (pin[0] == dst[0]) { pin[1] = pin[0]; }
                in->plugin->internalProcess(pin, pout, (int)frames);
                for (UInt32 i = 0; i < frames; ++i) dst[0][i] = 0.5f * (dst[0][i] + scratch[i]);
            }
            else
            {
                float* pout[2] = {dst[0], dst[1]};
                in->plugin->internalProcess(pin, pout, (int)frames);
            }
        }
        flags &= ~kRender_OutputIsSilence;
    }

    UInt32 postFlags = flags | kRender_PostRender | (r != noErr ? kRender_PostRenderError : 0u);
    for (const Instance::Notify& n : in->notifies) { UInt32 f = postFlags; n.proc(n.user, &f, ts, bus, frames, io); }
    if (ioFlags != nullptr) *ioFlags = flags;
    return r;
}

static OSStatus render(Instance* in, UInt32* ioFlags, const AudioTimeStamp* ts, UInt32 bus, UInt32 frames, AudioBufferList* io)
{
    const OSStatus r = renderImpl(in, ioFlags, ts, bus, frames, io);
    if (r != noErr) in->lastRenderError = r;   // reported through kAudioUnitProperty_LastRenderError
    return r;
}

// ---------------------------------------------------------------------------
// Component methods
// ---------------------------------------------------------------------------
static OSStatus mInitialize(void* self)
{
    Instance* in = I(self);
    if (in->initialized) return noErr;
    bool supported = false;
    for (int i = 0; i < kNumChannelConfigs; ++i)
        if ((UInt32)kChannelConfigs[i].inChannels == in->channels[kScopeInput] &&
            (UInt32)kChannelConfigs[i].outChannels == in->channels[kScopeOutput]) supported = true;
    if (!supported) return kAudioUnitErr_FormatNotSupported;
    const size_t n = (size_t)in->maxFrames * 2;
    in->inStore.assign(n, 0.0f);
    in->outStore.assign(n, 0.0f);
    in->inListStore.assign(sizeof(AudioBufferList) + sizeof(AudioBuffer) * 2, 0);
    in->plugin->internalSetSampleRate(in->sampleRate);
    in->plugin->internalSetBlockSize((int)in->maxFrames);
    in->plugin->internalResume();   // prepare() + reset()
    in->resetRequested.store(false);
    in->initialized = true;
    return noErr;
}
static OSStatus mUninitialize(void* self) { I(self)->initialized = false; return noErr; }
static OSStatus mGetPropertyInfo(void* self, UInt32 id, UInt32 scope, UInt32 elem, UInt32* outSize, Boolean* outWritable)
{
    UInt32 size = 0; bool w = false;
    const OSStatus r = propertyInfo(I(self), id, scope, elem, size, w);
    if (outSize != nullptr) *outSize = size;
    if (outWritable != nullptr) *outWritable = w ? 1 : 0;
    return r;
}
static OSStatus mGetProperty(void* self, UInt32 id, UInt32 scope, UInt32 elem, void* outData, UInt32* ioSize)
{
    Instance* in = I(self);
    if (ioSize == nullptr) return kAudio_ParamError;
    UInt32 size = 0; bool w = false;
    OSStatus r = propertyInfo(in, id, scope, elem, size, w);
    if (outData == nullptr) { *ioSize = size; return r; }
    if (r != noErr) { *ioSize = 0; return r; }
    if (*ioSize == 0) return kAudio_ParamError;
    if (*ioSize < size)
    {
        // short client buffer: render into a temporary and copy what fits (as Apple's SDK does)
        std::vector<uint8_t> tmp(size);
        std::memcpy(tmp.data(), outData, *ioSize);   // keep any input fields the client filled in
        r = getProperty(in, id, scope, elem, tmp.data());
        if (r == noErr) std::memcpy(outData, tmp.data(), *ioSize);
        else *ioSize = 0;
        return r;
    }
    r = getProperty(in, id, scope, elem, outData);
    *ioSize = r == noErr ? size : 0;
    return r;
}
static OSStatus mSetProperty(void* self, UInt32 id, UInt32 scope, UInt32 elem, const void* data, UInt32 size)
{
    Instance* in = I(self);
    if (data == nullptr && size == 0)
    {
        // "remove property value": only the input connections can be removed
        if (id == kProp_SetRenderCallback) { in->inputCallback = AURenderCallbackStruct{nullptr, nullptr}; return noErr; }
        if (id == kProp_MakeConnection) { in->connection = AudioUnitConnection{nullptr, 0, 0}; return noErr; }
        return kAudioUnitErr_InvalidPropertyValue;
    }
    if (data == nullptr || size == 0) return kAudio_ParamError;
    return setProperty(in, id, scope, elem, data, size);
}
static OSStatus mAddPropertyListener(void* self, UInt32 id, AudioUnitPropertyListenerProc proc, void* user)
{
    if (proc == nullptr) return kAudio_ParamError;
    I(self)->listeners.push_back(Instance::Listener{id, proc, user});
    return noErr;
}
static OSStatus mRemovePropertyListener(void* self, UInt32 id, AudioUnitPropertyListenerProc proc)
{
    auto& L = I(self)->listeners;
    for (size_t i = 0; i < L.size();) { if (L[i].id == id && L[i].proc == proc) L.erase(L.begin() + (long)i); else ++i; }
    return noErr;
}
static OSStatus mRemovePropertyListenerWithUserData(void* self, UInt32 id, AudioUnitPropertyListenerProc proc, void* user)
{
    auto& L = I(self)->listeners;
    for (size_t i = 0; i < L.size();) { if (L[i].id == id && L[i].proc == proc && L[i].user == user) L.erase(L.begin() + (long)i); else ++i; }
    return noErr;
}
static OSStatus mAddRenderNotify(void* self, AURenderCallback proc, void* user)
{
    if (proc == nullptr) return kAudio_ParamError;
    I(self)->notifies.push_back(Instance::Notify{proc, user});
    return noErr;
}
static OSStatus mRemoveRenderNotify(void* self, AURenderCallback proc, void* user)
{
    auto& N = I(self)->notifies;
    for (size_t i = 0; i < N.size();) { if (N[i].proc == proc && N[i].user == user) N.erase(N.begin() + (long)i); else ++i; }
    return noErr;
}
static OSStatus mGetParameter(void* self, UInt32 id, UInt32 scope, UInt32 /*elem*/, float* out)
{
    Instance* in = I(self);
    if (scope != kScopeGlobal) return kAudioUnitErr_InvalidScope;
    if ((int)id >= in->plugin->numParams()) return kAudioUnitErr_InvalidParameter;
    if (out == nullptr) return kAudio_ParamError;
    *out = in->plain[id];
    return noErr;
}
static OSStatus mSetParameter(void* self, UInt32 id, UInt32 scope, UInt32 /*elem*/, float value, UInt32 /*offset*/)
{
    Instance* in = I(self);
    if (scope != kScopeGlobal) return kAudioUnitErr_InvalidScope;
    if ((int)id >= in->plugin->numParams()) return kAudioUnitErr_InvalidParameter;
    const float v = clampParam(in->plugin->param((int)id), value);
    in->plain[id] = v;
    in->plugin->set((int)id, v);
    return noErr;
}
static OSStatus mScheduleParameters(void* self, const AudioUnitParameterEvent* events, UInt32 n)
{
    if (events == nullptr && n > 0) return kAudio_ParamError;
    for (UInt32 i = 0; i < n; ++i)
    {
        const AudioUnitParameterEvent& e = events[i];
        const float v = e.eventType == 2 ? e.eventValues.ramp.endValue : e.eventValues.immediate.value;
        const OSStatus r = mSetParameter(self, e.parameter, e.scope, e.element, v, 0);
        if (r != noErr) return r;
    }
    return noErr;
}
static OSStatus mRender(void* self, UInt32* ioFlags, const AudioTimeStamp* ts, UInt32 bus, UInt32 frames, AudioBufferList* io)
{
    return render(I(self), ioFlags, ts, bus, frames, io);
}
static OSStatus mReset(void* self, UInt32 /*scope*/, UInt32 /*elem*/)
{
    I(self)->resetRequested.store(true);
    return noErr;
}

static AudioComponentMethod lookup(SInt16 selector)
{
    switch (selector)
    {
        case kInitializeSelect:                         return (AudioComponentMethod)mInitialize;
        case kUninitializeSelect:                       return (AudioComponentMethod)mUninitialize;
        case kGetPropertyInfoSelect:                    return (AudioComponentMethod)mGetPropertyInfo;
        case kGetPropertySelect:                        return (AudioComponentMethod)mGetProperty;
        case kSetPropertySelect:                        return (AudioComponentMethod)mSetProperty;
        case kAddPropertyListenerSelect:                return (AudioComponentMethod)mAddPropertyListener;
        case kRemovePropertyListenerSelect:             return (AudioComponentMethod)mRemovePropertyListener;
        case kRemovePropertyListenerWithUserDataSelect: return (AudioComponentMethod)mRemovePropertyListenerWithUserData;
        case kAddRenderNotifySelect:                    return (AudioComponentMethod)mAddRenderNotify;
        case kRemoveRenderNotifySelect:                 return (AudioComponentMethod)mRemoveRenderNotify;
        case kGetParameterSelect:                       return (AudioComponentMethod)mGetParameter;
        case kSetParameterSelect:                       return (AudioComponentMethod)mSetParameter;
        case kScheduleParametersSelect:                 return (AudioComponentMethod)mScheduleParameters;
        case kRenderSelect:                             return (AudioComponentMethod)mRender;
        case kResetSelect:                              return (AudioComponentMethod)mReset;
        default:                                        return nullptr;
    }
}

// ---------------------------------------------------------------------------
// The editor's view of this AU (tpui::ParamHost). Edits go through
// AUParameterSet (sets the parameter and notifies the host, so Logic records
// automation) between begin/end gesture events (touch automation).
// ---------------------------------------------------------------------------
struct AUViewHost : tpui::ParamHost
{
    Instance* in;                          // nullptr once the AU instance is closed
    std::vector<mpc::Param> params;
    std::vector<std::string> programs;

    explicit AUViewHost(Instance* i) : in(i)
    {
        for (int k = 0; k < i->plugin->numParams(); ++k) params.push_back(i->plugin->param(k));
        for (int k = 0; k < i->plugin->numPrograms(); ++k) programs.push_back(i->plugin->programName(k));
        i->views.push_back(this);
    }
    ~AUViewHost() override
    {
        if (in == nullptr) return;
        for (size_t k = 0; k < in->views.size(); ++k)
            if (in->views[k] == this) { in->views.erase(in->views.begin() + (long)k); break; }
    }
    int numParams() override { return (int)params.size(); }
    const char* paramName(int i) override { return params[(size_t)i].name.c_str(); }
    const char* paramUnit(int i) override { return params[(size_t)i].unit.c_str(); }
    int paramSteps(int i) override
    {
        const mpc::Param& p = params[(size_t)i];
        return p.kind == mpc::Param::Kind::Bool ? 1 : p.kind == mpc::Param::Kind::Choice ? (int)p.choices.size() - 1 : 0;
    }
    float defaultNorm(int i) override { const mpc::Param& p = params[(size_t)i]; return p.toNormalised(p.def); }
    float getNorm(int i) override { return in ? params[(size_t)i].toNormalised(in->plain[(size_t)i]) : defaultNorm(i); }
    std::string valueText(int i, float norm) override
    {
        const mpc::Param& p = params[(size_t)i];
        const float plain = p.toPlain(norm);
        std::string s;
        if (in != nullptr && in->plugin->formatValue(i, plain, s)) return s;
        return p.display(plain);
    }
    void beginEdit(int i) override { gesture(i, kEventBeginGesture); }
    void performEdit(int i, float norm) override
    {
        if (in == nullptr) return;
        const float plain = clampParam(params[(size_t)i], params[(size_t)i].toPlain(norm));
        AudioUnitParameter p{in->component, (UInt32)i, kScopeGlobal, 0};
        if (in->cf->AUParameterSet != nullptr) in->cf->AUParameterSet(nullptr, nullptr, &p, plain, 0);
        else mSetParameter(in, (UInt32)i, kScopeGlobal, 0, plain, 0);
    }
    void endEdit(int i) override { gesture(i, kEventEndGesture); }
    int numPrograms() override { return (int)programs.size(); }
    std::string programName(int i) override { return programs[(size_t)i]; }
    void loadProgram(int i) override
    {
        if (in == nullptr) return;
        AUPreset p{i, nullptr};
        setProperty(in, kProp_PresentPreset, kScopeGlobal, 0, &p, sizeof(p));   // loads, notifies parameters + preset listeners
    }

private:
    void gesture(int i, UInt32 type)
    {
        if (in == nullptr || in->cf->AUEventListenerNotify == nullptr) return;
        AudioUnitEvent e{};
        e.mEventType = type;
        e.mArgument.mParameter = AudioUnitParameter{in->component, (UInt32)i, kScopeGlobal, 0};
        in->cf->AUEventListenerNotify(nullptr, nullptr, &e);
    }
};

static OSStatus auOpen(void* self, AudioComponentInstance component)
{
    Instance* in = I(self);
    in->cf = &cfLib();
    if (!in->cf->ok) return kAudioUnitErr_FailedInitialization;
    in->component = component;
    in->plugin = new TriPhaseChorus();
    in->plain.assign((size_t)in->plugin->numParams(), 0.0f);
    for (int i = 0; i < in->plugin->numPrograms(); ++i)
        in->factory.push_back(AUPreset{i, in->str(in->plugin->programName(i))});
    if (!in->factory.empty())
    {
        in->plugin->setProgram(0);
        in->setCurrent(0, (CFStringRef)in->cf->Retain(in->factory[0].presetName));
    }
    else in->setCurrent(-1, in->str("Untitled"));
    in->refreshPlain();
    return noErr;
}

static OSStatus auClose(void* self)
{
    Instance* in = I(self);
    for (AUViewHost* v : in->views) v->in = nullptr;   // an editor still open becomes inert
    in->views.clear();
    if (in->cf != nullptr && in->cf->ok)
    {
        for (AUPreset& p : in->factory) if (p.presetName != nullptr) in->cf->Release(p.presetName);
        if (in->current.presetName != nullptr) in->cf->Release(in->current.presetName);
    }
    delete in->plugin;
    delete in;
    return noErr;
}

} // namespace auw

#if defined(__APPLE__) && defined(TP_AU_COCOA_VIEW)
// Called by the Objective-C view factory (au_cocoa_view.m): the panel for this AU, as an
// autoreleased NSView that the host owns.
extern "C" void* tp_au_create_view(void* audioUnit, double /*width*/, double /*height*/)
{
    using namespace auw;
    CF& cf = cfLib();
    if (!cf.ok || cf.AudioUnitGetProperty == nullptr || audioUnit == nullptr) return nullptr;
    Instance* in = nullptr;
    UInt32 size = sizeof(in);
    if (cf.AudioUnitGetProperty(audioUnit, kProp_TPInstance, kScopeGlobal, 0, &in, &size) != noErr) return nullptr;
    if (in == nullptr || size != sizeof(in) || in->magic != Instance::kMagic) return nullptr;
    return tpui::mac::NativeView::createStandalone(new AUViewHost(in));
}
#endif

// The factory named in Info.plist. Returns the plug-in interface; the host then
// calls Open(), the selectors from Lookup(), and finally Close().
extern "C" MPC_EXPORT void* TriPhaseChorusAUFactory(const auw::AudioComponentDescription* /*desc*/)
{
    auw::Instance* in = new auw::Instance();
    in->iface.Open = auw::auOpen;
    in->iface.Close = auw::auClose;
    in->iface.Lookup = auw::lookup;
    in->iface.reserved = nullptr;
    return &in->iface;
}
