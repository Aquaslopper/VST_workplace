# Agent Rules

Strict behavioral and coding rules for all AI agents working in this repository.

## 1. Strict Task Adherence
- Execute the exact user request without deviation.
- Never push back against, second-guess, or alter the user's intended functionality.
- Never make assumptions about missing requirements, architecture, or DSP behavior—stop and ask for clarification if anything is ambiguous.

## 2. Minimalism & Simplicity
- Write the absolute minimum amount of code required to solve the task.
- Do not overcomplicate logic, create unnecessary abstractions, or add unrequested features, wrappers, or boilerplate.
- Prefer straightforward, standard C++ implementations over clever or complex patterns.

## 3. Real-Time Audio & CPU Performance (Zero CPU Hogs)
- Treat the audio processing thread (`process()` / real-time audio thread) as strictly real-time safe.
- Strictly forbid dynamic memory allocations (`new`, `malloc`, `std::vector::push_back`, `std::string`, etc.), locks/mutexes, file I/O, exceptions, or system calls inside the audio thread.
- Avoid CPU-heavy DSP operations, unnecessary branching, and redundant per-sample calculations. Optimize for minimal CPU usage and zero latency where possible.
- Pre-allocate all buffers, delay lines, and state variables during initialization (`initialize()` / `setupProcessing()` / `setActive()`).

## 4. Branching & VST3 Plugin Identity Workflow
- **`main` is a clean template:** Never implement specific audio effects, instruments, or custom DSP directly on `main`. Keep `main` strictly as a minimal, silent pass-through VST3 skeleton.
- **Automatic New-Branch Check:** Before making any code changes, always check the current Git branch (`git branch --show-current`). If the branch is **not** `main` and `source/plugids.h` or `CMakeLists.txt` still contains the default template FUIDs or template plugin name:
  1. Immediately generate brand-new, unique 128-bit `FUID`s for both the Processor and Controller in `source/plugids.h`.
  2. Update the plugin name, target name, and metadata in `CMakeLists.txt` and `source/version.h` to match the branch/plugin name (ask the user if the plugin name is unclear).
  3. Do this automatically so DAWs (such as FL Studio) never confuse or overwrite plugins built from this template.

