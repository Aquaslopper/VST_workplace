# Agent Rules

Follow these rules for every task in this repository.

## Strict Task Adherence

- Execute the user's exact request. Do not deviate from its scope or intended functionality.
- Do not push back against, second-guess, reinterpret, or alter the user's intended functionality.
- Do not assume missing requirements, frameworks, tools, or architecture.
- If a requirement is ambiguous or necessary information is missing, stop and ask the user for clarification before making changes.
- Do not add behavior, files, dependencies, or changes that the user did not request unless they are strictly necessary to complete the task.

## Minimalism and Simplicity

- Write the minimum amount of code needed to complete the task.
- Prefer standard, straightforward implementations over clever or complex patterns.
- Do not overcomplicate logic or introduce unnecessary abstractions, wrappers, boilerplate, or features.
- Keep changes focused on the requested task.

## Real-Time Audio and CPU Performance

- Treat `processBlock` and every audio-processing thread as strictly real-time code.
- Never allocate or deallocate memory in the audio thread. This includes `new`, `malloc`, container growth such as `std::vector::push_back`, and any operation that may allocate.
- Never use locks or mutexes, perform file I/O, or make system calls in the audio thread.
- Pre-allocate buffers and initialize processing state during construction, initialization, or prepare phases—not during audio processing.
- Keep audio-thread work low-latency and CPU-efficient. Avoid CPU-heavy DSP operations, unnecessary branching, and redundant per-sample calculations.
- Keep real-time constraints in mind when choosing APIs and implementing any audio-thread code.
