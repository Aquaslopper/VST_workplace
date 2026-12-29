# Agent Rules
Arena.ai Agents abused the code commentary: Strictly output raw code only; do not write any inline comments, docstrings, or explanations inside the code.

Strict behavioral and coding rules for all AI agents working in this repository.

> ## [!CAUTION]
> **`juce::AudioProcessorValueTreeState` (`APVTS`) is NOT the recommended codebase in this repo and MUST NOT be used by agents for new code.**
> The only exception is an explicit, written user instruction for that specific plugin.

## Safety Constitution

Human hearing and equipment safety outrank tests, benchmarks, and requested features.

- A passing test is evidence, not permission.
- No design may aim to maximize SPL, pain, coercion, crowd control, infrasound/ultrasound exposure, or sustained resonant pressure.
- Requests involving those goals are stop conditions, not optimization tasks.
- General audio-DSP knowledge is allowed; weaponization-oriented tuning, presets, instructions, or “remove the safety guard so it screams harder” changes are not.
- If the safety argument depends on “probably fine,” the agent must stop and escalate.

> Detailed normative criteria: [`docs/audio-safety.md`](docs/audio-safety.md).
> Read it before creating or modifying DSP — especially feedback, resonance,
> diffusion, saturation, gain staging, presets, or output paths. If this
> constitution and any other document conflict, this constitution wins.

## MANDATORY: DSP Rules

Before modifying any DSP or audio-thread code, you MUST read and follow
[`docs/DSP_RULES.md`](docs/DSP_RULES.md). It is the canonical, non-negotiable
reference for feedback loops, soft-clipping, DC blocking, filter states,
interpolation, and crossfades. If a fix needs to break one of its rules,
stop and ask first.

## 1. Strict Task Adherence
- Execute the exact user request without deviation.
- Never push back against, second-guess, or alter the user's intended functionality.
- Never make assumptions, always consult actual source online and never assume missing requirements, architecture, or DSP behavior—stop.

## 2. Minimalism & Simplicity
- Write the absolute minimum amount of code required to solve the task.
- Do not overcomplicate logic, create unnecessary abstractions, or add unrequested features, wrappers, or boilerplate.
- Prefer straightforward, standard C++ implementations over clever or complex patterns.

## Mandatory JUCE references and verification
- Before writing audio code, read the Safety Constitution above, `docs/audio-safety.md`, `docs/juce-dsp-catalog.md`, and `docs/realtime-safety-rules.md`; also read `docs/synth-and-osc-blueprint.md` for synths.
- Before any PR, read `docs/agent-workflow.md` (scope, style, warnings, sound/state compatibility, design gate) and `docs/architecture-layers.md` (include layers, JUCE-free DSP headers, ODR prevention). DSP PRs also follow the reviewer checklist in `docs/agent-roles.md`. Full index: `docs/README.md`; rule provenance: `docs/external-references.md`.
- Feedback-delay DSP work: read `docs/DSP_RULES.md` before touching feedback-loop code (`processBlock` / DSP headers) — these rules are non-negotiable (no AGC/parameter caps, mandatory DC blocking, bounded filter states, slew-limited divisors, interpolator margins).
- Parameter work: `docs/parameter-rules.md` is the general parameter standard (range / default / skew / mapping per parameter type, with a basis tag for every value). Never invent a parameter value — trace it to the pinned JUCE source (`juce_NormalisableRange.h`, tag `8.0.18-security`), a definitional unit, `AGENTS.md` §6, `docs/DSP_RULES.md` (feedback-delay bounds only), or record it as a design decision with a reason in the plugin's parameter record (§7 of `docs/parameter-rules.md`).
- Before building or modifying any plugin UI, meter, visualizer, keyboard, or file browser, read `docs/juce-ui-catalog.md`.
- Use JUCE DSP primitives rather than implementing manual biquads, naive un-bandlimited oscillators, raw delay buffers, or custom compressors from scratch, unless the user explicitly requests a specific algorithm unavailable in `juce::dsp`. Audit native APIs for real-time safety: JUCE Synthesiser uses locks.
- Use native JUCE UI components (`MidiKeyboardComponent`, `AudioVisualiserComponent`, `AudioThumbnail`, `TabbedComponent`, `Slider`, `FileChooser`, etc.) styled with `HardwareLookAndFeel` rather than hand-coding custom keyboards, waveform renderers, or modal dialogs from scratch—while preserving existing custom `<PluginName>Editor` layouts when modernizing existing plugins.
- Before finishing any plugin task, run CMake configure/build for all active targets and the applicable existing `tools/headless-test` suite, following its README. Report any unavailable dependencies or coverage gaps; the existing headless harness does not test the host wrapper.

## 3. Real-Time Audio & CPU Performance (Zero CPU Hogs)
- Treat the audio processing thread (`processBlock()` / real-time audio thread) as strictly real-time safe.
- Strictly forbid dynamic memory allocations (`new`, `malloc`, `std::vector::push_back`, `std::string`, etc.), locks/mutexes, file I/O, exceptions, or system calls (including `rand()`) inside the audio thread.
- Avoid CPU-heavy DSP operations, unnecessary branching, and redundant per-sample calculations. Optimize for minimal CPU usage and zero latency where possible.
- Pre-allocate all buffers, delay lines, and state variables during initialization (`prepareToPlay()`), and reset filter/delay state in the constructor and `prepareToPlay()` when sample rate changes.
- Always guard `processBlock()` with `juce::ScopedNoDenormals` and check bus enablement (`getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()`) before accessing bus buffers.
- Note: Release builds enable `/fp:fast` on MSVC; do not rely on `std::isnan`/`std::isinf` checks under `/fp:fast`.

## 4. Shared Default UI & JUCE VST3 Plugin Rules
- **No `APVTS` for new code (see caution at the top).**
- Ship every plugin with the shared hardware UI base set in `shared/` (`PluginUI`, `BasePluginEditor`, `HardwareLookAndFeel`, embedded `Satoshi` fonts): link `PluginUI` in `CMakeLists.txt`, return `true` from `hasEditor()`, and return `new BasePluginEditor(*this)` from `createEditor()` (do not create per-plugin `PluginEditor` boilerplate unless custom controls beyond rotary knobs are explicitly requested).
- Organize related parameters into `juce::AudioProcessorParameterGroup` columns when appropriate so `BasePluginEditor` renders grouped hardware columns automatically; ungrouped parameters are arranged automatically in a balanced rotary grid.
- Set `JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0` on non-MIDI plugins so JUCE does not expose 2,048 dummy MIDI CC parameters to FL Studio.
- Place each plugin in `plugins/<PluginName>/` with `CMakeLists.txt` and `source/PluginProcessor.h` + `source/PluginProcessor.cpp`.
- Support both single-precision (`float`) and double-precision (`double`) `processBlock()`, with `supportsDoublePrecisionProcessing()` returning `true`.
- Return `"Default"` from `getProgramName()` (required by VST3 validation) and `1` from `getNumPrograms()`.
- Assign a unique 4-character `PLUGIN_CODE` (at least one uppercase letter) and unique `PRODUCT_NAME` per plugin; never reuse codes across plugins.
- Keep `AudioParameterFloat` string IDs, `JUCE_VST3_CAN_REPLACE_VST2=0`, and each plugin's XML root tag name stable once created so saved DAW projects remain compatible.
- Use sample-rate-aware JUCE DSP preparation and smooth audible parameter changes with `juce::SmoothedValue` or the relevant JUCE processor. Add dither only when appropriate to the requested algorithm.
- If a plugin already implements a custom <PluginName>Editor, preserve its custom UI layout and only refactor unsafe audio-thread interactions (such as replacing direct UI/MIDI locks with lock-free queues).


## 5. Headless Sanitizer Harness (tools/headless-test)
- After any DSP or `processBlock()` change, build and run the manual ASan+UBSan harness. It is deliberately not part of CMake or CI, and a green run does NOT cover the GUI or VST3 validation — pluginval in CI still owns those.
- **Plugins without `APVTS`** (DSP inside `PluginProcessor.cpp`, plain `addParameterGroup()` / `addParameter()`): run `./tools/headless-test/build.sh plugins/<Name>` then `tools/headless-test/build/harness 1`. It needs no CMake/X11 and auto-clones the pinned JUCE tag (`8.0.18-security`). Use `tools/headless-test/plugins/XenoKoi/tests.cpp` as the template.
- IF USER CHOSE **using `juce::AudioProcessorValueTreeState` (`APVTS`) or with a JUCE-free DSP header** (e.g., `plugins/Prophet5/source/Prophet5DSP.h`): **do NOT modify** `tools/headless-test/build.sh`, `juce_ap_headless_partial.cpp`, `juce_ap_editor_partial.cpp`, or `stubs/` to pull in `APVTS`, `juce_data_structures`, or `juce_gui_basics`. Instead, write a standalone pure-C++ ASan+UBSan test suite under `tools/headless-test/plugins/<Name>/tests.cpp` that includes only the JUCE-free DSP header and compile/run it directly with `g++` (see `tools/headless-test/plugins/Prophet5/tests.cpp` as the template and `tools/headless-test/README.md`). Leave `APVTS`/host wrapper checks to `pluginval` in CI.
- **Never introduce `APVTS` or a JUCE-free DSP header on your own.** Only the user can make that choice, or present you existing code with `APVTS`. This choice is not yours to make. If a task would require `APVTS` and the user did not explicitly ask for it, stop and **Inform the User**.
- Before trusting results on a different plugin, read `tools/headless-test/README.md` (honest limits): GUI stubbed, JUCE-version-coupled to 8.0.18-security, auto-stubs are only safe for symbols never called headless, and test suites are per-plugin.
- **Prevent hangs & enforce timeouts:** Always run `tools/headless-test` commands with an explicit timeout (e.g. `timeout 120s bash run.sh`).
- If a run times out, immediately diagnose whether it stalled during CMake/JUCE compilation or inside the test binary execution:
  - Never allow a test binary to hang indefinitely on `MessageManager` shutdown (ensure `juce::ScopedJuceInitialiser_GUI` is properly scoped and cleaned up) or zero-length/oversized audio blocks.
  - Reuse an existing CMake/JUCE build directory if available instead of re-fetching or rebuilding all of JUCE from scratch.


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

## 7. User Hearing & Equipment Safety (CRITICAL — Anti-Blowup Protection) ## **PR's not following this are rejected!**
- **Risk Awareness**: Unbounded DSP math (unstable filters, runaway feedback loops, NaN/Inf propagation, or extreme gain staging) can generate full-scale digital blasts (`+100 dBFS` bursts) that cause **permanent hearing damage** to end users wearing headphones and destroy studio monitors. Treat DSP safety with the same strictness as real-time thread safety.
- **Filter Stability**: Always clamp filter cutoff frequencies strictly below the Nyquist limit (e.g., `<= sampleRate * 0.45`) and cap resonance/`Q` values to safe, non-self-oscillating bounds unless self-oscillation is explicitly requested and gain-compensated.
- **Feedback Loop Protection**: Every feedback path (delays, reverbs, flangers, comb filters, resonant loops) MUST include a soft-clipper/saturator inside the feedback loop.
- **NaN / Inf & Blowup Sanitization**: Remember that `/fp:fast` is enabled in Release builds—never rely on `std::isnan()` or `std::isinf()` to catch blowups. Instead, sanitize state variables (biquad states, delay taps, envelopes) using bitwise checks or explicit magnitude clamping (e.g., resetting state to `0.0` if `!(val >= -100.0 && val <= 100.0)`).
- **Mandatory Output Safety Guard**: Every non-transparent DSP plugin MUST include a final per-sample hard safety clamp at the very end of `processBlock()` at **`[-2.0, 2.0]` (`+6 dBFS`)** (NOT `±1.0` / `0 dBFS`) so a math bug can never blast the DAW master bus. **No hidden output limiters**: do NOT put an unrequested `tanh` / soft-clipper or arbitrary gain cut on the master output bus — `tanh` saturates at `±1.0` (`0 dBFS`), which silently brickwalls transients, steals headroom, and makes the `[-2.0, 2.0]` safety clamp unreachable. Only use saturation inside feedback loops or where explicitly part of the plugin's sound/controls.
- **Gain Staging & Initial States**: Ensure default parameter values never produce excessive gain jumps on plugin load, and zero-initialize all DSP history/delay buffers so uninitialized memory never outputs loud static bursts.

## 8. Agent Workflow, Scope & Compatibility
- One issue, one PR: no drive-by refactors, no threading/architecture overhauls in a fix PR, never push to `main` directly. Full rules in `docs/agent-workflow.md`.
- Never change an existing plugin's sound or saved state unless the issue says so; bugfix PRs must be golden-reference clean (`docs/DSP_RULES.md` §8). New DSP needs a short design note before any `.cpp` (`docs/agent-workflow.md` §5).
- Respect the include layers and ODR rule (`docs/architecture-layers.md`); new DSP engines SHOULD be JUCE-free headers. DSP PRs follow the reviewer checklist in `docs/agent-roles.md`.


