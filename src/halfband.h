// halfband.h - 2x up/down sampling with polyphase IIR half-band filters.
//
// SPDX-License-Identifier: MIT
//
// Structure (Valenzuela & Constantinides, "Digital signal processing schemes
// for efficient interpolation and decimation", IEE Proc. 1983):
//   H(z) = 0.5 * ( A0(z^2) + z^-1 A1(z^2) )
// where A0 and A1 are cascades of first-order all-pass sections
//   (a + z^-1) / (1 + a z^-1)  running at the LOW rate.
// The 7 coefficients below come from the closed-form elliptic design for
// ~96 dB stop-band attenuation (computed offline, see the project README).
// Response at 2 x 44.1 kHz: flat (< 0.0001 dB) to 20 kHz, -59 dB at 24.1 kHz,
// better than -90 dB above ~25.5 kHz. Group delay ~1.7 samples at 44.1 kHz
// for each direction (low latency, phase is nonlinear only near 20 kHz).

#ifndef TRIPHASE_HALFBAND_H
#define TRIPHASE_HALFBAND_H

namespace triphase {

struct HalfbandCoefs
{
    static constexpr int kNum = 7;
    static constexpr float c[kNum] = {
        0.041068476916f, 0.152519591124f, 0.306279525154f, 0.472990452999f,
        0.633477220167f, 0.782144236874f, 0.925449028103f };
};

// A chain of first-order all-pass sections at the low rate.
template <int N>
struct AllpassChain
{
    float a[N] = {};
    float x1[N] = {}, y1[N] = {};
    void reset() { for (int i = 0; i < N; ++i) x1[i] = y1[i] = 0.0f; }
    inline float process(float x)
    {
        for (int i = 0; i < N; ++i)
        {
            const float y = a[i] * (x - y1[i]) + x1[i];
            x1[i] = x; y1[i] = y; x = y;
        }
        return x;
    }
};

// Path 0 gets coefficients 0, 2, 4, 6; path 1 gets 1, 3, 5.
class Upsampler2x
{
public:
    Upsampler2x()
    {
        for (int i = 0; i < 4; ++i) p0_.a[i] = HalfbandCoefs::c[2 * i];
        for (int i = 0; i < 3; ++i) p1_.a[i] = HalfbandCoefs::c[2 * i + 1];
    }
    void reset() { p0_.reset(); p1_.reset(); }
    // One input sample -> two output samples (out0 first in time).
    inline void process(float x, float& out0, float& out1)
    {
        out0 = p0_.process(x);
        out1 = p1_.process(x);
    }
private:
    AllpassChain<4> p0_;
    AllpassChain<3> p1_;
};

class Downsampler2x
{
public:
    Downsampler2x()
    {
        for (int i = 0; i < 4; ++i) p0_.a[i] = HalfbandCoefs::c[2 * i];
        for (int i = 0; i < 3; ++i) p1_.a[i] = HalfbandCoefs::c[2 * i + 1];
    }
    void reset() { p0_.reset(); p1_.reset(); }
    // Two input samples (in0 first in time) -> one output sample.
    inline float process(float in0, float in1)
    {
        // Output at the time of in1:  y = 0.5 (A0(z^2) x + z^-1 A1(z^2) x)
        // -> the current sample (in1) goes through A0, the one before it (in0) through A1.
        return 0.5f * (p0_.process(in1) + p1_.process(in0));
    }
private:
    AllpassChain<4> p0_;
    AllpassChain<3> p1_;
};

} // namespace triphase

#endif // TRIPHASE_HALFBAND_H
