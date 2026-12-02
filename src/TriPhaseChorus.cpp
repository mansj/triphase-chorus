// TriPhase Chorus - an MPC insert effect by Proxi.
//
// SPDX-License-Identifier: MIT
//
// A circuit model of the Kawai SX-240 "Ensemble": three MN3009 bucket-brigade
// delay lines modulated by two three-phase LFOs (0.66 Hz chorus + 6.6 Hz
// vibrato, 120 degrees apart), with the board's NE571 compander and its
// anti-aliasing / reconstruction filters. The DSP lives in:
//   bbd.h             - variable-clock BBD with exact analog filters (Holters-Parker method)
//   sx240_ensemble.h  - the ST-17 board: compander, LFO rings, 3 BBDs, wet-path filters, L/R mix
//   halfband.h        - 2x oversampling around the BBDs (44.1 / 48 kHz hosts)
//
// Signal flow:
//   in L,R --> mono (the SX-240 ensemble is mono in) --> [SX-240 ensemble] --> wet L,R
//   out = dry * cos(mix * pi/2) + wet * sin(mix * pi/2)  (constant power),  x output gain.   "Ensemble Off" crossfades to dry.
//
// Parameters (index: what it does):
//   0 Output    output level, dB (harmless when the MPC nudges it on load)
//   1 Mix       dry / wet. 100 % = the SX-240 (its ensemble output is fully wet)
//   2 Depth     modulation depth. 100 % = the factory 2.5 Vp-p calibration (ADJ1)
//   3 Rate      chorus LFO rate in Hz. 0.66 Hz = the CD4049 ring with 56 nF;
//               the vibrato LFO always runs 10x faster (5.6 nF), like the circuit
//   4 Vibrato   share of the fast LFO. 100 % = the board's 4.7K : 39K mix
//   5 Delay     centre BBD delay (sets the clock), 1.94 ms = estimated original
//   6 Width     stereo width. 100 % = L = a+b, R = b+c like the SX-240's output summers
//   7 Drive     level into the compander / BBDs, dB
//   8 Hiss      BBD noise. 100 % = MN3009 datasheet noise level
//   9 Compander NE571 2:1 compressor before and 1:2 expanders after the BBDs
//  10 Ensemble  the SX-240's Ensemble on/off button

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/smoother.h"
#include "sx240_ensemble.h"

#include <cmath>

constexpr float triphase::HalfbandCoefs::c[];

namespace {

enum ParamIndex
{
    kOutput = 0,
    kMix,
    kDepth,
    kRate,
    kVibrato,
    kDelay,
    kWidth,
    kDrive,
    kHiss,
    kCompander,
    kEnsemble,
    kNumParams
};

constexpr float kNominalRateHz  = 0.658f;   // slow ring, from the circuit simulation
constexpr float kNominalDelayMs = 1.94f;    // 128 buckets / 66 kHz (estimate)

inline float dbToGain(float dB) { return std::pow(10.0f, dB * 0.05f); }

} // namespace

class TriPhaseChorus : public mpc::Plugin
{
public:
    TriPhaseChorus() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        addParam(floatParam("output",   "Output",   -24.0f, 12.0f,  0.0f,            "dB", 1));
        addParam(floatParam("mix",      "Mix",        0.0f, 100.0f, 100.0f,          "%",  0));
        addParam(floatParam("depth",    "Depth",      0.0f, 200.0f, 100.0f,          "%",  0));
        addParam(logParam  ("rate",     "Rate",       0.1f, 4.0f,   kNominalRateHz,  "Hz", 2));
        addParam(floatParam("vibrato",  "Vibrato",    0.0f, 300.0f, 100.0f,          "%",  0));
        addParam(logParam  ("delay",    "Delay",      1.0f, 6.0f,   kNominalDelayMs, "ms", 2));
        addParam(floatParam("width",    "Width",      0.0f, 150.0f, 100.0f,          "%",  0));
        addParam(floatParam("drive",    "Drive",    -12.0f, 12.0f,  0.0f,            "dB", 1));
        addParam(floatParam("hiss",     "Hiss",       0.0f, 300.0f, 100.0f,          "%",  0));
        addParam(boolParam ("compander","Compander", true));
        addParam(boolParam ("ensemble", "Ensemble",  true));
        if (numParams() != kNumParams) mpc::log("TriPhaseChorus: parameter count mismatch");

        // Built-in programs, plain values in parameter order:
        //            Output Mix  Depth Rate   Vib  Delay Width Drive Hiss Comp Ens
        addProgram("SX-240 Ensemble", {0.0f, 100.0f, 100.0f, kNominalRateHz, 100.0f, kNominalDelayMs, 100.0f, 0.0f, 100.0f, 1.0f, 1.0f});
        addProgram("Ensemble Clean",  {0.0f, 100.0f, 100.0f, kNominalRateHz, 100.0f, kNominalDelayMs, 100.0f, 0.0f,   0.0f, 1.0f, 1.0f});
        addProgram("Subtle Chorus",   {0.0f,  45.0f,  60.0f, 0.50f,           40.0f, 2.50f,            80.0f, 0.0f,  50.0f, 1.0f, 1.0f});
        addProgram("Wide Strings",    {0.0f, 100.0f, 130.0f, 0.60f,          120.0f, 2.20f,           150.0f, 0.0f, 100.0f, 1.0f, 1.0f});
        addProgram("Slow Swirl",      {0.0f, 100.0f, 160.0f, 0.25f,           30.0f, 3.00f,           120.0f, 0.0f, 100.0f, 1.0f, 1.0f});
        addProgram("Vibrato Shimmer", {0.0f, 100.0f,  70.0f, kNominalRateHz, 250.0f, 1.90f,           100.0f, 0.0f, 100.0f, 1.0f, 1.0f});
        addProgram("Long Chorus",     {0.0f,  50.0f, 100.0f, 0.50f,            0.0f, 3.50f,           100.0f, 0.0f, 100.0f, 1.0f, 1.0f});
        addProgram("Dirty BBD",       {0.0f, 100.0f, 110.0f, 0.70f,          100.0f, 4.00f,           100.0f, 9.0f, 250.0f, 0.0f, 1.0f});
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        engine_.prepare(sampleRate);
        output_.setTime(20.0f, sampleRate);
        mix_.setTime(20.0f, sampleRate);
        drive_.setTime(20.0f, sampleRate);
        on_.setTime(15.0f, sampleRate);
        pushSettings();
    }

    void reset() override
    {
        pushSettings();
        engine_.reset();
        output_.snap(dbToGain(get(kOutput)));
        mix_.snap(get(kMix) * 0.01f);
        on_.snap(getBool(kEnsemble) ? 1.0f : 0.0f);
        drive_.snap(dbToGain(get(kDrive)));
    }

    void process(mpc::ProcessContext& ctx) override
    {
        pushSettings();
        output_.setTarget(dbToGain(get(kOutput)));
        mix_.setTarget(get(kMix) * 0.01f);
        on_.setTarget(getBool(kEnsemble) ? 1.0f : 0.0f);
        drive_.setTarget(dbToGain(get(kDrive)));

        const bool haveIn = ctx.inputs != nullptr && ctx.numInputs > 0 && ctx.inputs[0] != nullptr;
        const float* inL = haveIn ? ctx.inputs[0] : nullptr;
        const float* inR = haveIn ? ((ctx.numInputs > 1 && ctx.inputs[1] != nullptr) ? ctx.inputs[1] : ctx.inputs[0]) : nullptr;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;

        for (int i = 0; i < ctx.numFrames; ++i)
        {
            // Read this frame's input before writing the output (buffers may be shared).
            const float dryL = haveIn ? inL[i] : 0.0f;
            const float dryR = haveIn ? inR[i] : 0.0f;

            // Drive: hit the BBDs harder, then undo the gain so only the character changes.
            const float drive = drive_.process();
            float wetL, wetR;
            engine_.process(0.5f * (dryL + dryR) * drive, wetL, wetR);
            const float undo = 1.0f / drive;
            wetL *= undo; wetR *= undo;

            // Constant-power dry/wet law: dry and wet sit at different delays, so
            // they add in power; a linear crossfade would dip ~3 dB at 50 %.
            const float mix = mix_.process() * on_.process();
            const float gWet = mpc::dsp::fastSin01(0.25f * mix);           // sin(pi/2 * mix)
            const float gDry = mpc::dsp::fastSin01(0.25f * mix + 0.25f);   // cos(pi/2 * mix)
            const float g = output_.process();
            const float l = (dryL * gDry + wetL * gWet) * g;
            const float r = (dryR * gDry + wetR * gWet) * g;
            outL[i] = l;
            if (outR != nullptr) outR[i] = r;
        }
    }

    bool formatValue(int index, float plain, std::string& out) override
    {
        if (index == kCompander || index == kEnsemble) { out = plain >= 0.5f ? "On" : "Off"; return true; }
        return false;
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "TriPhase Chorus";
        info.vendor       = "Proxi";                 // == plugin.json "manufacturer"
        info.uniqueId     = MPC_FOURCC('P', 'g', 'N', 'D');   // == plugin.json "uid"
        info.version      = 1001;
        info.isInstrument = false;
        info.numInputs    = 2;
        info.numOutputs   = 2;
        info.tailSamples  = 8820;                    // ~0.2 s: BBD delay + compander release
        return info;
    }

    // Parameters -> engine settings (cheap; called once per block).
    void pushSettings()
    {
        triphase::SX240Ensemble::Settings s;
        s.speed     = get(kRate) / kNominalRateHz;
        s.depth     = get(kDepth) * 0.01f;
        s.vibrato   = get(kVibrato) * 0.01f;
        s.delayMs   = get(kDelay);
        s.drive     = 1.0f;                        // applied per sample in process()
        // Hiss: 0-100 % scales the datasheet noise linearly (100 % = the real chip, buried under the compander).
        // Above 100 % it rises steeply, to +60 dB in the chip at 300 %, so the top of the range is plain,
        // breathing BBD hiss. (The expander doubles any change in dB, hence the gentler curve towards 200 %.)
        const float hiss = get(kHiss) * 0.01f;
        s.noise     = hiss <= 1.0f ? hiss : std::pow(1000.0f, std::pow((hiss - 1.0f) * 0.5f, 0.7f));
        s.compander = getBool(kCompander);
        s.width     = get(kWidth) * 0.01f;
        engine_.setSettings(s);
    }

    triphase::SX240Ensemble engine_;
    mpc::dsp::Smoother output_, mix_, drive_, on_;
};

MPC_PLUGIN_ENTRY(TriPhaseChorus)
