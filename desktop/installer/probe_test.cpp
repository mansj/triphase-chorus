// probe_test.cpp - runs the installer's plugin test (probe.h) against the Linux
// build of the plugin, so the test itself can be checked without Windows.
//
// SPDX-License-Identifier: MIT
//
// From the SDK root:
//   zig c++ -std=c++17 -O2 -shared -fPIC -fvisibility=hidden -I framework -I "plugins/TriPhase Chorus/src" \
//       -I "plugins/TriPhase Chorus/desktop/vst3sdk" "plugins/TriPhase Chorus/desktop/desktop_plugin.cpp" -o plugin.so
//   zig c++ -std=c++17 -g -fsanitize=address,undefined -I framework -I "plugins/TriPhase Chorus/desktop/installer" \
//       -I "plugins/TriPhase Chorus/desktop/vst3sdk" "plugins/TriPhase Chorus/desktop/installer/probe_test.cpp" -ldl -o probe_test
//   ./probe_test ./plugin.so
#include <dlfcn.h>
#include <cstdio>
#include "probe.h"
static void out(const char* l) { std::printf("%s\n", l); std::fflush(stdout); }
int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    void* h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { std::printf("FAIL load: %s\n", dlerror()); return 10; }
    auto entry = (bool (*)(void*))dlsym(h, "ModuleEntry");
    auto exitf = (bool (*)())dlsym(h, "ModuleExit");
    auto gpf = (Steinberg::IPluginFactory* (*)())dlsym(h, "GetPluginFactory");
    if (!entry || !gpf || !exitf) { std::printf("FAIL: missing entry points\n"); return 11; }
    if (!entry(h)) { std::printf("FAIL: ModuleEntry\n"); return 12; }
    const int r = tpprobe::run(gpf(), out, nullptr);
    exitf();
    std::printf("--- VST2\n");
    auto vmain = (AEffect* (*)(audioMasterCallback))dlsym(h, "VSTPluginMain");
    const int r2 = tpprobe::runVst2(vmain, out, nullptr);
    if (r2 != 0) return 100 + r2;
    dlclose(h);
    return r;
}
