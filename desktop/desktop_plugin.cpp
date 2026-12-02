// desktop_plugin.cpp - the single translation unit of the desktop builds.
//
// SPDX-License-Identifier: MIT
//
// One binary, three plugin formats, one DSP:
//   VST2  - VSTPluginMain / main_macho   (src/TriPhaseChorus.cpp, the SDK framework)
//   AU v2 - TriPhaseChorusAUFactory      (au_wrapper.cpp)
//   VST3  - GetPluginFactory + bundleEntry/bundleExit (vst3_wrapper.cpp)
// The same file goes into "TriPhase Chorus.vst", ".component" and ".vst3" on macOS;
// on Windows the build is VST2 + VST3: the same DLL is the .vst3 bundle's
// binary and, copied as "TriPhase Chorus.dll", the VST2 plugin. On Windows the
// VST2 entry point is wrapped so VST2 hosts (e.g. Reason before 12.5) get the
// SX-240 panel too (vst2_editor.h).
#if defined(_WIN32) || defined(TP_VST2_EDITOR_TEST)
#include "mpc_plugin.h"
#undef MPC_PLUGIN_ENTRY
#define MPC_PLUGIN_ENTRY(PluginClass) \
    static AEffect* tp_vst2_create(audioMasterCallback host) MPC_PLUGIN_ENTRY_BODY(PluginClass)
#define TRIPHASE_PLUGIN_CPP_INCLUDED
#include "../src/TriPhaseChorus.cpp"
#include "vst2_editor.h"
extern "C" MPC_EXPORT AEffect* VSTPluginMain(audioMasterCallback host)
{
    return tpvst2::withEditor(tp_vst2_create(host));
}
#endif

#if !defined(_WIN32)
#include "au_wrapper.cpp"     // Audio Units exist only on macOS (also built on Linux for the tests)
#endif
#include "vst3_wrapper.cpp"
