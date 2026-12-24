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
# The GUI modules are header-only for this build: PluginProcessor.cpp compiles
# against them, but no GUI .cpp is linked (editors are never instantiated).
# PluginProcessor.cpp is compiled from a staged copy whose EchoEchoEditor.h
# is the headless stub, so the real editor (which needs juce_graphics +
# CMake-generated binary assets) is never pulled in.
FLAGS=(-std=c++20 -O1 -g -fno-omit-frame-pointer "${SANITIZERS[@]}"
    -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1
    -DJUCE_MODULE_AVAILABLE_juce_core=1
    -DJUCE_MODULE_AVAILABLE_juce_events=1
    -DJUCE_MODULE_AVAILABLE_juce_data_structures=1
    -DJUCE_MODULE_AVAILABLE_juce_audio_basics=1
    -DJUCE_MODULE_AVAILABLE_juce_audio_formats=1
    -DJUCE_MODULE_AVAILABLE_juce_dsp=1
    -DJUCE_MODULE_AVAILABLE_juce_graphics=1
    -DJUCE_MODULE_AVAILABLE_juce_gui_basics=1
    -DJUCE_MODULE_AVAILABLE_juce_gui_extra=1
    -DJUCE_MODULE_AVAILABLE_juce_audio_processors=1
    -DJUCE_MODULE_AVAILABLE_juce_audio_processors_headless=1
    -DJUCE_USE_CURL=0 -DJUCE_WEB_BROWSER=0
    -DJucePlugin_Name='"EchoEcho"'
    -DJucePlugin_Manufacturer='"Aquaslopper"'
    -DJucePlugin_Version='"1.0.0"'
    -DJucePlugin_WantsMidiInput=0
    -DJucePlugin_ProducesMidiOutput=0
    -DJucePlugin_IsMidiEffect=0
    -DJucePlugin_IsSynth=0
    -DJucePlugin_WantsOfflineRender=0
    -DJucePlugin_WantsRealtimeRender=1
    -DJucePlugin_EditorRequiresKeyboardFocus=0
    -DJucePlugin_VST3UniqueID=0x456789AB
    -DJucePlugin_VST3Category='"Effect"'
    -DJucePlugin_VST3CanReplaceVST2=0
    -DJucePlugin_VST3EmulateMidiCcWithParam=0
    -DJucePlugin_DelayCompensation=0
    -DJucePlugin_EnableVST3ScanForParameters=0
    -DJucePlugin_EnableVST3PartialParameterAutomation=0
    -I"${BUILD_DIR}/staged" -I"${ROOT}/plugins/EchoEcho/source" -I"${JUCE_ROOT}/modules")

# Compile in parallel and reuse up-to-date JUCE objects. On two cores the first run took 3 minutes and
# later runs 2, so call this script with a timeout of 600 s.
mkdir -p "${BUILD_DIR}/staged"
cp "${ROOT}/plugins/EchoEcho/source/PluginProcessor.cpp" \
   "${ROOT}/plugins/EchoEcho/source/PluginProcessor.h" \
   "${ROOT}/plugins/EchoEcho/source/EchoEchoDSP.h" "${BUILD_DIR}/staged/"
cp "${ROOT}/tools/headless-test/plugins/EchoEcho/stubs/EchoEchoEditor.h" \
   "${ROOT}/tools/headless-test/plugins/EchoEcho/stubs/EchoEchoEditorStub.cpp" "${BUILD_DIR}/staged/"

# At most two compiles at a time: each JUCE unit with -O1 -g and the
# sanitizers takes ~500 MB of RSS, and the previous unbounded pool
# exhausted the sandbox's 4 GB and thrashed.
pids=()
compile() { # src out
    local src=$1 out=$2
    if [[ "${out}" -nt "${src}" && "${out}" -nt "${BASH_SOURCE[0]}" ]]; then
        return
    fi
    while [[ ${#pids[@]} -ge 2 ]]; do
        if ! wait "${pids[0]}"; then echo "compile failed: ${src}" >&2; exit 1; fi
        pids=("${pids[@]:1}")
    done
    g++ "${FLAGS[@]}" -c "${src}" -o "${out}.tmp" && mv "${out}.tmp" "${out}" &
    pids+=($!)
}

compile "${ROOT}/tools/headless-test/plugins/EchoEcho/tests.cpp" "${BUILD_DIR}/tests.o"
compile "${BUILD_DIR}/staged/PluginProcessor.cpp" "${BUILD_DIR}/processor.o"
compile "${BUILD_DIR}/staged/EchoEchoEditorStub.cpp" "${BUILD_DIR}/editor_stub.o"
compile "${ROOT}/tools/headless-test/plugins/EchoEcho/juce_apvts_partial.cpp" "${BUILD_DIR}/apvts_partial.o"
for unit in juce_core/juce_core juce_core/juce_core_CompilationTime juce_events/juce_events \
            juce_data_structures/juce_data_structures juce_audio_basics/juce_audio_basics \
            juce_audio_formats/juce_audio_formats juce_dsp/juce_dsp; do
    compile "${JUCE_ROOT}/modules/${unit}.cpp" "${BUILD_DIR}/$(basename "${unit}").o"
done

for pid in "${pids[@]}"; do
    if ! wait "${pid}"; then echo "compile failed" >&2; exit 1; fi
done

OBJS=("${BUILD_DIR}/tests.o" "${BUILD_DIR}/processor.o" "${BUILD_DIR}/editor_stub.o"
      "${BUILD_DIR}/apvts_partial.o" "${BUILD_DIR}/juce_core.o"
      "${BUILD_DIR}/juce_core_CompilationTime.o" "${BUILD_DIR}/juce_events.o"
      "${BUILD_DIR}/juce_data_structures.o" "${BUILD_DIR}/juce_audio_basics.o"
      "${BUILD_DIR}/juce_audio_formats.o" "${BUILD_DIR}/juce_dsp.o")

# GUI base-class symbols (AudioProcessorEditor / Component) are only declared
# through headers in this build; editors are never instantiated, so inert
# assembly stubs satisfy the linker, mirroring tools/headless-test/build.sh.
if g++ "${SANITIZERS[@]}" "${OBJS[@]}" -pthread -ldl -lrt -Wl,--no-demangle \
        -o "${BUILD_DIR}/echoecho_dsp_test" 2> "${BUILD_DIR}/link.log"; then
    "${BUILD_DIR}/echoecho_dsp_test"
    exit 0
fi

grep -o "undefined reference to \`[^']*'" "${BUILD_DIR}/link.log" \
    | sed "s/undefined reference to \`//;s/'$//" | sort -u > "${BUILD_DIR}/undefined.txt"
{
    echo ".text"
    echo ".align 16"
    while read -r sym; do
        case "${sym}" in
            _ZTV*|_ZTI*|_ZTS*) ;;
            _ZN4juce20juce_compilation*) ;;
            *)
                echo ".globl ${sym}"
                echo ".type ${sym}, @function"
                echo "${sym}:"
                echo "  xor %eax, %eax"
                echo "  ret"
                echo ".size ${sym}, .-${sym}"
                ;;
        esac
    done < "${BUILD_DIR}/undefined.txt"
    echo ".data"
    echo ".align 8"
    while read -r sym; do
        case "${sym}" in
            _ZTV*|_ZTI*|_ZTS*)
                echo ".globl ${sym}"
                echo ".type ${sym}, @object"
                echo "${sym}:"
                echo "  .zero 4096"
                echo ".size ${sym}, 4096"
                ;;
        esac
    done < "${BUILD_DIR}/undefined.txt"
    echo '.section .note.GNU-stack,"",@progbits'
} > "${BUILD_DIR}/gui_stubs.s"

as --64 "${BUILD_DIR}/gui_stubs.s" -o "${BUILD_DIR}/gui_stubs.o"

g++ "${SANITIZERS[@]}" "${OBJS[@]}" "${BUILD_DIR}/gui_stubs.o" \
    -pthread -ldl -lrt -o "${BUILD_DIR}/echoecho_dsp_test"
"${BUILD_DIR}/echoecho_dsp_test"
