#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)"
JUCE_ROOT="${JUCE:-${ROOT}/build/_deps/juce-src}"
BUILD_DIR="${ROOT}/tools/headless-test/build"

if [[ ! -f "${JUCE_ROOT}/modules/juce_dsp/juce_dsp.cpp" ]]; then
    echo "JUCE source not found at ${JUCE_ROOT}; configure the root CMake project first or set JUCE=/path/to/JUCE" >&2
    exit 2
fi

mkdir -p "${BUILD_DIR}"
g++ -std=c++20 -O1 -g -fno-omit-frame-pointer \
    -fsanitize=address,undefined -fno-sanitize-recover=all -fsanitize=float-divide-by-zero \
    -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1 \
    -DJUCE_MODULE_AVAILABLE_juce_core=1 \
    -DJUCE_MODULE_AVAILABLE_juce_audio_basics=1 \
    -DJUCE_MODULE_AVAILABLE_juce_audio_formats=1 \
    -DJUCE_MODULE_AVAILABLE_juce_dsp=1 \
    -DJUCE_USE_CURL=0 -DJUCE_WEB_BROWSER=0 \
    -I"${ROOT}/plugins/Keks/source" -I"${JUCE_ROOT}/modules" \
    "${ROOT}/tools/headless-test/plugins/Keks/tests.cpp" \
    "${JUCE_ROOT}/modules/juce_core/juce_core.cpp" \
    "${JUCE_ROOT}/modules/juce_core/juce_core_CompilationTime.cpp" \
    "${JUCE_ROOT}/modules/juce_audio_basics/juce_audio_basics.cpp" \
    "${JUCE_ROOT}/modules/juce_audio_formats/juce_audio_formats.cpp" \
    "${JUCE_ROOT}/modules/juce_dsp/juce_dsp.cpp" \
    -pthread -ldl -lrt -o "${BUILD_DIR}/keks_dsp_test"

"${BUILD_DIR}/keks_dsp_test"
