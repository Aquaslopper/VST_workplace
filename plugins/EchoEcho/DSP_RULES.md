# EchoEcho DSP House Rules

Non-negotiable rules for `plugins/EchoEcho/source/EchoEchoDSP.h`.
If a fix needs to break one of these, stop and ask first.

## 1. No Band-Aid AGCs or Parameter Cheating

Never add hidden AGC loops, envelope-follower gain reduction, or artificial
parameter caps (feedback ceilings that depend on delay time, `feedback > 1.0`
damping, and similar) to mask instability. Fix the physical/mathematical
root cause instead: bounded filter states, oversampled saturation, DC
blocking, and slew-limited gain divisors. A parameter must mean what it says
at every setting — `Feedback` is `Feedback`, at 1 ms as at 1 s.

## 2. Mandatory DC Blocking

Every nonlinear feedback loop (saturation, waveshaping, asymmetric
clipping) must include a `5–10 Hz` highpass DC blocker inside the loop,
on the circulating signal only. Asymmetric shapers (Tube, Tanh) accumulate
DC offset in short loops (1 ms = 1,000 loops/sec), which pushes the delay
line into saturation bursts. EchoEcho: `dcBlocker` (10 Hz
`juce::dsp::FirstOrderTPTFilter<double>`, highpass) on `color[2]`/`color[3]`
in `processColor()`, reset in `clearHistory()`.

## 3. Bounded Filter States

Resonant filters (SVF / biquad / TPT bandpass) inside feedback paths must
clamp internal state energy (`s1`, `s2`) so high `Q` modulation cannot
discharge spikes. EchoEcho: `ResonantBandpass::update()` caps `ceiling`
at `2.0` (`std::min(2.0, …)`), and every state write goes through
`boundedState()` / `guardedStep()`.

## 4. Slew-Limited Gain Divisors

Any parameter that divides signal gain (like the `driveGain` feedback
compensation) must be slew-limited when decreasing to prevent sudden gain
surges. EchoEcho: `sendDriveGain` follows `driveGain` instantly upward
(send drops, which is safe) and lags downward with a 50 ms one-pole.

## 5. Strict Buffer & Interpolator Margins

Ring-buffer reads with multi-tap interpolators (`Lagrange3rd`) must enforce
minimum read offsets (`>= 4` samples behind the write head) and reset
buffers completely on state clear. EchoEcho: `readHistory()` clamps
position to `[4.0, maxDelay]`; `process()` keeps a 4-sample
`safeLength` margin and an 8-sample chunk floor; `delaySamples()` keeps
heads at least `colorLatency + 16` samples; `clearHistory()` calls
`delay.reset()` (full zero + read/write pointer resync), never a few
pushed zeros.

## 6. Minimal Diffs

Keep DSP changes focused, deterministic, and verifiable with `pluginval`
(Strictness Level >= 8). One root cause per change; no drive-by refactors
of neighbouring sound-shaping code. The manual ASan+UBSan harness
(`tools/headless-test/plugins/EchoEcho/run.sh`) must stay green, and
pluginval in CI owns host-wrapper validation.
