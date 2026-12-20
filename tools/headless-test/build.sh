#!/usr/bin/env bash
# Builds the headless JUCE test harness for one plugin (Linux, g++, ASan+UBSan).
#
#   ./tools/headless-test/build.sh archive/XenoKoi
#   tools/headless-test/build/harness 1
#
# Env overrides:
#   JUCE             JUCE checkout (default /tmp/juceedk, auto-cloned if missing)
#   JUCE_TAG         clone tag (default 8.0.18-security; keep in sync with root CMakeLists)
#   JUCE_PLUGIN_NAME -DJucePlugin_Name value (default: plugin dir basename)
#   TESTS            test-suite source (default tools/headless-test/plugins/<Plugin>/tests.cpp)
#
# Not wired into CMake or CI on purpose: manual tool only, zero effect on
# normal build times. See README.md for how it works and its honest limits.
set -u
cd "$(dirname "$0")/../.."

PLUGIN_DIR=${1:-archive/XenoKoi}
PLUGIN=$(basename "$PLUGIN_DIR")
PROC="$PLUGIN_DIR/source/PluginProcessor.cpp"
TESTS=${TESTS:-tools/headless-test/plugins/$PLUGIN/tests.cpp}
OUT=tools/headless-test/build

if [ ! -f "$PROC" ]; then echo "ERROR: $PROC not found (pass e.g. archive/XenoKoi)"; exit 1; fi
if [ ! -f "$TESTS" ]; then
  echo "ERROR: no test suite for $PLUGIN."
  echo "       Expected $TESTS — copy tools/headless-test/plugins/XenoKoi/tests.cpp as a template"
  echo "       (its golden-default/wetProbe helpers use XenoKoi param IDs)."
  exit 1
fi

JUCE=${JUCE:-/tmp/juceedk}
JUCE_TAG=${JUCE_TAG:-8.0.18-security}
if [ ! -d "$JUCE/modules" ]; then
  echo "CLONE JUCE $JUCE_TAG -> $JUCE"
  git clone --depth 1 --branch "$JUCE_TAG" https://github.com/juce-framework/JUCE.git "$JUCE" || exit 1
fi
JUCE_PLUGIN_NAME=${JUCE_PLUGIN_NAME:-$PLUGIN}
mkdir -p "$OUT"

CXX=g++
FLAGS=(
  -std=c++20 -O1 -g -fno-omit-frame-pointer -pthread
  -fsanitize=address,undefined -fno-sanitize-recover=all -fsanitize=float-divide-by-zero
  -fno-sanitize=vptr
  -DNDEBUG
  -DJUCE_WEB_BROWSER=0 -DJUCE_USE_CURL=0 -DJUCE_DISPLAY_SPLASH_SCREEN=0
  -DJUCE_VST3_CAN_REPLACE_VST2=0 -DJUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0
  -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1
  "-DJucePlugin_Name=\"$JUCE_PLUGIN_NAME\""
  -Itools/headless-test/stubs -I"$PLUGIN_DIR/source" -I"$JUCE/modules"
)

FAIL=0
pids=()
names=()

compile() { # src out
  echo "CXX $1"
  "$CXX" "${FLAGS[@]}" -c "$1" -o "$2" > "$2.log" 2>&1 &
  pids+=($!)
  names+=("$2")
}

compile_dsp() { # Keep sanitizer instrumentation while avoiding bulky debug symbols.
  echo "CXX $1 (sanitized, no debug symbols)"
  "$CXX" "${FLAGS[@]}" -O0 -g0 -c "$1" -o "$2" > "$2.log" 2>&1 &
  pids+=($!)
  names+=("$2")
}

compile "$JUCE/modules/juce_core/juce_core.cpp"                 "$OUT/juce_core.o"
compile "$JUCE/modules/juce_events/juce_events.cpp"             "$OUT/juce_events.o"
compile "$JUCE/modules/juce_audio_basics/juce_audio_basics.cpp" "$OUT/juce_audio_basics.o"
EXTRA_OBJS=()
if grep -q 'juce_dsp/juce_dsp.h' "$PROC"; then
  compile_dsp "tools/headless-test/juce_dsp_partial.cpp" "$OUT/juce_dsp.o"
  EXTRA_OBJS+=("$OUT/juce_dsp.o")
fi
compile "tools/headless-test/juce_ap_headless_partial.cpp"      "$OUT/ap_headless.o"
compile "tools/headless-test/juce_ap_editor_partial.cpp"        "$OUT/ap_editor.o"
compile "$PROC"                                                 "$OUT/processor.o"
compile "$TESTS"                                                "$OUT/harness.o"

for i in "${!pids[@]}"; do
  if ! wait "${pids[$i]}"; then
    echo "---- compile failed: ${names[$i]} ----"
    tail -60 "${names[$i]}.log"
    FAIL=1
  fi
done

if [ "$FAIL" -ne 0 ]; then exit 1; fi

OBJS=("$OUT/juce_core.o" "$OUT/juce_events.o" "$OUT/juce_audio_basics.o"
      "${EXTRA_OBJS[@]}" "$OUT/ap_headless.o" "$OUT/ap_editor.o" "$OUT/processor.o" "$OUT/harness.o")

echo "PROBE LINK"
if "$CXX" -std=c++20 -O1 -g -pthread -fsanitize=address,undefined \
     "${OBJS[@]}" -o "$OUT/harness.probe" -ldl -Wl,--no-demangle \
     > "$OUT/link.log" 2>&1; then
  mv "$OUT/harness.probe" "$OUT/harness"
  echo "OK: $OUT/harness (no stubs needed)"
  exit 0
fi

# GUI symbols (Component/Graphics/Font/...) stay unresolved because the tests
# never instantiate an editor; provide inert stubs so the link is real.
grep -o "undefined reference to \`[^']*'" "$OUT/link.log" \
  | sed "s/undefined reference to \`//;s/'\$//" | sort -u > "$OUT/undefined.txt"
echo "STUBS ($(wc -l < "$OUT/undefined.txt") symbols)"

{
  echo ".text"
  echo ".align 16"
  while read -r sym; do
    case "$sym" in
      _ZTV*|_ZTI*|_ZTS*) ;; # data stubs below
      _ZN4juce20juce_compilation*) ;; # defined in other_stubs.cpp
      *)
        echo ".globl $sym"
        echo ".type $sym, @function"
        echo "$sym:"
        echo "  xor %eax, %eax"
        echo "  ret"
        echo ".size $sym, .-$sym"
        ;;
    esac
  done < "$OUT/undefined.txt"
  echo ".data"
  echo ".align 8"
  while read -r sym; do
    case "$sym" in
      _ZTV*|_ZTI*|_ZTS*)
        echo ".globl $sym"
        echo ".type $sym, @object"
        echo "$sym:"
        echo "  .zero 4096"
        echo ".size $sym, 4096"
        ;;
    esac
  done < "$OUT/undefined.txt"
  echo ".section .note.GNU-stack,\"\",@progbits"
} > "$OUT/gui_stubs.s"

cat > "$OUT/other_stubs.cpp" <<'EOF'
// Definitions for juce_core symbols that the real module guards out of this
// headless build but some translation units still reference.
namespace juce
{
char juce_compilationDate[] = "Jan 01 2026";
char juce_compilationTime[] = "00:00:00";
}
EOF

echo "AS stubs"
if ! as --64 "$OUT/gui_stubs.s" -o "$OUT/gui_stubs.o" > "$OUT/as.log" 2>&1; then
  tail -30 "$OUT/as.log"; exit 1
fi
echo "CXX other_stubs"
if ! "$CXX" -std=c++20 -O1 -c "$OUT/other_stubs.cpp" -o "$OUT/other_stubs.o"; then exit 1; fi

echo "LINK harness"
if ! "$CXX" -std=c++20 -O1 -g -pthread -fsanitize=address,undefined \
     "${OBJS[@]}" "$OUT/gui_stubs.o" "$OUT/other_stubs.o" -o "$OUT/harness" -ldl \
     > "$OUT/link.log" 2>&1; then
  echo "---- link failed ----"
  tail -60 "$OUT/link.log"
  exit 1
fi
echo "OK: $OUT/harness"
