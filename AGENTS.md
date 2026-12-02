# Agent Rules

Strict behavioral and coding rules for all AI agents working in this repository.

## 0. BRANCH INTEGRITY:
   - YOU MUST WORK ONLY ON THE `Reverb-plugin` BRANCH.
   - NEVER ATTEMPT TO PUSH TO OR MERGE INTO `main`.
     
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

## 5. REAL-TIME AUDIO SAFETY CONSTRAINTS:
   - The code inside `processBlock` runs on a high-priority real-time audio thread.
   - ABSOLUTELY NO dynamic allocations (`new`, `malloc`, `std::vector::resize`, `push_back`).
   - ABSOLUTELY NO locking primitives (`std::mutex`, semaphores, critical sections).
   - ABSOLUTELY NO file I/O, console logging (`std::cout`, `DBG`), or UI updates from the audio thread.
   - BOUND ALL LOOPS: Every loop must have an absolute compile-time upper limit to prevent audio engine deadlocks.

## 6. SIGNAL SANITIZATION:
   - All IIR/FIR filter coefficients and delay lines must be checked for stability.
   - Always sanitize output using `std::clamp(x, -1.0f, 1.0f)` and guard against `std::isnan` / `std::isinf`.
   - Always use `juce::ScopedNoDenormals` at the top of processing functions.

## 7. CODE VERIFICATION:
   - Do not guess JUCE API functions. Refer to JUCE 7/8 standard APIs.
   - Provide minimal, mathematically verified DSP implementations.
   - 
## 8. UI RULES:
   - This is a HEADLESS plugin.
   - `createView()` in `controller.cpp` MUST return `nullptr`. 
   - FL Studio must generate the generic host UI.
   - NEVER include <windows.h>, Win32 window handles, or custom UI classes.
