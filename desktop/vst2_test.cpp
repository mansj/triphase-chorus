// vst2_test.cpp - tests the Windows VST2 editor wrapper (vst2_editor.h) on any OS.
//
// SPDX-License-Identifier: MIT
//
// The Win32 window is replaced by a stand-in that records attach/detach; the
// rest is the real code: VSTPluginMain from desktop_plugin.cpp, the wrapped
// dispatcher, the framework underneath, and the panel drawn through the VST2
// parameter host. Build and run (ASan/UBSan):
//   zig c++ -std=c++17 -g -fsanitize=address,undefined -I framework -I src -I desktop/vst3sdk \
//       desktop/vst2_test.cpp -o vst2_test && ./vst2_test
#include "ui_panel.h"
namespace fake {
int attaches = 0, detaches = 0;
float lastScale = 0.0f;
void* lastParent = nullptr;
struct View
{
    explicit View(tpui::ParamHost* h) : panel(h) {}
    ~View() { detach(); }
    bool attach(void* parent, float scale)
    {
        if (attached || parent == nullptr) return false;
        attached = true; ++attaches; lastScale = scale; lastParent = parent;
        panel.update();   // render once, like the real window does
        return true;
    }
    void detach() { if (attached) { attached = false; ++detaches; } }
    tpui::Panel panel;
    bool attached = false;
};
} // namespace fake
#define TP_VST2_EDITOR_TEST 1
#define TP_VST2_VIEW fake::View
#include "desktop_plugin.cpp"

#include <cstdio>
#include <vector>

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static int automates = 0, begins = 0, ends = 0, updates = 0, lastIndex = -1;
static float lastValue = -1.0f;
static VstIntPtr hostCb(AEffect*, VstInt32 op, VstInt32 index, VstIntPtr, void*, float opt)
{
    switch (op)
    {
        case audioMasterVersion: return 2400;
        case audioMasterAutomate: ++automates; lastIndex = index; lastValue = opt; return 0;
        case audioMasterBeginEdit: ++begins; return 1;
        case audioMasterEndEdit: ++ends; return 1;
        case audioMasterUpdateDisplay: ++updates; return 1;
        default: return 0;
    }
}

int main()
{
    AEffect* e = VSTPluginMain(&hostCb);
    CHECK(e != nullptr);
    CHECK(e->magic == kEffectMagic);
    CHECK((e->flags & effFlagsHasEditor) != 0);
    CHECK((e->flags & effFlagsCanReplacing) != 0);
    CHECK(e->numParams == 11 && e->numPrograms == 8);
    char name[64] = {0};
    e->dispatcher(e, effGetEffectName, 0, 0, name, 0.0f);
    CHECK(std::string(name) == "TriPhase Chorus");

    e->dispatcher(e, effOpen, 0, 0, nullptr, 0.0f);
    e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, 44100.0f);
    e->dispatcher(e, effSetBlockSize, 0, 256, nullptr, 0.0f);
    e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0.0f);

    // editor size before opening (hosts size their window from this)
    ERect* r = nullptr;
    CHECK(e->dispatcher(e, effEditGetRect, 0, 0, &r, 0.0f) == 1);
    CHECK(r != nullptr && r->right - r->left == tpui::Panel::kW && r->bottom - r->top == tpui::Panel::kH);
    CHECK(e->dispatcher(e, effEditGetRect, 0, 0, nullptr, 0.0f) == 0);   // no crash on a null pointer

    int parent = 0;
    CHECK(e->dispatcher(e, effEditOpen, 0, 0, &parent, 0.0f) == 1);
    CHECK(fake::attaches == 1 && fake::lastParent == &parent && fake::lastScale == 1.0f);
    CHECK(e->dispatcher(e, effEditOpen, 0, 0, nullptr, 0.0f) == 0);

    // a knob turned on the panel reaches the plugin and the host
    tpvst2::Editor* ed = tpvst2::editorFor(e, false);
    CHECK(ed != nullptr);
    ed->host.beginEdit(2);
    ed->host.performEdit(2, 0.25f);
    ed->host.endEdit(2);
    CHECK(begins == 1 && ends == 1 && automates == 1 && lastIndex == 2 && lastValue == 0.25f);
    CHECK(e->getParameter(e, 2) == 0.25f);
    CHECK(ed->host.paramName(2) == std::string("Depth"));
    CHECK(!ed->host.valueText(3, ed->host.getNorm(3)).empty());
    CHECK(ed->host.paramSteps(10) == 1);   // Ensemble switch

    // host automation shows on the panel: the panel re-renders
    e->setParameter(e, 3, 0.9f);
    CHECK(ed->view.panel.update());
    CHECK(!ed->view.panel.update());

    // program buttons
    ed->host.loadProgram(7);
    CHECK(e->dispatcher(e, effGetProgram, 0, 0, nullptr, 0.0f) == 7);
    CHECK(updates == 1);
    CHECK(ed->host.programName(7) == "Dirty BBD");

    // audio still flows through the wrapped effect
    std::vector<float> inL(256), inR(256), outL(256), outR(256);
    float* ins[2] = {inL.data(), inR.data()};
    float* outs[2] = {outL.data(), outR.data()};
    double peak = 0.0;
    for (int b = 0; b < 100; ++b)
    {
        for (int i = 0; i < 256; ++i) inL[i] = inR[i] = 0.3f * (float)std::sin(0.03 * (b * 256 + i));
        e->processReplacing(e, ins, outs, 256);
        for (int i = 0; i < 256; ++i) peak = std::fmax(peak, std::fabs((double)outL[i]));
    }
    CHECK(peak > 0.01 && std::isfinite(peak));

    // close and reopen, then quit with the window still open
    CHECK(e->dispatcher(e, effEditClose, 0, 0, nullptr, 0.0f) == 1);
    CHECK(fake::detaches == 1);
    CHECK(e->dispatcher(e, effEditOpen, 0, 0, &parent, 0.0f) == 1);
    CHECK(fake::attaches == 2);
    // state chunk still works through the wrapper
    void* chunk = nullptr;
    const VstIntPtr n = e->dispatcher(e, effGetChunk, 0, 0, &chunk, 0.0f);
    CHECK(n > 0 && chunk != nullptr);
    std::vector<uint8_t> saved((uint8_t*)chunk, (uint8_t*)chunk + n);
    CHECK(e->dispatcher(e, effSetChunk, 0, (VstIntPtr)saved.size(), saved.data(), 0.0f) == 1);

    e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0.0f);
    e->dispatcher(e, effClose, 0, 0, nullptr, 0.0f);   // frees e
    CHECK(fake::detaches == 2);
    CHECK(tpvst2::editors().empty());

    // two instances keep separate editors
    AEffect* a = VSTPluginMain(&hostCb);
    AEffect* b = VSTPluginMain(&hostCb);
    a->dispatcher(a, effEditOpen, 0, 0, &parent, 0.0f);
    b->dispatcher(b, effEditOpen, 0, 0, &parent, 0.0f);
    CHECK(tpvst2::editors().size() == 2 && tpvst2::editorFor(a, false) != tpvst2::editorFor(b, false));
    a->dispatcher(a, effClose, 0, 0, nullptr, 0.0f);
    CHECK(tpvst2::editors().size() == 1 && tpvst2::editorFor(b, false) != nullptr);
    b->dispatcher(b, effClose, 0, 0, nullptr, 0.0f);
    CHECK(tpvst2::editors().empty());

    std::printf("%d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
