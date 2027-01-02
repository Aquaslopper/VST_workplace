# Sympatha — Design Note, Parameter Record & Safety Case

## 1. Concept & Physical Basis

**Sympatha** is a stereo 16-mode sympathetic acoustic resonator effect (`Fx`,
no `APVTS`, shared `BasePluginEditor` hardware UI). It transforms any incoming
audio signal—drums, vocals, synths, guitars, or ambient noise—into tuned
resonant acoustic bodies, and includes a built-in raised-cosine mallet strike
button (`Strike`) so it can also be auditioned directly with no input audio.

Unlike classic subtractive synths, delays, or FDN reverbs already in `archive/`,
every resonant body is solved directly in the modal domain using an exact
matrix-exponential complex one-pole phasor per mode:

```text
z[n] = exp((-alpha_k + j * omega_d,k) / fs) * z[n - 1] + u_k[n]
y_k[n] = g_k * Im(z_k[n])
```

with `double` recursive state for all 16 modes × 2 stereo banks (32 modes
total), exact `T60` amplitude decay constant:

```text
alpha_k = 3 * ln(10) / T60_k = 6.907755278982137 / T60_k
r_k     = exp(-alpha_k / fs) < 1   strictly for every T60_k > 0, fs > 0
```

and six verified physical body topologies:

1. **String** — Fixed-endpoint 1D string morphing continuously into a
   pinned-pinned Euler-Bernoulli stiff beam via `Structure` `b ∈ [0, 1]`:
   `r_n = n * sqrt((1 - b) + b * n^2)`.
2. **Bar** — Free-free Euler-Bernoulli beam (marimba/vibraphone/glockenspiel),
   exact roots of `cos(beta*L) * cosh(beta*L) = 1`
   (`1.000000, 2.756539, 5.403918, 8.932950, 13.344287, ...`); `Structure`
   morphs the bending exponent from warm undercut marimba toward metallic bar.
3. **Bell** — True-harmonic church bell / carillon partials (Rossing & Perrin
   1987, Lehr 1986, Taylor foundry measurements): Hum `0.500`, Prime `1.000`,
   Tierce `1.200`, Quint `1.500`, Nominal `2.000`, plus measured rim partials.
   `Structure` bends upper partials toward singing-bowl shell ratios.
4. **Drum** — Clamped circular membrane, exact sorted zeros `j(m,n) / j(0,1)`
   of Bessel functions `J_m(x)` (`j(0,1) = 2.404825558`):
   `1.000000, 1.593341, 2.135549, 2.295417, 2.653066, 2.917295, ...`.
5. **Plate** — Simply-supported rectangular Kirchhoff thin plate (Navier
   closed-form solution, Leissa 1969):
   `f(m,n) = f0 * (m^2 + (n/a)^2) / (1 + 1/a^2)`, where `Structure` morphs the
   aspect ratio `a ∈ [1.0, 2.4]`.
6. **Chord** — Sympathetic harp/piano string choir tuned in just-intonation
   harmonic intervals across octaves; `Structure` morphs smoothly between open
   fifths, major 9th, and minor/suspended sympathetic voicings.

Excitation/pickup position `x_s ∈ [0.04, 0.96]` weights each mode by its spatial
standing-wave coupling `|sin(k * pi * x_s)|` (nodal cancellation physics).
Rayleigh-style frequency-dependent damping shortens upper-partial `T60` relative
to the fundamental: `T60_k = T60_0 / (1 + dampSlope * (f_k / f_0 - 1))`.

## 2. Signal Flow & Gain Map

```text
Input (L/R, sanitized & clamped ±8.0)
  -> Drive (dB -> linear gain, smoothed 20 ms)
  -> 1st-order DC blocker (15 Hz, double state)
  -> juce::dsp::StateVariableTPTFilter<double> HPF (Low Cut, 20–1000 Hz)
  -> juce::dsp::StateVariableTPTFilter<double> LPF (Brightness, 200–18000 Hz)
  -> Transient detector (fast 2 ms / slow 40 ms envelope -> onset pulse)
       + manual Strike button rising-edge trigger
       -> raised-cosine mallet force pulse (0.2–3.2 ms contact time)
  -> Excitation sum (filtered input + mallet pulse + cross-bridge sympathy)
  -> Per-channel 16-mode complex phasor bank (double state, physical output units)
       - Exact pole radius r_k = exp(-alpha_k / fs) < 1
       - Continuous input gain modeInGain_k = sqrt(1 - r_k^2) * weight_k * bankScale
       - Finite-energy mallet gain modeMalletGain_k = 0.45 * weight_k * bankScale
         (keeps Strike peak uniform across Decay 0.05 s - 12.0 s)
       - Phase-preserving radial soft-bound inside each mode state
         (bit-exact linear below 0.07; smooth tanh radial cap at 0.14
         so pure sine resonance stays pure & strictly bounded)
       - Modes outside [20 Hz, 0.45 * sampleRate) are cleanly muted
  -> Cross-bank acoustic bridge sympathy (canonical DSP_RULES feedback path,
     strictly passive soundboard reflection — NEVER feeds back into high-Q modes):
       - juce::dsp::DelayLine<double, Linear> (13.7 ms L->R, 17.3 ms R->L)
       - 1st-order DC blocker (15 Hz) inside loop
       - 1st-order LP damping (2.5 kHz) inside loop
       - static soft-clipper on (delayed * bridgeFeedbackGain), gain <= 0.45
       - loop attenuation 0.55 -> max round-trip loop gain = 0.2475 << 1.0
       - cross-fed into opposite channel's soundboard output (gain 0.65)
  -> M/S stereo width (0% mono, 100% normal, 200% wide)
  -> Dry/Wet linear mix (exact at 0% / 100% endpoints)
  -> Output Trim (-24 to +12 dB, smoothed 20 ms)
  -> Final mandatory hard safety guard [-2.0, 2.0] (+6 dBFS)
```

No hidden master-bus limiter, no hidden AGC, no unrequested makeup gain.
`bankScale = 0.25` accounts for 16 parallel modes (`1 / sqrt(16)`), and each
mode's radial ceiling (`0.14`) keeps output strictly bounded in physical units
with zero volume jump when modulating `Decay`.

## 3. Loop-Energy & Hearing Safety Argument

1. **Modal bank passivity:** Every mode rotates by `r_k = exp(-alpha_k / fs)`.
   With `T60` clamped internally to `[0.05 s, 12.0 s]` and `fs ∈ [44100, 192000]`,
   `r_k` is strictly in `(0, 0.999999)`. No mode can grow autonomously.
2. **Resonant narrowband sine protection:** A continuous pure sine tuned
   exactly to a long-`T60` mode cannot build to `+38 dB` because each mode's
   complex phasor applies a phase-preserving **radial** soft bound inside the
   state update (`mag <= 0.07`: exact identity; `mag > 0.07`:
   `0.07 + 0.07*tanh((mag - 0.07) / 0.07)`). Slope is strictly `<= 1` and
   magnitude strictly `< 0.14`, keeping steady-state resonant sine output
   clean, pure, and strictly bounded.
3. **Sympathy bridge passivity:** The bridge delay line feeds the soundboard
   output cross-feed rather than re-entering the high-Q modal bank input. Its
   round-trip feedback gain is `sympathy * 0.45 * 0.55 <= 0.2475 << 1.0`,
   passing through a 15 Hz DC blocker, a 2.5 kHz low-pass damper, and a static
   soft-clipper (`ceiling = 0.8`) on the feedback product (`delayed * fbGain`),
   strictly obeying `docs/DSP_RULES.md` §§1–3.
4. **Filter stability:** Native `juce::dsp::StateVariableTPTFilter<double>`
   with Butterworth `Q = 0.70710678` (no self-oscillation) and cutoff strictly
   clamped to `[20 Hz, 0.45 * sampleRate]`.
5. **DC, subsonic & ultrasonic hygiene:** Input 15 Hz DC blocker, bridge 15 Hz
   DC blocker, `low_cut` HPF, modes clamped to `[20 Hz, 0.45 * sampleRate]`.
6. **Sanitization under `/fp:fast`:** Two distinct bitwise IEEE-754 exponent
   checks (never calls `std::isnan` / `std::isinf`): `isFiniteFast` (rejects
   only NaN/Inf, safe for Hz and `sampleRate`) and `isSane` (rejects NaN, Inf,
   and `|x| >= 128`, used for audio-signal/recursive states).
7. **Downstream assumption:** Digital output is strictly bounded to `[-2.0, 2.0]`
   (`+6 dBFS`) and decays to digital silence after excitation stops; actual
   listening SPL depends on downstream DAW/monitor/headphone gain outside the
   plugin's control.

## 4. Parameter Record

All parameters use plain `addParameterGroup()` / `addParameter()` (no `APVTS`).
XML root tag: `"sympatha"`. All IDs are version `1` and frozen once shipped.
Shared ramp duration for continuous parameters: `20 ms` (`SmoothedValue<double>`).
Control-rate modal coefficient refresh: every `16` absolute samples (counter
persists across block boundaries — block-size invariant Bar B1).

| ID | Group | Label / Unit | Type | Range / Step | Default [basis] | Mapping | Smoothing / DSP meaning |
|---|---|---|---|---|---|---|---|
| `body` | Resonator | Body | Choice | `String, Bar, Bell, Drum, Plate, Chord` | `String` (0) [DESIGN] | discrete | Retunes mode ratios via smooth interpolation on next control tick |
| `pitch` | Resonator | Pitch (st / Hz) | Float | `24.0–84.0`, step `0.01` | `48.0` (C3, 130.8 Hz) [DESIGN] | linear | `20 ms` smoother; MIDI note -> `440 * 2^((n - 69)/12)` Hz [DEF] |
| `structure` | Resonator | Structure (%) | Float | `0–100 %` (`0..1`) | `15 %` [DESIGN] | linear | `20 ms` smoother; body-specific inharmonicity / aspect / voicing morph |
| `position` | Resonator | Position (%) | Float | `0–100 %` (`0..1`) | `23 %` [DESIGN] | linear | `20 ms` smoother; mapped to `[0.04, 0.96]`, weights `|sin(k*pi*x)|` |
| `decay` | Damping | Decay (s) | Float | `0.05–12.0 s` | `1.80 s` [DESIGN] | power skew centre `1.2 s` | `20 ms` smoother; fundamental `T60` amplitude decay time |
| `damping` | Damping | Damping (%) | Float | `0–100 %` (`0..1`) | `45 %` [DESIGN] | linear | `20 ms` smoother; Rayleigh-style HF decay slope |
| `brightness` | Damping | Brightness (Hz) | Float | `200–18000 Hz` | `6500 Hz` [DESIGN] | power skew centre `2200 Hz` | `20 ms` smoother; SVF LPF cutoff (clamped `<= 0.45*fs`) |
| `low_cut` | Damping | Low Cut (Hz) | Float | `20–1000 Hz` | `60 Hz` [DESIGN] | power skew centre `160 Hz` | `20 ms` smoother; SVF HPF cutoff (clamped `<= 0.45*fs`) |
| `drive` | Exciter | Drive (dB) | Float | `-24 to +24 dB`, step `0.1` | `0.0 dB` [DEF] | linear in dB | `20 ms` smoother; `decibelsToGain`, exact `1.0` at `0 dB` |
| `mallet` | Exciter | Mallet (%) | Float | `0–100 %` (`0..1`) | `40 %` [DESIGN] | linear | `20 ms` smoother; transient-triggered raised-cosine mallet amount |
| `sympathy` | Exciter | Sympathy (%) | Float | `0–100 %` (`0..1`) | `20 %` [DESIGN] | linear | `20 ms` smoother; L<->R soundboard bridge coupling (round-trip `<= 0.2475`) |
| `strike` | Exciter | Strike | Bool | off / on (Latch) | `false` [DESIGN] | discrete | Rising edge triggers velocity-1.0 mallet strike (no audio needed) |
| `detune` | Stereo | Detune (ct) | Float | `0–50 ct` | `4.0 ct` [DESIGN] | power skew centre `10.0 ct` | `20 ms` smoother; ±half-detune L/R modal spread |
| `mod_rate` | Stereo | Drift Rate (Hz) | Float | `0.05–5.0 Hz` | `0.35 Hz` [DESIGN] | power skew centre `0.6 Hz` | `20 ms` smoother; slow thermal/bowed LFO rate (continuous phase) |
| `mod_depth` | Stereo | Drift Depth (ct) | Float | `0–30 ct` | `3.0 ct` [DESIGN] | linear | `20 ms` smoother; exact `0` by branch when zero |
| `width` | Stereo | Width (%) | Float | `0–200 %` (`0..2`) | `120 %` [DESIGN] | linear | `20 ms` smoother; M/S width (0% mono, 100% normal, 200% wide) |
| `dry` | Output | Dry (%) | Float | `0–100 %` (`0..1`) | `35 %` [DESIGN] | linear | `20 ms` smoother; exact `0` / `1` at ends (vertical fader) |
| `wet` | Output | Wet (%) | Float | `0–100 %` (`0..1`) | `85 %` [DESIGN] | linear | `20 ms` smoother; exact `0` / `1` at ends (vertical fader) |
| `output` | Output | Output (dB) | Float | `-24 to +12 dB`, step `0.1` | `0.0 dB` [DEF] | linear in dB | `20 ms` smoother; `decibelsToGain`, exact `1.0` at `0 dB` |

## 5. Verification Plan

Headless ASan+UBSan test suite (`tools/headless-test/plugins/Sympatha/tests.cpp`):
- Parameter contract checks (IDs, defaults, ranges, skew centres, exact neutral points).
- Exact frequency accuracy of fundamental mode across all 6 body models and sample rates (44.1 / 48 / 96 / 192 kHz).
- Exact T60 decay curve verification and post-excitation decay to silence (`< -60 dB`) across all body models and `sympathy = 100%`.
- Manual `Strike` trigger produces clean bounded resonant tone from zero input.
- Worst-case resonant pure sine at exact fundamental mode stays strictly bounded (`peak <= 2.0`, low sustained RMS) even at `Decay = 12 s`, `Drive = +24 dB`, `Sympathy = 100%`, `Output = +12 dB`.
- DC mean `< 0.005` under DC step and heavy excitation.
- Block-size partition invariance (Bar B1: 1, 7, 37, 64, 128, 512, 1024 vs 512 reference).
- Reset-equals-fresh and sample-rate/layout switch churn (mono/stereo, 44.1–192 kHz, float/double, zero-length & oversized blocks).
- Hostile finite inputs (`1e6`, `-1e6`, subnormals, NaN/Inf) and corrupt XML state round-trip.
- Randomized automation fuzz rounds.

### Measured Results (`./tools/headless-test/build.sh plugins/Sympatha && ./tools/headless-test/build/harness 5`)

- `Result: 0 failure(s)` under ASan + UBSan (`-fsanitize=address,undefined,float-divide-by-zero`).
- Zero heap allocations in both `float` and `double` `processBlock()`.
- Exact dry bypass error: `0.000000`.
- All 6 bodies `Strike` audition (`sympathy = 100%`, `T60 = 0.5 s`, 2.0 s render):
  - `String`: peak `0.1293`, early RMS `0.0631`, late RMS `5.68e-14`
  - `Bar`:    peak `0.1060`, early RMS `0.0568`, late RMS `5.68e-14`
  - `Bell`:   peak `0.2370`, early RMS `0.0962`, late RMS `7.67e-14`
  - `Drum`:   peak `0.2185`, early RMS `0.0787`, late RMS `5.68e-14`
  - `Plate`:  peak `0.1374`, early RMS `0.0626`, late RMS `5.68e-14`
  - `Chord`:  peak `0.2433`, early RMS `0.0928`, late RMS `6.23e-14`
- Pitch accuracy at `A3` (`220 Hz`): `G(220) = 0.0330–0.0331` vs `G(214) = 0.0033` / `G(226) = 0.0027` across 44.1 / 48 / 96 kHz.
- Worst-case resonant sine (`Drive = +24 dB`, `Output = +12 dB`, `Decay = 12 s`, `Damping = 0%`, `Sympathy = 100%`): peak `2.0000` (hard guard), tail immediately decays `0.3336 -> 0.0925`.
- DC step steady mean: `0.000001`.
- Block-size partition invariance (`1, 7, 37, 64, 128, 1024` vs `512`): `< -80 dB`.
- Coverage gap: `cmake` and `pluginval` (Windows CI) are unavailable in this Linux sandbox; GUI (`BasePluginEditor`) is stubbed in the headless harness and remains covered by Windows CI.
