# XenomorphDelay — Design Note

## Overview
A biomechanical feedback delay effect featuring three weird loop-embedded textures:
- **Bio-Warp**: Dual-rate organic LFO modulation of the delay tap (breathing pitch drift).
- **Exoskeleton**: Metallic ring-modulation + subtle resonant comb sheen inside the loop.
- **Acid**: Asymmetric wave-shaping/creep inside the feedback loop for alien harmonic decay.

## Architecture
- `plugins/XenomorphDelay/source/XenomorphDelayDSP.h`: JUCE-free, C++20 templated DSP engine (`float` / `double`).
- `plugins/XenomorphDelay/source/PluginProcessor.{h,cpp}`: Thin JUCE `AudioProcessor` shell with `APVTS`, double-precision support, and lock-free meter atomics.
- `plugins/XenomorphDelay/source/PluginEditor.{h,cpp}`: Custom H.R. Giger-inspired biomechanical editor (ribbed obsidian chassis, vertebrae arcs, hydraulic conduits, custom rotary knobs, pulsing core meter).

## Canonical Feedback Loop Order (per sample, per channel)
1. Read from pre-allocated ring buffer using smoothed delay time (1st-order LP at ~20 Hz) and linear interpolation (never boosts amplitude).
2. 1st-order highpass DC blocker (~15 Hz) inside the loop.
3. 1st-order lowpass damping filter inside the loop (cutoff clamped to `[200 Hz, 0.45 * Fs]`).
4. Biomechanical loop modulation: Exoskeleton ring-modulator + Acid asymmetric shaper.
5. Soft-clip the feedback product: `softClip(loopSample * feedback)` using `ceiling * tanh(x / ceiling)` with `ceiling = 0.5`.
6. Sum with dry input (plus bounded cross-channel spread) and write back to the ring buffer.

## Safety & Real-Time Guarantees
- Zero heap allocations, locks, or system calls in `processBlock()`.
- Ring buffers and state pre-allocated in `prepare()` and zero-initialized.
- `/fp:fast`-safe sanitization (`!(x >= -100.0 && x <= 100.0)` -> `0.0`).
- Final hard output safety clamp at `[-2.0, 2.0]` (`+6 dBFS`); no hidden output limiter/tanh.

## Parameter Record
| ID | Name | Range | Default | Skew Centre | Unit | Reason |
|---|---|---|---|---|---|---|
| `time` | Time | 1.0–2000.0 | 350.0 | 250.0 | ms | Fine control on short/slapback delays |
| `feedback` | Feedback | 0.0–100.0 | 45.0 | linear | % | Linear, capped at unity (`DSP_RULES.md` §7) |
| `mix` | Mix | 0.0–100.0 | 50.0 | linear | % | Parallel/insert delay balance |
| `biowarp` | Bio-Warp | 0.0–100.0 | 35.0 | linear | % | Organic delay-time LFO depth |
| `exo` | Exoskeleton | 0.0–100.0 | 25.0 | linear | % | Metallic ring-mod blend inside loop |
| `acid` | Acid | 0.0–100.0 | 20.0 | linear | % | Asymmetric loop drive/shaper |
| `damping` | Damping | 200.0–18000.0 | 6000.0 | 2000.0 | Hz | Perceptual HF roll-off inside loop |
| `spread` | Spread | 0.0–100.0 | 50.0 | linear | % | Stereo delay offset & cross-feed |

## Test Plan
- Standalone ASan+UBSan C++ test verifying:
  - Bounded output at min, default, and max parameters (including 100% feedback at 1 ms).
  - DC offset rejection inside feedback loop.
  - Non-NaN/Inf recovery after impulse/extreme input.
  - Both `float` and `double` processing paths.
- CMake configure and build of `XenomorphDelay` VST3 target (where toolchain/JUCE are available).
