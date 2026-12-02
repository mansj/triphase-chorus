// vst2_editor.h - the SX-240 style panel for the VST2 build on Windows.
//
// SPDX-License-Identifier: MIT
//
// The SDK framework's VST2 dispatcher (framework/mpc_plugin.h) has no editor:
// on the MPC the touch UI comes from Plugin Skins. For desktop hosts that only
// speak VST2 (Reason 9.5 to 12.2, older Live / FL Studio versions) this wraps
// the framework's AEffect: the editor opcodes open the same panel the VST3
// shows (desktop/ui_panel.h in a Win32 child window, desktop/ui_win.h), and
// every other opcode goes to the framework unchanged.
//
// Knob moves reach the host as audioMasterBeginEdit / audioMasterAutomate /
// audioMasterEndEdit, so they can be automated. A host without DPI awareness is
// scaled by Windows; a DPI-aware host gets the panel at the system scale.
//
// The instance map (not AEffect::user, which belongs to the host) keeps one
// editor per plugin instance; it is deleted on effClose.

#pragma once
#include "mpc_plugin.h"
#include "ui_panel.h"

#include <cmath>
#include <map>
#include <mutex>
#include <string>

#ifndef TP_VST2_VIEW
#include "ui_win.h"
#define TP_VST2_VIEW tpui::win::NativeView
#endif

namespace tpvst2 {

class Host : public tpui::ParamHost
{
public:
    explicit Host(AEffect* e) : e_(e) {}
    mpc::Plugin* p() const { return static_cast<mpc::Plugin*>(e_->object); }

    int numParams() override { return p()->numParams(); }
    const char* paramName(int i) override { return p()->param(i).name.c_str(); }
    const char* paramUnit(int i) override { return p()->param(i).unit.c_str(); }
    int paramSteps(int i) override
    {
        const mpc::Param& q = p()->param(i);
        return q.kind == mpc::Param::Kind::Bool ? 1 : q.kind == mpc::Param::Kind::Choice ? (int)q.choices.size() - 1 : 0;
    }
    float defaultNorm(int i) override { return p()->param(i).toNormalised(p()->param(i).def); }
    float getNorm(int i) override { return p()->getNormalised(i); }
    std::string valueText(int i, float norm) override
    {
        std::string s;
        const float plain = p()->param(i).toPlain(norm);
        if (!p()->formatValue(i, plain, s)) s = p()->param(i).display(plain);
        return s;
    }
    void beginEdit(int i) override { call(audioMasterBeginEdit, i, 0.0f); }
    void performEdit(int i, float norm) override
    {
        p()->setNormalised(i, norm);
        call(audioMasterAutomate, i, norm);
    }
    void endEdit(int i) override { call(audioMasterEndEdit, i, 0.0f); }
    int numPrograms() override { return p()->numPrograms(); }
    std::string programName(int i) override { return p()->programName(i); }
    void loadProgram(int i) override
    {
        p()->setProgram(i);
        call(audioMasterUpdateDisplay, 0, 0.0f);   // the host re-reads the program name and values
    }

private:
    void call(VstInt32 opcode, int index, float value)
    {
        mpc::Plugin* pl = p();
        if (pl != nullptr && pl->host_ != nullptr) pl->host_(e_, opcode, index, 0, nullptr, value);
    }
    AEffect* e_;
};

struct Editor
{
    explicit Editor(AEffect* e) : host(e), view(&host) {}
    Host host;
    TP_VST2_VIEW view;
    ERect rect{};
    float scale = 0.0f;   // fixed when first asked, so the size the host was given stays true
    bool open = false;
};

inline std::mutex& mapMutex() { static std::mutex m; return m; }
inline std::map<AEffect*, Editor*>& editors() { static std::map<AEffect*, Editor*> m; return m; }

inline Editor* editorFor(AEffect* e, bool create)
{
    std::lock_guard<std::mutex> lock(mapMutex());
    auto it = editors().find(e);
    if (it != editors().end()) return it->second;
    if (!create || e->object == nullptr) return nullptr;
    Editor* ed = new Editor(e);
    editors()[e] = ed;
    return ed;
}
inline void destroyEditor(AEffect* e)
{
    Editor* ed = nullptr;
    {
        std::lock_guard<std::mutex> lock(mapMutex());
        auto it = editors().find(e);
        if (it == editors().end()) return;
        ed = it->second;
        editors().erase(it);
    }
    delete ed;   // closes the window if the host did not
}

inline float systemScale()
{
#if defined(_WIN32) && !defined(TP_VST2_EDITOR_TEST)
    HDC dc = GetDC(nullptr);
    const int dpi = dc != nullptr ? GetDeviceCaps(dc, LOGPIXELSX) : 96;   // 96 in a DPI-unaware host
    if (dc != nullptr) ReleaseDC(nullptr, dc);
    float s = (float)dpi / 96.0f;
#else
    float s = 1.0f;
#endif
    s = std::round(s * 4.0f) / 4.0f;
    return s < 1.0f ? 1.0f : (s > 4.0f ? 4.0f : s);
}

inline VstIntPtr dispatcher(AEffect* e, VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt)
{
    switch (opcode)
    {
        case effEditGetRect:
        {
            Editor* ed = ptr != nullptr ? editorFor(e, true) : nullptr;
            if (ed == nullptr) return 0;
            if (ed->scale <= 0.0f) ed->scale = systemScale();
            ed->rect.top = 0;
            ed->rect.left = 0;
            ed->rect.bottom = (VstInt16)std::lround(tpui::Panel::kH * ed->scale);
            ed->rect.right = (VstInt16)std::lround(tpui::Panel::kW * ed->scale);
            *static_cast<ERect**>(ptr) = &ed->rect;
            return 1;
        }
        case effEditOpen:
        {
            Editor* ed = ptr != nullptr ? editorFor(e, true) : nullptr;
            if (ed == nullptr) return 0;
            if (ed->scale <= 0.0f) ed->scale = systemScale();
            ed->view.detach();
            ed->open = ed->view.attach(ptr, ed->scale);
            return ed->open ? 1 : 0;
        }
        case effEditClose:
        {
            Editor* ed = editorFor(e, false);
            if (ed != nullptr) { ed->view.detach(); ed->open = false; }
            return 1;
        }
        case effEditIdle: return 0;   // the panel has its own timer
        case effClose:
            destroyEditor(e);
            return mpc::detail::dispatcher(e, opcode, index, value, ptr, opt);   // frees the plugin and the AEffect
        default:
            return mpc::detail::dispatcher(e, opcode, index, value, ptr, opt);
    }
}

// Give a framework AEffect the editor.
inline AEffect* withEditor(AEffect* e)
{
    if (e != nullptr)
    {
        e->dispatcher = &dispatcher;
        e->flags |= effFlagsHasEditor;
    }
    return e;
}

} // namespace tpvst2
