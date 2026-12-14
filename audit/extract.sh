#!/bin/sh
# Mechanically extract the DSP under audit and the reference implementation,
# byte-identical, from their source files. No DSP math is ever retyped.
set -e
cd "$(dirname "$0")"
P=../plugins/XenoKoi

{
  echo "// VERBATIM PluginProcessor.cpp lines 7-13"
  sed -n '7,13p'   "$P/source/PluginProcessor.cpp"
} > p1_finitevalue.inc
{
  echo "// VERBATIM PluginProcessor.h lines 36-40"
  sed -n '36,40p'  "$P/source/PluginProcessor.h"
} > p2_paramenum.inc
{
  echo "// VERBATIM PluginProcessor.cpp lines 201-340"
  sed -n '201,340p' "$P/source/PluginProcessor.cpp"
} > p3_dspcore.inc
{
  echo "// VERBATIM PluginProcessor.cpp lines 342-479"
  sed -n '342,479p' "$P/source/PluginProcessor.cpp"
} > p4_engine.inc
{
  echo "// VERBATIM PluginProcessor.cpp lines 551-590"
  sed -n '551,590p' "$P/source/PluginProcessor.cpp"
} > p5_renderloop.inc
{
  echo "// VERBATIM references/ui_audio.c lines 13-155"
  sed -n '13,155p' "$P/references/ui_audio.c"
  echo "// VERBATIM references/ui_audio.c lines 157-333"
  sed -n '157,333p' "$P/references/ui_audio.c"
} > ref_all.inc

md5sum p*.inc ref_all.inc
