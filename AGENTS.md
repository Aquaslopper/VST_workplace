# Agent Rules

Follow these rules for every task in this repository.

1. **Strict Task Adherence**:
   - Execute the exact user request without deviation.
   - Never push back against, second-guess, or alter the user's intended functionality.
   - Never make assumptions about missing requirements, frameworks, or architecture—stop and ask for clarification if anything is ambiguous.

2. **Minimalism & Simplicity**:
   - Write the absolute minimum amount of code required to solve the task.
   - Do not overcomplicate logic, create unnecessary abstractions, or add unrequested features, wrappers, or boilerplate.
   - Prefer standard, straightforward implementations over clever or complex patterns.

3. **Real-Time Audio & CPU Performance (Zero CPU Hogs)**:
   - Treat the audio processing thread (`processBlock` / real-time thread) as strictly real-time safe.
   - Strictly forbid memory allocations (`new`, `malloc`, `std::vector::push_back`, etc.), locks/mutexes, file I/O, or system calls inside the audio thread.
   - Avoid CPU-heavy DSP operations, unnecessary branching, and redundant per-sample calculations. Optimize for low latency and minimal CPU footprint.
   - Pre-allocate all buffers and state during initialization/prepare phases.
