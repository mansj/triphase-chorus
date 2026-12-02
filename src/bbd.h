// bbd.h - variable-clock bucket-brigade delay (BBD) model with its analog
//         anti-aliasing and reconstruction filters.
//
// SPDX-License-Identifier: MIT
//
// Method (clean-room implementation, no code borrowed):
//   M. Holters, J. Parker, "A Combined Model for a Bucket Brigade Device and its
//   Input and Output Filters", Proc. DAFx-18, Aveiro, 2018.
//
// Why this model and not "a delay line with a modulated read pointer":
//   A real BBD (here the Panasonic MN3009, 256 stages) is a discrete-time
//   analog sampler. It takes a sample of the (already low-pass filtered) input
//   on every clock period, passes it through N/2 = 128 charge "buckets" and
//   puts out a sample-and-held staircase that is smoothed by an analog
//   reconstruction filter. The chorus effect comes from modulating the CLOCK
//   frequency, so:
//     * the delay is the time the last 128 clock periods took (history
//       dependent, exactly like the hardware - the pitch shift at the output is
//       the ratio of output-clock to input-clock rate),
//     * the sampling rate of the BBD itself moves between ~20 and ~90 kHz,
//       which gives the real device's aliasing, zero-order-hold roll-off and
//       clock-dependent imaging,
//     * the analog filters see continuous time, not our host's sample grid.
//   Holters & Parker showed that if both analog filters are written as a sum
//   of first-order complex sections  H(s) = sum_m r_m / (s - p_m),  every
//   section can be evaluated EXACTLY at an arbitrary instant between two host
//   samples: x_m(t + d) = exp(p_m d) x_m(t). So the BBD can be clocked at its
//   own, continuously varying rate with no extra oversampling inside the BBD
//   and no interpolation error.
//
//   This implementation adds one optimisation for slow ARM CPUs: exp(p_m*d*T)
//   for d in [0,1] is read from a small table (linear interpolation, error
//   < 1e-5) that is built in prepare(), so no transcendental function is ever
//   called on the audio thread.
//
// Signal flow of one BBDLine (all inside process(), at the engine rate fs):
//
//   x[n] --> input filter states X_m (exact update for a piecewise-linear input)
//                |
//                |  at each BBD clock tick t_k (between host samples):
//                v  v_in = sum_m Re(E_m(d) X_m + A_m(d) u0 + B_m(d) du)
//          [ soft charge-transfer nonlinearity + noise ]
//                v
//          128-bucket FIFO (advances one bucket per tick)
//                v  v_out (held until the next tick: zero-order hold)
//          output filter states Y_m, driven by the steps of v_out, each step
//          injected at its exact sub-sample time
//                v
//   y[n] = average over the sample period of sum_m Re(Y_m(t))   (exact box filter)

#ifndef TRIPHASE_BBD_H
#define TRIPHASE_BBD_H

#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <vector>

namespace triphase {

using cd = std::complex<double>;
constexpr double kPi = 3.14159265358979323846;   // pi (M_PI is not part of standard C++)

// ---------------------------------------------------------------------------
// Analog filter description (design time only, double precision).
// A transfer function is given by its poles and zeros (rad/s) and is
// normalised to a given DC gain. It is expanded into partial fractions
//   H(s) = sum_i r_i / (s - p_i)          (requires #zeros < #poles)
// and conjugate pole pairs are folded into one section that is counted twice
// (the real part of one complex section times 2).
// ---------------------------------------------------------------------------
struct AnalogFilter
{
    std::vector<cd> poles;   // every pole, both members of conjugate pairs
    std::vector<cd> zeros;   // finite zeros (often none)
    double dcGain = 1.0;

    // Real first-order low-pass section, -3 dB at fc.
    void addLowpass1(double fc) { poles.push_back(cd(-2.0 * kPi * fc, 0.0)); }
    // Second-order low-pass section with natural frequency f0 and quality Q.
    void addLowpass2(double f0, double q)
    {
        const double w0 = 2.0 * kPi * f0;
        const double re = -w0 / (2.0 * q);
        const double disc = 1.0 - 1.0 / (4.0 * q * q);
        if (disc >= 0.0) { const double im = w0 * std::sqrt(disc); poles.push_back(cd(re, im)); poles.push_back(cd(re, -im)); }
        else { const double d = w0 * std::sqrt(-disc); poles.push_back(cd(re + d, 0.0)); poles.push_back(cd(re - d, 0.0)); }
    }
    // Unity-gain Sallen-Key low-pass from component values (R1 at the input).
    //   w0 = 1/sqrt(R1 R2 C1 C2),  Q = sqrt(R1 R2 C1 C2) / (C2 (R1 + R2))
    // where C1 is the capacitor to the op-amp output (feedback) and C2 the one to ground.
    void addSallenKey(double r1, double r2, double c1, double c2)
    {
        const double w0 = 1.0 / std::sqrt(r1 * r2 * c1 * c2);
        const double q = std::sqrt(r1 * r2 * c1 * c2) / (c2 * (r1 + r2));
        addLowpass2(w0 / (2.0 * kPi), q);
    }

    // One section of the partial fraction expansion.
    struct Section { cd pole; cd residue; double weight; };   // weight 1 (real pole) or 2 (pair)

    std::vector<Section> sections() const
    {
        // K so that H(0) = dcGain:  H(0) = K * prod(-z) / prod(-p)
        cd numAt0(1.0, 0.0), denAt0(1.0, 0.0);
        for (const cd& z : zeros) numAt0 *= -z;
        for (const cd& p : poles) denAt0 *= -p;
        const cd k = dcGain * denAt0 / numAt0;

        std::vector<Section> out;
        for (size_t i = 0; i < poles.size(); ++i)
        {
            const cd p = poles[i];
            if (p.imag() < -1e-9) continue;   // the conjugate partner is represented by the upper one
            cd num = k, den(1.0, 0.0);
            for (const cd& z : zeros) num *= (p - z);
            for (size_t j = 0; j < poles.size(); ++j)
                if (j != i) den *= (p - poles[j]);
            Section s;
            s.pole = p;
            s.residue = num / den;
            s.weight = (std::fabs(p.imag()) > 1e-9) ? 2.0 : 1.0;
            out.push_back(s);
        }
        return out;
    }

    // Magnitude response, for tests and documentation.
    double magnitude(double hz) const
    {
        const cd s(0.0, 2.0 * kPi * hz);
        cd numAt0(1.0, 0.0), denAt0(1.0, 0.0), num(1.0, 0.0), den(1.0, 0.0);
        for (const cd& z : zeros) { numAt0 *= -z; num *= (s - z); }
        for (const cd& p : poles) { denAt0 *= -p; den *= (s - p); }
        return std::abs(dcGain * denAt0 / numAt0 * num / den);
    }
};

// ---------------------------------------------------------------------------
// The BBD is split in two parts, because on the SX-240 board ONE input filter
// (I16) feeds all THREE MN3009s:
//   BBDInputFilter<R, C>  - the anti-aliasing filter: state advanced once per
//                           engine sample, and evaluated exactly at any instant
//                           inside the sample (each BBD samples it at its own
//                           clock ticks).
//   BBDCore<R, C>         - clock phase, the 128 buckets, nonlinearity, noise
//                           and the reconstruction filter.
// Template arguments = number of REAL and COMPLEX (conjugate-pair) sections.
// Fixing them at compile time lets the compiler unroll the loops, and a real
// section costs a quarter of a complex one (this matters on the MPC's
// Cortex-A17). Everything lives inside the objects: no allocation.
// ---------------------------------------------------------------------------
constexpr int kBbdTable = 128;   // table resolution over one engine sample
constexpr int kAtLeast1(int n) { return n > 0 ? n : 1; }

template <int NR, int NC>
class BBDInputFilter
{
public:
    // ---- input (anti-aliasing) filter driven by a piecewise-LINEAR input ----
    // The host signal is interpreted as straight lines between samples
    // (first-order hold), which is much closer to the band-limited analog
    // signal the real chip sees than an impulse train: the spectral images
    // at fs - f are suppressed by an extra sinc^2 before the BBD samples them.
    // For u(t) = u0 + du * tau/T on tau in [0, T] the exact section state is
    //   X(d) = E(d) X0 + A(d) u0 + B(d) du
    //   E(d) = exp(p d),  A(d) = w r (E - 1) / p,  B(d) = w r (E - 1 - p d) / (p^2 T)
    // (w = section weight). All three are tabulated over d in [0, T].
    bool prepare(double fs, const AnalogFilter& f)
    {
        const double T = 1.0 / fs;
        int nr = 0, nc = 0;
        bool ok = true;
        for (const AnalogFilter::Section& sec : f.sections())
        {
            const cd p = sec.pole, r = sec.residue * sec.weight;
            const bool real = sec.weight < 1.5;
            if (real ? nr >= NR : nc >= NC) { ok = false; continue; }
            for (int i = 0; i <= kBbdTable; ++i)
            {
                const double d = T * ((double)i / kBbdTable);
                const cd e = std::exp(p * d);
                const cd a = r * (e - 1.0) / p;
                const cd b = r * (e - 1.0 - p * d) / (p * p * T);
                if (real) { rt_[nr][i][0] = (float)e.real(); rt_[nr][i][1] = (float)a.real(); rt_[nr][i][2] = (float)b.real(); }
                else
                {
                    // u0 and du are real, so evaluating needs Re(A) and Re(B) only.
                    ct_[nc][i][0] = (float)e.real(); ct_[nc][i][1] = (float)e.imag();
                    ct_[nc][i][2] = (float)a.real(); ct_[nc][i][3] = (float)b.real();
                }
                if (i == kBbdTable)   // full values for the per-sample state update
                {
                    if (real) { r1_[nr][0] = (float)e.real(); r1_[nr][1] = (float)a.real(); r1_[nr][2] = (float)b.real(); }
                    else
                    {
                        c1_[nc][0] = (float)e.real(); c1_[nc][1] = (float)e.imag();
                        c1_[nc][2] = (float)a.real(); c1_[nc][3] = (float)a.imag();
                        c1_[nc][4] = (float)b.real(); c1_[nc][5] = (float)b.imag();
                    }
                }
            }
            real ? ++nr : ++nc;
        }
        reset();
        return ok && nr == NR && nc == NC;
    }

    void reset()
    {
        for (int m = 0; m < kAtLeast1(NR); ++m) rx_[m] = 0.0f;
        for (int m = 0; m < kAtLeast1(NC); ++m) cx_[m][0] = cx_[m][1] = 0.0f;
        u0_ = du_ = 0.0f;
    }

    // Start a new engine sample whose input ramps from the previous sample to x.
    inline void begin(float x) { du_ = x - u0_; }
    // Filter output at the instant delta (0..1) inside the current sample.
    inline float valueAt(int i, float f) const
    {
        const int j = i + 1;
        float v = 0.0f;
        for (int m = 0; m < NR; ++m)
        {
            const float* t0 = rt_[m][i];
            const float* t1 = rt_[m][j];
            const float e = t0[0] + f * (t1[0] - t0[0]);
            const float a = t0[1] + f * (t1[1] - t0[1]);
            const float b = t0[2] + f * (t1[2] - t0[2]);
            v += e * rx_[m] + a * u0_ + b * du_;
        }
        for (int m = 0; m < NC; ++m)
        {
            const float* t0 = ct_[m][i];
            const float* t1 = ct_[m][j];
            const float er = t0[0] + f * (t1[0] - t0[0]);
            const float ei = t0[1] + f * (t1[1] - t0[1]);
            const float ar = t0[2] + f * (t1[2] - t0[2]);
            const float br = t0[3] + f * (t1[3] - t0[3]);
            v += er * cx_[m][0] - ei * cx_[m][1] + ar * u0_ + br * du_;
        }
        return v;
    }
    // Advance the states to the end of the current sample.
    inline void end()
    {
        for (int m = 0; m < NR; ++m) rx_[m] = r1_[m][0] * rx_[m] + r1_[m][1] * u0_ + r1_[m][2] * du_;
        for (int m = 0; m < NC; ++m)
        {
            const float* c = c1_[m];
            const float xr = cx_[m][0], xi = cx_[m][1];
            cx_[m][0] = c[0] * xr - c[1] * xi + c[2] * u0_ + c[4] * du_;
            cx_[m][1] = c[0] * xi + c[1] * xr + c[3] * u0_ + c[5] * du_;
        }
        u0_ += du_;
    }

private:
    float rx_[kAtLeast1(NR)] = {};
    float r1_[kAtLeast1(NR)][3] = {};
    float rt_[kAtLeast1(NR)][kBbdTable + 1][3] = {};   // E, A, B
    float cx_[kAtLeast1(NC)][2] = {};
    float c1_[kAtLeast1(NC)][6] = {};
    float ct_[kAtLeast1(NC)][kBbdTable + 1][4] = {};   // Re E, Im E, Re A, Re B
    float u0_ = 0.0f, du_ = 0.0f;
};

template <int NR, int NC>
class BBDCore
{
public:
    static constexpr int kMaxBuckets = 512;   // MN3009 needs 128 (256 stages / 2)

    // ---- output (reconstruction) filter driven by a staircase -------------
    // dY_m/dt = p_m Y_m + r_m v(t), v piecewise constant. Over one engine sample:
    //   Y_m(n+1) = a_m Y_m(n) + g_m (a_m - 1) v_start + sum_k g_m (exp(p_m (1-delta_k) T) - 1) dv_k
    // with g_m = w r_m / p_m and dv_k the step of v at tick k.
    //
    // The engine output is the AVERAGE of the continuous filter output over the
    // sample period, not a point sample. The real BBD's output images (at
    // f_clock - f, 2 f_clock - f, ...) are ultrasonic; point-sampling them at
    // the engine rate would fold them into the audio band. Averaging is an
    // exact continuous-time box filter whose nulls sit at multiples of the
    // engine rate, exactly where the folds land. In closed form:
    //   avg_m = I_m Y_m(n) + g_m (I_m - 1) v_start + sum_k J_m(delta_k) dv_k
    //   I_m = (exp(p T) - 1) / (p T),  J_m(d) = g_m [ (exp(p (1-d) T) - 1) / (p T) - (1 - d) ]
    bool prepare(double fs, const AnalogFilter& f, int stages)
    {
        buckets_ = stages / 2;
        if (buckets_ < 2) buckets_ = 2;
        if (buckets_ > kMaxBuckets) buckets_ = kMaxBuckets;
        const double T = 1.0 / fs;
        int nr = 0, nc = 0;
        bool ok = true;
        for (const AnalogFilter::Section& sec : f.sections())
        {
            const bool real = sec.weight < 1.5;
            if (real ? nr >= NR : nc >= NC) { ok = false; continue; }
            const cd p = sec.pole;
            const cd a = std::exp(p * T);
            const cd g = sec.residue / p * sec.weight;
            const cd c = g * (a - 1.0);
            const cd I = (a - 1.0) / (p * T);          // box average of exp(p t) over one sample
            const cd h = g * (I - 1.0);                // box average of the held-value response
            if (real) { ra_[nr] = (float)a.real(); rc_[nr] = (float)c.real(); ri_[nr] = (float)I.real(); rh_[nr] = (float)h.real(); }
            else
            {
                c1_[nc][0] = (float)a.real(); c1_[nc][1] = (float)a.imag(); c1_[nc][2] = (float)c.real(); c1_[nc][3] = (float)c.imag();
                ci_[nc][0] = (float)I.real(); ci_[nc][1] = (float)I.imag(); ch_[nc] = (float)h.real();
            }
            for (int i = 0; i <= kBbdTable; ++i)
            {
                const double rem = 1.0 - (double)i / kBbdTable;          // 1 - delta
                const cd e1 = std::exp(p * T * rem);
                const cd e = g * (e1 - 1.0);                               // end-of-sample state step
                const cd j = g * ((e1 - 1.0) / (p * T) - rem);             // its share of the average
                if (real) { rt_[nr][i][0] = (float)e.real(); rt_[nr][i][1] = (float)j.real(); }
                else { ct_[nc][i][0] = (float)e.real(); ct_[nc][i][1] = (float)e.imag(); ct_[nc][i][2] = (float)j.real(); }
            }
            real ? ++nr : ++nc;
        }
        reset();
        return ok && nr == NR && nc == NC;
    }

    void reset()
    {
        for (int m = 0; m < kAtLeast1(NR); ++m) ry_[m] = 0.0f;
        for (int m = 0; m < kAtLeast1(NC); ++m) cy_[m][0] = cy_[m][1] = 0.0f;
        for (int i = 0; i < kMaxBuckets; ++i) fifo_[i] = 0.0f;
        pos_ = 0;
        phase_ = 0.0f;
        hold_ = 0.0f;
        avg_ = 0.0f;
        noiseState_ = 0x9E3779B9u ^ seed_;
    }

    // Per-instance seed so three lines do not share the same noise.
    void setSeed(uint32_t s) { seed_ = s; noiseState_ = 0x9E3779B9u ^ s; }

    // Bucket nonlinearity: v -> v + k2 v^2 - k3 v^3 (second order = MOSFET
    // square law, gives the slightly asymmetric BBD overdrive). Noise: rms
    // level of white noise added per bucket (before the output filter, so it
    // comes out as band-limited hiss, like the real chip).
    void setCharacter(float k2, float k3, float noiseRms) { k2_ = k2; k3_ = k3; noise_ = noiseRms * 1.7320508f; }

    int buckets() const { return buckets_; }

    // One engine sample. `in` must have had begin() called for this sample.
    //   clockInc = f_clock / engine rate (clock periods per sample), invInc = 1 / clockInc.
    //   The delay is buckets / f_clock seconds.
    template <int IR, int IC>
    inline float process(const BBDInputFilter<IR, IC>& in, float clockInc, float invInc)
    {
        // Average over this sample from the start state and the held value ...
        float avg = 0.0f;
        for (int m = 0; m < NR; ++m) avg += ri_[m] * ry_[m] + rh_[m] * hold_;
        for (int m = 0; m < NC; ++m) avg += ci_[m][0] * cy_[m][0] - ci_[m][1] * cy_[m][1] + ch_[m] * hold_;
        avg_ = avg;   // ... ticks below add their share

        // Output filter: free evolution over this sample plus the held value.
        for (int m = 0; m < NR; ++m) ry_[m] = ra_[m] * ry_[m] + rc_[m] * hold_;
        for (int m = 0; m < NC; ++m)
        {
            const float* c = c1_[m];
            const float yr = cy_[m][0], yi = cy_[m][1];
            cy_[m][0] = c[0] * yr - c[1] * yi + c[2] * hold_;
            cy_[m][1] = c[0] * yi + c[1] * yr + c[3] * hold_;
        }

        // BBD clock ticks inside (t_prev, t_now]. Tick k happens when the clock
        // phase crosses the next integer; delta is its position in the interval.
        float p1 = phase_ + clockInc;
        if (p1 >= 1.0f)
        {
            float edge = 1.0f;
            while (p1 >= edge)
            {
                float fi = (edge - phase_) * invInc * (float)kBbdTable;
                if (fi > (float)kBbdTable) fi = (float)kBbdTable;
                if (fi < 0.0f) fi = 0.0f;
                int i = (int)fi;
                if (i >= kBbdTable) i = kBbdTable - 1;
                tick(in.valueAt(i, fi - (float)i), i, fi - (float)i);
                edge += 1.0f;
            }
            p1 -= (edge - 1.0f);
        }
        phase_ = p1;
        return avg_;
    }

private:
    inline void tick(float v, int i, float f)
    {
        // 1. Charge nonlinearity, clipping at the bucket capacity, and noise.
        v = v + k2_ * v * v - k3_ * v * v * v;
        // Soft saturation above kClip: continuous value and slope, asymptote kClip + kKnee.
        if (v > kClip)       { const float d = v - kClip;  v =  kClip + kKnee * d / (kKnee + d); }
        else if (v < -kClip) { const float d = -v - kClip; v = -kClip - kKnee * d / (kKnee + d); }
        if (noise_ > 0.0f)
        {
            noiseState_ ^= noiseState_ << 13; noiseState_ ^= noiseState_ >> 17; noiseState_ ^= noiseState_ << 5;
            v += noise_ * ((float)(int32_t)noiseState_ * 4.656612873e-10f);
        }

        // 2. Bucket brigade: the oldest bucket comes out, the new sample goes in.
        const float out = fifo_[pos_];
        fifo_[pos_] = v;
        if (++pos_ >= buckets_) pos_ = 0;

        // 3. The output steps from hold_ to out at this instant.
        const float dv = out - hold_;
        hold_ = out;
        const int j = i + 1;
        float a = 0.0f;
        for (int m = 0; m < NR; ++m)
        {
            const float* t0 = rt_[m][i];
            const float* t1 = rt_[m][j];
            ry_[m] += (t0[0] + f * (t1[0] - t0[0])) * dv;
            a      += (t0[1] + f * (t1[1] - t0[1])) * dv;
        }
        for (int m = 0; m < NC; ++m)
        {
            const float* t0 = ct_[m][i];
            const float* t1 = ct_[m][j];
            cy_[m][0] += (t0[0] + f * (t1[0] - t0[0])) * dv;
            cy_[m][1] += (t0[1] + f * (t1[1] - t0[1])) * dv;
            a         += (t0[2] + f * (t1[2] - t0[2])) * dv;
        }
        avg_ += a;
    }

    int buckets_ = 128;
    float ry_[kAtLeast1(NR)] = {}, ra_[kAtLeast1(NR)] = {}, rc_[kAtLeast1(NR)] = {};
    float ri_[kAtLeast1(NR)] = {}, rh_[kAtLeast1(NR)] = {};
    float rt_[kAtLeast1(NR)][kBbdTable + 1][2] = {};   // state step, average share
    float cy_[kAtLeast1(NC)][2] = {};
    float c1_[kAtLeast1(NC)][4] = {};
    float ci_[kAtLeast1(NC)][2] = {}, ch_[kAtLeast1(NC)] = {};
    float ct_[kAtLeast1(NC)][kBbdTable + 1][3] = {};   // Re/Im state step, Re average share
    float avg_ = 0.0f;

    float fifo_[kMaxBuckets] = {};
    int pos_ = 0;
    float phase_ = 0.0f;
    float hold_ = 0.0f;

    float k2_ = 0.0f, k3_ = 0.0f, noise_ = 0.0f;
    // Bucket charge capacity in board units (1.0 = 0 dB point): the MN3009
    // handles ~1.5 Vrms cleanly and saturates softly beyond ~2.5x that.
    static constexpr float kClip = 4.0f, kKnee = 1.5f;
    uint32_t seed_ = 1u, noiseState_ = 0x9E3779B9u;
};

// A complete single BBD with its own input filter (used by the tests; the
// ensemble shares one input filter between three cores).
template <int InR, int InC, int OutR, int OutC>
class BBDLine
{
public:
    bool prepare(double fs, const AnalogFilter& inF, const AnalogFilter& outF, int stages)
    {
        const bool a = in_.prepare(fs, inF);
        const bool b = core_.prepare(fs, outF, stages);
        return a && b;
    }
    void reset() { in_.reset(); core_.reset(); }
    void setSeed(uint32_t s) { core_.setSeed(s); }
    void setCharacter(float k2, float k3, float n) { core_.setCharacter(k2, k3, n); }
    inline float process(float x, float clockInc)
    {
        in_.begin(x);
        const float y = core_.process(in_, clockInc, 1.0f / clockInc);
        in_.end();
        return y;
    }
private:
    BBDInputFilter<InR, InC> in_;
    BBDCore<OutR, OutC> core_;
};

} // namespace triphase

#endif // TRIPHASE_BBD_H
