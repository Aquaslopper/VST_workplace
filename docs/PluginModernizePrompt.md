# Task: Modernize `plugins/<PluginName>` to JUCE DSP & Real-Time Safety Standards

## Objective
Audit and refactor `plugins/<PluginName>` (restored from `archive/`) to comply strictly with all rules in `AGENTS.md` (specifically enforcing **AGENTS.md §7**), `docs/juce-dsp-catalog.md`, `docs/realtime-safety-rules.md`, and (if applicable) `docs/synth-and-osc-blueprint.md`.

## Requirements
- Do not run CMake, the compiler or any tests before points 1–5 are finished. Copying a plugin from archive/ to plugins/ needs no check.

1. **Strict Compliance with `AGENTS.md` §7 & Removal of Hidden Limiters:**
   - Audit the entire signal path in `processBlock()` and **remove any hidden or unrequested limiters, hard-clippers (`jlimit`/`clamp`), or soft-clippers (`tanh`)** unless explicitly part of the requested effect. Preserve full floating-point DAW headroom.
2. **CMake & Build:**
   - Ensure `plugins/<PluginName>/CMakeLists.txt` links `juce::juce_dsp` and `PluginUI`, preserving its existing `PLUGIN_CODE` and `PRODUCT_NAME`.
3. **Preserve DAW State Compatibility:**
   - Keep all existing APVTS parameter string IDs, ranges, and the XML root tag in `getStateInformation`/`setStateInformation` completely unchanged so saved FL Studio projects load all parameter states accurately. Fix any missing null-pointer guards in `setStateInformation`.
4. **Upgrade DSP & Oscillators:**
   - Replace manual filter loops, raw delay buffers, or naive oscillators with native `juce::dsp` primitives (`StateVariableTPTFilter`, `LadderFilter`, `DelayLine`, `Oscillator`, `ProcessorChain`, `SmoothedValue`, etc.). Ensure all DSP objects are properly initialized in `prepareToPlay(sampleRate, samplesPerBlock)` and reset cleanly on state/sample-rate changes.
5. **Real-Time Safety:**
   - Enforce `juce::ScopedNoDenormals` and verify zero heap allocations, locks, or I/O in `processBlock` (single and double precision).
6. **Verification:**
   - Build the target with CMake, run `tools/headless-test` with an explicit timeout (`timeout 120s`) including ASan+UBSan checks if applicable, and confirm that `BasePluginEditor` (or the plugin's dedicated custom `<PluginName>Editor`, if present) renders all parameter groups cleanly without overwriting custom UI layouts.
