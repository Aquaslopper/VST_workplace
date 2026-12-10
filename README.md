# Audio Plugin Project

This repository contains the source code for JUCE-based VST3 audio plugins built in C++.
The goal is to develop VST3 plugins that can be used in FL STUDIO (DAWs).

The project may include various audio processing features and will evolve
over time.

NOGUI, let fl studio handle it itself

Target **Windows only**

Plugins in this workspace have **no custom UI**

**FL Studio provides and manages the user interface.** Plugins only expose parameters for FL Studio to display.

## Workflow (Adding a Plugin)
1. Copy `plugins/PassThrough/` to `plugins/<PluginName>/`.
2. Update `plugins/<PluginName>/CMakeLists.txt` with the new target name, unique 4-character `PLUGIN_CODE`, and `PRODUCT_NAME`.
3. Implement parameters and single/double-precision DSP in `plugins/<PluginName>/source/PluginProcessor.h` and `plugins/<PluginName>/source/PluginProcessor.cpp` (return `new juce::GenericAudioProcessorEditor(*this)` from `createEditor()` with `hasEditor() -> true` when exposing parameters in FL Studio's VST3 window without custom UI).
4. Root `CMakeLists.txt` and CI automatically discover and build every `plugins/<PluginName>/` folder.
