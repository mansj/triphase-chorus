// sx240_ensemble.h - circuit model of the Kawai SX-240 "Ensemble" board (ST-17).
//
// SPDX-License-Identifier: MIT
//
// Everything below is derived from the ST-17 circuit diagram in the Kawai
// SX-240 service manual (pp. 33-34) and its adjustment notes (p. 45). Values
// that could not be read with certainty from the 100 dpi scan are marked
// ESTIMATE and are exposed as user parameters.
//
//  mono in (UPPER/LOWER mix, I7)
//     |
//  NE571 compressor (I8a), 2:1, average detector, tau = 10k * 3.3uF = 33 ms
//     |
//  input low-pass I16: 47K/220p -> 39K/470p -> 33K/680p -> 33K/22p MFB, 120K
//     |                 (4 poles: 13.6 kHz real, 19.1 kHz Q=1.39 pair, 41.7 kHz real)
//     +---------------------+---------------------+
//  MN3009 (ch-a)         MN3009 (ch-b)         MN3009 (ch-c)      256 stages each
//  clock: 2SA564 pair    clock                 clock              (no MN3101: discrete
//     |                     |                     |                multivibrator, CV-tuned)
//  Sallen-Key HP 49.5 Hz Q 0.62 (I9b) + 47nF coupling (28 Hz) + same 4-pole low-pass (I9a)
//     |                     |                     |
//  NE571 expander (I8b)  expander (I12a)       expander (I12b)
//     |                     |                     |
//     +--------> L = a + b  <---------+           |
//                           +-------> R = b + c <-+       (I1 summers, 82K each)
//
//  Modulation: two rings of three CD4049 inverters (I18), each stage a lossy
//  integrator (10M || C, 3.3M coupling). Slow ring C = 56 nF, fast ring C = 5.6 nF.
//  A ring oscillates with its three outputs 120 degrees apart; the stage gain of
//  10M/3.3M = 3 drives it into the rails, so it runs at ~0.66 Hz / ~6.6 Hz
//  (not the small-signal sqrt(3)/(2 pi R C) = 0.49 / 4.9 Hz) with a rounded
//  trapezoid shape. Each BBD clock gets one slow phase through 4.7K and one fast
//  phase through 39K: 89 % chorus sweep + 11 % vibrato, the classic string-
//  ensemble recipe.

#ifndef TRIPHASE_SX240_ENSEMBLE_H
#define TRIPHASE_SX240_ENSEMBLE_H

#include <cmath>
#include <cstdint>
#include "bbd.h"
#include "halfband.h"

namespace triphase {

// ---------------------------------------------------------------------------
// Circuit constants
// ---------------------------------------------------------------------------
namespace sx240 {
    constexpr int    kStages        = 256;          // MN3009
    // LFO rings (CD4049): tau = 10M * C, stage gain 10M / 3.3M
    constexpr double kRf            = 10.0e6;
    constexpr double kRin           = 3.3e6;
    constexpr double kCSlow         = 56.0e-9;       // "563"
    constexpr double kCFast         = 5.6e-9;        // "562"
    // summing resistors into each clock control line
    constexpr double kRSlowMix      = 4.7e3;
    constexpr double kRFastMix      = 39.0e3;
    // BBD clock: ESTIMATE (see README). Centre frequency and the fractional
    // frequency swing produced by the factory 2.5 Vp-p modulation setting.
    constexpr double kClockCentreHz = 66000.0;       // -> 128 / 66 kHz = 1.94 ms centre delay
    constexpr double kClockSwing    = 0.30;          // +-30 % at the factory depth
    // NE571: rectifier R = 10k (internal), C = 3.3 uF
    constexpr double kCompanderTau  = 10.0e3 * 3.3e-6;
    // Wet path high-pass: Sallen-Key (C1 100n, C2 10n, R1 47K, R2 220K) and 47n into the ladder
    constexpr double kSkHpHz        = 49.5;
    constexpr double kSkHpQ         = 0.622;
    constexpr double kCouplingHpHz  = 28.4;

    // The I16 / I9a ladder low-pass, poles from nodal analysis of the
    // component values (rad/s). DC gain -1.008 (inverting, both stages -> +).
    inline AnalogFilter ladderLowpass()
    {
        AnalogFilter f;
        f.poles.push_back(cd(-85176.9, 0.0));
        f.poles.push_back(cd(-43213.4, 111893.2));
        f.poles.push_back(cd(-43213.4, -111893.2));
        f.poles.push_back(cd(-262069.5, 0.0));
        f.dcGain = 1.0;
        return f;
    }
}

// ---------------------------------------------------------------------------
// Three-phase ring oscillator: three inverting lossy integrators in a loop,
// with the amplifiers clamping at their supply rails (normalised to +-1).
// High-gain limit of the CD4049 stage (validated against a finite-gain
// circuit simulation: same frequency within 0.2 %).
//   state vc = voltage across the feedback capacitor
//   vo = clamp(vc, -1, 1),  vi = vo - vc
//   tau dvc/dt = -( A (v_prev - vi) + vc ),  A = Rf / Rin,  tau = Rf C
// Within one mode the equation is linear, so each step is solved exactly.
// ---------------------------------------------------------------------------
class RingLFO
{
public:
    void prepare(double sampleRate, double tau, double gainA)
    {
        sr_ = sampleRate; tau_ = tau; a_ = (float)gainA; invA1_ = 1.0f / (a_ + 1.0f);
        setSpeed(1.0f);
        reset();
    }
    // speed multiplies the frequency (scales 1/tau)
    void setSpeed(float speed)
    {
        if (speed == speed_ && eLin_ != 0.0f) return;
        speed_ = speed;
        const double dt = speed / sr_;
        eLin_ = (float)std::exp(-dt / tau_);
        eSat_ = (float)std::exp(-(a_ + 1.0) * dt / tau_);
    }
    void reset(float phaseKick = 0.0f)
    {
        // Start on (close to) the limit cycle, so the modulation is there at once.
        vc_[0] = 1.15f; vc_[1] = -0.35f - phaseKick; vc_[2] = -0.80f + phaseKick;
    }
    inline void step()
    {
        for (int i = 0; i < 3; ++i)
        {
            const float vp = clampf(vc_[i == 0 ? 2 : i - 1]);
            const float v  = vc_[i];
            float bk, e;   // bk = b / k: the mode's steady state is -bk
            if (v <= 1.0f && v >= -1.0f) { bk = a_ * vp; e = eLin_; }
            else { const float vo = v > 0.0f ? 1.0f : -1.0f; bk = a_ * (vp - vo) * invA1_; e = eSat_; }
            vc_[i] = (v + bk) * e - bk;
        }
    }
    float out(int i) const { return clampf(vc_[i]); }

private:
    static inline float clampf(float v) { return v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v); }
    double sr_ = 44100.0, tau_ = 0.56;
    float a_ = 3.0f, invA1_ = 0.25f, speed_ = 1.0f, eLin_ = 0.0f, eSat_ = 0.0f;
    float vc_[3] = {1.15f, -0.35f, -0.8f};
};

// ---------------------------------------------------------------------------
// NE571 half: average-responding full-wave rectifier with equal attack and
// release (tau = 10k * C_RECT) and a gain cell.
//   expander:   y = x * env(x) / E0
//   compressor: the gain cell sits in the op-amp feedback, so the detector
//               sees the OUTPUT:  y = x * E0 / env(y)   (-> y ~ sqrt(x))
// E0 = average of |x| at the 0 dB point (a 1.0 rms sine -> 0.9003).
// ---------------------------------------------------------------------------
class NE571
{
public:
    static constexpr float kE0 = 0.9003163f;
    void prepare(double sampleRate) { a_ = (float)(1.0 - std::exp(-1.0 / (sx240::kCompanderTau * sampleRate))); reset(); }
    void reset() { env_ = kE0 * 0.05f; }
    inline float compress(float x)
    {
        float e = env_ < kMinEnv ? kMinEnv : env_;
        const float y = x * (kE0 / e);
        env_ += a_ * (std::fabs(y) - env_);
        return y;
    }
    inline float expand(float x)
    {
        env_ += a_ * (std::fabs(x) - env_);
        return x * (env_ * (1.0f / kE0));
    }
private:
    static constexpr float kMinEnv = kE0 * 0.01f;   // compressor gain limited to +40 dB
    float a_ = 0.001f, env_ = 0.05f;
};

// Simple TPT/bilinear filters used on the wet path at host rate.
struct Biquad
{
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void setHighpass(double f0, double q, double fs)
    {
        const double w = std::tan(kPi * f0 / fs);
        const double n = 1.0 / (1.0 + w / q + w * w);
        b0 = (float)n; b1 = (float)(-2.0 * n); b2 = (float)n;
        a1 = (float)(2.0 * (w * w - 1.0) * n); a2 = (float)((1.0 - w / q + w * w) * n);
    }
    void reset() { z1 = z2 = 0; }
    inline float process(float x)
    {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};
struct OnePoleHP
{
    float a = 0, b = 0, x1 = 0, y1 = 0;
    void set(double fc, double fs)
    {
        const double w = std::tan(kPi * fc / fs);
        a = (float)((1.0 - w) / (1.0 + w)); b = (float)(1.0 / (1.0 + w));
    }
    void reset() { x1 = y1 = 0; }
    inline float process(float x) { const float y = b * (x - x1) + a * y1; x1 = x; y1 = y; return y; }
};

// ---------------------------------------------------------------------------
// The whole ensemble board.
// ---------------------------------------------------------------------------
class SX240Ensemble
{
public:
    struct Settings
    {
        float speed     = 1.0f;   // LFO speed multiplier (1 = circuit values)
        float depth     = 1.0f;   // modulation depth multiplier (1 = factory 2.5 Vp-p)
        float vibrato   = 1.0f;   // fast-ring share multiplier (1 = 4.7K : 39K)
        float delayMs   = 0.0f;   // centre delay; 0 = circuit estimate
        float drive     = 1.0f;   // linear gain into the board
        float noise     = 1.0f;   // BBD hiss multiplier
        bool  compander = true;
        float width     = 1.0f;   // 1 = L=a+b, R=b+c; 0 = mono
    };

    void prepare(double hostRate)
    {
        hostRate_ = hostRate;
        os_ = hostRate < 80000.0 ? 2 : 1;
        engineRate_ = hostRate * os_;
        const AnalogFilter lp = sx240::ladderLowpass();
        filtersOk_ = inFilter_.prepare(engineRate_, lp);
        for (int k = 0; k < 3; ++k)
        {
            if (!bbd_[k].prepare(engineRate_, lp, sx240::kStages)) filtersOk_ = false;
            bbd_[k].setSeed(0x1234567u * (uint32_t)(k + 1));
            hpSk_[k].setHighpass(sx240::kSkHpHz, sx240::kSkHpQ, hostRate);
            hpCc_[k].set(sx240::kCouplingHpHz, hostRate);
            exp_[k].prepare(hostRate);
        }
        inHp_.set(1.3, hostRate);   // 1 uF coupling into the input filter
        // The BBD model's first-order-hold input and box-averaged output each
        // roll off like sinc(f / f_engine) (sinc^3 in total: -0.55 dB at 10 kHz,
        // -2.2 dB at 20 kHz at 88.2 kHz). A 3-tap FIR [-a, 1+2a, -a] on the
        // shared input undoes it; a is matched at 15 kHz for this engine rate.
        {
            const double x = 15000.0 / engineRate_;
            const double sinc = std::sin(kPi * x) / (kPi * x);
            firA_ = (float)((1.0 / (sinc * sinc * sinc) - 1.0) / (2.0 * (1.0 - std::cos(2.0 * kPi * x))));
        }
        smooth_ = (float)(1.0 - std::exp(-1.0 / (0.03 * hostRate)));
        primed_ = false;
        comp_.prepare(hostRate);
        slow_.prepare(hostRate, sx240::kRf * sx240::kCSlow, sx240::kRf / sx240::kRin);
        fast_.prepare(hostRate, sx240::kRf * sx240::kCFast, sx240::kRf / sx240::kRin);
        reset();
    }

    void reset()
    {
        inFilter_.reset();
        for (int k = 0; k < 3; ++k) { bbd_[k].reset(); hpSk_[k].reset(); hpCc_[k].reset(); exp_[k].reset(); down_[k].reset(); }
        up_.reset(); inHp_.reset(); comp_.reset();
        fir1_ = fir2_ = 0.0f;
        slow_.reset(0.0f); fast_.reset(0.12f);
        clockCentre_ = centreTarget_; swing_ = swingTarget_;
    }

    void setSettings(const Settings& s)
    {
        s_ = s;
        slow_.setSpeed(s.speed);
        fast_.setSpeed(s.speed);
        // modulation mix: each clock line = (slow/4.7K + fast/39K) / (1/4.7K + 1/39K)
        const float gs = (float)(1.0 / sx240::kRSlowMix), gf = (float)(1.0 / sx240::kRFastMix);
        wSlow_ = gs / (gs + gf);
        wFast_ = gf / (gs + gf) * s.vibrato;
        const double centre = s.delayMs > 0.0f ? (double)(sx240::kStages / 2) / (s.delayMs * 0.001) : sx240::kClockCentreHz;
        centreTarget_ = (float)(centre / engineRate_);
        swingTarget_ = (float)sx240::kClockSwing * s.depth;
        if (!primed_) { clockCentre_ = centreTarget_; swing_ = swingTarget_; primed_ = true; }
        for (int k = 0; k < 3; ++k) bbd_[k].setCharacter(kBbdK2, kBbdK3, kBbdNoise * s.noise);
    }

    // mono in -> stereo wet out (host rate). Signals in the board are scaled so
    // that 1.0 = the NE571 0 dB point; kRef maps the host's full scale onto it.
    inline void process(float in, float& outL, float& outR)
    {
        float x = clip(inHp_.process(in) * s_.drive * (1.0f / kRef));   // the input stage runs out of headroom when driven
        if (s_.compander) x = comp_.compress(x);

        // Knob moves glide (~30 ms), like the RC-filtered clock control voltage.
        clockCentre_ += smooth_ * (centreTarget_ - clockCentre_);
        swing_ += smooth_ * (swingTarget_ - swing_);

        // LFOs (host rate) -> one clock rate per BBD for this host sample
        slow_.step(); fast_.step();
        float inc[3], inv[3];
        for (int k = 0; k < 3; ++k)
        {
            const float m = wSlow_ * slow_.out(k) + wFast_ * fast_.out(k);
            float r = clockCentre_ * (1.0f + swing_ * m);
            const float lo = clockCentre_ * 0.15f;
            inc[k] = r < lo ? lo : r;
            inv[k] = 1.0f / inc[k];
        }

        float w[3];
        if (os_ == 2)
        {
            float u0, u1, y0[3], y1[3];
            up_.process(x, u0, u1);
            u0 = droopFix(u0);
            u1 = droopFix(u1);
            inFilter_.begin(u0);
            for (int k = 0; k < 3; ++k) y0[k] = bbd_[k].process(inFilter_, inc[k], inv[k]);
            inFilter_.end();
            inFilter_.begin(u1);
            for (int k = 0; k < 3; ++k) y1[k] = bbd_[k].process(inFilter_, inc[k], inv[k]);
            inFilter_.end();
            for (int k = 0; k < 3; ++k) w[k] = down_[k].process(y0[k], y1[k]);
        }
        else
        {
            inFilter_.begin(droopFix(x));
            for (int k = 0; k < 3; ++k) w[k] = bbd_[k].process(inFilter_, inc[k], inv[k]);
            inFilter_.end();
        }

        for (int k = 0; k < 3; ++k)
        {
            float v = hpCc_[k].process(hpSk_[k].process(w[k]));
            if (s_.compander) v = exp_[k].expand(v);
            w[k] = v;
            last_[k] = v;
        }
        // I1 summers: L = a + b, R = b + c (each 68K/82K in the circuit).
        const float l = kSumGain * (w[0] + w[1]);
        const float r = kSumGain * (w[1] + w[2]);
        const float mid = 0.5f * (l + r), side = 0.5f * (l - r) * s_.width;
        outL = (mid + side) * kRef;
        outR = (mid - side) * kRef;
    }

    // Soft limit of the board's input stage: transparent below about half of kHeadroom, then a smooth cubic knee into a
    // hard ceiling at kHeadroom (in NE571 units). The Drive control pushes the signal into it.
    static inline float clip(float x)
    {
        const float u = x * (1.0f / kHeadroom);
        if (u >= 1.0f) return kHeadroom * (2.0f / 3.0f);
        if (u <= -1.0f) return -kHeadroom * (2.0f / 3.0f);
        return kHeadroom * (u - u * u * u * (1.0f / 3.0f));
    }

    double engineRate() const { return engineRate_; }
    float lastWet(int k) const { return last_[k] * kRef; }   // one BBD channel (tests)
    float centreDelayMs() const { return (float)((sx240::kStages / 2) / (clockCentre_ * engineRate_) * 1000.0); }

    // host full scale -> board level: -12 dBFS rms ~ NE571 0 dB point
    static constexpr float kRef = 0.25f;
    static constexpr float kHeadroom = 8.0f;   // input stage clip point, NE571 units (+18 dB over 0 dB, i.e. +6 dBFS)

private:
    inline float droopFix(float x)
    {
        const float y = (1.0f + 2.0f * firA_) * fir1_ - firA_ * (x + fir2_);
        fir2_ = fir1_; fir1_ = x;
        return y;
    }

    // MN3009: THD ~0.3 % near maximum level (1.5 Vrms, ~2x the 0 dB point),
    // mostly 2nd + 3rd harmonic; output noise ~ -72 dB re 0 dB (0.2 mVrms / 0.775 V).
    // Peak at max level ~2.7 in board units:  H2 ~ k2 A / 2,  H3 ~ k3 A^2 / 4.
    static constexpr float kBbdK2 = 0.0020f;
    static constexpr float kBbdK3 = 0.0010f;
    static constexpr float kBbdNoise = 2.5e-4f;

    Settings s_;
    double hostRate_ = 44100.0, engineRate_ = 88200.0;
    int os_ = 2;
    // The I16 / I9a ladder: 2 real poles + 1 complex pair, on both sides of the BBD.
    // One input filter (I16) feeds all three BBDs, exactly like the board.
    BBDInputFilter<2, 1> inFilter_;
    BBDCore<2, 1> bbd_[3];
    Upsampler2x up_;
    Downsampler2x down_[3];
    Biquad hpSk_[3];
    OnePoleHP hpCc_[3], inHp_;
    NE571 comp_, exp_[3];
    RingLFO slow_, fast_;
    float last_[3] = {0, 0, 0};
    float firA_ = 0.15f, fir1_ = 0.0f, fir2_ = 0.0f;
    // Two channels with different delays add in power, not in amplitude, over
    // most of the spectrum; 0.68 keeps broadband material at unity loudness.
    static constexpr float kSumGain = 0.68f;
    float wSlow_ = 0.89f, wFast_ = 0.11f, clockCentre_ = 0.75f, swing_ = 0.3f;
    float centreTarget_ = 0.75f, swingTarget_ = 0.3f, smooth_ = 0.001f;
    bool primed_ = false;
    bool filtersOk_ = true;   // false if the filter sections did not fit the BBDLine template
public:
    bool filtersOk() const { return filtersOk_; }
private:
};

} // namespace triphase

#endif // TRIPHASE_SX240_ENSEMBLE_H
