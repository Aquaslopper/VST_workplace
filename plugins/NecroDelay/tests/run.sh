#!/usr/bin/env bash
# Builds and runs the Necronomicon DSP checks (Linux, g++, ASan + UBSan).
# Needs JUCE_MODULES pointing at a JUCE 8.0.18-security checkout's modules/ folder;
# the three module objects are compiled once into OUT and reused.
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
PLUGIN_DIR="$(dirname "$HERE")"
OUT="${OUT:-$PLUGIN_DIR/build/tests}"
JUCE_MODULES="${JUCE_MODULES:-$PLUGIN_DIR/build/juce-src/modules}"
mkdir -p "$OUT"

COMMON=(-std=c++20 -O1 -g -fno-omit-frame-pointer -pthread -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1
        -DJUCE_WEB_BROWSER=0 -DJUCE_USE_CURL=0 -I"$JUCE_MODULES")

for module in juce_core juce_audio_basics; do
  if [ ! -f "$OUT/$module.o" ]; then
    g++ "${COMMON[@]}" -O1 -g0 -DNDEBUG -c "$JUCE_MODULES/$module/$module.cpp" -o "$OUT/$module.o"
  fi
done
if [ ! -f "$OUT/juce_dsp.o" ]; then
  g++ "${COMMON[@]}" -O1 -g0 -DNDEBUG -c "$HERE/juce_dsp_partial.cpp" -o "$OUT/juce_dsp.o"
fi
if [ ! -f "$OUT/juce_core_stubs.o" ]; then
  g++ "${COMMON[@]}" -O1 -g0 -c "$HERE/juce_core_stubs.cpp" -o "$OUT/juce_core_stubs.o"
fi

g++ "${COMMON[@]}" -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
    -fsanitize=float-divide-by-zero -fno-sanitize=vptr -I"$PLUGIN_DIR/source" \
    "$HERE/NecroDelayTests.cpp" "$OUT/juce_core.o" "$OUT/juce_audio_basics.o" "$OUT/juce_dsp.o" "$OUT/juce_core_stubs.o" \
    -ldl -o "$OUT/necro_tests"

"$OUT/necro_tests"
