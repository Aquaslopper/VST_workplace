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

## 4. Platform & UI (Non-Negotiable)
- Target **Windows only**. Do not add or propose macOS or Linux support.
- Plugins in this workspace have **no custom UI**: no editor windows, views, controls, graphics, or UI frameworks.
- **FL Studio provides and manages the user interface.** Plugins only expose parameters for FL Studio to display.
- Never enable VSTGUI, add editor/view code, or create UI assets unless the user explicitly changes this rule.
