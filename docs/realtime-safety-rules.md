# Real-time safety checklist

## Before playback / prepareToPlay

- Construct APVTS parameters once; cache `getRawParameterValue` pointers and
  verify IDs. Raw values are atomic and in the parameter's actual, not
  normalised, units. Use relaxed loads for independent scalar controls.
- Allocate all buffers, delay capacity, FFT scratch space, voices and DSP
  objects outside the callback. Prepare with the actual sample rate, maximum
  expected block size and channel count; initialise smoothing from current
  parameter values. Reset state on re-prepare and handle sample-rate changes.
- Hosts may deliver zero-length or larger-than-expected blocks. Design for these
  without allocating in the callback (e.g. process oversized blocks in chunks).
- Set up UI communication using lock-free atomics for independent values or a
  preallocated bounded SPSC FIFO (e.g. `juce::AbstractFifo` plus storage) for
  streams. Define overflow policy and ensure only one producer and consumer.

## Every processBlock (including double precision)

- Start with `juce::ScopedNoDenormals`; validate enabled buses and channel
  layouts, and clear output-only channels. Do not assume stereo or fixed block
  size. Only access buffers supplied for the current layout.
- No heap allocation/free, locks, waiting, filesystem/network/logging I/O,
  system calls, UI access, or unbounded work. Audit called library methods too;
  a convenient JUCE API is not automatically real-time safe.
- Load cached atomic parameter values, smooth audible changes per sample or
  appropriately sized sub-block, and advance a shared ramp once per sample,
  not once per channel. Never read or mutate a ValueTree in the callback.
- Do not post UI messages or call listeners directly from audio. Publish bounded
  data through atomics/FIFOs and have the message thread poll it.
- Avoid allocating/destructing reference-counted objects or swapping ownership
  if the final destructor could run on the callback. Prepare expensive changes
  elsewhere and use a bounded, explicitly safe handoff and reclamation scheme.
- JUCE `Synthesiser` uses an internal lock when rendering and handling MIDI;
  do not claim it is strictly lock-free. For strict no-lock requirements, use
  a suitable preallocated voice engine with a proven lock-free control path.

Host state save/restore and UI interaction must use the relevant JUCE threading
contracts; `APVTS::copyState`/`replaceState` use locks and must not be called
from a real-time callback. Test with actual hosts and sanitizers; neither static
rules nor tests alone prove real-time safety.

## Per-block hoisting

Hoist per-block work out of per-sample loops: coefficient computation,
smoothing setup, branch/mode decisions, and the parameter snapshot happen
once per block (or per appropriately sized sub-block), not per sample. The
per-sample loop does arithmetic and state only. (The "advance a shared ramp
once per sample, not once per channel" rule above is a special case.)

## Denormals: FTZ/DAZ

`juce::ScopedNoDenormals` sets FTZ/DAZ for the block. Do not rely on
denormal handling elsewhere and do not disable it. Every headless test
executable's `main()` must pin FTZ/DAZ so baselines do not flip between CI
runners and CPUs.

## Block-size / sample-rate audit bars

Every changed block path must pass all four bars (adapted from krate-audio's
block-rate audit):

- **B1 Partition invariance:** the render at any host block size nulls
  against the 512-sample render to −80 dB. Per-call restarted sub-block
  loops (e.g. `for (i = 0; i < n; i += 32)` restarting at each call) are
  forbidden; control-rate phase (LFO, modulation clocks) must survive block
  boundaries and tick at the same absolute sample whatever the host's block
  lengths.
- **B2 Rate invariance:** 44.1–192 kHz all work and do the same thing in
  physical units (Hz, ms, dB — never samples or per-sample constants
  derived outside `prepare()`).
- **B3 Voicing reference:** 44.1 kHz is the voicing reference and its sound
  stays. Rate-derived constants branch from 44.1 kHz, never arithmetic that
  happens to cancel.
- **B4 Robustness:** no crash, NaN, allocation, or silence at any rate ×
  block, including zero-length and oversized blocks.

Every changed `prepare()` / `reset()` also gets a reset-equals-fresh case:
`prepare()` and `reset()` leave an object as a never-used one is (run state
restored, members a setter writes returned to construction values). The live
object is brought to the fresh one, never the other way round.

## Recursive state precision

State updated from its own previous value every sample (phase accumulator,
smoother, slow envelope, one-pole / biquad / allpass state) must use
`double` where the API allows (e.g. `SmoothedValue<double>`): the step such
state takes shrinks about 4× from 44.1 to 192 kHz and drops below `float`
resolution, so the same setting does something else at a higher rate.
Samples, buffers, and delay lines stay `float`; convert once at the output.
In templated `float`/`double` engines, the `double` path must keep `double`
state; never accumulate phase in `float` when `double` is available.

## Allocation-trap test

New headless suites SHOULD trap allocations during `processBlock`: override
`operator new` / `malloc` (or ASan allocator hooks) to fail the test if
called between `prepare` and the end of block processing. ASan+UBSan alone
do not prove real-time safety. The two gates are complementary: the headless
suite is the DSP gate, pluginval strictness-10 validation in CI
(`.github/workflows/build.yml`, Windows) is the host-compatibility gate;
neither replaces the other. (Upstream pluginval's rtcheck is macOS-only
and is not claimed as a gate in this repo's Windows CI.)
