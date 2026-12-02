// ui_canvas.h - tiny anti-aliased software renderer for the editor.
//
// SPDX-License-Identifier: MIT
//
// The editor draws itself into an RGBX pixel buffer, which the platform layer
// only has to blit (desktop/ui_mac.h). That keeps the look identical everywhere,
// needs no graphics libraries, and lets the UI be rendered to PNG and checked
// on any OS (desktop/ui_test.cpp).
//
// Coordinates are logical points; the buffer has kScale (2) pixels per point,
// so the panel is sharp on Retina screens and downsampled smoothly elsewhere.
// Shapes are drawn from signed distance functions, so edges are anti-aliased.

#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include "ui_assets.h"

namespace tpui {

constexpr int kScale = 2;

struct Color
{
    float r, g, b, a;
    static Color hex(uint32_t rgb, float a = 1.0f)
    {
        return Color{((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f, a};
    }
    Color alpha(float k) const { return Color{r, g, b, a * k}; }
    Color mix(const Color& o, float t) const { return Color{r + (o.r - r) * t, g + (o.g - g) * t, b + (o.b - b) * t, a + (o.a - a) * t}; }
};

// A decoded font (glyph bitmaps expanded from the RLE assets once).
struct FontData
{
    const assets::Font* src = nullptr;
    std::vector<std::vector<uint8_t>> bitmaps;   // indexed by glyph slot
    void load(const assets::Font& f)
    {
        src = &f;
        bitmaps.resize((size_t)f.count);
        for (int i = 0; i < f.count; ++i)
        {
            const assets::Glyph& g = f.glyphs[i];
            std::vector<uint8_t>& out = bitmaps[(size_t)i];
            out.assign((size_t)(g.w * g.h), 0);
            const uint8_t* p = f.data + g.offset;
            size_t k = 0;
            while (k < out.size()) { const int n = *p++; const uint8_t v = *p++; for (int j = 0; j < n && k < out.size(); ++j) out[k++] = v; }
        }
    }
    int slot(char c) const
    {
        const int code = (unsigned char)c;
        return (code >= 32 && code < 32 + src->count) ? code - 32 : 0;
    }
};

struct MaskData
{
    int w = 0, h = 0;
    std::vector<uint8_t> px;
    void load(const assets::Mask& m)
    {
        w = m.w; h = m.h;
        px.assign((size_t)(w * h), 0);
        const uint8_t* p = m.data;
        const uint8_t* end = m.data + m.size;
        size_t k = 0;
        while (p < end && k < px.size()) { const int n = *p++; const uint8_t v = *p++; for (int j = 0; j < n && k < px.size(); ++j) px[k++] = v; }
    }
};

class Canvas
{
public:
    void resize(int logicalW, int logicalH)
    {
        lw_ = logicalW; lh_ = logicalH;
        pw_ = logicalW * kScale; ph_ = logicalH * kScale;
        px_.assign((size_t)pw_ * (size_t)ph_ * 4, 255);
    }
    int width() const { return pw_; }
    int height() const { return ph_; }
    int logicalWidth() const { return lw_; }
    int logicalHeight() const { return lh_; }
    uint8_t* data() { return px_.data(); }
    const uint8_t* data() const { return px_.data(); }
    void copyFrom(const Canvas& o) { px_ = o.px_; pw_ = o.pw_; ph_ = o.ph_; lw_ = o.lw_; lh_ = o.lh_; }

    // --- pixel blend (physical coordinates) ---------------------------------
    inline void blend(int x, int y, const Color& c, float cov)
    {
        if ((unsigned)x >= (unsigned)pw_ || (unsigned)y >= (unsigned)ph_) return;
        const float a = c.a * cov;
        if (a <= 0.0f) return;
        uint8_t* p = &px_[((size_t)y * (size_t)pw_ + (size_t)x) * 4];
        p[0] = (uint8_t)std::lround(p[0] + (c.r * 255.0f - p[0]) * a);
        p[1] = (uint8_t)std::lround(p[1] + (c.g * 255.0f - p[1]) * a);
        p[2] = (uint8_t)std::lround(p[2] + (c.b * 255.0f - p[2]) * a);
    }

    void clear(const Color& c) { fillRect(0, 0, (float)lw_, (float)lh_, c); }

    // --- shapes (logical coordinates) ----------------------------------------
    void fillRect(float x, float y, float w, float h, const Color& c)
    {
        const float x0 = x * kScale, y0 = y * kScale, x1 = (x + w) * kScale, y1 = (y + h) * kScale;
        const int ix0 = std::max(0, (int)std::floor(x0)), iy0 = std::max(0, (int)std::floor(y0));
        const int ix1 = std::min(pw_, (int)std::ceil(x1)), iy1 = std::min(ph_, (int)std::ceil(y1));
        for (int py = iy0; py < iy1; ++py)
        {
            const float cy = std::min((float)py + 1.0f, y1) - std::max((float)py, y0);
            for (int px = ix0; px < ix1; ++px)
            {
                const float cx = std::min((float)px + 1.0f, x1) - std::max((float)px, x0);
                blend(px, py, c, std::max(0.0f, cx) * std::max(0.0f, cy));
            }
        }
    }
    void gradientRect(float x, float y, float w, float h, const Color& top, const Color& bottom)
    {
        const int rows = (int)std::ceil(h * kScale);
        for (int i = 0; i < rows; ++i)
        {
            const float t = rows > 1 ? (float)i / (float)(rows - 1) : 0.0f;
            fillRect(x, y + (float)i / kScale, w, std::min(1.0f / kScale, h - (float)i / kScale), top.mix(bottom, t));
        }
    }
    void fillRoundRect(float x, float y, float w, float h, float r, const Color& c)
    {
        sdf(x - 1, y - 1, w + 2, h + 2, c, [&](float px, float py) { return roundRectDist(px, py, x, y, w, h, r); });
    }
    void strokeRoundRect(float x, float y, float w, float h, float r, float lineW, const Color& c)
    {
        sdf(x - lineW, y - lineW, w + 2 * lineW, h + 2 * lineW, c,
            [&](float px, float py) { return std::fabs(roundRectDist(px, py, x, y, w, h, r)) - lineW * 0.5f * kScale; });
    }
    void fillCircle(float cx, float cy, float r, const Color& c)
    {
        sdf(cx - r - 1, cy - r - 1, 2 * r + 2, 2 * r + 2, c, [&](float px, float py)
            { return std::hypot(px - cx * kScale, py - cy * kScale) - r * kScale; });
    }
    void ring(float cx, float cy, float r, float lineW, const Color& c)
    {
        sdf(cx - r - lineW - 1, cy - r - lineW - 1, 2 * (r + lineW) + 2, 2 * (r + lineW) + 2, c, [&](float px, float py)
            { return std::fabs(std::hypot(px - cx * kScale, py - cy * kScale) - r * kScale) - lineW * 0.5f * kScale; });
    }
    // Arc of a ring from angle a0 to a1 (radians, 0 = up, clockwise).
    void arc(float cx, float cy, float r, float lineW, float a0, float a1, const Color& c)
    {
        const float pi = 3.14159265f;
        sdf(cx - r - lineW - 1, cy - r - lineW - 1, 2 * (r + lineW) + 2, 2 * (r + lineW) + 2, c, [&](float px, float py)
        {
            const float dx = px - cx * kScale, dy = py - cy * kScale;
            float ang = std::atan2(dx, -dy);   // 0 up, clockwise positive
            if (ang < a0 - 1e-4f) ang += 2 * pi;
            const float dRing = std::fabs(std::hypot(dx, dy) - r * kScale) - lineW * 0.5f * kScale;
            if (ang >= a0 && ang <= a1) return dRing;
            // distance to the nearest end cap
            auto endDist = [&](float a)
            {
                const float ex = cx * kScale + std::sin(a) * r * kScale, ey = cy * kScale - std::cos(a) * r * kScale;
                return std::hypot(px - ex, py - ey) - lineW * 0.5f * kScale;
            };
            return std::min(endDist(a0), endDist(a1));
        });
    }
    void line(float x0, float y0, float x1, float y1, float width, const Color& c)
    {
        const float pad = width + 1;
        sdf(std::min(x0, x1) - pad, std::min(y0, y1) - pad, std::fabs(x1 - x0) + 2 * pad, std::fabs(y1 - y0) + 2 * pad, c,
            [&](float px, float py) { return segDist(px, py, x0 * kScale, y0 * kScale, x1 * kScale, y1 * kScale) - width * 0.5f * kScale; });
    }
    // Convex polygon, points in clockwise or counter-clockwise order.
    void fillConvex(const float* pts, int n, const Color& c)
    {
        float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
        float area = 0;
        for (int i = 0; i < n; ++i)
        {
            minx = std::min(minx, pts[2 * i]); maxx = std::max(maxx, pts[2 * i]);
            miny = std::min(miny, pts[2 * i + 1]); maxy = std::max(maxy, pts[2 * i + 1]);
            const int j = (i + 1) % n;
            area += pts[2 * i] * pts[2 * j + 1] - pts[2 * j] * pts[2 * i + 1];
        }
        const float orient = area > 0 ? 1.0f : -1.0f;
        sdf(minx - 1, miny - 1, maxx - minx + 2, maxy - miny + 2, c, [&](float px, float py)
        {
            float d = -1e9f;
            for (int i = 0; i < n; ++i)
            {
                const int j = (i + 1) % n;
                const float ax = pts[2 * i] * kScale, ay = pts[2 * i + 1] * kScale;
                const float bx = pts[2 * j] * kScale, by = pts[2 * j + 1] * kScale;
                const float ex = bx - ax, ey = by - ay;
                const float len = std::hypot(ex, ey);
                if (len < 1e-6f) continue;
                // outward normal for this orientation
                const float nx = orient * ey / len, ny = -orient * ex / len;
                d = std::max(d, (px - ax) * nx + (py - ay) * ny);
            }
            return d;
        });
    }
    // Speckled texture (the SX-240's end cheeks).
    void speckle(float x, float y, float w, float h, const Color& base, uint32_t seed)
    {
        fillRect(x, y, w, h, base);
        const int x0 = (int)(x * kScale), y0 = (int)(y * kScale), x1 = (int)((x + w) * kScale), y1 = (int)((y + h) * kScale);
        for (int py = y0; py < y1; ++py)
            for (int px = x0; px < x1; ++px)
            {
                uint32_t v = (uint32_t)px * 73856093u ^ (uint32_t)py * 19349663u ^ seed;
                v ^= v >> 13; v *= 0x5bd1e995u; v ^= v >> 15;
                const float r = (float)(v & 0xFFFF) / 65535.0f;
                if (r < 0.10f) blend(px, py, Color{0, 0, 0, 1}, 0.55f);
                else if (r > 0.94f) blend(px, py, Color{1, 1, 1, 1}, 0.35f);
                else if (r > 0.80f) blend(px, py, Color{0, 0, 0, 1}, 0.18f);
            }
    }

    // --- text ------------------------------------------------------------------
    enum Align { kLeft, kCenter, kRight };
    static float textWidth(const FontData& f, const char* s, float tracking = 0)
    {
        float w = 0; int n = 0;
        for (const char* p = s; *p; ++p, ++n) w += f.src->glyphs[f.slot(*p)].advance64 / 64.0f;
        return w / kScale + (n > 1 ? tracking * (float)(n - 1) : 0.0f);
    }
    // y is the baseline. Returns the logical width drawn.
    float text(const FontData& f, const char* s, float x, float y, const Color& c, Align align = kLeft, float tracking = 0)
    {
        const float w = textWidth(f, s, tracking);
        float pen = (align == kLeft ? x : align == kCenter ? x - w * 0.5f : x - w) * kScale;
        const int base = (int)std::lround(y * kScale);
        for (const char* p = s; *p; ++p)
        {
            const int i = f.slot(*p);
            const assets::Glyph& g = f.src->glyphs[i];
            const std::vector<uint8_t>& bm = f.bitmaps[(size_t)i];
            const int ox = (int)std::lround(pen) + g.x, oy = base + g.y;
            for (int gy = 0; gy < g.h; ++gy)
                for (int gx = 0; gx < g.w; ++gx)
                {
                    const uint8_t a = bm[(size_t)(gy * g.w + gx)];
                    if (a) blend(ox + gx, oy + gy, c, a / 255.0f);
                }
            pen += g.advance64 / 64.0f + tracking * kScale;
        }
        return w;
    }
    // A pre-rendered mask at its native (2x) size; stripes > 0 cuts SX-240 style
    // horizontal lines through the lower part of the letters.
    void mask(const MaskData& m, float x, float y, const Color& c, bool stripes = false)
    {
        const int ox = (int)std::lround(x * kScale), oy = (int)std::lround(y * kScale);
        for (int my = 0; my < m.h; ++my)
        {
            float k = 1.0f;
            if (stripes)
            {
                const float t = (float)my / (float)m.h;           // 0 top .. 1 bottom
                if (t > 0.42f)
                {
                    const int period = 7;                              // physical px
                    const float gap = 1.0f + (t - 0.42f) / 0.58f * 3.2f;   // gaps grow towards the bottom
                    if ((float)(my % period) < gap) k = 0.0f;
                }
            }
            if (k <= 0.0f) continue;
            for (int mx = 0; mx < m.w; ++mx)
            {
                const uint8_t a = m.px[(size_t)(my * m.w + mx)];
                if (a) blend(ox + mx, oy + my, c, k * a / 255.0f);
            }
        }
    }

private:
    template <typename F>
    void sdf(float x, float y, float w, float h, const Color& c, F dist)
    {
        const int ix0 = std::max(0, (int)std::floor(x * kScale)), iy0 = std::max(0, (int)std::floor(y * kScale));
        const int ix1 = std::min(pw_, (int)std::ceil((x + w) * kScale)), iy1 = std::min(ph_, (int)std::ceil((y + h) * kScale));
        for (int py = iy0; py < iy1; ++py)
            for (int px = ix0; px < ix1; ++px)
            {
                const float d = dist((float)px + 0.5f, (float)py + 0.5f);
                const float cov = 0.5f - d;
                if (cov > 0.0f) blend(px, py, c, cov > 1.0f ? 1.0f : cov);
            }
    }
    static float roundRectDist(float px, float py, float x, float y, float w, float h, float r)
    {
        const float cx = (x + w * 0.5f) * kScale, cy = (y + h * 0.5f) * kScale;
        const float hx = w * 0.5f * kScale - r * kScale, hy = h * 0.5f * kScale - r * kScale;
        const float qx = std::fabs(px - cx) - hx, qy = std::fabs(py - cy) - hy;
        const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
        return std::hypot(ox, oy) + std::min(std::max(qx, qy), 0.0f) - r * kScale;
    }
    static float segDist(float px, float py, float ax, float ay, float bx, float by)
    {
        const float ex = bx - ax, ey = by - ay;
        const float l2 = ex * ex + ey * ey;
        float t = l2 > 0 ? ((px - ax) * ex + (py - ay) * ey) / l2 : 0.0f;
        t = std::max(0.0f, std::min(1.0f, t));
        return std::hypot(px - (ax + t * ex), py - (ay + t * ey));
    }

    int lw_ = 0, lh_ = 0, pw_ = 0, ph_ = 0;
    std::vector<uint8_t> px_;
};

} // namespace tpui
