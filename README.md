# Audio Plugin Project

This repository contains the source code for an audio plugin built in C++.
The goal is to develop a VST3 plugin that can be used in compatible digital
audio workstations (DAWs).

The project may include various audio processing features and will evolve
over time. GitHub Actions can be used to build the plugin for different
operating systems.

IMPORTANT!
 Branching & VST3 Plugin Identity Workflow
- **`main` is a clean template:** Never implement specific audio effects, instruments, or custom DSP directly on `main`. Keep `main` strictly as a minimal, silent pass-through VST3 skeleton.
- **New plugin branches:** When working on any branch other than `main` for a new plugin, immediately ensure the plugin has a unique identity so DAWs (such as FL Studio) do not overwrite or confuse it with other plugins built from this template:
  1. Generate brand-new, unique 128-bit `FUID`s for both the Processor and Controller in `source/plugids.h`.
  2. Update the plugin name, target name, and metadata in `CMakeLists.txt` and `source/version.h`.
