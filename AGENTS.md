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
