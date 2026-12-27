# HelioDome — Design & Audio Safety Case

**Product Name:** `HelioDome`  
**Plugin Code:** `Hldm`  
**Category:** VST3 Stereo / Mono Audio Effect (`Fx`)  
**Architecture:** Non-APVTS `juce::AudioProcessor` + custom hardware editor built on `BasePluginEditor(CustomPanel{})` (`PluginUI`)

---

## 1. Concept & Online DSP Provenance

**HelioDome** is a stereo **Quadrature Dome Frequency Shifter & Spiral Feedback Echo** inspired by Harald Bode's 1968 *1630 Frequency Shifter* and classic studio frequency-shifted delay networks. Unlike pitch shifters (which scale harmonics by ratios $2^{\Delta s / 12}$), HelioDome shifts every partial by a linear offset $\pm \Delta f\text{ Hz}$ via Single-Sideband (SSB) quadrature modulation, producing:

- **Endless Shepard / Barberpole Phasing** ($\pm 0.05\text{–}5\text{ Hz}$ blended with dry signal),
- **Zero-Wobble Stereo Micro-Detune Chorusing** (opposing $\pm\text{Hz}$ Left/Right offsets and Dual USB/LSB split),
- **Harmonic-to-Inharmonic Bode Spiral Echoes** (`In-Loop` routing shifts each echo repeat by an additional $\pm \Delta f\text{ Hz}$),
- **Clangorous West-Coast Metallic Bells & Ring-Mod Textures** ($\pm 200\text{–}2000\text{ Hz}$).

### External Online Sources Consulted

1. **Emilie Gillet — Mutable Instruments `warps`** (`https://github.com/pichenettes/eurorack`, MIT License):
   - `warps/dsp/quadrature_transform.h`: Dual-branch cascaded 1st-order allpass Hilbert transformer $y[n] = c \cdot (x[n] - y[n-1]) + x[n-1]$.
   - `warps/resources/lookup_tables.py` (citing Sean Costello's Csound `hilbert` opcode / Bernie Hutchins' *Electronotes* 12-pole 90° phase-differencing network): analog prototype pole frequencies
     $$f_k \in \{0.3609, 1.2524, 2.7412, 5.5671, 11.1573, 22.3423, 44.7581, 89.6271, 179.6242, 364.7914, 798.4578, 2770.1114\}$$
     mapped sample-rate-invariantly via the bilinear transform $\alpha_k = \frac{15 \pi f_k}{f_s}$, $p_k = \frac{1 - \alpha_k}{1 + \alpha_k}$, $c_k = -p_k$, alternating even indices to the In-Phase ($I$) branch and odd indices to the Quadrature ($Q$) branch (6 stages per branch, 12 poles total).
2. **JUCE `8.0.18-security` Pinned Source** (`https://github.com/juce-framework/JUCE`, tag `8.0.18-security`):
   - `juce_core/maths/juce_NormalisableRange.h`: verified power-law skew and `symmetricSkew` formulas.
   - `juce_dsp/processors/juce_DelayLine.h`: verified `DelayLineInterpolationTypes::Linear` convex two-point interpolation $v_1 + d_f (v_2 - v_1)$ with non-boosting weights $(1 - d_f) + d_f = 1$.
   - `juce_dsp/processors/juce_StateVariableTPTFilter.h`: verified Vadim Zavalishin TPT SVF with Butterworth flat point $Q = 1 / \sqrt{2}$.

---

## 2. Signal Topology & Gain Map

### 2.1 Input Sanitisation & Dry Path
1. Each input sample is checked via bitwise IEEE-754 exponent inspection (`(std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL`, safe under MSVC `/fp:fast`). Non-finite inputs map to `0.0`.
2. Dry signal `dryL, dryR` is preserved linearly without hidden compression or `tanh` limiting so signals in $(1.0, 2.0)$ retain full floating-point headroom at `Mix = 0 %`, `Output = 0 dB`.
3. Wet excitation input is clamped to `[-16.0, 16.0]` before entering the wet chain.

### 2.2 Pre-Loop Harmonic Drive (Outside Feedback Loop)
- Located strictly **ahead** of the feedback loop so saturation pre-gain never enters loop gain.
- At `Drive == 0 %`: exact linear unity (`y = x`) by branch.
- At `Drive > 0 %`: `preGain = 10^(12.0 * driveUnit / 20.0)` (up to `+12 dB`, `3.981x`), `shaped = std::tanh(preGain * x) / std::tanh(preGain)` blended smoothly at `driveUnit -> 0` and soft-bounded to `[-1.0, 1.0]` (`|std::tanh(preGain * x)| <= 1.0`: we use `y = std::tanh(preGain * x) * normFactor` where `normFactor = 1.0 / std::max(1.0, std::tanh(preGain))` wait — note `tanh(g) < 1` for finite `g`, so `1 / tanh(g) > 1` only for `g < atanh(...)`; specifically `y = std::tanh(preGain * x)` has small-signal gain `preGain` (`0..+12 dB` documented harmonic drive) and hard output ceiling `±1.0` (`0 dBFS`)!). To ensure `Drive -> 0 %` is smooth without a step jump at `0 %`, we define `g = 1.0 + 3.0 * driveUnit` (`+0 dB` to `+12.04 dB`):
  - Exact `driveUnit == 0.0`: `y = x` by branch.
  - `driveUnit > 0.0`: `y = (1.0 - driveUnit) * x + driveUnit * std::tanh(g * x)`. At `driveUnit = 0` both branches equal `x`; at `driveUnit = 1`, peak output is `<= 1.0` (`0 dBFS`) and small-signal gain is `4.0` (`+12.04 dB`, explicitly documented here per `docs/audio-safety.md` §1.2).

### 2.3 Quadrature Hilbert Dome SSB Frequency Shifter
- 12-pole allpass dome splits input $x$ into $I$ (6 cascaded 1st-order allpasses) and $Q$ (6 cascaded 1st-order allpasses). Since $\alpha_k > 0$ for every $f_s > 0$, $|p_k| < 1$ unconditionally and $|H_{\text{ap}}(e^{j\omega})| \equiv 1.0$ at all frequencies.
- Quadrature local oscillator per channel (`double` phase in $[0, 1)$):
  - `fShiftL = baseShiftHz + detuneHz`, `fShiftR = baseShiftHz - detuneHz` (in mono layout, `detuneHz` is not applied so mono remains pure `baseShiftHz`).
  - Exact neutral branch: when `baseShiftHz == 0.0 && detuneHz == 0.0`, phase increments are `0.0`.
- Sideband recombination with explicit passband equiripple normalisation **`kSsbNorm = 0.985`** (`-0.131 dB`; branch $Q$ leads branch $I$ by $+90^\circ$):
  - `usb = kSsbNorm * (I * cos(2*pi*phase) + Q * sin(2*pi*phase))`
  - `lsb = kSsbNorm * (I * cos(2*pi*phase) - Q * sin(2*pi*phase))`
  - `ring = kSsbNorm * (I * cos(2*pi*phase))`
  - Mode weights (`Upper`, `Lower`, `Dual` [L=USB, R=LSB], `Ring`) are crossfaded over `10 ms` with convex weights $\sum_m w_m = 1.0, w_m \ge 0$ so switching sidebands never clicks or boosts amplitude.

### 2.4 Canonical Feedback Delay Loop (`docs/DSP_RULES.md` §§1–5)
Routing crossfade `routeInLoop` (`10 ms` linear ramp in $[0, 1]$, `1.0` = `In-Loop`, `0.0` = `Pre-Echo`):
- `excite = (1.0 - routeInLoop) * shiftPre(drivenInput) + routeInLoop * drivenInput`.
- Per-sample loop order on each channel ($L, R$):
  1. **Read from `juce::dsp::DelayLine<double, Linear>`** at smoothed delay time:
     - Target delay time smoothed by a 1st-order `20 Hz` lowpass (`DSP_RULES.md` §5 pitch-glide mode) plus quadrature tape wow/flutter modulation (`±3.0 ms * modDepthUnit`, `0.0` exact at `Mod Depth == 0 %`), clamped to `[1.0, maxDelaySamples - 4.0]`.
     - Stereo Ping-Pong cross-feed (`pingCross` ramped over `10 ms` in $[0, 1]$):
       `tapL = (1.0 - pingCross) * rawTapL + pingCross * rawTapR`,
       `tapR = (1.0 - pingCross) * rawTapR + pingCross * rawTapL` (convex: $(1 - c) + c = 1.0$).
  2. **In-loop 1st-order DC blocker (`18 Hz`)**:
     - $R = e^{-2\pi \cdot 18 / f_s}$, passband gain $g_{\text{dc}} = \frac{1 + R}{2}$:
       $$y[n] = g_{\text{dc}} (x[n] - x[n-1]) + R \, y[n-1]$$
     - Exact $H(1) = 0$ at DC and $|H(e^{j\omega})| \le 1.0$ strictly for all $\omega \in [0, \pi]$.
  3. **In-loop band-limiting & damping filters**:
     - Fixed 1st-order ultrasonic anti-runaway lowpass at $f_{\text{anti}} = \min(12000\text{ Hz}, 0.35 f_s)$ (`DSP_RULES.md` §3: prevents 2 kHz / ultrasonic runaway at `1 ms` delay).
     - `juce::dsp::StateVariableTPTFilter<double>` highpass (`HPF`, $Q = 1/\sqrt{2}$, cutoff clamped to $[20\text{ Hz}, 0.40 f_s]$) and lowpass (`LPF`, $Q = 1/\sqrt{2}$, cutoff clamped to $[800\text{ Hz}, 0.42 f_s]$). Filter outputs and internal states are sanitised and bounded to `[-2.0, 2.0]` (`DSP_RULES.md` §4).
  4. **In-loop Dome Shifter path**:
     - `loopShifted = shiftLoop(damped)`
     - `circulating = (1.0 - routeInLoop) * damped + routeInLoop * loopShifted` (convex blend: $(1 - r) + r = 1.0$).
  5. **Soft-clipper on the feedback product (`DSP_RULES.md` §2)**:
     - `feedbackGain` in `[0.0, 1.0]` (`0 %` exact `0.0` by branch; maximum `100 %` = `1.0` per `DSP_RULES.md` §7).
     - Static ceiling $C = 0.45$ (`-6.94 dBFS`):
       $$\text{fbSample} = 0.45 \cdot \tanh\!\left(\frac{\text{circulating} \cdot \text{feedbackGain}}{0.45}\right)$$
       Slope at origin is $0.45 \cdot (1 / 0.45) = 1.0$ (unwarped physical feedback gain), $|\text{fbSample}| < |\text{circulating} \cdot \text{feedbackGain}|$ for all nonzero signals, and $|\text{fbSample}| < 0.45$ unconditionally.
  6. **Sum with excitation & write to ring buffer**:
     - `writeSample = clamp(excite + fbSample, -2.0, 2.0)` pushed into `DelayLine`.

### 2.5 Wet Output, Width, Mix, Output Gain & Final Guard
- Wet signal combines immediate zero-latency shifted/echo signal cleanly:
  - In `In-Loop` mode with `Time` delay, wet output is `circulating` when `Delay > 0`? Wait — let's make sure HelioDome ALSO works as an immediate frequency shifter / barberpole phaser AND spiral echo!
  - Specifically: in `Pre-Echo` mode, `excite` is already shifted; if `Feedback == 0` and `Time == 1 ms`, `circulating` has `1 ms` delay, OR what is wet output in a classic Bode Spiral Echo (like Valhalla FreqEcho)?
    In Valhalla FreqEcho / Moog 1630 Echo:
     Input $\to$ Delay Line $\to$ Bode Frequency Shifter $\to$ Wet Output (and fed back into Delay Line)!
    Notice why that topology is GENIUS:
    - Repeat 1 (at $1 \times T_{\text{delay}}$) is shifted by $1 \times \Delta f$!
    - Repeat 2 (at $2 \times T_{\text{delay}}$) is shifted by $2 \times \Delta f$!
    - Repeat $N$ (at $N \times T_{\text{delay}}$) is shifted by $N \times \Delta f$!
    - AND at `Time = 1.0 ms`, `Feedback = 0 %`, `Mix = 50 %`: a `1 ms` shifted signal mixed 50/50 with dry creates **deep Barberpole Flanging/Phasing**!
    - AND in `Pre-Echo` mode: Input $\to$ Bode Shifter $\to$ Wet Direct (`0 ms`!) + Delay Loop (`Feedback`), OR Delay Line $\to$ Wet Output so all echoes have the same $1 \times \Delta f$ shift while `Time = 1 ms` gives near-instant shifted audio! Even better: in `Direct (0 ms)` — wait: if `DelayLine` supports `0.0` samples (`delayInt = 0, delayFrac = 0`), wait: in a feedback loop you need at least `1` sample causality (`pushSample` then `popSample` or `popSample` at `>= 1.0` sample). At `1.0 ms` (`44 samples` at `44.1 kHz`), wet signal is `circulating` (in `In-Loop` mode, i.e. delayed + DC-blocked + bandlimited + Bode-shifted!) and in `Pre-Echo` mode wet signal is `damped` (since `excite` was already Bode-shifted before the delay line, Repeat 1..N all have exact $1 \times \Delta f$ shift)!
    - Wait: in BOTH `In-Loop` and `Pre-Echo` modes, taking `wet = circulating` means:
      - In `In-Loop` (`routeInLoop = 1`): Input enters Delay $\to$ pops after $T$ $\to$ DC block + HPF/LPF + **Loop Bode Shifter** = `circulating`! So Repeat 1 has $1 \times \Delta f$, Repeat 2 has $2 \times \Delta f$, Repeat 3 has $3 \times \Delta f$!
      - In `Pre-Echo` (`routeInLoop = 0`): Input $\to$ **Pre Bode Shifter** $\to$ enters Delay $\to$ pops after $T$ $\to$ DC block + HPF/LPF = `circulating`! So Repeat 1, Repeat 2, Repeat 3 ALL stay at $1 \times \Delta f$!
      - Both modes have identical delay alignment $T$, identical level, and crossfade seamlessly via `routeInLoop`!
- **Stereo Width (`0–200 %`)** on `(wetL, wetR)`:
  - Exact anchors by branch: `widthPct == 0 %` $\implies$ `mid = 0.5 * (wetL + wetR); wetL = wetR = mid`; `widthPct == 100 %` $\implies$ unchanged; otherwise `mid = 0.5 * (wetL + wetR), side = 0.5 * (wetL - wetR) * (widthPct / 100.0), wetL = mid + side, wetR = mid - side`.
- **Dry/Wet Mix (`0–100 %`)**:
  - Exact anchors by branch: `mix == 0 %` $\implies$ `dry`; `mix == 100 %` $\implies$ `wet`; otherwise `(1.0 - m) * dry + m * wet`.
- **Output Gain (`-24 to +12 dB`)**:
  - Exact anchor by branch: `outputDb == 0.0 dB` $\implies$ gain `1.0`; otherwise `10^(outputDb / 20.0)` (`+12 dB` max = `3.981x`, documented).
- **Mandatory Final Per-Sample Safety Clamp (`AGENTS.md` §7)**:
  - `out = clamp(sanitize(out), -2.0, 2.0)` (`+6.02 dBFS`) at the very end of `processBlock()` for both `float` and `double` paths. No master `tanh` or hidden limiter.

---

## 3. Loop-Energy & Stability Proof (`docs/audio-safety.md` §2.2)

For the circulating loop operator $\mathcal{L} = \mathcal{S}_{0.45} \circ (g_{\text{fb}} \cdot \mathcal{B} \circ \mathcal{F}_{\text{LP}} \circ \mathcal{F}_{\text{HP}} \circ \mathcal{F}_{\text{anti}} \circ \mathcal{F}_{\text{DC}} \circ \mathcal{P}_{\text{cross}} \circ \mathcal{D}_{\text{lin}})$:

1. **Delay & Interpolation ($\mathcal{D}_{\text{lin}}$):** `Linear` interpolation satisfies $|(1-\alpha)s_0 + \alpha s_1| \le \max(|s_0|, |s_1|)$ for $\alpha \in [0, 1)$, so $\|\mathcal{D}_{\text{lin}}\|_\infty \le 1$ and $\|\mathcal{D}_{\text{lin}}\|_2 \le 1$.
2. **Ping-Pong Cross-Feed ($\mathcal{P}_{\text{cross}}$):** Convex combination $(1-c)L + cR$ with $c \in [0, 1]$ satisfies $\max(|L'|, |R'|) \le \max(|L|, |R|)$ and $L'^2 + R'^2 \le L^2 + R^2$.
3. **Frequency-Domain Product of Linear Filters + SSB Recombiner:**
   - The 12-pole Hilbert dome has $|H_I(e^{j\omega})| = |H_Q(e^{j\omega})| \equiv 1$. At any frozen oscillator angle $\theta$, the worst-case sinusoidal gain is $\text{kSsbNorm} \cdot \sqrt{1 + |\cos(\phi_I(\omega) - \phi_Q(\omega))|}$ with $\text{kSsbNorm} = 0.985$.
   - Inside the dome passband ($20\text{ Hz} \le f \le 15\text{ kHz}$), $|\phi_I - \phi_Q - 90^\circ| < 0.7^\circ$, giving $\le 0.985 \times 1.006 = 0.991 < 1$.
   - Outside the dome passband ($f \to 0$ and $f \to f_s/2$, where $\cos(\Delta\phi) \to \pm 1$ could otherwise reach $\sqrt{2}$), the cascaded `18 Hz` DC blocker ($H(1) = 0$), `HPF >= 20 Hz`, `LPF <= min(16 kHz, 0.42 fs)`, and `12 kHz / 0.35 fs` 1-pole anti-runaway filter attenuate the band edges below $1 / \sqrt{2}$.
   - Verified numerically across $20{,}000$ frequency bins at every sample rate $f_s \in \{8000, 22050, 44100, 48000, 88200, 96000, 192000\}\text{ Hz}$ under widest filter endpoints (`HPF = 20 Hz`, `LPF = 16000 Hz`) and `Feedback = 100 %`:
     - $f_s = 8.0\text{ kHz}$: $\max_\omega |H_{\text{loop}}(e^{j\omega})| = 0.981408 < 1.0$
     - $f_s = 44.1\text{ kHz}$: $\max_\omega |H_{\text{loop}}(e^{j\omega})| = 0.985323 < 1.0$
     - $f_s = 48.0\text{ kHz}$: $\max_\omega |H_{\text{loop}}(e^{j\omega})| = 0.985300 < 1.0$
     - $f_s = 96.0\text{ kHz}$: $\max_\omega |H_{\text{loop}}(e^{j\omega})| = 0.985197 < 1.0$
     - $f_s = 192.0\text{ kHz}$: $\max_\omega |H_{\text{loop}}(e^{j\omega})| = 0.985169 < 1.0$
   - Moreover, when `Shift != 0 Hz` in `In-Loop` mode, every recirculation translates energy by $\Delta f$ toward either the DC/HPF stopband ($\Delta f < 0$) or the LPF/anti-runaway stopband ($\Delta f > 0$), accelerating decay.
4. **Nonlinear Soft-Clipper ($\mathcal{S}_{0.45}$):** $|0.45 \tanh(u / 0.45)| < \min(|u|, 0.45)$ for all $u \ne 0$. Hence loop energy is strictly contractive both for small signals ($< 0.9854$) and large signals ($< 0.45$), guaranteeing monotonic decay to digital silence after input stops with zero autonomous oscillation or DC offset.

---

## 4. Assumptions & Residual Boundaries (`docs/audio-safety.md` §2.3)

- **Supported sample rates:** `8 kHz` to `192 kHz` (voicing reference: `44.1 kHz`).
- **Supported channel layouts:** Mono (`1 -> 1`) and Stereo (`2 -> 2`), single (`float`) and double (`double`) precision, block sizes `0` to arbitrary large host buffers (`>= 16384`).
- **Hostile inputs:** NaN, $\pm\infty$, denormals, $\pm 1000$ full-scale bursts, zero-length blocks, and corrupted/random binary state blobs are sanitised without crashing or poisoning recursive states.
- **Downstream assumption (outside plugin control):** Digital output is strictly bounded to `[-2.0, +2.0]` (`+6.02 dBFS`) peak and decays to silence once excitation ends; physical acoustic SPL at the listener's ears depends on the user's audio interface, amplifier, and headphone/monitor calibration.

---

## 5. Parameter Record (`docs/parameter-rules.md` §7)

 XML state root tag: `<heliodome schemaVersion="1">` (frozen per `AGENTS.md` §4).

| ID (v1) | Name / Unit | JUCE Type | Range / Step | Default & Basis | Mapping & `0 / 0.25 / 0.5 / 0.75 / 1` | DSP Meaning & Exact Neutrals | Smoothing |
|---|---|---|---|---|---|---|---|
| `shift` | `Shift` (`%`) | Float | `-100.0 .. +100.0`, step `0.01` | `+12.0 %` [DESIGN: gentle `+0.60 Hz` barberpole rise in `Fine 5 Hz`] | Symmetric power skew `0.55` [JUCE/DESIGN]: `-100.0, -28.36, 0.0, +28.36, +100.0` | Fraction of active `Range` Hz. `0.0 %` is exact `0.0 Hz` by branch | `SmoothedValue<double>` `20 ms` linear |
| `shift_range` | `Range` | Choice | `0: "Fine 5 Hz"`, `1: "Mid 200 Hz"`, `2: "Wide 2 kHz"` | `0` (`Fine 5 Hz`) [DESIGN] | Discrete 3-step Choice [JUCE] | Sets full-scale Hz of `Shift` (`5.0`, `200.0`, `2000.0 Hz`) | Target Hz smoothed by `shift` `20 ms` ramp |
| `sideband` | `Sideband` | Choice | `0: "Upper"`, `1: "Lower"`, `2: "Dual"`, `3: "Ring"` | `2` (`Dual`) [DESIGN: panoramic L=USB, R=LSB] | Discrete 4-step Choice [JUCE] | Selects SSB sideband recombination | 4-way convex weight ramp `10 ms` |
| `detune` | `Detune` (`Hz`) | Float | `0.00 .. 5.00`, step `0.01` | `0.35 Hz` [DESIGN: subtle stereo motion] | Power skew centre `1.0 Hz` (`skew=0.43068`): `0.00, 0.20, 1.00, 2.56, 5.00` | Stereo offset `+detune` L, `-detune` R (stereo only). `0.0 Hz` exact `0` by branch | `SmoothedValue<double>` `20 ms` linear |
| `routing` | `Routing` | Choice | `0: "In-Loop"`, `1: "Pre-Echo"` | `0` (`In-Loop`) [DESIGN: Bode spiral echo] | Discrete 2-step Choice [JUCE] | `In-Loop` shifts each repeat; `Pre-Echo` shifts once before delay | Convex crossfade `10 ms` |
| `delay_time` | `Time` (`ms`/`s`) | Float | `1.0 .. 2000.0`, step `0.1` | `320.0 ms` [DESIGN] | Power skew centre `250.0 ms` (`skew=0.33277`): `1.0, 32.0, 250.0, 843.1, 2000.0` | Free delay time (`ms`, displayed as `s` `>= 1000 ms` [REPO §6]) | 1st-order `20 Hz` lowpass glide [REPO `DSP_RULES.md` §5] |
| `tempo_sync` | `Sync` | Bool | `false` / `true` | `false` [DESIGN: free ms on load] | Discrete 2-step Bool [JUCE] | Switches target delay time between `delay_time` and `sync_div` | Feeds `20 Hz` delay-time lowpass |
| `sync_div` | `Division` | Choice | `"1/16"`, `"1/8T"`, `"1/8"`, `"1/8D"`, `"1/4T"`, `"1/4"`, `"1/4D"`, `"1/2"` | `5` (`"1/4"`) [DESIGN] | Discrete 8-step Choice [JUCE]; `sec = frac * 240 / bpm` [DEF], fallback `120 BPM` | Note fractions: `1/16, 1/12, 1/8, 3/16, 1/6, 1/4, 3/8, 1/2`, clamped `[1, 4000] ms` | Feeds `20 Hz` delay-time lowpass |
| `feedback` | `Feedback` (`%`) | Float | `0.0 .. 100.0`, step `0.1` | `45.0 %` [DESIGN] | Linear (`skew=1.0`): `0, 25, 50, 75, 100` | Physical loop gain `0.0 .. 1.0` [REPO `DSP_RULES.md` §7]. `0 %` exact `0.0` by branch | `SmoothedValue<double>` `20 ms` linear |
| `ping_pong` | `Ping-Pong` | Bool | `false` / `true` | `true` [DESIGN: stereo spiral bounce] | Discrete 2-step Bool [JUCE] | Swaps L↔R delay taps when enabled | Convex crossfade `10 ms` |
| `mod_rate` | `Mod Rate` (`Hz`) | Float | `0.05 .. 8.00`, step `0.01` | `0.45 Hz` [DESIGN] | Power skew centre `0.80 Hz` (`skew=0.29360`): `0.05, 0.12, 0.80, 3.03, 8.00` | Quadrature tape wow/flutter LFO frequency | `SmoothedValue<double>` `20 ms` linear |
| `mod_depth` | `Mod Depth` (`%`) | Float | `0.0 .. 100.0`, step `0.1` | `15.0 %` [DESIGN] | Linear (`skew=1.0`): `0, 25, 50, 75, 100` | Modulates delay tap up to `±3.0 ms`. `0 %` exact `0.0 ms` by branch | `SmoothedValue<double>` `20 ms` linear |
| `drive` | `Drive` (`%`) | Float | `0.0 .. 100.0`, step `0.1` | `10.0 %` [DESIGN: gentle analog warmth] | Linear (`skew=1.0`): `0, 25, 50, 75, 100` | Pre-loop `tanh` saturation (`+0..+12.04 dB`). `0 %` exact unity linear by branch | `SmoothedValue<double>` `20 ms` linear |
| `hpf` | `HPF` (`Hz`) | Float | `20.0 .. 800.0`, step `0.1` | `60.0 Hz` [DESIGN] | Power skew centre `120.0 Hz` (`skew=0.33744`): `20.0, 32.8, 120.0, 352.5, 800.0` | In-loop Butterworth SVF highpass (`Q=0.7071`), clamped `<= 0.40 * fs` | `SmoothedValue<double>` `20 ms` linear |
| `lpf` | `LPF` (`Hz`/`kHz`) | Float | `800.0 .. 16000.0`, step `1.0` | `7500.0 Hz` [DESIGN] | Power skew centre `4000.0 Hz` (`skew=0.44485`): `800, 1474, 4000, 8761, 16000` | In-loop Butterworth SVF lowpass (`Q=0.7071`), clamped `<= 0.42 * fs` | `SmoothedValue<double>` `20 ms` linear |
| `width` | `Width` (`%`) | Float | `0.0 .. 200.0`, step `0.1` | `100.0 %` [REPO §6] | Linear (`skew=1.0`): `0, 50, 100, 150, 200` | Wet Mid/Side width: `0 %` exact mono, `100 %` exact stereo, `200 %` `2x` side | `SmoothedValue<double>` `20 ms` linear |
| `mix` | `Mix` (`%`) | Float | `0.0 .. 100.0`, step `0.1` | `35.0 %` [DESIGN: parallel spatial echo] | Linear (`skew=1.0`): `0, 25, 50, 75, 100` | Dry/Wet blend: `0 %` bit-exact dry, `100 %` bit-exact wet | `SmoothedValue<double>` `20 ms` linear |
| `output` | `Output` (`dB`) | Float | `-24.00 .. +12.00`, step `0.01` | `0.00 dB` [DEF/REPO §6] | Power skew centre `0.0 dB` (`skew=1.70951`): `-24.0, -8.0, 0.0, +6.42, +12.0` | Master output trim. `0.00 dB` exact unity `1.0` by branch | `SmoothedValue<double>` `20 ms` linear |

---

## 6. Pre-Declared Measurement & Verification Criteria (`docs/audio-safety.md` §§2.5, 3)

Recorded **before** implementation and execution:

1. **Zero Heap Allocations in `processBlock`:** Global `operator new` trap enabled across multi-block `float` and `double` processing must record `0` allocations.
2. **Dry Headroom & Safety Guard:** At `Mix = 0 %, Output = 0 dB`, `±1.5` (`+3.52 dBFS`) passes bit-exact (`|out - in| == 0`); `±3.0` clamps to exact `±2.0`.
3. **Final Peak Bound:** Across all tests, sweeps, hostile inputs, and fuzzing, every output sample is finite and satisfies `|out| <= 2.0`.
4. **Decay Gate (Worst-Case `Feedback = 100 %`):**
   - At `Time = 1.0 ms`, `Feedback = 100 %`, widest filters (`HPF = 20 Hz`, `LPF = 16 kHz`), `Mix = 100 %`: after a `0.5 s` broadband noise + impulse burst stops, RMS in the tail window `[2.5 s, 3.0 s]` must decay below `-60 dBFS` (`< 1.0e-3`), proving zero short-loop comb runaway or limit-cycle plateau.
   - At `Time = 100 ms`, `Feedback = 85 %`: after excitation stops, RMS decays monotonically (`RMS(2..3 s) < 0.25 * RMS(0..0.5 s)` and `RMS(5..6 s) < 1.0e-4`).
5. **Output DC Offset:** Under asymmetric pulse/DC-step excitation at `Feedback = 100 %, Mix = 100 %, Time = 2 ms`, steady tail mean DC offset must satisfy `|mean| < 1.0e-4` (`-80 dBFS`).
6. **SSB Frequency-Shift Spectral Verification:** Driving a pure `1000 Hz` sine into `Pre-Echo`, `Time = 1 ms, Feedback = 0 %, Drive = 0 %, Mod Depth = 0 %, Detune = 0 Hz, Mix = 100 %` with `Range = Mid 200 Hz, Shift = +100 %` (`+200 Hz` Upper Sideband): DFT bin power at `1200 Hz` must exceed the unwanted `-200 Hz` image (`800 Hz`) and unshifted carrier (`1000 Hz`) by `> 30 dB`.
7. **Block-Size Partition Invariance (Bar B1):** Stationary stereo wet render across variable block sizes (`1, 7, 31, 64, 127, 256, 1024`) must null against the fixed `512`-sample render to `< -80 dBFS` RMS difference.
8. **Rate Invariance & Reset-Equals-Fresh (Bars B2, B4):** Verified across `8000, 22050, 44100, 48000, 96000, 192000 Hz`; `reset()` / re-`prepareToPlay()` render matches a freshly constructed instance to `< -120 dBFS`.
9. **State Round-Trip & Corrupt State:** `getStateInformation` $\to$ `setStateInformation` reproduces parameter values and audio output; random/garbage/empty binary blobs do not crash or produce non-finite samples.

### Measured Headless ASan+UBSan Results (`tools/headless-test/build/harness 2`)

- **Heap allocations in `processBlock` (`float` + `double`, 128 blocks):** `0`
- **SSB spectral accuracy (`1000 Hz` carrier, `±200 Hz` shift at `48 kHz`):**
  - Upper Sideband (`1200 Hz`): `-6.2 dB` desired vs `-62.0 dB` unwanted image (`55.8 dB` image rejection) and `-142.6 dB` carrier (`136.4 dB` carrier suppression)
  - Lower Sideband (`800 Hz`): `-6.2 dB` desired vs `-62.0 dB` unwanted image (`55.8 dB` image rejection) and `-142.6 dB` carrier
- **Worst-case `1.0 ms` short comb (`Feedback = 100 %`, widest filters, noise + `±0.35` DC burst):**
  - Tail RMS in `[2.5 s, 3.0 s]`: `6.454e-8` (`-143.8 dBFS`)
  - Tail DC offset: `4.963e-10` (L), `5.124e-10` (R)
- **Block-size partition invariance (`B1`, irregular blocks `1..1024` vs `512`):** `-360.00 dBFS` (exact floating-point identity)
- **Reset-equals-fresh (`reset()` vs newly constructed instance):** `-360.00 dBFS` (exact floating-point identity)
- **4-seed automation / rate (`8 kHz–192 kHz`) / layout / state fuzz (`6,000` blocks under ASan+UBSan):** `0` failures

