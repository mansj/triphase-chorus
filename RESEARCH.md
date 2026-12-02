# Modelling the Kawai SX-240 Ensemble: research and design notes

This document records:
- what the SX-240's chorus actually is;
- which kind of simulation it needs;
- how the plugin's algorithm reproduces it;
- how far the model was verified, and what is still an estimate.

## 1. Summary

- **What the circuit is.** The SX-240's "Ensemble" (ST-17 board) is a **string-ensemble-style triple chorus**:
  - three MN3009 bucket-brigade delay lines, each with its own discrete clock oscillator;
  - a slow and a fast **three-phase** LFO (0.66 Hz and 6.6 Hz, outputs 120° apart);
  - an NE571 compander around the BBDs;
  - a fully wet stereo output (left = lines a + b, right = lines b + c).
- **Why a modulated delay line isn't enough.** A BBD chorus gets its sound from **modulating a sampling clock**. The delay is a sum over past clock periods, the BBD's own sampling rate moves between roughly 45 and 90 kHz (giving aliasing and zero-order-hold effects), and analog filters sit on both sides of the sampler.
- **What the plugin does instead.** It simulates the BBD as a variable-rate discrete-time system with exact continuous-time filters (the Holters–Parker method, section 4.1). It also simulates the LFO rings and the compander as circuits.

## 2. Sources

| Source | What it gave |
|---|---|
| Kawai SX-240 Service Manual: ST-17 circuit diagram (pp. 33–34), circuit functions (p. 43), adjustments (p. 45). archive.org item `sm_Kawai_SX-240_Service_Manual` | Topology, component values, part list, depth calibration |
| SX-240 owner's manual §5.8 | The panel control: one Ensemble on/off switch, stored per patch |
| Tauntek SX-240 CC map | Ensemble on/off is CC 43, per upper/lower program |
| Panasonic / Xvive MN3009 data | 256 stages, clock range, noise (0.2 mVrms max), THD (0.3–0.4 %) |
| Holters & Parker, DAFx-18 | Combined model of a BBD and its input/output filters |
| Raffel & Smith, DAFx-10 | BBD nonlinearity and compander modelling |
| User reports (Gearspace, Mod Wiggler, KVR) | "Very wet", "noisy string-machine type chorus", "as good as the Juno" |

Common online claims that the schematic **corrects**:
- **Two BBDs or three?** It has three MN3009s, not two.
- **No MN3101 clock driver.** The clock is a discrete 2SA564 multivibrator per channel.
- **It has a compander.** An NE571 is wrapped around the BBDs.
- **Two LFOs, not one.** Each BBD gets a slow chorus LFO mixed with a fast vibrato LFO, Solina-style, rather than a single triangle LFO.

## 3. The circuit (ST-17)

```
SYN-53 UPPER/LOWER --(4053/4066 routing, Ensemble on/off per part)--> I7b mono sum
  --> NE571 compressor (I8a)
  --> I16 input low-pass ---------------+------------------+
        |                               |                  |
     MN3009 (I13) ch-a           MN3009 ch-b         MN3009 ch-c
     clock: Q3/Q6 2SA564         (same)              (same)
        |                               |                  |
     I9b Sallen-Key HP --> I9a low-pass (same ladder as I16), per channel
        |                               |                  |
     NE571 expander I8b          I12a                I12b
        |                               |                  |
        +---- 82K --> I1a (L) <-- 82K --+                  |
                      I1b (R) <-- 82K --+---- 82K ---------+
```

### 3.1 Filters

The input filter (I16) and each channel's output filter (I9a) have the **same topology and values**:
- **Passive section:** 47K / 220 pF → 39K / 470 pF;
- **Active section:** a multiple-feedback stage (33K / 680 pF, 33K into the op-amp, 22 pF across it, 120K feedback).

The 120K feedback equals the series resistance (47K + 39K + 33K = 119K), so each stage has unity gain and is inverting; the two stages together are non-inverting.

Nodal analysis gives four poles:

| Pole | Frequency | Q |
|---|---|---|
| real | 13.56 kHz | |
| complex pair | 19.09 kHz | 1.39 |
| real | 41.7 kHz | |

| f | 1 k | 5 k | 10 k | 15 k | 20 k |
|---|---|---|---|---|---|
| \|H\| | +0.06 dB | −0.10 dB | −0.31 dB | −0.62 dB | −3.48 dB |

So the SX-240's BBD filters are **much brighter than a Juno-60's** (≈10 kHz, 6th order). This is consistent with the "dirty", lively character users describe, and with a high clock rate.

**Wet-path high-pass.** After each BBD:
- a unity-gain Sallen-Key high-pass (C 100 nF / 10 nF, R 47K / 220K) at **49.5 Hz, Q 0.62**;
- the 47 nF coupling into the ladder, a **28.4 Hz** first-order high-pass.

The input coupling (1 µF) is at 1.3 Hz.

### 3.2 MN3009 bucket brigades

- **Delay:** 256 stages, so 128 buckets of delay: delay = 128 / f_clock.
- **Outputs:** OUT1 and OUT2 are summed through 5.6K each, which cancels clock feedthrough, with 100K load resistors.
- **Supplies:** the chip floats on the 12 V rail (an MTZ-12 zener). Its GND pin is tied to the rail and VDD to circuit ground, so the clock swings 0…12 V.
- **Bias:** VGG comes from a 150K / 12K divider, and the input bias (~5.7 V from the 110K / 68K divider on I16) sits around 0.55·VDD.

### 3.3 Clock

Each channel has its own clock oscillator: a cross-coupled pair of 2SA564 PNP transistors.
- **Coupling:** collector-to-base through 220K ∥ 100 pF, 330K base to ground, 1K collector loads, emitter diodes.
- **Control:** both bases are clamped through 1K + diode to a control node. That node has 10 nF to the rail, 120K to ground, a 2.7K / 8.2K bias divider through a diode, and the LFO AC-coupled through 47 µF.
- **No MN3101.** The transistors drive CP1/CP2 directly.

**Not resolved.** At 100 dpi a few connections in this corner of the scan are ambiguous. A transient simulation of the most likely reading (a small MNA simulator; ngspice could not be installed in this environment) did not produce a plausible clock: it would not oscillate, or ran far above the MN3009's 100 kHz limit. So the clock frequency is an **estimate**:

- the timing network (100 pF with 132–220K, τ ≈ 13–22 µs) suggests tens of kHz;
- the ~20 kHz filters need f_clock ≳ 45 kHz to keep aliasing reasonable;
- the MN3009 is specified up to 100 kHz.

**Model default:** centre 66 kHz (1.94 ms), swing ±30 % at the factory depth, giving 1.5–2.8 ms. Both are user parameters (Delay, Depth).

### 3.4 LFOs: two three-phase rings

**The rings.**
- **Structure:** I18 (CD4049) holds two rings of three inverting stages.
- **Each stage** is a lossy integrator: 10 MΩ ∥ C in feedback, with 3.3 MΩ from the previous stage.
- **Values:** C = 56 nF (563) in the slow ring, 5.6 nF (562) in the fast ring.
- **Taps:** each ring has three outputs, 120° apart.

**Small-signal analysis.** Each stage is −A/(1 + sτ), with A = 10M/3.3M = 3.03 and τ = R·C. The loop oscillates where each pole adds 60°, so ωτ = √3, giving f = √3/(2πτ) = **0.49 Hz / 4.9 Hz**.

**Large-signal behaviour.** At that frequency the loop gain is (A/2)³ ≈ 3.5, so the stages run into the CD4049's rails.

A time-domain circuit simulation (finite-gain tanh inverter, G = 10–40) gives:

| | Slow ring | Fast ring |
|---|---|---|
| Frequency | **0.658 Hz** | **6.58 Hz** |
| Phase shift per stage | 120° (240°) | 120° (240°) |
| Waveform | rounded trapezoid, 3rd harmonic ≈ −22 dB | same |

- The result changes by only 0.2 % between G = 20 and G = 40. That justifies the plugin's model: a high-gain integrator with a hard clamp at the rails, solved exactly in each linear mode, which matches the full simulation to within 0.1 %.
- The frequencies closely match the Solina String Ensemble's (~0.6 Hz / ~6 Hz), the design the SX-240's circuit follows.

**Modulation mix.** Each BBD's clock line sums one slow phase through 4.7K and one fast phase through 39K: 89 % chorus sweep plus 11 % vibrato.

**Calibration.** ADJ1 ("Modulation Depth") is set so the modulation at CP1 measures **2.5 Vp-p** relative to CP2.

### 3.5 Compander

- **Chip:** the NE571 halves use **3.3 µF** rectifier capacitors. With the internal 10k that gives τ = 33 ms, the same for attack and release.
- **Arrangement:** one compressor before the (shared) input filter and one expander per channel after its output filter.
- **Mistracking:** because the expanders sit after the 50 Hz high-pass and the low-pass, they mistrack on material with deep bass or very bright highs. That is part of the real unit's character.

### 3.6 Output

The I1 summers have 68K feedback and 82K per wet input, so L = a + b and R = b + c (an 0.83 gain per channel on the board). With Ensemble on, the part's signal is routed only through the ensemble, so the output is **fully wet**. The manual: "the left and right signals have the same volume but are modulated with differing phases."

## 4. The algorithm

### 4.1 BBD core: Holters–Parker, with three changes

**The method.** Both analog filters are expanded into partial fractions, H(s) = Σ rₘ / (s − pₘ). Each first-order section can be advanced **exactly** to any instant inside a host sample: xₘ(t + d) = e^{pₘd} xₘ(t). The model:

1. Advances the input filter states once per engine sample.
2. Runs a clock phase accumulator for each BBD (increment = f_clock / f_engine). Each time it wraps, a **tick** happens at fractional position δ inside the sample.
3. At each tick, evaluates the input filter at δ and pushes that value into a 128-bucket FIFO. The value that comes out is the BBD's new held output (zero-order hold).
4. Injects each output step Δv into the output filter states with the exact factor gₘ(e^{pₘ(1−δ)T} − 1), where gₘ = rₘ/pₘ.

The time-varying delay, the pitch modulation (the ratio of output to input clock rate), BBD aliasing and the hold roll-off all come out of this by construction.

**Changes made in this implementation:**

- **First-order-hold input.** The digital input is treated as straight lines between samples, solved exactly per section, rather than as impulses. With impulses, the images at fs − f leak through the input filter and alias in the BBD sampler. Measured effect: spurious tones fell from −41 dBc to −85 dBc at 1×, and from −58 dBc to −110 dBc at 2×.
- **Tables instead of exp().** e^{pδT} and the hold terms are tabulated over δ (129 points, linear interpolation, error < 1e-5). No transcendental function runs on the audio thread.
- **One shared input filter.** One input filter feeds all three BBD cores, exactly like the board's single I16. Its state is advanced once per sample; each core samples it at its own ticks.
- **Box-averaged output.** The engine output is the exact average of the continuous output filter over each sample, not a point sample. The real BBD's output images (f_clk ± f, 2f_clk − f, …) are ultrasonic, but the SX-240's bright 20 kHz reconstruction filter lets them through. Point-sampling at 88.2 kHz would fold them into the audio band. The average is a continuous-time box filter with nulls exactly where the folds land, and it has a closed form (one more table lookup per tick). Measured effect: the worst fold fell from −62.8 dBc to −73.5 dBc.
- **Droop compensation.** The first-order-hold input and the box-averaged output together roll off like sinc³(f/f_engine): −0.55 dB at 10 kHz and −2.2 dB at 20 kHz at 88.2 kHz. A 3-tap FIR [−a, 1+2a, −a] on the shared input undoes that, with a matched at 15 kHz for the current engine rate.

**Oversampling.** At 44.1/48 kHz the BBDs run at 2× with low-latency polyphase IIR half-band filters (7 coefficients, flat to 20 kHz, ≥ 96 dB stop band). At 88.2 kHz and above they run at 1×.

### 4.2 BBD non-idealities

- **Distortion:** a bucket transfer of v + k₂v² − k₃v³ (MOSFET square law) gives ~0.3 % THD near the MN3009's maximum level. Above that, a soft rational saturation stands in for the bucket's charge capacity.
- **Noise:** white noise is added per bucket, so it is band-limited by the reconstruction filter like the real chip's hiss. The default level is −72 dB relative to the NE571 0 dB point (the datasheet's 0.2 mVrms against 0.775 V).
- **Left out:** charge-transfer inefficiency (under 0.1 dB in-band for 256 stages) and clock feedthrough (cancelled by the dual outputs, ultrasonic at these clock rates).

### 4.3 NE571

- **Expander:** y = x · env(x)/E₀.
- **Compressor:** y = x · E₀/env(y). The detector watches the output, as in the chip's feedback configuration, so the steady state is y ∝ √x.
- **Detector:** env is a full-wave average with τ = 33 ms. E₀ is the 0 dB average level.
- **Gain limit:** the compressor's gain is capped at +40 dB.

### 4.4 Clock law

f_clock,k(t) = f_c · (1 + s · (0.892 · slow_k(t) + 0.108 · v · fast_k(t)))

- f_c: from Delay;
- s: 0.30 × Depth;
- v: Vibrato;
- slow and fast: the ring outputs, normalised to ±1.

Clock centre and depth changes glide with a ~30 ms time constant, like the RC-filtered control node.

### 4.5 Parameters vs. circuit

Defaults equal the circuit or the estimate: Mix 100 %, Depth 100 % (2.5 Vp-p), Rate 0.66 Hz, Vibrato 100 % (4.7K:39K), Delay 1.94 ms, Width 100 %, Compander on.

## 5. Verification

All numbers were measured with the C++ engine through a test harness, or with the built plugin through the SDK's host simulator.

| Test | Result |
|---|---|
| Static clock: magnitude vs. H_in·H_out·sinc(f/f_clk) | within 0.2 dB to 10 kHz, at clocks of 25–80 kHz |
| Static clock: group delay | 128/f_clk + filter delay (e.g. 3.200 ms → 3.261 ms measured at 40 kHz, 9 kHz test filters) |
| Whole wet path vs. the analog circuit (SX-240 filters, 50 Hz + 28 Hz high-pass, static clock) | ±0.1 dB from 100 Hz to 15 kHz, −0.2 … −0.3 dB at 20 kHz (at 44.1, 48 and 96 kHz) |
| Spurious, non-physical tones, SX-240 filters, clock 46 / 66 / 86 kHz, 2× | 1 kHz: ≤ −111 dBc · 5 kHz: ≤ −77.6 dBc · 10 kHz: ≤ −73.5 dBc |
| Modulated clock (46–86 kHz, SX-240 filters): output pitch vs. theory f₀·f_clk(t)/f_clk(t − τ) | rms error 0.025 Hz |
| Half-band up + down | flat ±0.0001 dB to 20 kHz, images ≤ −99 dB (−59 dB right at 24.1 kHz) |
| Pitch modulation per channel (defaults) | −17.6 … +15.9 cents (trapezoid LFOs; slow and fast contribute about equally) |
| Loudness, pink noise 100 Hz–10 kHz | −0.2 … −0.6 dB vs. input, at −30 to −10 dBFS |
| L/R correlation (pad, defaults) | 0.73 (Wide Strings: 0.28) |
| host_sim | 20/20 PASS. Block sizes 32 and 512, parameter sweep, state round trip, in-place processing, silence, denormals |
| CPU | ~0.9–1.0 % of a desktop core at 44.1 kHz (BBDs ~77 %, LFO rings ~11 %, resampling ~11 %) |

## 6. What would make it more exact

The remaining uncertainty is almost all in the **clock**. With access to a working SX-240, three oscilloscope readings would settle it:

1. The clock frequency at an MN3009's CP1 (pin 2): its minimum and maximum with Ensemble on. That gives Delay = 128/f_centre and the swing.
2. The waveform at I18's outputs (pins 2, 4, 6 and 10, 12, 15): this confirms the 0.66 Hz and 6.6 Hz rates and the trapezoid shape.
3. An impulse through the ensemble, recorded from the outputs: this gives the delays directly.

A higher-resolution scan of p. 33 (Vintage Synth Explorer forum thread 96680 mentions one) would also allow a proper transistor-level simulation of the clock oscillator.

## 7. References

- Kawai Musical Instruments, *SX-240 Service Manual*, ST-17 circuit diagram and adjustment procedure.
- M. Holters, J. Parker, "A Combined Model for a Bucket Brigade Device and its Input and Output Filters", Proc. DAFx-18, Aveiro, 2018.
- C. Raffel, J. Smith, "Practical Modeling of Bucket-Brigade Device Circuits", Proc. DAFx-10, Graz, 2010.
- L. Gabrielli et al., "Antialiasing in BBD Chips Using BLEP", Proc. DAFx-25, 2025.
- M. Valenzuela, A. Constantinides, "Digital signal processing schemes for efficient interpolation and decimation", IEE Proc. G, 1983.
- Panasonic MN3009 datasheet; Xvive MN3009 reissue data.
- Signetics/Philips NE570/571 compandor datasheet.
