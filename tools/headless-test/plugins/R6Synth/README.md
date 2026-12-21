# R6 engine sanitizer test

This test links the actual pinned JUCE ladder filter and oscillator, without
APVTS or the host/editor. It needs g++ and a checkout of JUCE 8.0.18-security.
For example (run from the repository root):

```sh
JUCE=/path/to/JUCE
mkdir -p tools/headless-test/build
timeout 180s g++ -std=c++20 -O1 -g -fno-omit-frame-pointer \
  -fsanitize=address,undefined -fno-sanitize-recover=all -fsanitize=float-divide-by-zero \
  -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1 -DJUCE_STANDALONE_APPLICATION=1 \
  -DJUCE_USE_CURL=0 -DJUCE_WEB_BROWSER=0 -I"$JUCE/modules" -Iplugins/R6Synth/source \
  tools/headless-test/plugins/R6Synth/tests.cpp tools/headless-test/plugins/R6Synth/juce_ladder.cpp \
  "$JUCE/modules/juce_core/juce_core.cpp" "$JUCE/modules/juce_core/juce_core_CompilationTime.cpp" \
  "$JUCE/modules/juce_audio_basics/juce_audio_basics.cpp" -pthread -ldl -lrt \
  -o tools/headless-test/build/r6_test
timeout 90s tools/headless-test/build/r6_test
```

The suite includes an engine-side endpoint safety sweep for each parameter
setting, in both float and double precision. It checks bounded, finite output,
not the correctness of every parameter’s audible effect.

This does not test parameter IDs or conversions in the processor, the VST3 wrapper, MIDI handling in the processor, APVTS,
state restore, graphical editor, or real host behavior.

## Basic CPU timing

`benchmark.cpp` measures the engine alone with 8 and 16 held notes and with
one or six audible oscillators per note, at one and eight unison layers. It is **not** a DAW benchmark;
results depend on the CPU, compiler, build flags, and environment. Compile it
with the same command above, replacing `tests.cpp` with `benchmark.cpp`, the
output filename with `r6_benchmark`, and the sanitizer flags and `-O1 -g` with
`-O3 -DNDEBUG`. Run it with an explicit timeout.
