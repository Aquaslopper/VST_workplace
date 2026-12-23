#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)"
JUCE_ROOT="${JUCE:-${ROOT}/build/_deps/juce-src}"
BUILD_DIR="${ROOT}/tools/headless-test/build/EchoEcho"

if [[ ! -f "${JUCE_ROOT}/modules/juce_dsp/juce_dsp.cpp" ]]; then
    echo "JUCE source not found at ${JUCE_ROOT}; configure the root CMake project first or set JUCE=/path/to/JUCE" >&2
    exit 2
fi

SANITIZERS=(-fsanitize=address,undefined -fno-sanitize-recover=all -fsanitize=float-divide-by-zero)
FLAGS=(-std=c++20 -O1 -g -fno-omit-frame-pointer "${SANITIZERS[@]}"
    -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1
    -DJUCE_MODULE_AVAILABLE_juce_core=1
    -DJUCE_MODULE_AVAILABLE_juce_audio_basics=1
    -DJUCE_MODULE_AVAILABLE_juce_audio_formats=1
    -DJUCE_MODULE_AVAILABLE_juce_dsp=1
    -DJUCE_USE_CURL=0 -DJUCE_WEB_BROWSER=0
    -I"${ROOT}/plugins/EchoEcho/source" -I"${JUCE_ROOT}/modules")

# Compile in parallel and reuse up-to-date JUCE objects. On two cores the first run took 3 minutes and
# later runs about 75 s. `timeout 120s` is therefore enough once the JUCE objects are compiled.
mkdir -p "${BUILD_DIR}"
pids=()
g++ "${FLAGS[@]}" -c "${ROOT}/tools/headless-test/plugins/EchoEcho/tests.cpp" -o "${BUILD_DIR}/tests.o" &
pids+=($!)
for unit in juce_core/juce_core juce_core/juce_core_CompilationTime juce_audio_basics/juce_audio_basics \
            juce_audio_formats/juce_audio_formats juce_dsp/juce_dsp; do
    source="${JUCE_ROOT}/modules/${unit}.cpp"
    object="${BUILD_DIR}/$(basename "${unit}").o"
    if [[ "${object}" -nt "${source}" && "${object}" -nt "${BASH_SOURCE[0]}" ]]; then
        continue
    fi
    (g++ "${FLAGS[@]}" -c "${source}" -o "${object}.tmp" && mv "${object}.tmp" "${object}") &
    pids+=($!)
done
for pid in "${pids[@]}"; do
    wait "${pid}"
done

g++ "${SANITIZERS[@]}" "${BUILD_DIR}"/*.o -pthread -ldl -lrt -o "${BUILD_DIR}/echoecho_dsp_test"

# Run both precisions in parallel, so that the suite stays below 120 s on two cores.
"${BUILD_DIR}/echoecho_dsp_test" float > "${BUILD_DIR}/float.log" &
float_pid=$!
status=0
"${BUILD_DIR}/echoecho_dsp_test" double || status=1
wait "${float_pid}" || status=1
cat "${BUILD_DIR}/float.log"
exit "${status}"
