# Undertow — design note

Stereo wobble chorus. A slow sine LFO sweeps two short delay lines (one per
channel, offset by a user-set "Spin" angle), so the wet signal drifts in and
out of pitch and phase against the dry signal, and a tone filter darkens the
wet path. The effect reads like a sea swell pulling the sound sideways.

Scope: this is a **non-feedback** effect. No loop exists, so the feedback
rules in `docs/DSP_RULES.md` §1–§2 do not apply to it. Nothing resonates
after the input stops.

## 1. Topology and gain map

```
in ──┬────────────────────────────── dry ──┐
     │                                     × (1 − Mix)
     └─ DelayLine[ch] (Lagrange3rd) ─ TPT LPF (Tone, 12 dB/oct) ─ wet ─ × Mix ─┤
                                                                          +
                                                              × Gain (≤ +6 dB) ─ clamp ±2.0 ─ out
```

- Delay time per channel: `d(t) = 7 ms + Depth · 5 ms · sin(2π·φ(t) + spin_ch)`
  where `φ` is one phase accumulator (double) advanced by `Rate / fs` per
  sample, and `spin_ch = 0` for left and `Spin/360` cycles for right.
  Delay stays in [2 ms, 12 ms]: always positive, always within the buffer.
- Tone: TPT state-variable lowpass, `Q = 1/√2` (Butterworth, maximally flat,
  no resonant peak). Cutoff is clamped to `≤ 0.45 · fs` [AGENTS §7].
- Gain above unity: only the **output Gain** (up to +6 dB). Mix is a plain
  crossfade with weights `(1 − Mix)` and `Mix` that sum to 1, so the mix stage
  cannot add gain. The wet path is unity-gain at DC and the Butterworth lowpass
  has no peaking, so the only over-unity source is Lagrange interpolation
  overshoot (small, a few % at most for slow sweeps).
- Gain staging: default Gain is 0 dB, Mix 50 %, so there is no load-time jump.
- Hidden makeup gain: none. No AGC, no limiter, no soft clipper on the master.

## 2. Loop-energy argument

No feedback path exists, so there is no loop gain to bound. Energy in equals
energy out (up to the Gain stage). The output at any time is a finite sum of
delayed and filtered copies of the input, which is bounded by the input peak
times `(1 − Mix) + Mix · G_interp` (`G_interp ≈ 1`). The final `[-2, 2]` clamp
and the input sanitiser guard the numerical edge cases.

## 3. Assumptions

- Mono or stereo (in-place, matching layouts only), any sample rate
  44.1–192 kHz. `prepareToPlay` sizes the delay line from the sample rate.
- `processBlock` in `float` and `double`. The DSP state is always `double`
  (state-precision rule, `docs/realtime-safety-rules.md`); samples are cast at
  the boundary.
- Input samples outside ±100 or NaN are treated as 0 before reaching the delay
  line. Under `/fp:fast` the check is a range check, not `std::isnan`.
- Downstream monitor/transducer gain is outside the plugin's control. The plugin
  does not guarantee any listening level. The output is bounded at ±2.0 (+6 dBFS)
  digital, and by construction it cannot emit a tone after the input stops.
- Latency: none reported. The wet path is a 7 ms average delay, which is the
  chorus effect itself, so the dry and wet signals are intentionally not
  time-aligned. Comb colouring at Mix ≈ 50 % is part of the sound.

## 4. Worst cases considered

- Defaults: Rate 0.5 Hz, Depth 50 %, Spin 90°, Tone 12 kHz, Mix 50 %, Gain 0 dB.
- Endpoints: Rate 0.05 Hz and 8 Hz; Depth 0 % and 100 %; Spin 0° and 180°;
  Tone 800 Hz and 20 kHz (clamped to 0.45 fs); Mix 0 % and 100 %; Gain −24 dB
  and +6 dB. All are tested in `tools/headless-test/plugins/Undertow/tests.cpp`.
- Silence after an excitation burst: the output decays to zero within the
  12 ms delay span plus filter settle time (tested).
- Corrupt/out-of-range state, automation fuzz, sample-rate switches, and
  block-size changes: the parameter values are clamped by their ranges and
  the DSP sanitises its input. The phase accumulator is wrapped to [0, 1).
- Zero-length and oversized blocks: handled by per-sample loops with no
  allocation.

## 5. Parameter record (`docs/parameter-rules.md` §7)

| ID (v1) | Name / unit | JUCE type | Range, step | Default (basis) | Mapping | DSP meaning | Smoothing |
|---|---|---|---|---|---|---|---|
| `rate` | Rate, Hz | Float | 0.05…8.0 Hz, 0.001 | 0.5 Hz [DESIGN] | power skew, centre 0.5 Hz (interior) [DESIGN: keeps most of the knob for slow swells] | LFO frequency | `SmoothedValue<double>`, 50 ms [DESIGN] |
| `depth` | Depth, % | Float | 0…100 %, 0.1 | 50 % [DESIGN] | linear, `%`/100 = unit | scales the 5 ms swing (see below) | `SmoothedValue<double>`, 50 ms [DESIGN] |
| `spin` | Spin, deg | Float | 0…180°, 1 | 90° [DEF: quadrature stereo] | linear | right-channel LFO offset, `spin/360` cycles | `SmoothedValue<double>`, 50 ms [DESIGN] |
| `tone` | Tone, Hz | Float | 800…20 000 Hz, 1 | 12 kHz [DESIGN] | power skew, centre 5 kHz (interior) [DESIGN] | wet-path lowpass cutoff, clamped `≤ 0.45 fs` | `SmoothedValue<double>`, 30 ms; coefficients refreshed every 8 absolute samples |
| `mix` | Mix, % | Float | 0…100 %, 0.1 | 50 % [DESIGN] | linear | `(1−m)·dry + m·wet` | `SmoothedValue<double>`, 20 ms |
| `gain` | Gain, dB | Float | −24…+6 dB, 0.01 | 0 dB [DEF: unity] | linear in dB; converted via `Decibels::decibelsToGain`; smoothing done on linear gain | output gain | `SmoothedValue<double>`, 20 ms |

Fixed DSP constants (one definition each, in `PluginProcessor.h`):
centre delay 7 ms [DESIGN], max swing 5 ms [DESIGN], delay buffer margin for
Lagrange interpolation [JUCE], output clamp ±2.0 [REPO AGENTS §7], Q 1/√2
[DEF: Butterworth].

Groups for the editor: **Wobble** (Rate, Depth, Spin), **Tone** (Tone, Mix),
**Output** (Gain). Frozen once released: IDs, ranges, skews, defaults, unit,
the XML root tag `undertow`.

## 6. State

No APVTS (AGENTS §4). Plain `AudioParameterFloat`s in `AudioProcessorParameterGroup`s.
State is XML with the root tag `undertow`, holding each parameter's value.
`setStateInformation` clamps every restored normalised value to [0, 1] (so to its
range), ignores NaN and unknown tags, so corrupt state degrades to defaults.

## 7. Test plan

Headless (`tools/headless-test/build.sh plugins/Undertow`), ASan+UBSan:

- Defaults and parameter endpoints match this record.
- Silence in → exact silence out (bit-exact zero).
- Finite, bounded output at min/max/default for every parameter, under sweeps.
- Decay: after a 0.1 s burst, output reaches silence within 50 ms.
- Partition invariance (block 512 vs 37 vs 1): renders match within −80 dB.
- Rate invariance: 44.1, 48, 96, 192 kHz run finite and bounded.
- float and double `processBlock` both work and agree.
- State round-trip and corrupt-state load.
- Allocation trap during `processBlock`.

pluginval (CI) still owns VST3 validation and the GUI.

## 8. Verification status

- Headless ASan+UBSan suite (`tools/headless-test/build.sh plugins/Undertow`,
  JUCE 8.0.18-security): 76 checks pass, including the allocation trap during
  `processBlock`, block-size invariance (37 and 1 vs 512), rates 44.1–192 kHz,
  float/double, mono, hostile input, and state round-trip/corrupt state.
- Full-JUCE syntax check of `PluginProcessor.cpp` with `-Wall -Wextra -Wshadow`
  (includes the shared `BasePluginEditor.h`): no warnings.
- Not run in this environment: CMake/VST3 build (needs the Windows toolchain
  or X11/freetype/ALSA headers on Linux) and pluginval, which run in CI.
  The GUI has not been exercised.
