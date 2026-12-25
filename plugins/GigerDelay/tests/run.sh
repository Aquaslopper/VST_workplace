#!/bin/sh
# Builds and runs the standalone JUCE-free DSP suite (AGENTS.md §5).
# Artifacts go to /tmp so nothing outside the plugin folder is written.
set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build_dir="${TMPDIR:-/tmp}/gigerdelay-dsp-test"
mkdir -p "$build_dir"

g++ -std=c++20 -O1 -g -fno-omit-frame-pointer -Wall -Wextra -Wshadow -Wpedantic \
    -fsanitize=address,undefined -fno-sanitize-recover=all -fsanitize=float-divide-by-zero \
    -I"$script_dir/../source" \
    "$script_dir/dsp_tests.cpp" \
    -o "$build_dir/dsp_tests"

"$build_dir/dsp_tests"
