// ui_panel.h - the TriPhase Chorus editor, styled after the Kawai SX-240's front panel.
//
// SPDX-License-Identifier: MIT
//
// Visual language taken from the SX-240 (service manual cover photo): matte
// black panel, thin silver rules between rows, white header bars over groups,
// tall rectangular buttons with LED windows, a round data entry dial with
// arrow buttons above it, a display window under a header bar, two vertical
// faders at the left, speckled grey end cheeks and a striped italic logotype.
// The Kawai name and logo are NOT reproduced.
//
// Platform independent: draws into a tpui::Canvas, takes mouse events in
// logical coordinates and talks to the plugin through ParamHost.
//
// Controls:
//   * parameter buttons: click = select (shown in the display), drag up/down =
//     change, double-click = default. Shift (fine) divides the drag speed by 5.
//   * DATA dial: drag up/down or use the mouse wheel to change the selected
//     parameter. Arrow buttons: < > select, the middle one steps up / down.
//   * MIX / OUTPUT faders, ENSEMBLE and COMPANDER buttons, PROGRAM MEMORY 1-8.

#pragma once
#include <cmath>
#include <cstdio>
#include <string>
#include "ui_canvas.h"

namespace tpui {

// What the panel needs from the plugin side (implemented by the VST3 controller).
struct ParamHost
{
    virtual ~ParamHost() {}
    virtual int numParams() = 0;
    virtual const char* paramName(int i) = 0;
    virtual const char* paramUnit(int i) = 0;
    virtual int paramSteps(int i) = 0;                  // 0 = continuous, 1 = switch, n = n+1 choices
    virtual float defaultNorm(int i) = 0;
    virtual float getNorm(int i) = 0;
    virtual std::string valueText(int i, float norm) = 0;
    virtual void beginEdit(int i) = 0;
    virtual void performEdit(int i, float norm) = 0;
    virtual void endEdit(int i) = 0;
    virtual int numPrograms() = 0;
    virtual std::string programName(int i) = 0;
    virtual void loadProgram(int i) = 0;
};

// ---------------------------------------------------------------------------
// 16-segment LED characters
// ---------------------------------------------------------------------------
namespace seg16 {
enum : uint32_t
{
    A1 = 1u << 0, A2 = 1u << 1, B = 1u << 2, C = 1u << 3, D2 = 1u << 4, D1 = 1u << 5, E = 1u << 6, F = 1u << 7,
    G1 = 1u << 8, G2 = 1u << 9, H = 1u << 10, I = 1u << 11, J = 1u << 12, K = 1u << 13, L = 1u << 14, M = 1u << 15,
    ALL = 0xFFFF
};
inline uint32_t glyph(char c)
{
    switch (c)
    {
        case '0': return A1 | A2 | B | C | D1 | D2 | E | F;
        case '1': return B | C;
        case '2': return A1 | A2 | B | G1 | G2 | E | D1 | D2;
        case '3': return A1 | A2 | B | C | D1 | D2 | G2;
        case '4': return F | G1 | G2 | B | C;
        case '5': return A1 | A2 | F | G1 | G2 | C | D1 | D2;
        case '6': return A1 | A2 | F | E | D1 | D2 | C | G1 | G2;
        case '7': return A1 | A2 | B | C;
        case '8': return A1 | A2 | B | C | D1 | D2 | E | F | G1 | G2;
        case '9': return A1 | A2 | B | C | D1 | D2 | F | G1 | G2;
        case 'A': return A1 | A2 | B | C | E | F | G1 | G2;
        case 'B': return A1 | A2 | B | C | D1 | D2 | I | L | G2;
        case 'C': return A1 | A2 | F | E | D1 | D2;
        case 'D': return A1 | A2 | B | C | D1 | D2 | I | L;
        case 'E': return A1 | A2 | F | E | D1 | D2 | G1;
        case 'F': return A1 | A2 | F | E | G1;
        case 'G': return A1 | A2 | F | E | D1 | D2 | C | G2;
        case 'H': return F | E | B | C | G1 | G2;
        case 'I': return A1 | A2 | I | L | D1 | D2;
        case 'J': return B | C | D1 | D2 | E;
        case 'K': return F | E | G1 | J | K;
        case 'L': return F | E | D1 | D2;
        case 'M': return F | E | B | C | H | J;
        case 'N': return F | E | B | C | H | K;
        case 'O': return A1 | A2 | B | C | D1 | D2 | E | F;
        case 'P': return A1 | A2 | B | F | E | G1 | G2;
        case 'Q': return A1 | A2 | B | C | D1 | D2 | E | F | K;
        case 'R': return A1 | A2 | B | F | E | G1 | G2 | K;
        case 'S': return A1 | A2 | F | G1 | G2 | C | D1 | D2;
        case 'T': return A1 | A2 | I | L;
        case 'U': return F | E | D1 | D2 | C | B;
        case 'V': return F | E | M | J;
        case 'W': return F | E | B | C | M | K;
        case 'X': return H | J | M | K;
        case 'Y': return H | J | L;
        case 'Z': return A1 | A2 | J | M | D1 | D2;
        case '-': return G1 | G2;
        case '+': return G1 | G2 | I | L;
        case '/': return J | M;
        case '%': return F | A1 | I | G1 | J | M | G2 | L | C | D2;
        case '_': return D1 | D2;
        case '=': return G1 | G2 | D1 | D2;
        case '(': return J | K;
        case ')': return H | M;
        case '*': return H | I | J | K | L | M | G1 | G2;
        default:  return 0;
    }
}
} // namespace seg16

// ---------------------------------------------------------------------------
class Panel
{
public:
    static constexpr int kW = 900, kH = 314;

    // parameter indices (match src/TriPhaseChorus.cpp)
    enum { pOutput = 0, pMix, pDepth, pRate, pVibrato, pDelay, pWidth, pDrive, pHiss, pCompander, pEnsemble };

    explicit Panel(ParamHost* host) : host_(host)
    {
        small_.load(assets::small);
        medium_.load(assets::medium);
        brand_.load(assets::brand);
        logo_.load(assets::logo);
        bg_.resize(kW, kH);
        out_.resize(kW, kH);
        drawBackground(bg_);
        for (int i = 0; i < 32; ++i) last_[i] = -1.0f;
    }

    // Re-render if anything changed. Returns true when the image is new.
    bool update()
    {
        bool changed = dirty_;
        const int n = std::min(host_->numParams(), 32);
        for (int i = 0; i < n; ++i)
        {
            const float v = host_->getNorm(i);
            if (v != last_[i]) { last_[i] = v; changed = true; }
        }
        if (!changed) return false;
        dirty_ = false;
        out_.copyFrom(bg_);
        drawDynamic(out_);
        return true;
    }
    const Canvas& image() const { return out_; }

    // --- mouse (logical coordinates, origin top-left) ---------------------------
    void mouseDown(float x, float y, bool doubleClick, bool fine)
    {
        dragParam_ = -1;
        lastY_ = y;
        fine_ = fine;
        const int pb = paramButtonAt(x, y);
        if (pb >= 0)
        {
            select(pb);
            if (doubleClick) { setToDefault(pb); return; }
            startDrag(pb, 200.0f);
            return;
        }
        if (inDial(x, y))
        {
            if (doubleClick) { setToDefault(selected_); return; }
            startDrag(selected_, 260.0f);
            return;
        }
        const int f = faderAt(x, y);
        if (f >= 0)
        {
            select(f);
            if (doubleClick) { setToDefault(f); return; }
            startDrag(f, kFaderLen);
            return;
        }
        const int a = arrowAt(x, y);
        if (a == 0) { selectStep(-1); return; }
        if (a == 2) { selectStep(+1); return; }
        if (a == 1) { stepSelected(y < kArrowY + kArrowH * 0.5f ? +1 : -1); return; }
        if (hit(x, y, kEnsX, kTallY, kTallW, kTallH)) { select(pEnsemble); toggle(pEnsemble); return; }
        if (hit(x, y, kNrX, kTallY, kTallW, kTallH)) { select(pCompander); toggle(pCompander); return; }
        const int prog = programAt(x, y);
        if (prog >= 0 && prog < host_->numPrograms()) { host_->loadProgram(prog); program_ = prog; programShown_ = true; dirty_ = true; }
    }
    void mouseDrag(float /*x*/, float y, bool fine)
    {
        if (dragParam_ < 0) return;
        const float dy = lastY_ - y;
        lastY_ = y;
        float v = dragValue_ + dy / dragRange_ * (fine ? 0.2f : 1.0f);
        v = std::max(0.0f, std::min(1.0f, v));
        dragValue_ = v;
        host_->performEdit(dragParam_, quantise(dragParam_, v));
        dirty_ = true;
    }
    void mouseUp()
    {
        if (dragParam_ >= 0) host_->endEdit(dragParam_);
        dragParam_ = -1;
    }
    void wheel(float x, float y, float dy)
    {
        int target = paramButtonAt(x, y);
        if (target < 0) target = faderAt(x, y);
        if (target < 0 && inDial(x, y)) target = selected_;
        if (target < 0) return;
        select(target);
        const int steps = host_->paramSteps(target);
        const float inc = steps > 0 ? (dy > 0 ? 1.0f : -1.0f) / (float)steps : dy * 0.004f;
        nudge(target, inc);
    }

private:
    // ---- layout (logical points) -------------------------------------------------
    static constexpr float kCheek = 26.0f;
    static constexpr float kRule1 = 30.0f, kRule2 = 170.0f, kRule3 = 270.0f;
    // arrows + dial
    static constexpr float kArrowY = 40.0f, kArrowH = 22.0f, kArrowW = 26.0f;
    static constexpr float kDialX = 262.0f, kDialY = 118.0f, kDialR = 34.0f;
    // display
    static constexpr float kDispX = 352.0f, kDispY = 38.0f, kDispW = 252.0f, kDispH = 120.0f;
    // parameter buttons
    static constexpr float kPbX = 634.0f, kPbW = 46.0f, kPbH = 26.0f, kPbDX = 58.0f;
    static constexpr float kPbRow1 = 62.0f, kPbRow2 = 122.0f;
    // faders
    static constexpr float kFaderY = 86.0f, kFaderLen = 62.0f;
    static constexpr float kFader1X = 98.0f, kFader2X = 150.0f;
    // tall buttons
    static constexpr float kTallY = 196.0f, kTallW = 24.0f, kTallH = 44.0f;
    static constexpr float kEnsX = 56.0f, kNrX = 128.0f;
    static constexpr float kProgX = 222.0f, kProgDX = 31.5f;

    static bool hit(float x, float y, float rx, float ry, float rw, float rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }
    int paramButtonParam(int slot) const { static const int map[8] = {pDepth, pRate, pVibrato, pDelay, pMix, pWidth, pDrive, pHiss}; return map[slot]; }
    void paramButtonRect(int slot, float& x, float& y) const { x = kPbX + (float)(slot % 4) * kPbDX; y = slot < 4 ? kPbRow1 : kPbRow2; }
    int paramButtonAt(float x, float y) const
    {
        for (int s = 0; s < 8; ++s)
        {
            float bx, by; paramButtonRect(s, bx, by);
            if (hit(x, y, bx - 4, by - 14, kPbW + 8, kPbH + 18)) return paramButtonParam(s);   // label counts too
        }
        return -1;
    }
    bool inDial(float x, float y) const { return std::hypot(x - kDialX, y - kDialY) <= kDialR + 6; }
    int faderAt(float x, float y) const
    {
        if (y < kFaderY - 10 || y > kFaderY + kFaderLen + 10) return -1;
        if (std::fabs(x - kFader1X) < 16) return pMix;
        if (std::fabs(x - kFader2X) < 16) return pOutput;
        return -1;
    }
    int arrowAt(float x, float y) const
    {
        if (y < kArrowY || y > kArrowY + kArrowH) return -1;
        for (int i = 0; i < 3; ++i)
        {
            const float cx = kDialX + (float)(i - 1) * 34.0f;
            if (std::fabs(x - cx) < kArrowW * 0.5f) return i;
        }
        return -1;
    }
    int programAt(float x, float y) const
    {
        if (y < kTallY || y > kTallY + kTallH) return -1;
        for (int i = 0; i < 8; ++i)
            if (hit(x, y, kProgX + (float)i * kProgDX, kTallY, kTallW, kTallH)) return i;
        return -1;
    }

    // ---- editing --------------------------------------------------------------------
    float quantise(int p, float v) const
    {
        const int steps = host_->paramSteps(p);
        return steps > 0 ? std::round(v * (float)steps) / (float)steps : v;
    }
    void select(int p) { if (selected_ != p) { selected_ = p; dirty_ = true; } programShown_ = false; }
    void startDrag(int p, float range)
    {
        dragParam_ = p;
        dragRange_ = range;
        dragValue_ = host_->getNorm(p);
        host_->beginEdit(p);
    }
    void setToDefault(int p)
    {
        host_->beginEdit(p); host_->performEdit(p, host_->defaultNorm(p)); host_->endEdit(p);
        dirty_ = true;
    }
    void toggle(int p)
    {
        host_->beginEdit(p); host_->performEdit(p, host_->getNorm(p) >= 0.5f ? 0.0f : 1.0f); host_->endEdit(p);
        dirty_ = true;
    }
    void nudge(int p, float inc)
    {
        const float v = std::max(0.0f, std::min(1.0f, quantise(p, host_->getNorm(p) + inc)));
        host_->beginEdit(p); host_->performEdit(p, v); host_->endEdit(p);
        dirty_ = true;
    }
    void selectStep(int dir)
    {
        static const int order[] = {pDepth, pRate, pVibrato, pDelay, pMix, pWidth, pDrive, pHiss, pOutput, pEnsemble, pCompander};
        const int n = (int)(sizeof(order) / sizeof(order[0]));
        int at = 0;
        for (int i = 0; i < n; ++i) if (order[i] == selected_) at = i;
        select(order[(at + dir + n) % n]);
    }
    void stepSelected(int dir)
    {
        const int steps = host_->paramSteps(selected_);
        nudge(selected_, steps > 0 ? (float)dir / (float)steps : (float)dir * 0.01f);
    }

    // ---- drawing helpers --------------------------------------------------------------
    Color cWhite() const { return Color::hex(0xE9E9E6); }
    Color cRule() const { return Color::hex(0xA0A0A0); }
    Color cLedOn() const { return Color::hex(0xFF3A22); }
    Color cLedOff() const { return Color::hex(0x3A0E0A); }

    void headerBar(Canvas& c, float x, float y, float w, const char* label)
    {
        c.fillRect(x, y, w, 10, Color::hex(0xDADAD6));
        c.text(small_, label, x + w * 0.5f, y + 8.2f, Color::hex(0x101010), Canvas::kCenter, 0.6f);
    }
    void legend(Canvas& c, const char* s, float x, float y, Canvas::Align a = Canvas::kCenter)
    {
        c.text(small_, s, x, y, cWhite(), a, 0.5f);
    }
    void squareButton(Canvas& c, float x, float y, float w, float h)
    {
        c.fillRoundRect(x, y, w, h, 1.5f, Color::hex(0x000000));
        c.fillRoundRect(x + 0.6f, y + 0.6f, w - 1.2f, h - 1.2f, 1.2f, Color::hex(0x2E2E30));
        c.gradientRect(x + 1.5f, y + 1.5f, w - 3.0f, h - 3.0f, Color::hex(0x3E3E41), Color::hex(0x1C1C1E));
        c.fillRect(x + 1.5f, y + 1.5f, w - 3.0f, 0.8f, Color::hex(0x6A6A6E, 0.8f));
    }
    void led(Canvas& c, float x, float y, float w, float h, bool on)
    {
        if (on)
        {
            c.fillRoundRect(x - 2, y - 2, w + 4, h + 4, 3, cLedOn().alpha(0.18f));
            c.fillRoundRect(x, y, w, h, 1, cLedOn());
            c.fillRect(x + 1, y + 0.8f, w - 2, 1.0f, Color::hex(0xFFC0A0, 0.7f));
        }
        else c.fillRoundRect(x, y, w, h, 1, cLedOff());
    }
    void tallButton(Canvas& c, float x, float y, bool on)
    {
        squareButton(c, x, y, kTallW, kTallH);
        led(c, x + kTallW * 0.5f - 4.5f, y + 6, 9, 5, on);
    }

    // 16-segment text. x, y = top-left of the first cell.
    void segText(Canvas& c, const std::string& s, float x, float y, float cw, float ch, float gap, int cells, bool dimUnlit = true)
    {
        // build cells with decimal points attached to the previous character
        std::vector<std::pair<uint32_t, bool>> cell;
        for (char raw : s)
        {
            const char k = (char)std::toupper((unsigned char)raw);
            if (k == '.' && !cell.empty()) { cell.back().second = true; continue; }
            cell.push_back({seg16::glyph(k), false});
        }
        const float slant = 0.12f;
        const float lw = cw * 0.15f;
        for (int i = 0; i < cells; ++i)
        {
            const float ox = x + (float)i * (cw + gap);
            const uint32_t on = i < (int)cell.size() ? cell[(size_t)i].first : 0u;
            const bool dp = i < (int)cell.size() && cell[(size_t)i].second;
            auto P = [&](float u, float v, float& px, float& py) { px = ox + u * cw + (1.0f - v) * slant * ch; py = y + v * ch; };
            struct S { uint32_t bit; float u0, v0, u1, v1; };
            static const S segs[] = {
                {seg16::A1, 0, 0, .5f, 0}, {seg16::A2, .5f, 0, 1, 0}, {seg16::B, 1, 0, 1, .5f}, {seg16::C, 1, .5f, 1, 1},
                {seg16::D2, 1, 1, .5f, 1}, {seg16::D1, .5f, 1, 0, 1}, {seg16::E, 0, 1, 0, .5f}, {seg16::F, 0, .5f, 0, 0},
                {seg16::G1, 0, .5f, .5f, .5f}, {seg16::G2, .5f, .5f, 1, .5f}, {seg16::H, 0, 0, .5f, .5f}, {seg16::I, .5f, 0, .5f, .5f},
                {seg16::J, 1, 0, .5f, .5f}, {seg16::K, .5f, .5f, 1, 1}, {seg16::L, .5f, .5f, .5f, 1}, {seg16::M, .5f, .5f, 0, 1}};
            for (int pass = 0; pass < 3; ++pass)   // 0 unlit, 1 glow, 2 lit
                for (const S& sg : segs)
                {
                    const bool lit = (on & sg.bit) != 0;
                    if ((pass == 0) == lit) continue;
                    if (pass == 0 && !dimUnlit) continue;
                    float x0, y0, x1, y1;
                    P(sg.u0, sg.v0, x0, y0); P(sg.u1, sg.v1, x1, y1);
                    // shorten each segment so neighbours do not touch
                    const float dx = x1 - x0, dy = y1 - y0, len = std::hypot(dx, dy);
                    const float sh = std::min(len * 0.2f, lw * 0.9f) / std::max(len, 1e-3f);
                    x0 += dx * sh; y0 += dy * sh; x1 -= dx * sh; y1 -= dy * sh;
                    if (pass == 0) c.line(x0, y0, x1, y1, lw, Color::hex(0x1F0605));
                    else if (pass == 1) c.line(x0, y0, x1, y1, lw * 2.6f, cLedOn().alpha(0.13f));
                    else { c.line(x0, y0, x1, y1, lw, cLedOn()); c.line(x0, y0, x1, y1, lw * 0.35f, Color::hex(0xFF9A80, 0.55f)); }
                }
            float dpx, dpy; P(1.0f, 1.0f, dpx, dpy);
            if (dp) { c.fillCircle(dpx + lw * 1.2f, dpy - lw * 0.4f, lw * 1.4f, cLedOn().alpha(0.15f)); c.fillCircle(dpx + lw * 1.2f, dpy - lw * 0.4f, lw * 0.62f, cLedOn()); }
            else if (dimUnlit) c.fillCircle(dpx + lw * 1.2f, dpy - lw * 0.4f, lw * 0.62f, Color::hex(0x1F0605));
        }
    }

    std::string valueWithUnit(int p)
    {
        std::string v = host_->valueText(p, host_->getNorm(p));
        const std::string u = host_->paramUnit(p);
        if (!u.empty()) v += (u == "%" ? "%" : " " + u);
        return v;
    }
    static std::string upper(std::string s) { for (char& ch : s) ch = (char)std::toupper((unsigned char)ch); return s; }

    // ---- static layer -----------------------------------------------------------------
    void drawBackground(Canvas& c)
    {
        c.gradientRect(0, 0, kW, kH, Color::hex(0x161617), Color::hex(0x0A0A0B));
        // end cheeks
        c.speckle(0, 0, kCheek, kH, Color::hex(0x6E6E6C), 0x1234u);
        c.speckle(kW - kCheek, 0, kCheek, kH, Color::hex(0x6E6E6C), 0x9876u);
        c.fillRect(kCheek - 1.2f, 0, 1.2f, kH, Color::hex(0x000000, 0.8f));
        c.fillRect(kW - kCheek, 0, 1.2f, kH, Color::hex(0x000000, 0.8f));
        c.fillRect(kCheek, 0, kW - 2 * kCheek, 1.0f, Color::hex(0x3A3A3C));   // top edge highlight
        // rules
        for (float yy : {kRule1, kRule2, kRule3}) c.fillRect(kCheek + 10, yy, kW - 2 * kCheek - 20, 0.8f, cRule());
        // small triangles along the top edge (above the button columns, as on the SX-240)
        for (int s = 0; s < 4; ++s)
        {
            const float tx = kPbX + (float)s * kPbDX + kPbW * 0.5f;
            const float tri[6] = {tx - 2.4f, 18.5f, tx + 2.4f, 18.5f, tx, 14.0f};
            c.fillConvex(tri, 3, cWhite());
        }
        for (float tx : {kDialX - 34.0f, kDialX, kDialX + 34.0f, kFader1X, kFader2X})
        {
            const float tri[6] = {tx - 2.4f, 18.5f, tx + 2.4f, 18.5f, tx, 14.0f};
            c.fillConvex(tri, 3, cWhite());
        }

        // brand
        c.mask(brand_, 44.0f, 40.0f, cWhite());

        // faders (left, like the SX-240's two vertical sliders)
        for (int f = 0; f < 2; ++f)
        {
            const float fx = f == 0 ? kFader1X : kFader2X;
            c.fillRect(fx - 26, kFaderY + kFaderLen * 0.5f, 52, 0.8f, cRule().alpha(0.7f));   // centre line through both
            c.fillRoundRect(fx - 2.2f, kFaderY - 4, 4.4f, kFaderLen + 8, 2.2f, Color::hex(0x000000));
            c.strokeRoundRect(fx - 2.2f, kFaderY - 4, 4.4f, kFaderLen + 8, 2.2f, 0.6f, Color::hex(0x5A5A5C));
            for (int t = 0; t <= 10; ++t)
            {
                const float ty = kFaderY + kFaderLen * (float)t / 10.0f;
                const float tw = (t % 5 == 0) ? 7.0f : 4.0f;
                c.fillRect(fx - 9 - tw, ty - 0.35f, tw, 0.7f, cWhite().alpha(0.75f));
            }
            legend(c, f == 0 ? "MIX" : "OUTPUT", fx, kFaderY + kFaderLen + 20);
        }

        // arrow buttons + dial
        for (int i = 0; i < 3; ++i)
        {
            const float cx = kDialX + (float)(i - 1) * 34.0f;
            squareButton(c, cx - kArrowW * 0.5f, kArrowY, kArrowW, kArrowH);
            c.strokeRoundRect(cx - kArrowW * 0.5f + 4, kArrowY + 3.5f, kArrowW - 8, kArrowH - 7, 1, 0.7f, cWhite().alpha(0.85f));
            const float my = kArrowY + kArrowH * 0.5f;
            if (i == 0) { const float t[6] = {cx + 3.5f, my - 4.5f, cx + 3.5f, my + 4.5f, cx - 4.0f, my}; c.fillConvex(t, 3, cWhite()); }
            if (i == 2) { const float t[6] = {cx - 3.5f, my - 4.5f, cx - 3.5f, my + 4.5f, cx + 4.0f, my}; c.fillConvex(t, 3, cWhite()); }
            if (i == 1)
            {
                const float u[6] = {cx - 4, my - 1.5f, cx + 4, my - 1.5f, cx, my - 6.5f};
                const float d[6] = {cx - 4, my + 1.5f, cx + 4, my + 1.5f, cx, my + 6.5f};
                c.fillConvex(u, 3, cWhite()); c.fillConvex(d, 3, cWhite());
            }
        }
        // crosshair through the dial
        c.fillRect(kDialX - 0.4f, kArrowY + kArrowH + 4, 0.8f, (kDialY + kDialR + 6) - (kArrowY + kArrowH + 4), cRule().alpha(0.85f));
        c.fillRect(kDialX - kDialR - 18, kDialY - 0.4f, 2 * kDialR + 36, 0.8f, cRule().alpha(0.85f));
        c.fillCircle(kDialX, kDialY, kDialR + 3, Color::hex(0x0B0B0C));
        c.fillCircle(kDialX, kDialY, kDialR - 1, Color::hex(0x141415));
        c.ring(kDialX, kDialY, kDialR, 2.0f, cWhite());
        c.ring(kDialX, kDialY, kDialR - 9, 0.6f, cWhite().alpha(0.25f));
        legend(c, "DATA ENTRY", kDialX, kRule2 - 4, Canvas::kCenter);

        // display window
        headerBar(c, kDispX, kDispY, kDispW, "IDENTIFIER");
        c.fillRect(kDispX, kDispY + 11, kDispW, kDispH - 11, Color::hex(0x000000));
        c.fillRect(kDispX + 3, kDispY + 14, kDispW - 6, kDispH - 17, Color::hex(0x120403));
        c.strokeRoundRect(kDispX + 3, kDispY + 14, kDispW - 6, kDispH - 17, 1.0f, 0.6f, Color::hex(0x2A2A2A));

        // parameter matrix
        headerBar(c, kPbX - 6, 38, 4 * kPbDX - kPbDX + kPbW + 12, "MODULATION");
        headerBar(c, kPbX - 6, 98, 4 * kPbDX - kPbDX + kPbW + 12, "CHARACTER");
        for (int s = 0; s < 8; ++s)
        {
            float bx, by; paramButtonRect(s, bx, by);
            legend(c, upper(host_->paramName(paramButtonParam(s))).c_str(), bx + kPbW * 0.5f, by - 3.5f);
            squareButton(c, bx, by, kPbW, kPbH);
        }

        // second row: ensemble / compander / program memory / logo
        headerBar(c, kEnsX + kTallW * 0.5f - 31, 180, 62, "ENSEMBLE");
        headerBar(c, kNrX + kTallW * 0.5f - 33, 180, 66, "COMPANDER");
        legend(c, "ON/OFF", kEnsX + kTallW * 0.5f, kTallY + kTallH + 12);
        legend(c, "ON/OFF", kNrX + kTallW * 0.5f, kTallY + kTallH + 12);
        headerBar(c, kProgX - 4, 180, 7 * kProgDX + kTallW + 8, "PROGRAM MEMORY");
        for (int i = 0; i < 8; ++i)
        {
            char num[4]; std::snprintf(num, sizeof(num), "%d", i + 1);
            legend(c, num, kProgX + (float)i * kProgDX + kTallW * 0.5f, kTallY + kTallH + 12);
        }

        // logo with the stacked caption to its left
        const float logoW = (float)logo_.w / kScale, logoH = (float)logo_.h / kScale;
        const float logoX = kW - kCheek - 18 - logoW, logoY = 200;
        c.mask(logo_, logoX, logoY, cWhite(), true);
        legend(c, "TRIPLE-PHASE", logoX - 14, logoY + 9, Canvas::kRight);
        legend(c, "BUCKET BRIGADE", logoX - 14, logoY + 20, Canvas::kRight);
        legend(c, "ENSEMBLE", logoX - 14, logoY + 31, Canvas::kRight);
        c.text(small_, "C H O R U S", logoX + logoW, logoY + logoH + 14, cWhite().alpha(0.85f), Canvas::kRight, 1.2f);

        // bottom strip: the program chart (the SX-240 prints its parameter chart here)
        const int np = std::min(8, host_->numPrograms());
        const float colW = (kW - 2 * kCheek - 40) / 4.0f;
        for (int i = 0; i < np; ++i)
        {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%d  %s", i + 1, upper(host_->programName(i)).c_str());
            const float tx = kCheek + 20 + (float)(i % 4) * colW, ty = kRule3 + 16 + (float)(i / 4) * 13;
            c.text(small_, buf, tx, ty, cWhite().alpha(0.75f), Canvas::kLeft, 0.4f);
        }
    }

    // ---- dynamic layer --------------------------------------------------------------
    void drawDynamic(Canvas& c)
    {
        // faders
        for (int f = 0; f < 2; ++f)
        {
            const int p = f == 0 ? pMix : pOutput;
            const float fx = f == 0 ? kFader1X : kFader2X;
            const float cy = kFaderY + kFaderLen * (1.0f - host_->getNorm(p));
            c.fillRoundRect(fx - 11, cy - 5.5f, 22, 11, 1.5f, Color::hex(0x000000, 0.6f));
            c.fillRoundRect(fx - 10, cy - 5, 20, 10, 1.5f, Color::hex(0x2A2A2C));
            c.gradientRect(fx - 9, cy - 4, 18, 8, Color::hex(0x47474A), Color::hex(0x1A1A1C));
            c.fillRect(fx - 9, cy - 0.5f, 18, 1.0f, cWhite());
            if (selected_ == p) c.strokeRoundRect(fx - 11.5f, cy - 6.5f, 23, 13, 2, 0.6f, cLedOn().alpha(0.8f));
        }

        // dial marker for the selected parameter
        {
            const float v = host_->getNorm(selected_);
            const float a0 = -2.35f, a1 = 2.35f;
            const float ang = a0 + (a1 - a0) * v;
            c.arc(kDialX, kDialY, kDialR - 9, 2.2f, a0, ang, cLedOn().alpha(0.85f));
            const float mx = kDialX + std::sin(ang) * (kDialR - 9), my = kDialY - std::cos(ang) * (kDialR - 9);
            c.fillCircle(mx, my, 4.0f, cLedOn().alpha(0.2f));
            c.fillCircle(mx, my, 2.2f, Color::hex(0xFFD0C0));
        }

        // display: parameter name, value, program
        {
            const float x = kDispX + 14, w = kDispW - 28;
            std::string name = upper(programShown_ ? std::string("PROGRAM ") + std::to_string(program_ + 1) : std::string(host_->paramName(selected_)));
            const int cells1 = 12;
            const float cw1 = 13.0f, gap1 = (w - cells1 * cw1) / (float)(cells1 - 1);
            segText(c, name, x, kDispY + 24, cw1, 22, gap1, cells1);
            std::string val = upper(programShown_ ? host_->programName(program_) : valueWithUnit(selected_));
            const int cells2 = 9;
            const float cw2 = 18.0f, gap2 = (w - cells2 * cw2) / (float)(cells2 - 1);
            if (programShown_) segText(c, val, x, kDispY + 60, cw1, 22, gap1, cells1);
            else segText(c, val, x, kDispY + 58, cw2, 32, gap2, cells2);
            char buf[64];
            std::snprintf(buf, sizeof(buf), "P%d  %s", program_ + 1, upper(host_->programName(program_)).c_str());
            c.text(small_, buf, kDispX + 14, kDispY + kDispH - 7, cLedOn().alpha(0.9f), Canvas::kLeft, 0.5f);
        }

        // parameter buttons: LED (selected) + value
        for (int s = 0; s < 8; ++s)
        {
            float bx, by; paramButtonRect(s, bx, by);
            const int p = paramButtonParam(s);
            led(c, bx + 4, by + 4, 7, 4, selected_ == p);
            std::string v = host_->valueText(p, host_->getNorm(p));
            c.text(small_, v.c_str(), bx + kPbW - 4, by + kPbH - 6, cWhite().alpha(0.9f), Canvas::kRight, 0.3f);
        }

        // tall buttons
        tallButton(c, kEnsX, kTallY, host_->getNorm(pEnsemble) >= 0.5f);
        tallButton(c, kNrX, kTallY, host_->getNorm(pCompander) >= 0.5f);
        for (int i = 0; i < 8; ++i) tallButton(c, kProgX + (float)i * kProgDX, kTallY, i == program_);
    }

    ParamHost* host_;
    FontData small_, medium_;
    MaskData brand_, logo_;
    Canvas bg_, out_;
    float last_[32];
    bool dirty_ = true;
    int selected_ = pDepth;
    int program_ = 0;
    bool programShown_ = false;
    int dragParam_ = -1;
    float dragRange_ = 200.0f, dragValue_ = 0.0f, lastY_ = 0.0f;
    bool fine_ = false;
};

} // namespace tpui
