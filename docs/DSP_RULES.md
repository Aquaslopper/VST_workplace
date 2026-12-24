# DSP Rules

Mandatory DSP reference for this repository. If a fix needs to break one of
these rules, stop and ask first. These rules describe the canonical feedback
delay architecture; plugin-specific details (e.g. `plugins/EchoEcho/DSP_RULES.md`)
may add constraints but must not contradict them.

## 1. Canonical Feedback Loop Order (Per Sample)

Every feedback delay loop processes one sample in this order:

1. Read from the ring buffer.
2. Highpass DC blocker (`10–20 Hz`).
3. Band-limiting filter.
4. Soft-clipper on the feedback product (`softClip(delayed * feedback)`).
5. Sum with the input and write back to the ring buffer.

The DC blocker and band-limiting filter live *inside* the loop, on the
circulating signal only — never on the dry path.

## 2. Soft-Clip the Product (`delayed * feedback`), Not Just `delayed`

The soft-clipper must bound the *product* of the delayed signal and the
feedback gain, immediately before the write back into the delay buffer.
Never apply `feedback > 1.0` after clipping, and never use artificial
parameter-warping caps (such as `limitExcess` or hidden AGCs) to mask
instability. Bound the feedback loop physically with a static
soft-clipper (`std::tanh` / `softClip` with a controlled ceiling such as
`0.35–0.5` / `-9` to `-6 dBFS`). A parameter must mean what it says:
`Feedback` is `Feedback`, at 1 ms as at 1 s.

## 3. Mandatory DC Blocker & Loop Damping

Every nonlinear feedback loop must include a 1st-order highpass DC blocker
(`10–20 Hz`) and high-frequency roll-off inside the loop to prevent DC
integration and harsh ultrasonic / 2 kHz runaway at short delay times
(`1 ms`). Asymmetric shapers (Tube, Tanh) accumulate DC offset in short
loops (1 ms = 1,000 loops/sec), which pushes the delay line into
saturation bursts. The DC blocker stops that at the source.

## 4. Energy-Neutral Filters & Bounded States

Use Topology-Preserving Transform (TPT / SVF) filters for modulated
cutoffs and resonances, and cap internal filter state energy
(`ceiling <= 2.0`) so rapid parameter sweeps cannot discharge spikes.
Every state write into a resonant filter must go through a bounded-state
guard.

## 5. Non-Boosting Delay Interpolation & Crossfades

Smooth delay times with a 1st-order lowpass (`~15–30 Hz`) in pitch-glide
mode. In dual-tap crossfade (Keep Pitch) mode, ensure the crossfade
weights satisfy `wA + wB <= 1.0` at all times, so splicing never injects
energy into the feedback loop. Delay interpolation must never boost
amplitude above the stored samples.

## 6. Test Integrity

Never loosen test assertions or raise peak / dBFS thresholds in
`tests.cpp` to make a failing test pass. Fix the DSP code, not the test.
