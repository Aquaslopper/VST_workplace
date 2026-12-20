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
