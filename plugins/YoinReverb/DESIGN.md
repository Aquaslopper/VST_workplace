# YoinReverb — Design Note, Parameter Record & Safety Case

Written before any `.cpp` (`docs/agent-workflow.md` §5). This document is the
per-plugin parameter record (`docs/parameter-rules.md` §7) and the written
safety case (`docs/audio-safety.md`). All plugin files live inside
`plugins/YoinReverb/`.

## 1. Overview & Architecture

`YoinReverb` (*余韻* — the lingering resonance after a bell stops moving) is a
stereo algorithmic reverb plugin inspired by Japanese woodblock printing
(*mokuhanga*) and damp kozo washi paper.

Signal flow (per sample, stereo in → stereo out):

1. **Input Sanitization & Dry Capture**: Finite range check
   (`v >= -100.0 && v <= 100.0`, else `0.0`; never `std::isnan` under
   `/fp:fast`, `AGENTS.md` §7). Dry signal is preserved for the final mix.
2. **Stage I — Registration Notch (Pre-Delay & 24-Tap Early Reflections)**:
   - Stereo pre-delay buffer (`0–250 ms`, smoothed glide, linear interpolation).
   - Discrete 24-tap early reflection lattice (12 L, 12 R) with mutually uneven
     prime-scaled reflection times, Interaural Time Differences (ITD), and
     gentle 1-pole low-pass shadowing (`Edge` parameter: `0%` crisp cedar/stone
     to `100%` soft shoji/kozo).
   - Scaled by `Early Level` (`-24 dB` to `+6 dB`, `-inf` at bottom if needed;
     kept linear-dB `[-24, +6]` with default `-6.0 dB` matching mockup).
   - Early reflections feed both the wet sum and (gently) the late diffuser.
3. **Stage II — Bokashi in Code (Input Diffuser & 16-Channel FDN)**:
   - **Input Diffuser**: 4-stage cascaded Schroeder all-pass filters per stereo
     channel with mutually prime delay lengths and `Wash` (`0–100%`) controlling
     all-pass feedback coefficient `g ∈ [0.0, 0.72]` (strictly `< 1.0`,
     all-pass magnitude unity).
   - **16-Channel Feedback Delay Network (FDN)**:
     - 16 mutually prime base delay lengths (scaled by `Size` `10–100%` and
       active Hanafuda card macro ratios, clamped to `[16, maxDelaySamples]`).
     - Per-line **asynchronous wandering LFO** (16 independent prime-ratio drift
       rates around `Mod Rate`, depth controlled by `Mod Depth` `0–100%`, max
       excursion `±1.8 ms` so read pointers stay well inside buffer headroom).
     - **Cubic fractional-delay interpolation** (Catmull-Rom / 4-point Hermite
       with bounded overshoot guard: read output is clamped to `[-2.0, 2.0]` so
       cubic overshoot can never exceed the state ceiling).
4. **Stage III — Absorbency of Paper (In-Loop 3-Band Damping & DC Blocker)**:
   - Inside every one of the 16 FDN loops, in canonical order:
     1. **1st-order High-Pass DC Blocker** at `15 Hz` (`docs/DSP_RULES.md` §3).
     2. **3-Band Damping Network** (state-clamped to `±2.0`):
        - Low-shelf / low-band attenuation around `120 Hz` (`Damp Low`: `-12..0 dB`, default `-0.5 dB`).
        - Mid-band body contour around `1 kHz` (`Damp Mid`: `-12..0 dB`, default `-1.0 dB`).
        - High-frequency damping slope around `8 kHz` (`Damp High`: `-18..0 dB`, default `-3.2 dB`).
        All three bands are **strictly attenuating (`≤ 0 dB`, gain ≤ 1.0)** so
        the in-loop filter can never boost energy at any frequency.
     3. **Decay Gain**: Computed per line from `Decay` (`0.2–20.0 s`, default
        `3.8 s`) and each line's current delay length `T_i`:
        `g_i = 10^(-3 * T_i / RT60)`, hard-capped at `0.996` (never ≥ 1.0).
5. **Stage IV — Mineral Pigment Soft-Clipper & Hadamard Scattering Matrix**:
   - **Mineral Pigment** (`0–100%`, default `28%`): Gentle asymmetric/even-order
     + odd-order soft-clipper applied to the feedback product *before* the
     Hadamard matrix. At `0%`, pure safety soft-clipper
     `0.85 * tanh(x / 0.85)`. As `Pigment` increases, blends in a subtle
     DC-compensated even-harmonic warm saturation `(tanh(drive*(x + b)) - tanh(drive*b)) / drive`
     followed by the static ceiling `0.85 * tanh(u / 0.85)`. Because the
     in-loop DC blocker follows every cycle and the outer static ceiling bounds
     every line strictly to `(-0.85, +0.85)`, feedback energy is strictly
     bounded.
   - **16×16 Normalized Hadamard Matrix** (`H_16 / 4`): Fast Walsh-Hadamard
     Transform (FWHT) in `O(N log N)` (`16 * 4 = 64` adds/subs, then `* 0.25`).
     `H_16 / 4` is **exact orthogonal** (`||H x||_2 = ||x||_2`, singular values
     all `1.0`).
   - Output stereo tap sums alternating-polarity FDN channels into L and R
     (scaled by `1 / sqrt(8)` so stereo output energy matches input energy).
6. **Stage V — The Twelve Cards (Macro-Topology Morphing)**:
   - 12 Hanafuda cards (`card` choice `0..11`, default `10` = *Nov: Yanagi /
     Willow in Rain* matching mockup).
   - Each card defines a musical macro-topology: delay-length ratio profile,
     Hadamard cross-feed blend (between identity and full `H_16 / 4` via
     orthogonal Givens/energy-preserving crossfade), damping tilt, diffuser
     density bias, and modulation drift character.
   - Discrete card selection is crossfaded smoothly via 20 ms smoothers on all
     derived continuous targets (never snapping delay pointers or gains).
7. **Output Mix & Mandatory Safety Clamp**:
   - `Mix` (`0–100%`, default `62%` matching mockup): Linear crossfade
     `(1 - mix) * dry + mix * wet`. At `0%`, bit-exact dry (by branch).
     At `100%`, pure wet (dry term exactly `0.0`).
   - Bypass (`active` bool, default `ON`): Smoothly crossfaded or clean bypass.
   - **Mandatory final per-sample hard clamp `[-2.0, 2.0]`** on both float and
     double `processBlock` paths (`AGENTS.md` §7). No hidden master limiter or
     `tanh` on the output bus.

## 2. Written Safety Case (`docs/audio-safety.md`)

### Topology & Gain Map
- **Input**: Sanitized to `[-100, 100]` (non-finite/extreme → `0.0`).
- **Pre-Delay**: Unity gain linear read.
- **24-Tap Early Reflections**: Tap weights normalized so `sum(|w_k|) <= 1.0`,
  scaled by `Early Level` (`≤ +6 dB` = `2.0`), then `0.25` into FDN input.
- **Input Diffuser**: 4 cascaded Schroeder all-pass filters with `|g| <= 0.72`;
  all-pass transfer function has `|H(e^{jω})| = 1.0` at all frequencies; state
  clamped to `±2.0`.
- **16-Channel FDN Loop**:
  - Loop gain per line `g_i <= 0.996 < 1.0`.
  - 3-band damping filter has `|H_damp(e^{jω})| <= 1.0` at all frequencies
    (all three bands strictly `<= 0 dB`).
  - In-loop 15 Hz DC blocker has `|H_dc(e^{jω})| <= 1.0` and zero gain at DC.
  - Static soft-clipper `0.85 * tanh(x / 0.85)` bounds every line output to
    `(-0.85, +0.85)` before the Hadamard matrix.
  - Normalized Hadamard matrix `H_16 / 4` is unitary (`||H||_2 = 1.0`).
  - **Loop-Energy Proof**: In the `L_2` norm across the 16 channels,
    `||H * clip(g * D(x))||_2 <= ||clip(g * D(x))||_2 <= 0.996 * ||x||_2` in
    the linear region, and strictly bounded by `sqrt(16) * 0.85 = 3.4` in `L_2`
    even under continuous full-scale noise injection. Per-line write is clamped
    to `[-2.0, 2.0]`. Therefore the FDN is **strictly BIBO stable** and cannot
    diverge, self-oscillate to infinity, or accumulate DC at any parameter
    setting or sample rate (`8–192 kHz`).
- **Output**: `(1 - mix) * dry + mix * wet`, followed by final hard clamp
  `[-2.0, 2.0]`.

### Assumptions & Worst-Case Conditions Tested
- Worst cases: `Decay = 20.0 s`, `Size = 10%` (shortest prime delays),
  `Wash = 100%`, `Damp High/Mid/Low = 0 dB`, `Pigment = 100%`,
  `Mod Depth = 100%`, `Mod Rate = 4.0 Hz`, `Early Level = +6 dB`, `Mix = 100%`,
  driven by full-scale white noise, DC (`+0.5`), and hostile NaN/Inf/`±1e6`
  at `8 kHz`, `44.1 kHz`, `48 kHz`, `96 kHz`, and `192 kHz`.
- Pre-set thresholds:
  - Output peak `<= 2.0` on every sample in every test.
  - Zero non-finite samples.
  - Zero heap allocations inside `processBlock`.
  - Settled DC mean `< 0.05` at `Mix = 100%`.
  - Block-size partition invariance (B1) and reset-equals-fresh.

### Residual Risks
- Downstream host gain or monitoring level is outside plugin control; the
  `[-2.0, 2.0]` (`+6.02 dBFS`) hard clamp protects against runaway DSP bugs
  while preserving floating-point headroom.

## 3. Parameter Record (`docs/parameter-rules.md` §7)

XML root tag: `yoinreverb`. All IDs use `ParameterID(id, 1)` and are frozen.
Every `AudioParameterFloat` carries `withLabel`, `withStringFromValueFunction`,
and `withValueFromStringFunction`.

| ID | Name / Unit | Type | Range + step | Default | Mapping | DSP Meaning | Smoothing |
|---|---|---|---|---|---|---|---|
| `predelay` | Pre-Delay / `ms` | Float | 0–250 ms, step 0.1 | 32.0 ms | Power skew, centre 40 ms | Pre-delay time before ER & late tank | 20 ms smoother |
| `early_level` | Early Level / `dB` | Float | -24–+6 dB, step 0.1 | -6.0 dB | Linear in dB | 24-tap Early Reflections level | 20 ms smoother |
| `edge` | Edge / `%` | Float | 0–100 %, step 0.1 | 75.0 % | Linear | ER low-pass shadowing (`0%` crisp → `100%` soft) | 20 ms smoother |
| `wash` | Wash / `%` | Float | 0–100 %, step 0.1 | 64.0 % | Linear | Input Schroeder all-pass diffusion depth | 20 ms smoother |
| `decay` | Decay / `s` | Float | 0.2–20.0 s, step 0.01 | 3.8 s | Power skew, centre 3.0 s | FDN RT60 decay time | 20 ms smoother |
| `size` | Size / `%` | Float | 10–100 %, step 0.1 | 55.0 % | Linear | FDN prime delay scale (Small Room → Vast Hall) | 20 ms smoother |
| `damp_high` | Damp High / `dB` | Float | -18–0 dB, step 0.1 | -3.2 dB | Linear in dB | In-loop high-frequency damping @ 8 kHz | 20 ms smoother |
| `damp_mid` | Damp Mid / `dB` | Float | -12–0 dB, step 0.1 | -1.0 dB | Linear in dB | In-loop mid-band contour @ 1 kHz | 20 ms smoother |
| `damp_low` | Damp Low / `dB` | Float | -12–0 dB, step 0.1 | -0.5 dB | Linear in dB | In-loop low-frequency damping @ 120 Hz | 20 ms smoother |
| `pigment` | Mineral Pigment / `%` | Float | 0–100 %, step 0.1 | 28.0 % | Linear | In-loop soft-clip / even-harmonic warmth | 20 ms smoother |
| `mod_depth` | Mod Depth / `%` | Float | 0–100 %, step 0.1 | 22.0 % | Linear | Asynchronous FDN LFO modulation depth | 20 ms smoother |
| `mod_rate` | Mod Rate / `Hz` | Float | 0.05–4.0 Hz, step 0.01 | 0.42 Hz | Power skew, centre 0.5 Hz | Asynchronous FDN LFO drift rate | 20 ms smoother |
| `mix` | Mix / `%` | Float | 0–100 %, step 0.1 | 62.0 % | Linear | Dry/wet crossfade (0% bit-exact dry, 100% pure wet) | 20 ms smoother |
| `card` | Twelve Cards / choice | Choice | 12 Hanafuda cards (Jan–Dec) | 10 (Nov: Yanagi) | Stepped | Macro-topology morphing (ratios, cross-feed, damping) | Derived targets smoothed 20 ms |
| `active` | Active / — | Bool | on/off | on | Discrete | Master bypass toggle (`ON` in top bar) | 10 ms crossfade |

## 4. Custom Editor (`YoinReverbEditor.h/.cpp`)

Faithful 1:1 recreation of the supplied YOIN mockup:
- Fixed canvas `1200 × 800` (3:2 ratio matching the mockup).
- Background: generated `yoin_bg.png` washi paper & woodblock texture baked
  into `YoinReverbAssets` binary data.
- Top dark-wood bar: `YOIN / — 余韻 —` cartouche, cherry blossom branch,
  `YOIN — REVERB` title, preset selector (`Preset: Willow in Rain ▼`), `A|B`
  comparison toggle, folder/save button, `ON` power pill, and
  `VST3 | 48kHz | v1.0` status strip.
- Three washi panels:
  - **I. The Registration Notch**: woodblock stamp icon, `PRE-DELAY` (`32 ms`),
    `EARLY LEVEL` (`-6.0 dB`), 24-tap Early Reflections stereo impulse plot
    (`L • • • R`, `cedar • shoji • stone lantern • ITD spread`), `EDGE: SOFT`
    horizontal slider.
  - **II. Bokashi in Code**: large ink-wash `WASH` (`64%`), `DECAY` (`3.8 s`),
    `SIZE` (`55% MEDIUM HALL`), 16-node Hadamard scattering diagram
    (`cross-feed -> orthogonal scattering`, `FDN ×16`).
  - **III. Absorbency of Paper**: `DAMPING` `HIGH` (`-3.2 dB @ 8k`), `MID`
    (`-1.0 dB @ 1k`), `LOW` (`-0.5 dB @ 120Hz`) horizontal sliders with ink
    droplet icons, `MINERAL PIGMENT` (`28%`, `soft-clip / even harmonics`),
    `MODULATION` `DEPTH` (`22%`) & `RATE` (`0.42 Hz`), `MIX` (`DRY — 62% — WET`)
    horizontal slider + live stereo tail/waveform display (`L`..`R`).
- Bottom panel **V. The Twelve Cards — Macro-Topology Morphing**: 12 clickable
  illustrated Hanafuda cards (`JAN MATSU` through `DEC PAULOWNIA`) with active
  card elevation/highlight glow and right-click context menu on every parameter
  control for full DAW compatibility (`getHostContext()->getContextMenuForParameter`).
