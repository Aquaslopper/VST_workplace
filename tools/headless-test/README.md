# Headless JUCE test harness

Builds and runs a JUCE `AudioProcessor` plugin **without a windowing system** (no
X11/freetype/alsa/CMake needed) under **AddressSanitizer + UBSan**, on plain
Linux with g++. This is how the XenoKoi "random silent death" (a heap
out-of-bounds read in the delay tap that NaN-poisoned the feedback state) was
found and locked down with a regression test.

Not wired into CMake or CI on purpose: it is a **manual tool** and adds zero
time to normal builds.

## Quick start

```bash
./tools/headless-test/build.sh archive/XenoKoi   # auto-clones pinned JUCE into /tmp if missing
tools/headless-test/build/harness 1              # run the suite (arg = fuzz rounds)
```

## How it works

1. Compiles the plugin's `PluginProcessor.cpp` against a *partial* headless
   build of `juce_core`, `juce_events`, `juce_audio_basics`, and a curated
   subset of `juce_audio_processors`; it compiles the DSP implementations
   listed in `juce_dsp_partial.cpp` when the plugin includes that module. The
   shared `BasePluginEditor` remains stubbed.
2. **Probe-links first**: whatever GUI symbols come back undefined are
   auto-extracted and emitted as inert assembly stubs, so the final link is
   real and the tests can run. The stub list adapts automatically to whatever
   UI code a plugin references.
3. Runs the suite with ASan/UBSan (`-fno-sanitize=vptr` is required: stub
   typeinfos trip UBSan's vptr checks).

## Using it for another plugin

1. Copy `tools/headless-test/plugins/XenoKoi/tests.cpp` to `tools/headless-test/plugins/<Name>/tests.cpp`.
2. Adapt the plugin-specific parts: golden defaults, `setWetProbe`,
   `investigate`, and tests that reference parameter IDs (e.g. `"space"`,
   `"external"`). The generic core — `Host`, `configure/run`, param sweep via
   `getParameters()`, lifecycle churn, hostile input, fuzz, the rolling
   silence/NaN death detector — is copy-and-run.
3. Check the plugin's JUCE module needs (see limit 3 below).
4. `./tools/headless-test/build.sh plugins/<Name> && tools/headless-test/build/harness 1`

## Pure-DSP plugins and plugins using `AudioProcessorValueTreeState` (`APVTS`)

The shared `build.sh` harness intentionally omits `juce_data_structures` and the
GUI-side `juce_audio_processors` utilities (`AudioProcessorValueTreeState`,
`ParameterAttachments`). **Do not edit** `build.sh`,
`juce_ap_headless_partial.cpp`, `juce_ap_editor_partial.cpp`, or `stubs/` to
force `APVTS` into the harness.

When a plugin uses `APVTS` (e.g. `plugins/Prophet5`) and/or keeps its engine in
a JUCE-free header (e.g. `plugins/Prophet5/source/Prophet5DSP.h`), write a
standalone pure-C++ ASan+UBSan test suite instead:

1. Copy `tools/headless-test/plugins/Prophet5/tests.cpp` to
   `tools/headless-test/plugins/<Name>/tests.cpp` and include only the
   JUCE-free DSP header.
2. Compile and run directly with `g++` (no JUCE checkout needed):
   ```bash
   mkdir -p tools/headless-test/build
   g++ -std=c++20 -O1 -g -fno-omit-frame-pointer -Wall -Wextra \
       -fsanitize=address,undefined -fno-sanitize-recover=all \
       -fsanitize=float-divide-by-zero \
       -Iplugins/<Name>/source \
       tools/headless-test/plugins/<Name>/tests.cpp \
       -o tools/headless-test/build/<name>_dsp_test
   tools/headless-test/build/<name>_dsp_test 1
   ```
3. Leave the thin `PluginProcessor` / `APVTS` / XML state wrapper to
   `pluginval` in CI.

## Honest limits — read before trusting a green run

1. **The GUI is not tested.** The editor path is compiled but stubbed; a green
   run says nothing about `BasePluginEditor` behaviour, fonts, or drawing.
   pluginval in CI remains the authority for the UI and for VST3 validation.
2. **It mirrors JUCE internals.** Which `.cpp` files to compile and the exact
   umbrella-header order are hand-picked for **JUCE 8.0.18-security** (the tag
   pinned in the root `CMakeLists.txt`). Bumping JUCE means revisiting
   `juce_ap_headless_partial.cpp` / `juce_ap_editor_partial.cpp`.
3. **Auto-stubbing is only safe for symbols never called headless** (GUI
   calls). A plugin that *functionally* needs another JUCE module (e.g.
   `juce_audio_formats` for sample loading) must compile that module for real —
   a stub would silently return zeros and fake a passing test.
4. **Tests are per-plugin.** The build machinery is universal; the suites are
   not. `tools/headless-test/plugins/XenoKoi/tests.cpp` contains XenoKoi parameter IDs and DSP
   invariants (delay-tap rounding, sidechain ducking) and is the reference
   template, not a generic runner.
5. **Linux/g++ + sanitizers only** (so far), full rebuild each run (~75 s),
   artifacts in `tools/headless-test/build/` (gitignored). Default JUCE clone
   lives in `/tmp` (may be wiped); override with `JUCE=/path`.
6. **Passing ≠ bug-free.** The sanitizers catch memory errors, UB and
   non-finite/silent output along the paths the suite exercises — they do not
   prove DSP correctness or catch logic bugs outside those paths. Use it before
   every DSP/processBlock change, alongside pluginval.
