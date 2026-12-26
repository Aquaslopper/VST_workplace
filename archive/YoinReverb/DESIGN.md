# YoinReverb — Design & Safety Record

## 1. Overview
`YoinReverb` is a stereo algorithmic reverb inspired by Japanese woodblock printing on dampened washi paper (*yoin* — lingering resonance). It uses plain JUCE parameters (`addParameterGroup()` / `addParameter()`, **no `APVTS`**), keeps its DSP inside `PluginProcessor.h/.cpp` in `double` recursive precision, supports both `float` and `double` `processBlock()`, and renders its custom woodblock/Hanafuda UI in `YoinReverbEditor.h/.cpp` using the exact attached `background.png` and `twelve_cards.png` (exact copy of `12cards.png`, renamed solely so `juce_add_binary_data` emits a valid C++ identifier) binary assets.

## 2. Signal Flow
1. **Input sanitization**: Bitwise IEEE-754 finite guard (unaffected by `/fp:fast`) + hard clamp `[-16.0, 16.0]` on incoming samples. Mono inputs duplicate identically to internal stereo `(L, R)`.
2. **Stage I — The Registration Notch (Pre-Delay & 24-Tap Early Reflections)**:
   - Stereo `juce::dsp::DelayLine<double, Linear>` pre-delay (`0–250 ms`), exact zero-delay bypass at `0 ms`, exponentially glided delay time (`~25 ms`).
   - 24-tap unevenly spaced early-reflection lattice read from pre-delayed input (`juce::dsp::DelayLine<double, Linear>` via `popSample`), modeling first- and second-order reflections with per-tap ITD offsets (`0.05–0.45 ms`) and opposite-ear 1st-order TPT low-pass shadowing modulated by the `EDGE ↔ SOFT` control.
   - Tap gains are L1/energy-normalized (`sum |g_i| <= 1.0` per ear) so the ER stage cannot boost level.
3. **Stage II — Bokashi in Code (Input Diffuser & 16-Channel FDN)**:
   - Two stereo chains of 4 nested Schroeder all-pass diffusers (`juce::dsp::DelayLine<double, Linear>`), prime-spaced lengths, `|g| <= 0.68`, all-pass magnitude identically `1.0`. At `Wash = 0%`, exact bypass.
   - 16-channel Feedback Delay Network with mutually prime base lengths at 44.1 kHz: `{ 593, 719, 863, 1013, 1187, 1367, 1579, 1811, 2069, 2347, 2657, 2999, 3371, 3779, 4229, 4723 }` (`13.45–107.1 ms`), scaled physically in seconds across `44.1–192 kHz` (bar B2 rate invariance).
   - **Per-sample canonical feedback loop order (`docs/DSP_RULES.md` §§1–5)**:
     1. Read from masked ring buffer using **overshoot-clamped `double` Lagrange-3rd cubic interpolation** (monotonic clamp to `[min(s1, s2), max(s1, s2)]` guarantees zero amplitude boost).
     2. Normalized 1st-order high-pass **DC blocker** (`15 Hz`): `H(z) = ((1 + R) / 2) * (1 - z^-1) / (1 - R * z^-1)` (`H(1) = 0`, `|H(ω)| <= 1.0` for all `ω`).
     3. In-loop **3-band passive TPT damping network** (`|H(ω)| <= 1.0` strictly at every frequency and setting):
        - Low-shelf trim (1st-order TPT at `380 Hz`, `0` to `-18.0 dB` per pass).
        - Mid-body contour dip (2nd-order TPT SVF normalized bandpass subtraction at `1.2 kHz`, `Q = 0.71`, `0` to `-3.5 dB` per pass).
        - High-frequency damping slope (1st-order TPT LPF, `15 kHz` down to `1.8 kHz`, clamped to `[200 Hz, 0.45 * fs]`).
     4. Feedback gain `g_i = 10^(-3 * d_i / decaySeconds)` applied to the circulating sample, then passed through the **Mineral Pigment** C^1 soft-knee asymmetric clipper:
        - Static ceiling `c ∈ [0.42, 0.50]` (`-7.5` to `-6.0 dBFS`, tightening smoothly with `Harmonics` control).
        - Strictly linear (`0.000 dB` loss) below the knee (`kneeNeg = 0.72 * c`, `kneePos = (0.72 - 0.20 * harmonics) * c`) so quiet, mid-level, and card-sculpted FDN tails pass completely uncrushed.
        - Above the knee, smooth C^1 `tanh` saturation into `c`: `knee + (c - knee) * tanh((x - knee) / (c - knee))`.
        - Properties: `f(0) = 0`, C^1 smooth, `0 < f'(x) <= 1.0` everywhere, `|f(x)| <= |x|`, `|f(x)| < c <= 0.50`.
     5. **Orthogonal 16×16 scattering matrix** (fast Walsh-Hadamard transform scaled by `1/4 = 0.25`, followed by card-driven lossless 2D Givens orthogonal rotations `R(theta)`). Strictly unitary (`||R(theta) * H||_2 == 1.000` for every card and every morph position — zero mid-morph energy loss!).
     6. Sum with diffused input (orthonormal `1/sqrt(8)` injection) and write back clamped to `[-2.0, 2.0]`.
4. **Stage III — Asynchronous Modulation**:
   - Each of the 16 lines has an independent dual-sine incommensurate drifting LFO (`double` phase, rate multipliers `0.63–1.41`, secondary ratio `0.6180339887...`), ticking at the absolute sample index (bar B1 partition invariant). Excursion `0–3.5 ms` scaled by card multiplier, strictly clamped inside buffer margin.
5. **Stage IV — Output Mix & Final Safety Clamp**:
   - Balanced orthonormal stereo readout from the 16 FDN lines (`1/sqrt(8)` scaling) summed with Early Reflections (`earlyLevel`).
   - Exact-endpoint linear `Dry` and `Wet` gains smoothed over `20 ms`. At `Dry = 100%, Wet = 0%`, output equals sanitized dry input bit-for-bit.
   - Final mandatory hard safety clamp at **`[-2.0, 2.0]` (`+6 dBFS`)** with bitwise finite guard. **No hidden output limiter, `tanh`, or makeup gain on the master bus.**

## 3. Twelve Hanafuda Cards (Macro-Topology Morphing)
Exact 12-card order matching `assets/twelve_cards.png`:
0. Jan · Matsu · Pine (tight crystalline eaves)
1. Feb · Ume · Plum (brisk courtyard bloom)
2. Mar · Sakura · Cherry (airy spring hall)
3. Apr · Fuji · Wisteria (fluid hanging canopy)
4. May · Ayame · Iris (clear pond focus)
5. Jun · Botan · Peony (warm interior chamber)
6. Jul · Hagi · Bush Clover (soft dusk rolloff)
7. Aug · Susuki · Pampas Grass (vast moonlit tail)
8. Sep · Kiku · Chrysanthemum (balanced temple sanctuary)
9. Oct · Momiji · Maple (dry courtyard early reflections)
10. Nov · Yanagi · Willow in Rain (wide wash, weeping drift, heavy darkening)
11. Dec · Kiri · Paulownia (hushed winter indigo)

Card A and Card B are blended by `Card Morph (0–100%)` smoothly over `40 ms` (interpolation of ER scale, ER edge bias, FDN delay scale, per-line prime ratio offsets `[0.88, 1.14]`, wash multiplier, high/low damping biases, modulation depth multiplier, and orthogonal matrix blend).

## 4. Parameter Record (`docs/parameter-rules.md` §7)
XML root tag: `"yoinreverb"` (`version="1"`). All IDs frozen at v1.

| ID | Name | Unit | Type | Range (step) | Default | Mapping / Reason | Smoothing |
|---|---|---|---|---|---|---|---|
| `predelay` | Pre-Delay | `ms` | Float | `0.0–250.0` (`0.1`) | `20.0 ms` [DESIGN] | Power skew centre `40.0` (fine short ma timing) | 20 ms ramp + 25 ms delay glide |
| `earlyLevel` | Early Level | `%` | Float | `0.0–100.0` (`0.1`) | `50.0 %` [DESIGN] | Linear; exact 0 branch | 20 ms `SmoothedValue<double>` |
| `earlyEdge` | Edge / Soft | `%` | Float | `0.0–100.0` (`0.1`) | `40.0 %` [DESIGN] | Linear (`0%` crisp, `100%` soft shadowed) | 20 ms `SmoothedValue<double>` |
| `wash` | Wash | `%` | Float | `0.0–100.0` (`0.1`) | `65.0 %` [DESIGN] | Linear (`g = min(0.68, 0.65 * wash * cardWash)`) | 20 ms `SmoothedValue<double>` |
| `decay` | Decay | `s` | Float | `0.20–12.00` (`0.01`) | `2.80 s` [DESIGN] | Power skew centre `2.20` (fine room/chamber range) | 20 ms `SmoothedValue<double>` |
| `size` | Size | `%` | Float | `50.0–200.0` (`0.1`) | `100.0 %` [DESIGN] | Linear (`100%` = nominal prime lengths) | 25 ms delay glide |
| `dampHigh` | High Damping | `%` | Float | `0.0–100.0` (`0.1`) | `45.0 %` [DESIGN] | Linear (`15 kHz -> 1.8 kHz` LPF damping) | 20 ms `SmoothedValue<double>` |
| `dampMid` | Mid Damping | `%` | Float | `0.0–100.0` (`0.1`) | `20.0 %` [DESIGN] | Linear (`0 -> -3.5 dB` dip at `1.2 kHz`) | 20 ms `SmoothedValue<double>` |
| `dampLow` | Low Damping | `%` | Float | `0.0–100.0` (`0.1`) | `30.0 %` [DESIGN] | Linear (`0 -> -18.0 dB` low shelf below `380 Hz`) | 20 ms `SmoothedValue<double>` |
| `harmonics` | Harmonics | `%` | Float | `0.0–100.0` (`0.1`) | `20.0 %` [DESIGN] | Linear (Mineral Pigment even-harmonic soft-clip) | 20 ms `SmoothedValue<double>` |
| `modDepth` | Mod Depth | `%` | Float | `0.0–100.0` (`0.1`) | `25.0 %` [DESIGN] | Linear (`0–3.5 ms` base excursion; exact 0) | 20 ms `SmoothedValue<double>` |
| `modRate` | Mod Rate | `Hz` | Float | `0.05–3.00` (`0.01`) | `0.45 Hz` [DESIGN] | Power skew centre `0.45` (fine slow wind drift) | 20 ms `SmoothedValue<double>` |
| `dry` | Dry | `%` | Float | `0.0–100.0` (`0.1`) | `100.0 %` [DESIGN] | Linear; exact 0/1 endpoints | 20 ms `SmoothedValue<double>` |
| `wet` | Wet | `%` | Float | `0.0–100.0` (`0.1`) | `35.0 %` [DESIGN] | Linear; exact 0/1 endpoints | 20 ms `SmoothedValue<double>` |
| `cardA` | Card A | — | Choice | 12 items (0–11) | `0` (Jan Matsu) [DESIGN] | Discrete; list order frozen | 40 ms topology crossfade |
| `cardB` | Card B | — | Choice | 12 items (0–11) | `7` (Aug Susuki) [DESIGN] | Discrete; list order frozen | 40 ms topology crossfade |
| `cardMorph` | Card Morph | `%` | Float | `0.0–100.0` (`0.1`) | `0.0 %` [DESIGN] | Linear (`0%` = pure Card A, `100%` = pure Card B) | 40 ms `SmoothedValue<double>` |

## 5. Audio Safety Case (`docs/audio-safety.md` §2)
- **Gain/energy map**: Zero internal paths exceed unity gain. ER tap sums are normalized (`<= 1.0`). Schroeder all-pass filters satisfy `|H| == 1.0`. FDN normalized DC blocker satisfies `|H| <= 1.0` (`H(1) = 0`). In-loop 3-band damping cascade satisfies `|H| <= 1.0` at all frequencies. Orthogonal matrix convex blend satisfies `||M||_2 <= 1.0`. Mineral Pigment saturator satisfies `|f'(x)| <= 1.0`, `|f(x)| <= |x|`, and `|f(x)| < c <= 0.5`. Delay feedback gain `g_i = 10^(-3 * d_i / decay)` is strictly `< 1.0` for all `decay >= 0.20 s` and all `d_i > 0`.
- **Loop-energy proof**: By sub-multiplicativity of operator norms, per-cycle loop gain is strictly `< max_i g_i < 1.0` at every frequency, amplitude, sample rate, card, and morph setting. Self-oscillation and runaway are mathematically impossible.
- **State & hostile input handling**: Zero-initialized in constructor and `prepareToPlay()`/`releaseResources()`. Bitwise finite guard rejects NaN/Inf even under `/fp:fast`. Recursive states clamped to `[-2.0, 2.0]`. Loaded XML state values clamped and validated before use.
- **Assumptions & residual risks**: Supports mono/stereo in-out at `44.1–192 kHz` (also safe at non-standard rates by clamping cutoffs to `<= 0.45 * fs` and buffer sizes dynamically). Downstream monitor/PA analog gain is outside plugin control; digital output is strictly hard-clamped at `[-2.0, 2.0]` (`+6 dBFS`).
- **Verification**: ASan+UBSan headless suite exercises impulse, sine, noise, DC step, hostile finite/NaN/Inf inputs, decay gate to silence, DC mean, endpoints, random automation, corrupt XML state round-trip, mono/stereo, float/double, block partition invariance (B1), rate invariance 44.1–192 kHz (B2), reset-equals-fresh, zero-length/oversized blocks, and allocation trap during `processBlock()`.
