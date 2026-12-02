// ui_win.h - hosts the software-rendered panel in a native Windows child window.
//
// SPDX-License-Identifier: MIT
//
// The VST3 host gives us a parent HWND. We create a child window of a class
// registered once per loaded module (the class name includes the module
// address, so two copies of the plugin in one process do not collide), paint
// the panel's 2x buffer with StretchDIBits (HALFTONE scaling: sharp at 200 %,
// smooth at 100-150 %), and forward the mouse to tpui::Panel. A 30 Hz timer
// re-renders when parameters change (automation, presets).
//
// Scale: the host reports the display scale through
// IPlugViewContentScaleSupport; the window is then kW x kH times that scale.

#pragma once
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <cmath>
#include <cstdio>
#include <vector>
#include "ui_panel.h"

namespace tpui {
namespace win {

class NativeView
{
public:
    explicit NativeView(ParamHost* host) : panel_(host) {}
    ~NativeView() { detach(); }

    static int pixels(float logical, float scale) { return (int)std::lround(logical * scale); }

    bool attach(void* parent, float scale)
    {
        if (hwnd_ != nullptr || parent == nullptr) return false;
        scale_ = scale;
        HINSTANCE inst = moduleHandle();
        const wchar_t* cls = windowClass(inst);
        if (cls == nullptr) return false;
        hwnd_ = CreateWindowExW(0, cls, L"TriPhase Chorus", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                                0, 0, pixels((float)Panel::kW, scale_), pixels((float)Panel::kH, scale_),
                                static_cast<HWND>(parent), nullptr, inst, this);
        if (hwnd_ == nullptr) return false;
        SetTimer(hwnd_, 1, 33, nullptr);
        panel_.update();
        imageDirty_ = true;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    void detach()
    {
        if (hwnd_ == nullptr) return;
        KillTimer(hwnd_, 1);
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    void setScale(float scale)
    {
        scale_ = scale;
        if (hwnd_ != nullptr)
            SetWindowPos(hwnd_, nullptr, 0, 0, pixels((float)Panel::kW, scale_), pixels((float)Panel::kH, scale_),
                         SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
    }

private:
    static HINSTANCE moduleHandle()
    {
        static int anchor = 0;
        HMODULE m = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&anchor), &m);
        return m;
    }
    static const wchar_t* windowClass(HINSTANCE inst)
    {
        static wchar_t name[64] = {0};
        static bool registered = false;
        if (registered) return name;
        std::swprintf(name, 64, L"TriPhaseChorusView_%p", (void*)inst);
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = &NativeView::wndProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
        wc.lpszClassName = name;
        if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
        registered = true;
        return name;
    }
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (msg == WM_NCCREATE)
        {
            const CREATESTRUCTW* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        }
        NativeView* self = reinterpret_cast<NativeView*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self != nullptr) return self->handle(hwnd, msg, wp, lp);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    LRESULT handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        const float x = (float)GET_X_LPARAM(lp) / scale_, y = (float)GET_Y_LPARAM(lp) / scale_;
        const bool fine = (wp & MK_SHIFT) != 0;
        switch (msg)
        {
            case WM_PAINT: paint(hwnd); return 0;
            case WM_ERASEBKGND: return 1;
            case WM_TIMER: refresh(); return 0;
            case WM_LBUTTONDOWN:
            case WM_LBUTTONDBLCLK:
                SetCapture(hwnd);
                dragging_ = true;
                panel_.mouseDown(x, y, msg == WM_LBUTTONDBLCLK || (wp & MK_CONTROL) != 0, fine);   // double / ctrl-click: default
                refresh();
                return 0;
            case WM_MOUSEMOVE:
                if (dragging_) { panel_.mouseDrag(x, y, fine); refresh(); }
                return 0;
            case WM_LBUTTONUP:
                if (dragging_) { dragging_ = false; panel_.mouseUp(); ReleaseCapture(); refresh(); }
                return 0;
            case WM_CAPTURECHANGED:
                if (dragging_) { dragging_ = false; panel_.mouseUp(); refresh(); }
                return 0;
            case WM_MOUSEWHEEL:
            {
                POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};   // screen coordinates
                ScreenToClient(hwnd, &p);
                const float steps = (float)GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA;
                panel_.wheel((float)p.x / scale_, (float)p.y / scale_, steps);
                refresh();
                return 0;
            }
            case WM_DESTROY: KillTimer(hwnd, 1); return 0;
            default: return DefWindowProcW(hwnd, msg, wp, lp);
        }
    }
    void refresh()
    {
        if (hwnd_ != nullptr && panel_.update()) { imageDirty_ = true; InvalidateRect(hwnd_, nullptr, FALSE); }
    }
    void paint(HWND hwnd)
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        const Canvas& img = panel_.image();
        const int w = img.width(), h = img.height();
        if (imageDirty_ || bgra_.size() != (size_t)w * (size_t)h * 4)
        {
            // GDI wants B, G, R, x
            bgra_.resize((size_t)w * (size_t)h * 4);
            const uint8_t* s = img.data();
            for (size_t i = 0, n = (size_t)w * (size_t)h; i < n; ++i)
            {
                bgra_[4 * i] = s[4 * i + 2]; bgra_[4 * i + 1] = s[4 * i + 1]; bgra_[4 * i + 2] = s[4 * i]; bgra_[4 * i + 3] = 255;
            }
            imageDirty_ = false;
        }
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;   // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        RECT rc;
        GetClientRect(hwnd, &rc);
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        StretchDIBits(dc, 0, 0, rc.right - rc.left, rc.bottom - rc.top, 0, 0, w, h, bgra_.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        EndPaint(hwnd, &ps);
    }

    Panel panel_;
    HWND hwnd_ = nullptr;
    float scale_ = 1.0f;
    bool dragging_ = false;
    bool imageDirty_ = true;
    std::vector<uint8_t> bgra_;
};

} // namespace win
} // namespace tpui
#endif
