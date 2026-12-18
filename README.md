# Audio Plugin Project

This repository contains the source code for JUCE-based VST3 audio plugins built in C++.
The goal is to develop VST3 plugins that can be used in FL Studio and other Windows VST3 hosts.

## GoodComp

GoodComp is a straightforward stereo compressor with threshold, ratio, attack, release, and makeup controls. Its optional stereo/mono external sidechain can be blended with the internal detector; a selectable 12 dB/oct sidechain high-pass filter (Off, 60–250 Hz) helps keep bass energy from over-triggering compression. The detector uses stereo-linked peak sensing and a fixed 6 dB soft knee.

Target **Windows only**

Plugins in this workspace share a default hardware-style UI base set (`shared/` -> `PluginUI` with `BasePluginEditor`, `HardwareLookAndFeel`, fluted rotary knobs, brushed charcoal panel texture, and embedded `Satoshi` typography) so every plugin ships with a consistent, real-time-safe rotary interface automatically.

## Workflow (Adding a Plugin)
1. Copy `plugins/PassThrough/` to `plugins/<PluginName>/`.
2. Update `plugins/<PluginName>/CMakeLists.txt` with the new target name, unique 4-character `PLUGIN_CODE`, and `PRODUCT_NAME` (keeping `PluginUI` linked).
3. Implement parameters (optionally grouped with `juce::AudioProcessorParameterGroup` for column sections) and single/double-precision DSP in `plugins/<PluginName>/source/PluginProcessor.h` and `plugins/<PluginName>/source/PluginProcessor.cpp`, keeping `hasEditor() -> true` and `createEditor() -> new BasePluginEditor(*this)`.
4. Root `CMakeLists.txt` and CI automatically discover and build every `plugins/<PluginName>/` folder.

## Archive
Finished, no-longer-developed plugins live in `archive/`. They are kept for reference and are **not** built by CMake or CI — only `plugins/` is discovered. The `PassThrough` template stays in `plugins/`.
