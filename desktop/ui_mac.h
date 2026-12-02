// ui_mac.h - hosts the software-rendered panel in a native macOS NSView.
//
// SPDX-License-Identifier: MIT
//
// No Apple headers or SDK: the Objective-C runtime, AppKit and CoreGraphics
// are reached through dlopen/dlsym, so this cross-compiles from any OS like
// the rest of the desktop build. What it does:
//   * registers an NSView subclass at run time (a unique class name per loaded
//     binary, because the VST2 and VST3 bundles can load the same binary twice
//     into one process);
//   * drawRect: blits the panel's RGBX buffer with CGContextDrawImage (the
//     buffer is 2x, so it is sharp on Retina and smoothly scaled elsewhere);
//   * mouseDown/Dragged/Up and scrollWheel go to tpui::Panel;
//   * a 30 Hz NSTimer re-renders when parameters change (automation, presets);
//     it runs only while the view is in a window.
// Two ways to use it:
//   * VST3: attach(parentView) adds the view to the host's view; detach()
//     removes it (IPlugView::removed);
//   * AU:   createStandalone(host) returns an autoreleased view that the AU
//     host owns; the panel is deleted when the view is deallocated.

#pragma once
#if defined(__APPLE__)
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <type_traits>
#include "ui_panel.h"

namespace tpui {
namespace mac {

typedef void* id;
typedef void* SEL;
typedef void* Class;
typedef void* IMP;
typedef void* Ivar;
#if defined(__aarch64__)
typedef bool BOOL;
#else
typedef signed char BOOL;
#endif
struct CGPoint { double x, y; };
struct CGSize { double width, height; };
struct CGRect { CGPoint origin; CGSize size; };

struct Runtime
{
    // libobjc
    Class (*getClass)(const char*) = nullptr;
    SEL (*sel)(const char*) = nullptr;
    void* msgSend = nullptr;
    void* msgSendSuper = nullptr;
    Class nsview = nullptr;
    Class (*allocateClassPair)(Class, const char*, size_t) = nullptr;
    void (*registerClassPair)(Class) = nullptr;
    BOOL (*addMethod)(Class, SEL, IMP, const char*) = nullptr;
    BOOL (*addIvar)(Class, const char*, size_t, uint8_t, const char*) = nullptr;
    Ivar (*getIvar)(Class, const char*) = nullptr;
    ptrdiff_t (*ivarOffset)(Ivar) = nullptr;
    // CoreGraphics
    void* (*colorSpaceRGB)() = nullptr;
    void (*colorSpaceRelease)(void*) = nullptr;
    void* (*providerCreate)(void*, const void*, size_t, void*) = nullptr;
    void (*providerRelease)(void*) = nullptr;
    void* (*imageCreate)(size_t, size_t, size_t, size_t, size_t, void*, uint32_t, void*, const double*, bool, int) = nullptr;
    void (*imageRelease)(void*) = nullptr;
    void (*drawImage)(void*, CGRect, void*) = nullptr;
    void (*setInterpolation)(void*, int) = nullptr;

    Class viewClass = nullptr;
    ptrdiff_t editorOffset = 0;
    bool ok = false;

    template <typename R, typename... A> R send(id obj, const char* s, A... a)
    {
        return reinterpret_cast<R (*)(id, SEL, A...)>(msgSend)(obj, sel(s), a...);
    }
};

class NativeView;
inline Runtime& rt();

// ---- the NSView methods ------------------------------------------------------------
inline NativeView* editorOf(id self) { return *reinterpret_cast<NativeView**>(reinterpret_cast<char*>(self) + rt().editorOffset); }
inline void viewDraw(id self, SEL, CGRect);
inline void viewMouse(id self, SEL, id event);
inline void viewDrag(id self, SEL, id event);
inline void viewUp(id self, SEL, id event);
inline void viewWheel(id self, SEL, id event);
inline void viewTick(id self, SEL, id timer);
inline void viewMoved(id self, SEL);
inline void viewDealloc(id self, SEL);
inline BOOL viewYes(id, SEL, id) { return (BOOL)1; }
inline BOOL viewOpaque(id, SEL) { return (BOOL)1; }

inline Runtime& rt()
{
    static Runtime r;
    static bool tried = false;
    if (tried) return r;
    tried = true;
    void* objc = dlopen("/usr/lib/libobjc.A.dylib", RTLD_LAZY | RTLD_LOCAL);
    void* appkit = dlopen("/System/Library/Frameworks/AppKit.framework/AppKit", RTLD_LAZY | RTLD_LOCAL);
    void* cg = dlopen("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics", RTLD_LAZY | RTLD_LOCAL);
    if (!objc || !appkit || !cg) return r;
    auto S = [](void* lib, const char* n) { return dlsym(lib, n); };
    r.getClass = reinterpret_cast<Class (*)(const char*)>(S(objc, "objc_getClass"));
    r.sel = reinterpret_cast<SEL (*)(const char*)>(S(objc, "sel_registerName"));
    r.msgSend = S(objc, "objc_msgSend");
    r.msgSendSuper = S(objc, "objc_msgSendSuper");
    r.allocateClassPair = reinterpret_cast<Class (*)(Class, const char*, size_t)>(S(objc, "objc_allocateClassPair"));
    r.registerClassPair = reinterpret_cast<void (*)(Class)>(S(objc, "objc_registerClassPair"));
    r.addMethod = reinterpret_cast<BOOL (*)(Class, SEL, IMP, const char*)>(S(objc, "class_addMethod"));
    r.addIvar = reinterpret_cast<BOOL (*)(Class, const char*, size_t, uint8_t, const char*)>(S(objc, "class_addIvar"));
    r.getIvar = reinterpret_cast<Ivar (*)(Class, const char*)>(S(objc, "class_getInstanceVariable"));
    r.ivarOffset = reinterpret_cast<ptrdiff_t (*)(Ivar)>(S(objc, "ivar_getOffset"));
    r.colorSpaceRGB = reinterpret_cast<void* (*)()>(S(cg, "CGColorSpaceCreateDeviceRGB"));
    r.colorSpaceRelease = reinterpret_cast<void (*)(void*)>(S(cg, "CGColorSpaceRelease"));
    r.providerCreate = reinterpret_cast<void* (*)(void*, const void*, size_t, void*)>(S(cg, "CGDataProviderCreateWithData"));
    r.providerRelease = reinterpret_cast<void (*)(void*)>(S(cg, "CGDataProviderRelease"));
    r.imageCreate = reinterpret_cast<void* (*)(size_t, size_t, size_t, size_t, size_t, void*, uint32_t, void*, const double*, bool, int)>(S(cg, "CGImageCreate"));
    r.imageRelease = reinterpret_cast<void (*)(void*)>(S(cg, "CGImageRelease"));
    r.drawImage = reinterpret_cast<void (*)(void*, CGRect, void*)>(S(cg, "CGContextDrawImage"));
    r.setInterpolation = reinterpret_cast<void (*)(void*, int)>(S(cg, "CGContextSetInterpolationQuality"));
    if (!r.getClass || !r.sel || !r.msgSend || !r.msgSendSuper || !r.allocateClassPair || !r.registerClassPair || !r.addMethod || !r.addIvar ||
        !r.getIvar || !r.ivarOffset || !r.colorSpaceRGB || !r.colorSpaceRelease || !r.providerCreate || !r.providerRelease ||
        !r.imageCreate || !r.imageRelease || !r.drawImage || !r.setInterpolation)
        return r;

    // One view class per loaded copy of this binary.
    static int anchor = 0;
    char name[64];
    std::snprintf(name, sizeof(name), "TriPhaseChorusView_%llx", (unsigned long long)(uintptr_t)&anchor);
    Class nsview = r.getClass("NSView");
    if (!nsview) return r;
    r.nsview = nsview;
    Class cls = r.getClass(name);
    if (!cls)
    {
        cls = r.allocateClassPair(nsview, name, 0);
        if (!cls) return r;
        r.addIvar(cls, "tp_editor", sizeof(void*), (uint8_t)(sizeof(void*) == 8 ? 3 : 2), "^v");
        r.addMethod(cls, r.sel("drawRect:"), (IMP)viewDraw, "v@:{CGRect={CGPoint=dd}{CGSize=dd}}");
        r.addMethod(cls, r.sel("mouseDown:"), (IMP)viewMouse, "v@:@");
        r.addMethod(cls, r.sel("mouseDragged:"), (IMP)viewDrag, "v@:@");
        r.addMethod(cls, r.sel("mouseUp:"), (IMP)viewUp, "v@:@");
        r.addMethod(cls, r.sel("scrollWheel:"), (IMP)viewWheel, "v@:@");
        r.addMethod(cls, r.sel("tp_tick:"), (IMP)viewTick, "v@:@");
        r.addMethod(cls, r.sel("viewDidMoveToWindow"), (IMP)viewMoved, "v@:");
        r.addMethod(cls, r.sel("dealloc"), (IMP)viewDealloc, "v@:");
        r.addMethod(cls, r.sel("acceptsFirstMouse:"), (IMP)viewYes, sizeof(BOOL) == 1 && !std::is_same<BOOL, bool>::value ? "c@:@" : "B@:@");
        r.addMethod(cls, r.sel("isOpaque"), (IMP)viewOpaque, sizeof(BOOL) == 1 && !std::is_same<BOOL, bool>::value ? "c@:" : "B@:");
        r.registerClassPair(cls);
    }
    Ivar iv = r.getIvar(cls, "tp_editor");
    if (!iv) return r;
    r.editorOffset = r.ivarOffset(iv);
    r.viewClass = cls;
    r.ok = true;
    return r;
}

// ---- one editor window -------------------------------------------------------------
class NativeView
{
public:
    explicit NativeView(ParamHost* host, ParamHost* owned = nullptr) : panel_(host), owned_(owned) {}
    ~NativeView()
    {
        if (owned_ == nullptr) detach();   // VST3 mode
        else stopTimer();                  // AU mode: the view is being deallocated
        delete owned_;
    }

    // AU: a view owned by the host. The NativeView (and `ownedHost`) live until
    // the view is deallocated.
    static id createStandalone(ParamHost* ownedHost)
    {
        Runtime& r = rt();
        if (!r.ok) { delete ownedHost; return nullptr; }
        NativeView* nv = new NativeView(ownedHost, ownedHost);
        if (!nv->createView()) { delete nv; return nullptr; }
        r.send<void, BOOL>(nv->view_, "setNeedsDisplay:", (BOOL)1);
        return r.send<id>(nv->view_, "autorelease");
    }

    // VST3: a subview of the host's view, removed again by detach().
    bool attach(void* parentView)
    {
        Runtime& r = rt();
        if (!r.ok || parentView == nullptr || view_ != nullptr) return false;
        if (!createView()) return false;
        r.send<void, id>(parentView, "addSubview:", view_);
        windowChanged();
        r.send<void, BOOL>(view_, "setNeedsDisplay:", (BOOL)1);
        return true;
    }
    void detach()
    {
        Runtime& r = rt();
        if (!view_) return;
        stopTimer();
        *reinterpret_cast<NativeView**>(reinterpret_cast<char*>(view_) + r.editorOffset) = nullptr;
        r.send<void>(view_, "removeFromSuperview");
        r.send<void>(view_, "release");
        view_ = nullptr;
    }

    // called from the NSView methods
    void windowChanged()
    {
        if (!view_) return;
        if (rt().send<id>(view_, "window") != nullptr) startTimer(); else stopTimer();
    }
    void deallocated()   // AU mode only: the host released the view
    {
        view_ = nullptr;
        delete this;
    }
    void draw()
    {
        Runtime& r = rt();
        id gc = r.send<id>(r.getClass("NSGraphicsContext"), "currentContext");
        if (!gc) return;
        void* ctx = r.send<void*>(gc, "CGContext");
        if (!ctx) return;
        const Canvas& img = panel_.image();
        void* cs = r.colorSpaceRGB();
        void* prov = r.providerCreate(nullptr, img.data(), (size_t)img.width() * (size_t)img.height() * 4, nullptr);
        // kCGImageAlphaNoneSkipLast = 5: bytes are R, G, B, (unused)
        void* image = r.imageCreate((size_t)img.width(), (size_t)img.height(), 8, 32, (size_t)img.width() * 4, cs, 5u, prov, nullptr, true, 0);
        if (image)
        {
            r.setInterpolation(ctx, 3);   // kCGInterpolationHigh
            r.drawImage(ctx, CGRect{{0, 0}, {(double)Panel::kW, (double)Panel::kH}}, image);
            r.imageRelease(image);
        }
        r.providerRelease(prov);
        r.colorSpaceRelease(cs);
    }
    void mouse(id event, int kind)
    {
        Runtime& r = rt();
        const CGPoint w = r.send<CGPoint>(event, "locationInWindow");
        const CGPoint p = r.send<CGPoint, CGPoint, id>(view_, "convertPoint:fromView:", w, (id) nullptr);
        const float x = (float)p.x, y = (float)((double)Panel::kH - p.y);   // the view is not flipped
        const unsigned long mods = r.send<unsigned long>(event, "modifierFlags");
        const bool fine = (mods & (1ul << 17)) != 0;                         // shift
        if (kind == 0)
        {
            const long clicks = r.send<long>(event, "clickCount");
            const bool reset = clicks >= 2 || (mods & (1ul << 20)) != 0;     // double-click or cmd-click
            panel_.mouseDown(x, y, reset, fine);
        }
        else if (kind == 1) panel_.mouseDrag(x, y, fine);
        else panel_.mouseUp();
        refresh();
    }
    void wheel(id event)
    {
        Runtime& r = rt();
        const CGPoint w = r.send<CGPoint>(event, "locationInWindow");
        const CGPoint p = r.send<CGPoint, CGPoint, id>(view_, "convertPoint:fromView:", w, (id) nullptr);
        double dy = r.send<double>(event, "scrollingDeltaY");
        const bool precise = r.send<BOOL>(event, "hasPreciseScrollingDeltas") != 0;
        if (precise) dy *= 0.1;
        if (dy != 0.0) panel_.wheel((float)p.x, (float)((double)Panel::kH - p.y), (float)dy);
        refresh();
    }
    void refresh()
    {
        if (view_ && panel_.update()) rt().send<void, BOOL>(view_, "setNeedsDisplay:", (BOOL)1);
    }

private:
    bool createView()
    {
        Runtime& r = rt();
        const CGRect frame{{0, 0}, {(double)Panel::kW, (double)Panel::kH}};
        id v = r.send<id>(r.viewClass, "alloc");
        v = r.send<id, CGRect>(v, "initWithFrame:", frame);
        if (!v) return false;
        *reinterpret_cast<NativeView**>(reinterpret_cast<char*>(v) + r.editorOffset) = this;
        view_ = v;
        panel_.update();
        return true;
    }
    // The timer retains the view, so it only runs while the view is in a window.
    void startTimer()
    {
        if (timer_ || !view_) return;
        Runtime& r = rt();
        timer_ = r.send<id, double, id, SEL, id, BOOL>(r.getClass("NSTimer"), "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:",
                                                      1.0 / 30.0, view_, r.sel("tp_tick:"), (id) nullptr, (BOOL)1);
    }
    void stopTimer()
    {
        if (!timer_) return;
        rt().send<void>(timer_, "invalidate");
        timer_ = nullptr;
    }

    Panel panel_;
    ParamHost* owned_ = nullptr;
    id view_ = nullptr;
    id timer_ = nullptr;
};

inline void viewDraw(id self, SEL, CGRect) { if (NativeView* e = editorOf(self)) e->draw(); }
inline void viewMouse(id self, SEL, id ev) { if (NativeView* e = editorOf(self)) e->mouse(ev, 0); }
inline void viewDrag(id self, SEL, id ev) { if (NativeView* e = editorOf(self)) e->mouse(ev, 1); }
inline void viewUp(id self, SEL, id ev) { if (NativeView* e = editorOf(self)) e->mouse(ev, 2); }
inline void viewWheel(id self, SEL, id ev) { if (NativeView* e = editorOf(self)) e->wheel(ev); }
inline void viewTick(id self, SEL, id) { if (NativeView* e = editorOf(self)) e->refresh(); }
inline void viewMoved(id self, SEL) { if (NativeView* e = editorOf(self)) e->windowChanged(); }
struct ObjcSuper { id receiver; Class superClass; };
inline void viewDealloc(id self, SEL)
{
    Runtime& r = rt();
    NativeView** slot = reinterpret_cast<NativeView**>(reinterpret_cast<char*>(self) + r.editorOffset);
    if (NativeView* e = *slot) { *slot = nullptr; e->deallocated(); }   // AU mode (VST3 detach clears it first)
    ObjcSuper sup{self, r.nsview};
    reinterpret_cast<void (*)(ObjcSuper*, SEL)>(r.msgSendSuper)(&sup, r.sel("dealloc"));
}

} // namespace mac
} // namespace tpui
#endif
