# Gyre — design note

![Gyre — barber-pole spiral](../../design/Gyre.jpg)

Barber-pole frequency shifter with a soft-clipped feedback echo.

Gyre shifts the whole spectrum of a signal by a fixed number of **hertz**, not by
a musical interval: a 1 kHz sine with `Shift = +120 Hz` leaves as a 1.12 kHz
sine with the lower sideband suppressed by ~46 dB. Sweeping that offset with an
LFO produces the barber-pole / Shepard-tone illusion — the spectrum appears to
keep rising or falling forever without ever leaving the audible band. Feeding
the shifted signal back through a delay re-shifts it on every pass, which turns
a static offset into a rising (or falling) spiral of echoes.

This note is the plugin's design note (design gate, `docs/agent-workflow.md`
§5), parameter record (`docs/parameter-rules.md` §7) and safety case
(`docs/audio-safety.md` §2). Measured numbers are from
`tools/headless-test/plugins/Gyre/tests.cpp` and were produced by that suite in
this workspace (Linux, g++ 12, ASan + UBSan, pinned JUCE `8.0.18-security`).

---

## 1. Signal flow

```
                  ┌──────────────────── feedback loop ────────────────────┐
                  │                                                       │
 Input ──(+)──────┴──> quadrature shift ──> wet HP 20 Hz ──> Mix ──> Output ──> ±2 guard ──> Out
           ↑                  │
           │                  └──> delay line ──> HP 20 Hz ──> LP 0.45·fs ──> ×Feedback
           │                                                                     │
           └──────────────────────────── soft clip (ceiling 0.5) ────────────────┘
```

- The dry signal is never filtered or delayed; `Mix = 0 %` is an exact dry path
  (branch, not arithmetic).
- The wet signal is the shifted loop input, taken **before** the delay line, so
  a plugin with `Feedback = 0 %` is a pure shifter with no slapback.
- The delay line only carries the feedback path; it is where repeated shifts
  accumulate.

## 2. The frequency shift

### 2.1 Analytic signal from a 90° phase-difference network

A real signal has no negative-frequency information; shifting it needs the
analytic signal `x + j·x̂`. Two allpass chains whose phase responses differ by
90° over the audio band approximate `x` and `x̂` with zero latency. Gyre uses
Olli Niemitalo's optimised pair ([1]), built from second-order allpass sections

```
H_sect(z, a) = (a² − z⁻²) / (1 − a² z⁻²)      y[n] = a²·(x[n] + y[n−2]) − x[n−2]
```

with these coefficients:

| branch | coefficients `a` | extra |
|---|---|---|
| imaginary (`x̂`) | 0.6923878, 0.9360654322959, 0.9882295226860, 0.9987488452737 | one-sample delay |
| real (`x`) | 0.4021921162426, 0.8561710882420, 0.9722909545651, 0.9952884791278 | — |

The one-sample delay on the imaginary branch is required to interleave the pole
orders; without it the phase difference collapses at high frequencies. The
implementation follows the source's recurrence exactly (one multiplication per
section per sample). The phase difference was re-derived numerically for this
design at 44.1, 48, 88.2, 96, 176.4 and 192 kHz before writing any C++.

### 2.2 Single-sideband rotation

With the oscillator phase `θ` advancing by `2π·f_shift/fs` per sample:

```
y = Re{ (x + j·x̂) · e^{jθ} } = x·cos θ − x̂·sin θ
```

For `x = cos(ωt)` this is `cos((ω + ω_s)t)` — a single sideband, amplitude
preserved. Negative `Shift` values make `θ` run backwards and lower the
spectrum. The sign convention is pinned by a test: `+100 Hz` on a 1 kHz sine
must produce 1.1 kHz, not 900 Hz.

The oscillator is a 2048-point interpolated sine table (phase accumulator in
`double`), not `std::sin`, to keep four trig evaluations per sample out of the
audio thread.

### 2.3 Accuracy

The coefficients are a fixed digital design; the accurate band scales with the
sample rate (the response is symmetric about `fs/4`). Measured sideband
rejection at 44.1–192 kHz is **45.9 dB worst case** over 100 Hz–10 kHz input,
and 44.3 dB at 8 kHz with a 300 Hz input. Because the coefficients are fixed,
the lower edge of the accurate band rises with `fs`: ≈20 Hz at 44.1 kHz,
≈100 Hz at 192 kHz. This is documented rather than hidden; a shift is still a
shift there, the image rejection is just lower below that edge.

## 3. Controls

| control | meaning in the DSP |
|---|---|
| `Shift` | Base frequency offset in Hz. Positive raises, negative lowers. Internally clamped to ±2000 Hz (the parameter range), so the range endpoint and the DSP limit agree. `Shift = ±2000 Hz` together with high `Spread` therefore runs into the clamp; that is documented, tested at the endpoints, and audible only at the very edge of the range. |
| `Motion` | Free-running LFO rate, Hz. The LFO clock is an absolute sample clock, so the modulation does not restart at host block boundaries. |
| `Depth` | LFO sweep in Hz: `sweep = Depth · 700 Hz` (`0…±700 Hz`). At `0 %` the sweep term is exactly zero (multiplied by zero by branch), so the shifter is static. |
| `Spread` | Stereo law: `shift_L = Shift·(1 + 0.5·Spread)`, `shift_R = Shift·(1 − 0.5·Spread)`, and the right channel's LFO runs `0.25·Spread` cycles (max 90°) behind the left. At `0 %` both channels are identical; at `100 %` the left shifts 1.5× and the right 0.5× the setting and the modulation rotates. |
| `Delay` | Feedback delay time, 10–2000 ms. Linear interpolation (convex, non-boosting), first-order 20 Hz glide on the delay time so automation and tempo changes do not click. |
| `Feedback` | Physical loop gain, 0–95 %. The product `delayed · feedback` is soft-clipped before it re-enters the loop. |
| `Mix` | Linear dry/wet blend with exact branches at 0 % (dry) and 100 % (wet). |
| `Output` | Post-mix trim, ±12 dB. Range rationale is in the parameter record. |

Every continuous control is smoothed per sample with a 20 ms linear ramp
(`juce::SmoothedValue<double>`), advanced **once per sample**, not per channel.

## 4. The echo loop

Per sample, per channel, the loop follows the canonical order from
`docs/DSP_RULES.md` §1:

1. Read from the delay line at the glided delay time.
2. DC blocker: TPT highpass at 20 Hz (`kDcBlockHz`).
3. Band limit: TPT lowpass at `min(18 kHz, 0.45·fs)`.
4. Soft clip the product: `f(x) = 0.5·tanh(x / 0.5)` applied to
   `delayed · feedback`. Small-signal slope is 1.0 (the feedback control means
   what it says); the ceiling is 0.5 (−6 dBFS).
5. Sum with the input, shift it with the quadrature network, write the shifted
   result back into the delay line.

After the loop, the wet signal passes a second 20 Hz highpass
(`wetHighpass`). Down-shifting moves content towards and through DC, so this
keeps a `Shift = −f` setting from parking energy at 0 Hz. It is a documented
part of the wet path, not a hidden limiter.

State handling:

- Every allpass state is written through a magnitude check
  (`|y| ≤ 16384`); a poisoned state resets to zero instead of propagating. Under
  `/fp:fast` a NaN fails the range comparison and therefore *is* caught by the
  same check (no `std::isnan`).
- The input is bounded to ±16 before it reaches any recursive state. Hosts never
  deliver more than full scale; this only stops one-in-a-million hostile data
  from poisoning the Hilbert chain. The final guard still bounds the output.
- The delay line is reset and zero-filled on every `prepareToPlay`/`reset`, so
  an uninitialised buffer can never be read.

## 5. Gain map (honest, no hidden makeup)

| path | gain |
|---|---|
| dry | 1.0, then `Output` |
| quadrature shift | unity magnitude per sinusoidal component (allpass pair). Instantaneous worst case for two uncorrelated components is √2 ≈ +3 dB, bounded by the loop's soft clip and measured in the endpoint tests. |
| wet highpass | −0.25 dB @ 40 Hz, 0 dB above ≈100 Hz |
| loop: feedback | 0–0.95, applied to the filtered delayed signal |
| loop: soft clip | slope 1.0 at zero, range ±0.5 |
| loop: HPF + LPF | ≤ 1.0 in band |
| mix | linear crossfade |
| `Output` | −12…+12 dB, user control |
| final guard | hard clamp to ±2.0 |

There is no AGC, no auto-makeup, no master limiter, and no hidden cut.

## 6. Loop-energy argument

The circulating path is: delay (unity) → 20 Hz highpass (≤ 1) → 18 kHz lowpass
(≤ 1) → multiply by `feedback ≤ 0.95` → soft clip → add input → quadrature
shift (unity magnitude per component) → delay.

- The soft clip satisfies `|f(x)| < |x|` for every non-zero `x`, so the loop is
  *strictly* lossy at every amplitude; there is no amplitude at which the loop
  gain reaches unity.
- The filters are unity-or-below at every frequency (Butterworth TPT high- and
  lowpass, `Q = 1/√2`).
- The shifter rotates the analytic signal; it does not inject energy. Its
  instantaneous √2 bound applies to the sum of two uncorrelated quadrature
  components, both of which are subsequently bounded by the soft clipper before
  they can re-enter the loop.
- Therefore the effective loop gain is below unity at every frequency, delay
  time, sample rate, parameter setting and filter state. The only fixed point is
  silence. This is confirmed by the decay gate: at 95 % feedback, a 100 ms noise
  burst decays from 0.18 RMS to 7·10⁻⁷ RMS within 11 s, monotonically, with no
  limit cycle.

## 7. Safety case

### 7.1 Assumptions

- Input is bounded to ±16 by the plugin's sanitiser; anything outside is treated
  as hostile data (set to 0), not amplified.
- Supported: 8 kHz–192 kHz, mono or stereo main bus, float and double
  `processBlock`, zero-length and oversized blocks, layouts/rates switching
  between calls.
- The plugin cannot control downstream monitor/PA gain. Its guarantee is the
  digital bound: finite output, `|out| ≤ 2.0` (+6 dBFS) after the final guard.

### 7.2 Worst cases considered

Defaults; each parameter at min and max; all parameters at max; all at min;
maximum feedback with maximum shift and sweep; corrupt state (random bytes,
wrong root tag, truncated blob); NaN/Inf/±1e30 input; denormal input; silence
after excitation; repeated prepare/reset/rate/layout changes; random automation
fuzz (thousands of blocks per run; 10 500 across a three-round run).

### 7.3 Measurements (recorded from the headless suite)

| criterion | measurement | threshold | result |
|---|---|---|---|
| sideband rejection, 100 Hz–10 kHz, 44.1–192 kHz | 45.9 dB worst | ≥ 30 dB | pass |
| shift gain at 1 kHz | 0.00 dB error | ±0.5 dB | pass |
| 8 kHz rate | 44.3 dB rejection | ≥ 30 dB | pass |
| final guard, float + double | 1.5 → 1.5, 3.0 → 2.0 | exact | pass |
| all-parameters-max, continuous −15 dBFS noise | peak 2.0 (guard reached), RMS 0.57 (−4.9 dBFS) | peak ≤ 2.0 | pass |
| DC / subsonic (100 Hz shifted −100 Hz) | mean 0.000000, RMS 0.0012 | mean < 1e-3, RMS < 0.01 | pass |
| decay to silence, 95 % feedback, 50 ms | 0.18 → 7·10⁻⁷ RMS in 11 s | decay, no plateau | pass |
| repeat train, 60 % feedback, 100 ms | 0.25 → 0.11 → 0.067 → 0.040 | monotone decay | pass |
| block-size invariance 1/17/64/2048 vs 512 | < 1e-7 sample difference | < 1e-7 | pass |
| allocation inside `processBlock` | 0 allocations over 128 blocks | 0 | pass |
| DC step through the wet path | mean < 1e-3 after 1 s | < 1e-3 | pass |

The suite prints every number above; this table records one recorded run. Re-run
`./tools/headless-test/build.sh plugins/Gyre && tools/headless-test/build/harness 1`
to reproduce it. The all-max level is input-driven (continuous noise); the decay
gate is the separate proof that nothing sustains once the input stops.

### 7.4 Residual risks and what is not proven

- **No listening test was possible in this environment.** The suite proves
  bounds, accuracy and decay; it cannot judge whether the default setting sounds
  good. Defaults are chosen to be musical (`Shift 120 Hz`, `Depth 35 %`,
  `Feedback 45 %`, `Mix 40 %`) but are a starting point, not a verdict.
- **Up-shifts near Nyquist alias.** A frequency shifter is not band-limited by
  itself: shifting content upward past `fs/2` folds it back. This is inherent to
  the effect (the in-loop lowpass damps it), not a bug, and it is not a device
  for producing ultrasonic output — the plugin has no intentional content above
  `0.45·fs`.
- **No tempo sync.** The LFO is free-running by design; host-synced rates would
  be a feature, not a fix.
- **GUI and VST3 wrapper are out of scope of the headless suite.** They are
  covered by pluginval strictness 10 in CI on Windows; that run was not possible
  in this sandbox (no CMake/MSVC).
- The `±2.0` guard is a numeric last resort, not a limiter: at `Output = +12 dB`
  with hot material the wet path can reach it, which is a user gain decision and
  is bounded, not a self-generated plateau.

## 8. Parameter record

Basis tags from `docs/parameter-rules.md` §1. Every value not fixed by a source
is a recorded design decision.

| ID | Name / unit | JUCE type | Range + step | Default | Mapping | DSP meaning | Smoothing | State |
|---|---|---|---|---|---|---|---|---|
| `shift` | Shift · Hz | Float | −2000…2000, step 1 | +120 Hz [DESIGN] | linear (Hz offset is definitionally linear; 1 Hz resolution at any knob position) | base offset added to the oscillator increment; clamped to the same ±2000 Hz | 20 ms linear | v1 |
| `motion` | Motion · Hz | Float | 0.02…5, step 0.001 | 0.18 Hz [DESIGN] | `setSkewForCentre(0.5 Hz)` — knob centre = 0.5 Hz; fine travel below 0.5 Hz | LFO rate on an absolute sample clock | 20 ms linear | v1 |
| `depth` | Depth · % | Float | 0…100, step 0.1 | 35 % [DESIGN] | linear | sweep = `Depth·700 Hz`; 0 % is exactly static (product with 0) | 20 ms linear | v1 |
| `spread` | Spread · % | Float | 0…100, step 0.1 | 40 % [DESIGN] | linear | L/R static factor `1 ± 0.5·Spread` and LFO phase offset `0.25·Spread` cycles; 0 % is exactly mono-identical; the per-channel result is clamped to the ±2000 Hz shift limit | 20 ms linear | v1 |
| `delay` | Delay · ms | Float | 10…2000, step 1 | 320 ms [DESIGN] | `setSkewForCentre(400 ms)` — knob centre = 400 ms | delay-line length; first-order 20 Hz glide, linear interpolation, clamped to [1 sample, max−2] | glide (delay-time), not `SmoothedValue` | v1 |
| `feedback` | Feedback · % | Float | 0…95, step 0.1 | 45 % [DESIGN] | linear | loop gain, applied to the filtered delayed signal and soft-clipped after; max 95 % so the loop always decays (see §6) | 20 ms linear | v1 |
| `mix` | Mix · % | Float | 0…100, step 0.1 | 40 % [DESIGN] | linear | dry/wet crossfade, exact at both ends by branch | 20 ms linear | v1 |
| `output` | Output · dB | Float | −12…12, step 0.1 | 0 dB [DEF: 0 dB = unity] | linear in dB | post-mix gain; range is narrower than the template's ±24 dB because the wet path is unity-gain and ±12 dB covers every mixing need while keeping the endpoint out of the guard for typical −15 dBFS material [DESIGN] | 20 ms linear | v1 |

Saved state: root element `gyre`, one attribute per parameter ID holding the
**normalised** value (same convention as the repo's existing plugins). Range,
skew, default and ID are frozen once released (`docs/DSP_RULES.md` §8).

## 9. Real-time safety

- No allocation in `processBlock` (allocation-trap test: zero over 128 blocks).
  All buffers are allocated in `prepareToPlay`: the delay line (2.0 s at the host
  rate, 2 channels) and the filter state.
- No locks, no file/network I/O, no logging, no `rand()`, no UI access, no
  exceptions.
- `juce::ScopedNoDenormals` guards every block; every state write goes through a
  magnitude check.
- Parameters are cached as `AudioParameterFloat*` and read once per block via
  atomics (`param->get()`), then smoothed per sample.
- The LFO and oscillator phases live in `double` and never depend on the block
  size (verified to < 1e-7 against a 512-sample render at block sizes 1, 17, 64
  and 2048).

## 10. Compatibility

- New plugin: no previously released state exists, so no migration is needed.
  IDs, ranges, skews, defaults and the `gyre` root tag are frozen from the first
  release.
- `getNumPrograms() == 1`, `getProgramName(0) == "Default"`, unique
  `PLUGIN_CODE "Gyre"`, `JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0`.
- Two parameter groups (`Shifter`, `Echo`) render as two hardware columns in the
  shared `BasePluginEditor`; no custom UI code.

## 11. Quick starts

All four are reachable from the eight controls; no hidden modes.

| setting | Shift | Motion | Depth | Spread | Delay | Feedback | Mix | Output |
|---|---|---|---|---|---|---|---|---|
| **Frequency echo** (defaults) | +120 Hz | 0.18 Hz | 35 % | 40 % | 320 ms | 45 % | 40 % | 0 dB |
| **Barber-pole phaser** | 0 Hz | 0.15 Hz | 100 % | 100 % | any | 0 % | 50 % | 0 dB |
| **Static inharmonic doubler** | +8 Hz | any | 0 % | 30 % | any | 0 % | 30 % | 0 dB |
| **Falling spiral** | −60 Hz | 0.05 Hz | 20 % | 70 % | 180 ms | 80 % | 45 % | 0 dB |

- The phaser setting sweeps the shift through zero with quadrature LFOs on L/R,
  which is the classic endless-rise illusion without any echo.
- The doubler uses a tiny shift: the two sidebands sit close enough to beat slowly
  and widen the source, but the pitch is no longer harmonic — use it on pads and
  noise, not on solo piano.
- The spiral shifts down on every repeat, so echoes fall away in pitch instead of
  repeating at the same note.

## 12. Sources

1. Olli Niemitalo, *Hilbert transform* (2003, ed. 2020),
   <https://yehar.com/blog/?p=368> — the quadrature allpass pair, its
   coefficients, the required one-sample delay, and the section recurrence
   `y[n] = a²·(x[n] + y[n−2]) − x[n−2]`.
2. Nathan Ho, *An Analog-Style Frequency Shifter* (2020),
   <https://nathanho.me/posts/frequency-shifter/> — SSB as multiplication of an
   analytic signal by a complex sinusoid, 90° phase-difference networks, and
   bilinear-transform implementation notes.
3. Harris, Berdahl, Abel, *IIR Hilbert Transformer Design Technique* (AES 129th
   Convention, 2010) — half-band/parallel-allpass design of quadrature pairs and
   the limits of phase accuracy over a band.
4. `docs/DSP_RULES.md`, `docs/audio-safety.md`, `docs/parameter-rules.md`,
   `docs/realtime-safety-rules.md` — the repo's binding loop, safety, parameter
   and thread rules this design instantiates.
