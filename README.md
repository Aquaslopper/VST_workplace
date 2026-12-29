# Audio Plugin Project

This repository contains the source code for JUCE-based VST3 audio plugins built in C++.
The goal is to develop VST3 plugins that can be used in FL Studio and other Windows VST3 hosts.

Target **Windows only**

Agent and DSP rules live in `AGENTS.md` and `docs/` (index: `docs/README.md`).

Plugins in this workspace share a default hardware-style UI base set (`shared/` -> `PluginUI` with `BasePluginEditor`, `HardwareLookAndFeel`, fluted rotary knobs, brushed charcoal panel texture, and embedded `Satoshi` typography) so every plugin ships with a consistent, real-time-safe rotary interface automatically.

## Workflow (Adding a Plugin)
1. Copy `plugins/PassThrough/` to `plugins/<PluginName>/`.
2. Update `plugins/<PluginName>/CMakeLists.txt` with the new target name, unique 4-character `PLUGIN_CODE`, and `PRODUCT_NAME` (keeping `PluginUI` linked).
3. Implement parameters (optionally grouped with `juce::AudioProcessorParameterGroup` for column sections) and single/double-precision DSP in `plugins/<PluginName>/source/PluginProcessor.h` and `plugins/<PluginName>/source/PluginProcessor.cpp`, keeping `hasEditor() -> true` and `createEditor() -> new BasePluginEditor(*this)`.
4. Root `CMakeLists.txt` and CI automatically discover and build every `plugins/<PluginName>/` folder.

## Archive
Finished, no-longer-developed plugins live in `archive/`. They are kept for reference and are **not** built by CMake or CI — only `plugins/` is discovered. The `PassThrough` template stays in `plugins/`.

## Website

A static landing page presenting every released plugin (screenshot, direct
`.7z` download, PDF manual where shipped, and a parameter reference for
plugin) lives in [`website/`](website/). Preview it locally with
`python3 -m http.server 8000 --bind 0.0.0.0 --directory website`. The page
**updates itself**: `website/tools/sync_releases.py` regenerates the
catalogue from the live releases page at Pages deploy time
(`.github/workflows/pages.yml`, dispatched by
`.github/workflows/update-website.yml` on every published release), so a
new release appears on the site — download, manual and screenshot included
— without a code change.
Deep parameter tables are curated per plug-in in `website/catalogue.json`.
See [`website/README.md`](website/README.md) for the Pages setup and how the
sync works.
