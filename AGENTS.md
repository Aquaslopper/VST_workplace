# Agent Rules

Strict behavioral and coding rules for all AI agents working in this repository.

## 1. Strict Task Adherence
- Execute the exact user request without deviation.
- Never push back against, second-guess, or alter the user's intended functionality.
- Never make assumptions about missing requirements, architecture, or DSP behavior—stop and ask for clarification if anything is ambiguous.

## 2. Minimalism & Simplicity
- Write the absolute minimum amount of code required to solve the task.
- Do not overcomplicate logic, create unnecessary abstractions, or add unrequested features, wrappers, or boilerplate.
- Prefer straightforward, standard C++ implementations over clever or complex patterns.

## 3. Real-Time Audio & CPU Performance (Zero CPU Hogs)
- Treat the audio processing thread (`processBlock()` / real-time audio thread) as strictly real-time safe.
- Strictly forbid dynamic memory allocations (`new`, `malloc`, `std::vector::push_back`, `std::string`, etc.), locks/mutexes, file I/O, exceptions, or system calls (including `rand()`) inside the audio thread.
- Avoid CPU-heavy DSP operations, unnecessary branching, and redundant per-sample calculations. Optimize for minimal CPU usage and zero latency where possible.
- Pre-allocate all buffers, delay lines, and state variables during initialization (`prepareToPlay()`), and reset filter/delay state in the constructor and `prepareToPlay()` when sample rate changes.
- Always guard `processBlock()` with `juce::ScopedNoDenormals` and check bus enablement (`getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()`) before accessing bus buffers.
- Note: Release builds enable `/fp:fast` on MSVC; do not rely on `std::isnan`/`std::isinf` checks under `/fp:fast`.

## 4. Shared Default UI & JUCE VST3 Plugin Rules
- Ship every plugin with the shared hardware UI base set in `shared/` (`PluginUI`, `BasePluginEditor`, `HardwareLookAndFeel`, embedded `Satoshi` fonts): link `PluginUI` in `CMakeLists.txt`, return `true` from `hasEditor()`, and return `new BasePluginEditor(*this)` from `createEditor()` (do not create per-plugin `PluginEditor` boilerplate unless custom controls beyond rotary knobs are explicitly requested).
- Organize related parameters into `juce::AudioProcessorParameterGroup` columns when appropriate so `BasePluginEditor` renders grouped hardware columns automatically; ungrouped parameters are arranged automatically in a balanced rotary grid.
- Set `JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0` on non-MIDI plugins so JUCE does not expose 2,048 dummy MIDI CC parameters to FL Studio.
- Place each plugin in `plugins/<PluginName>/` with `CMakeLists.txt` and `source/PluginProcessor.h` + `source/PluginProcessor.cpp`.
- Support both single-precision (`float`) and double-precision (`double`) `processBlock()`, with `supportsDoublePrecisionProcessing()` returning `true`.
- Return `"Default"` from `getProgramName()` (required by VST3 validation) and `1` from `getNumPrograms()`.
- Assign a unique 4-character `PLUGIN_CODE` (at least one uppercase letter) and unique `PRODUCT_NAME` per plugin; never reuse codes across plugins.
- Keep `AudioParameterFloat` string IDs, `JUCE_VST3_CAN_REPLACE_VST2=0`, and each plugin's XML root tag name stable once created so saved DAW projects remain compatible.
- For DSP plugins: scale sample-rate-dependent math via `overallscale = getSampleRate() / 44100.0` (guarding `getSampleRate() > 0.0`), smooth parameters block-to-block (`A`/`B` interpolation) to prevent zipper noise, and use Airwindows-style `fpdL`/`fpdR` xorshift32 denormal/dither handling when processing non-transparent DSP.

## 5. Headless Sanitizer Harness (tools/headless-test)
- After any DSP or `processBlock()` change, build and run the manual harness: `./tools/headless-test/build.sh plugins/<Name>` then `tools/headless-test/build/harness 1`. It is ASan+UBSan, needs no CMake/X11/CMake, auto-clones the pinned JUCE tag, and is deliberately not part of the CMake build or CI.
- It catches heap OOB, UB, and silent/non-finite output deaths (it found the XenoKoi delay-tap OOB). A green run does NOT cover the GUI or VST3 validation — pluginval in CI still owns those.
- Before trusting results on a different plugin, read `tools/headless-test/README.md` (honest limits): GUI stubbed, JUCE-version-coupled to 8.0.18-security, auto-stubs are only safe for symbols never called headless, and test suites are per-plugin (`plugins/XenoKoi/tests.cpp` is the template).

## 6. Audio Engineering & Industry-Standard Parameter Conventions
- Strictly follow music production, mixing, and mastering industry standards for all parameter labels, units, value ranges, and tapers/scaling.
- **Units & Labels**: Use clean, standard hardware/DAW unit labels in `AudioParameterFloat` / UI readouts:
  - Level / Gain / Threshold / Ceiling: Display as `dB` (never `dBFS`, `decibels`, or raw linear gain values like `0.0–1.0` unless explicitly requested as a percentage/ratio).
  - Frequency: Display as `Hz` (switching cleanly to `kHz` above 1,000 Hz where appropriate, or keeping consistent `Hz` with proper formatting).
  - Time (Attack, Release, Delay, Pre-Delay): Display as `ms` (or `s` for longer times > 1,000 ms).
  - Ratio: Format as `X:1` (e.g., `4.0:1`, `Inf:1` for limiting).
  - Dry/Wet Mix & Depth: Display as `%` (`0%` to `100%`).
  - Q / Bandwidth / Resonance: Display as `Q` (dimensionless, e.g., `0.71` to `10.0`).
  - Stereo Width / Pan: Display Width as `%` (`0%` mono, `100%` normal, `200%` wide) and Pan as `L` / `C` / `R` (e.g., `50L`, `C`, `50R`).
- **Parameter Naming**: Keep parameter display names short, clear, and recognizable from classic studio hardware and professional DAWs (e.g., `Threshold`, `Ratio`, `Attack`, `Release`, `Makeup`, `Drive`, `Mix`, `Ceiling`, `HPF`, `LPF`). Avoid overly technical DSP jargon in user-facing labels.
- **Perceptual Scaling (Skew/Taper)**: Apply musically appropriate parameter curves (`NormalisableRange` skew factors or logarithmic mapping) so knobs feel natural—e.g., logarithmic scaling for frequency (`20 Hz–20 kHz`) and time constants, and fine resolution around `0 dB` for gain/trim controls.
- **Sensible Defaults**: Set default parameter values to transparent, musically useful starting points (e.g., `0.0 dB` for Gain/Trim, `100%` for Mix on insert effects unless parallel by design, `0.71` for Q).

## 7. User Hearing & Equipment Safety (CRITICAL — Anti-Blowup Protection)
- **Risk Awareness**: Unbounded DSP math (unstable filters, runaway feedback loops, NaN/Inf propagation, or extreme gain staging) can generate full-scale digital blasts (`+100 dBFS` bursts) that cause **permanent hearing damage** to end users wearing headphones and destroy studio monitors. Treat DSP safety with the same strictness as real-time thread safety.
- **Filter Stability**: Always clamp filter cutoff frequencies strictly below the Nyquist limit (e.g., `<= sampleRate * 0.45`) and cap resonance/`Q` values to safe, non-self-oscillating bounds unless self-oscillation is explicitly requested and gain-compensated.
- **Feedback Loop Protection**: Every feedback path (delays, reverbs, flangers, comb filters, resonant loops) MUST include a soft-clipper/saturator inside the feedback loop.
- **NaN / Inf & Blowup Sanitization**: Remember that `/fp:fast` is enabled in Release builds—never rely on `std::isnan()` or `std::isinf()` to catch blowups. Instead, sanitize state variables (biquad states, delay taps, envelopes) using bitwise checks or explicit magnitude clamping (e.g., resetting state to `0.0` if `!(val >= -100.0 && val <= 100.0)`).
- **Mandatory Output Safety Guard**: Every non-transparent DSP plugin MUST include a final per-sample output safety clamp/soft-clip at the very end of `processBlock()` (e.g., hard-clamping output samples to `[-2.0, 2.0]` / `+6 dBFS` after soft saturation) so a math bug can never blast the DAW master bus.
- **Gain Staging & Initial States**: Ensure default parameter values never produce excessive gain jumps on plugin load, and zero-initialize all DSP history/delay buffers so uninitialized memory never outputs loud static bursts.


## 8. WRAP GLT — Three-Knob Delay Stack (PSXVerb)

WRAP GLT is **not** a wrap morph and not a crossfade between two engines. It is
a plain delay concept: a delay whose feedback is laid out as stacked layers.

| Knob | Means | Range | Default |
|---|---|---|---|
| **GTL** (`rev_wrap_glitch`) | Feedback — the level returned by each pass. 0 = off. | 0–100 % (capped at 0.95 internally) | 0 |
| **TIME** (`gtl_time_ms`) | Spacing between stacked layers. | 0–500 ms, shifted-log taper | 5 ms |
| **PITCH** (`gtl_pitch_oct`) | Transposition **per repeat**, in **whole octaves only**. Not semitones: a semitone step turns the stack into a harmonizer, which is the thing this control must not be. | −12 … +12 octaves, 1-octave steps | 0 |

`rev_wrap_glitch` keeps its parameter ID and float type (§4); only its meaning
changed, from morph amount to feedback.

### How it is built

- **Eight layers**, the number of write destinations the SPU reverb has. Fixed;
  never a percentage, never more than eight.
- Layer *n* is read at `n × TIME` behind the write head, transposed by
  `2^(n × PITCH)`, and weighted `w_n = (1−g)·g^(n−1)` where `g` is GTL.
- **No recursion.** Eight finite taps read the tank wet, so the structure is
  bounded by construction rather than by a limiter catching it.
- Transposition is a **swept read head**: the read index advances by `ratio` per
  output sample, so the head's delay offset moves by `(1 − ratio)`. Two heads
  half a window apart are crossfaded by a raised cosine whose taps are exactly
  zero where each head wraps, and the two gains sum to 1.
- Stage sits on the **wet path only**, after the tank: the dry signal never
  passes through it, and no other knob changes meaning.

### Safety invariants (§7)

- `Σ w_n = 1 − g^8 ≤ 1`: the stack can never add gain, at any GTL setting.
- Feedback is hard-capped at 0.95, below unity, always.
- A DC blocker sits **after** the shifter heads: a transposition cannot move DC,
  and folded high-ratio content lands there.
- An anti-alias low-pass sits **ahead of** the heads.
- The stage output is soft-clipped, and the plugin's final −1 dBFS clamp is
  untouched and unreachable by these knobs.
- At GTL 0 the block is a pass-through: **bit-identical** to the engine without
  it, provable sample for sample.

### Consequences to keep in mind

- At TIME 0 ms with PITCH 0 the layers coincide, so a zero-length delay is an
  identity and the stage is a no-op. With PITCH ≠ 0 the layers differ in rate and
  the stack is audible. A zero-length delay cannot "stack" further without
  becoming the unstable zero-delay feedback loop §7 forbids.
- Large |PITCH| values put content above Nyquist. The result is deliberately
  lo-fi and aliased; it is bounded and DC-free, not clean.

### Gates (all five must pass before this ships)

1. GTL 0 %: TIME and PITCH are inert, output identical sample for sample.
2. GTL 100 %, TIME 0 ms and 500 ms, PITCH ±12: peak ≤ full scale, DC < 2 % of
   signal, tail decays ≥ 20 dB in 12 s and never grows.
3. Cold engine with no input: exactly 0 at every knob position.
4. Full-scale input at extremes: no non-finite output under ASan/UBSan.
5. A 440 Hz tone gains ≥ 4× energy at 880 Hz with +1 octave and at 220 Hz with
   −1 octave.
