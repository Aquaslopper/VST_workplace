# YoinReverb — Design Note & Safety Case

YOIN (*余韻* — the lingering resonance after a bell stops moving) is a digital reverb modeled on the tactile behavior of Japanese woodblock printing: damp washi paper receiving sumi ink, pigment bleeding across mulberry fibers, and macro-topologies inspired by twelve seasonal Hanafuda cards.

## 1. DSP Architecture & Signal Flow

1. **Pre-Delay & Early Reflections Lattice (The Registration Notch)**
   - Pre-delay ring buffer (up to 500 ms) holding pure negative space (*ma*).
   - 24-tap discrete multi-delay lattice calculating 1st- and 2nd-order acoustic reflections with irregular time and amplitude spacing across stereo channels (ITD).
   - Early reflection high-cut / edge filter (`early_soft`): smooth 1st-order lowpass filter simulating soft paper edge vs crisp woodblock outline.
   - Early level trim (`early_level`, -60 dB to 0 dB).

2. **Input Diffuser (Bokashi Diffuser)**
   - 4 nested Schroeder allpass filters in series per channel.
   - Delay lengths prime-spaced: 149, 223, 331, 467 samples (scaled with sample rate).
   - Diffusion coefficient mapped to `wash` (0.0 to 1.0).

3. **Sixteen-Block Feedback Delay Network (FDN)**
   - 16 mutually prime delay lines:
     Base lengths (at 44.1 kHz): 887, 997, 1087, 1181, 1297, 1409, 1523, 1627, 1753, 1877, 1999, 2131, 2273, 2411, 2557, 2699 samples.
     Lengths are scaled by `size` (0.2x to 1.8x) and sample rate.
   - Prime lengths eliminate common divisors and prevent metallic comb-filtering.
   - Fast Walsh-Hadamard Transform (16x16 FWHT): orthogonal matrix with scaling $1/\sqrt{16} = 0.25$ ensuring exact energy preservation without gain or loss.

4. **In-Loop Multi-Band Damping Network (The Absorbency of Paper)**
   - In-loop 1st-order highpass DC blocker (15 Hz) per feedback channel (MANDATORY per `docs/DSP_RULES.md` §3).
   - In-loop 3-band filter:
     - Low damping shelf / highpass crossover (`damp_low`, 20 Hz to 800 Hz) to prevent low-end mud accumulation.
     - Mid-body contour (`damp_mid`, -12 dB to +12 dB).
     - High-frequency damping slope (`damp_high`, 500 Hz to 20 kHz) simulating paper fiber absorption.
   - Cutoff frequencies strictly clamped to $\le 0.45 \times \text{sampleRate}$.
   - Filter internal state variables sanitized and clamped (`abs(s) <= 2.0`).

5. **Asynchronous Modulation & Cubic Interpolation (The Tremor of the Hand)**
   - 16 wandering LFOs with mutually irrational rates derived from `mod_rate` (0.05 to 5.0 Hz).
   - Cubic Hermite / Catmull-Rom fractional-delay interpolation: smooth non-boosting estimation between digital grid points.
   - Breaks up standing waves and provides organic pitch drift.

6. **Mineral Saturation / Soft-Clipping (Mineral Pigment)**
   - Inside each of the 16 feedback loops, immediately prior to matrix cross-feeding:
     $y = \text{softClip}(x \cdot g_i)$ where $g_i$ is the decay feedback gain ($g_i \le 0.995$).
   - Soft-clipper includes even-harmonic warmth controlled by `harmonics` (0% to 100%):
     $f(v) = \tanh(v + 0.2 \cdot h \cdot v^2)$ clamped strictly to $[-1.0, 1.0]$.
   - Physically bounds feedback product so loop energy can never blow up.

7. **Twelve Cards: Macro-Topology Morphing**
   - 12 selectable seasonal macro-topologies reconfiguring delay ratios, diffusion coefficient biases, damping profiles, and modulation depth:
     0. Matsu (Pine - Jan): Tight crystalline early reflections, crisp temple eaves.
     1. Ume (Plum - Feb): Delicate blossom reflections, gentle high absorption.
     2. Sakura (Cherry - Mar): Lush blooming diffusion, floating decay.
     3. Fuji (Wisteria - Apr): Cascading diffusion wash, gentle shimmer.
     4. Ayame (Iris - May): Serene reflections, rich low-mid balance.
     5. Botan (Peony - Jun): Sumptuous body, rich resonance contour.
     6. Hagi (Bush Clover - Jul): Fast transient breakup, intricate lattice.
     7. Susuki (Pampas Grass - Aug): Infinite moonlit late tail, deep saturation bloom.
     8. Kiku (Chrysanthemum - Sep): Golden sheen, crisp architectural separation.
     9. Momiji (Maple - Oct): Tight dry courtyard reflections, warm mid damping.
     10. Yanagi (Willow - Nov): Weeping pitch drift, dark rain-soaked twilight damping.
     11. Kiri (Paulownia - Dec): Noble density, deep velvety absorption.

8. **Stereo Output & Output Guard**
   - Dry / Wet mix via `dry_level` and `wet_level`.
   - Final per-sample hard safety clamp at `[-2.0, 2.0]` (`+6 dBFS`) at the very end of `processBlock()` (`AGENTS.md` §7). No unrequested master limiter or tanh.

---

## 2. Safety Case (docs/audio-safety.md)

1. **Topology & Gain Map**:
   - Pre-delay buffer: unity gain.
   - Early reflections: 24-tap sum normalized with total gain $\le 1.0$, trimmed by `early_level`.
   - Input diffusers: allpass filters with gain $= 1.0$.
   - FDN feedback loop: loop gain $g_i = 10^{-3 \cdot T_i / T_{60}} < 1.0$.
   - Hadamard matrix: unitary, scaled by $0.25$, gain $= 1.0$.
   - In-loop filters: passive shelving / damping with gain $\le 1.0$ at all frequencies.
   - In-loop soft-clipper: ceiling at $1.0$, saturates smoothly.
   - Net loop gain is strictly $< 1.0$ at all frequencies and settings.

2. **Loop-Energy Argument**:
   - Every single one of the 16 delay lines has an in-loop DC blocker (15 Hz) preventing DC integration.
   - The feedback product $(delayed \times g_i)$ is passed through the soft-clipper before summation.
   - Because $g_i < 1.0$, all in-loop filters have magnitude $\le 1.0$, and Hadamard scattering is unitary, total energy decreases on every circulation cycle.
   - When input ceases, output is guaranteed to decay exponentially to exact silence.

3. **Assumptions**:
   - Supported sample rates: 44.1 kHz to 192 kHz.
   - Supported block sizes: 1 to 8192 samples.
   - Single (`float`) and double (`double`) precision supported.
   - Mono and Stereo layouts supported.

4. **Worst Cases Considered**:
   - Full feedback (`decay` at 20 s), `harmonics` at 100%, `size` at minimum, maximum input (+0 dBFS step/noise).
   - Rapid parameter automation / sweeping of `size`, `decay`, and `card`.
   - Denormal and NaN/Inf input sanitization.

---

## 3. Parameter Record (docs/parameter-rules.md §7)

| ID | Name | Unit | Type | Range / Steps | Default | Mapping / Skew | DSP Meaning / Neutral |
|---|---|---|---|---|---|---|---|
| `pre_delay` | Pre-Delay | ms | Float | 0.0 to 250.0 ms | 20.0 ms | Skew centre 40.0 ms | Clean buffer negative space before wet signal |
| `early_level` | Early Level | dB | Float | -60.0 to 0.0 dB | -6.0 dB | Skew centre -12.0 dB | 24-tap early reflections mix gain |
| `early_soft` | Edge Softness | % | Float | 0.0 to 100.0 % | 50.0 % | Linear | Lowpass filter cutoff on early reflections |
| `wash` | Wash | % | Float | 0.0 to 100.0 % | 50.0 % | Linear | Allpass input diffuser smearing coefficient |
| `decay` | Decay | s | Float | 0.2 to 20.0 s | 2.5 s | Skew centre 2.5 s | FDN $T_{60}$ reverberation time |
| `size` | Size | % | Float | 20.0 to 100.0 % | 70.0 % | Linear | FDN delay line prime base length scaling |
| `damp_high` | High Damping | % | Float | 0.0 to 100.0 % | 50.0 % | Linear | In-loop high-frequency absorption |
| `damp_mid` | Mid Contour | % | Float | 0.0 to 100.0 % | 50.0 % | Linear | In-loop mid-body frequency contour |
| `damp_low` | Low Damping | % | Float | 0.0 to 100.0 % | 50.0 % | Linear | In-loop low-frequency bass trim |
| `harmonics` | Harmonics | % | Float | 0.0 to 100.0 % | 15.0 % | Linear | Mineral pigment saturation & even harmonics |
| `mod_depth` | Mod Depth | % | Float | 0.0 to 100.0 % | 25.0 % | Linear | Asynchronous LFO wander excursion |
| `mod_rate` | Mod Rate | Hz | Float | 0.05 to 5.00 Hz | 0.40 Hz | Skew centre 0.50 Hz | Base LFO drift frequency |
| `dry_level` | Dry | dB | Float | -60.0 to +6.0 dB | 0.0 dB | Skew centre -6.0 dB | Dry signal level |
| `wet_level` | Wet | dB | Float | -60.0 to +6.0 dB | 0.0 dB | Skew centre -6.0 dB | Reverb wet signal level |
| `card` | Card | Choice | Choice | 12 cards (Matsu to Kiri) | Matsu (0) | Discrete | Macro-topology configuration |

---

## 4. Real-Time Thread Safety

- Zero heap allocation in `processBlock()`: all delay lines, filter states, and buffers pre-allocated in `prepareToPlay()`.
- No locks, mutexes, file I/O, or system calls on audio thread.
- `juce::ScopedNoDenormals` active in all `processBlock()` calls.
- Parameters smoothed per sample or crossfaded.
