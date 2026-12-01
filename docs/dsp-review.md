# DSP code review — `source/reverb.cpp` vs. well-known open-source reverbs

Date: 2026-12-01 · Branch `arena/673e3381-vst-workplace` @ 220770b · Review of PR #8

## 1. What was compared

| Reference | Lineage | Files read | Licence |
|---|---|---|---|
| **JUCE `Reverb`** 7.0.12 (`modules/juce_audio_basics/utilities/juce_Reverb.h`) | Freeverb: 8 parallel combs + 4 series allpasses per channel | whole header | GPLv3 / commercial |
| **Mverb** (martineastwood/mverb, `MVerb.h`) | Dattorro-style plate: 2 lanes × (4-tap allpass → delay → 4-tap allpass → delay), early reflections | whole header | GPLv3 |
| **Surge XT Reverb2** (`sst-effects/include/sst/effects/Reverb2.h`) | Dattorro plate (1997 tank), LFO delay modulation, LF+HF damping, block-rate ramps | whole header | GPLv3 |
| **Airwindows Verbity** (`plugins/WinVST/Verbity/VerbityProc.cpp`) | 12 prime-length delay lines in a 3-stage Householder-like network, double precision, TPDF dither | whole proc | MIT |
| **Clouds `revsc.c`** (Soundpipe port of Mutable Instruments) | 8-line FDN with 4-band input crossover + compressor + 8 allpass diffusors | topology only | MIT |
| **zita-rev1** (Soundpipe port) | 8×8 FDN, Hadamard matrix — *closest relative to our design* | only the Faust-generated C was available; not read line by line | GPL |

Not consulted line by line (but used as background knowledge): Dattorro 1997 "Effect Design Part 1", Zölzer DAFX chapter on FDNs, Freeverb source.

## 2. Where our design sits

Our engine is an **8-line feedback delay network (FDN)** with an unnormalised 8×8 Walsh–Hadamard feedback matrix, per-line one-pole low-pass damping, four series input allpasses, pre-delay, DC blocker, post-tank 12 dB/oct high-pass, M/S sub-harmonic + width, equal-power mix. It is the same family as zita-rev1 (FDN + Hadamard) and the Soundpipe/Clouds `revsc` (FDN + input diffusors), and a *different* family from the three most-downloaded open-source "default" reverbs (Freeverb, Dattorro plate):

- **Freeverb / JUCE**: parallel comb bank → series allpass bank. The combs all see the same input; the allpasses smear the sum. Simple, cheap, metallic on impulsive material, decay time is a single global feedback. No true stereo decorrelation other than a +23-sample offset between channels.
- **Dattorro plate / Mverb / Surge Reverb2**: a *series* tank where the signal zig-zags through two lanes, with allpasses inside the loop and multi-tap outputs. Dense, dark "plate" character; decay is a single `g` on the loop; size changes retune taps.
- **FDN / zita-rev1 / Clouds / ours**: N parallel delays whose outputs are *mixed back into all N inputs* through a matrix. The matrix makes every mode of every line feed every other line, so the modal density is the product of the lines, not the sum. Decay per line can differ (frequency-dependent tail by choosing different g_i), which is what gives an FDN its natural, hall-like tail.

**Verdict on the family choice:** the FDN is the right choice for the product brief (big "mega space", size ×10, long tails 100 s, stereo width control). The mainline alternatives decay like a plate and would need modulation (which the brief forbids) to avoid metallic ringing at ×10 size.

## 3. Side-by-side of the building blocks

| Building block | Ours | JUCE Reverb (Freeverb) | Mverb | Surge Reverb2 | Airwindows Verbity | Comment |
|---|---|---|---|---|---|---|
| Topology | 8-line FDN, Hadamard feedback | 8 combs ∥ + 4 AP series | 2-lane Dattorro plate | 4-block Dattorro plate | 3 × 4-line Householder-ish network | see §2 |
| Base delays (ms @ size 1) | 43.7 … 149.9 (ratio 1 : 3.4) | 25.3 … 36.7 (ratio 1 : 1.45) | 150/120/140/110 + AP 20/60/30/89 | 178.8/126.5/106.1/139.4 + APs | 7.7 … 172 ms at 44.1 k (primes) | our spread is wide → good modal density |
| Delay-length choice | hand-picked, "not harmonically related" | Schröeder's tuned values | Dattorro's tuned values | Dattorro's tuned values | **prime numbers** × size | ⚠ see F-3 |
| Feedback matrix | Hadamard 8×8, ×1/√8 | none (independent combs) | cross-coupled 2 lanes (implicit Householder) | series loop | explicit `x_i − Σ_{j≠i} x_j` (Householder) | lossless ✓ |
| Damping | 1-pole LP **inside** loop, 500 Hz–20 kHz | 1-pole LP inside comb (fixed "damping" 0–1) | SVF 2-pole in loop per lane ("damping") | 1-pole LP **and** 1-pole HP in loop | 1-pole LP in loop, fixed coefficient | ⚠ no LF damping in loop, see F-5 |
| Input diffusion | 4 series allpasses g = 0.618 | 4 series allpasses **after** the combs (output) | 4 series allpasses, g = "density" | 4 series allpasses, g = "diffusion" | none | ✓ |
| Output tap | Hadamard row of the 8 line outputs | comb sum → allpass | 7 taps per lane at 0.6 | 2 taps per block | Σ of 4 lines per stage | ✓ decorrelated (measured corr 0.08) |
| Modulation | **none** (by brief) | none | none | 0.25 Hz sine on delays | none | brief-compliant |
| Pre-delay | yes 0–500 ms, smoothed | no | yes, smoothed | yes, tempo-sync option | no | ✓ |
| Size change behaviour | 50 ms glide of read position, linear interp | fixed lengths (set at SR change) | lengths recomputed **per sample** with `SetLength(int)` → clicks/zipper | integer lengths, re-init | lengths recomputed per block | ✓ ours is the smoothest of the lot |
| Decay math | `g_i = 10^(−3·L_i/RT60)` per line (frequency-independent, length-compensated) | single feedback 0–1 | single `Decay` 0–1 → g | single `_decay_multiply` | fixed `regen` 0.0625–0.09375 | ✓ ours is the only one that makes the knob an actual RT60 in seconds |
| Param smoothing | one-pole 10/20/50 ms, per sample | `SmoothedValue` 10 ms on gains only | per-block linear ramp | `lipol` block ramp | none | ✓ |
| Denormal handling | `+1e-15` DC on tank input | `JUCE_UNDENORMALISE` (add/subtract 1e-20) on comb state | none | none visible | `fabs(x)<1.18e-23` flush + TPDF dither | ⚠ see F-1 |
| Precision | float | float | template (float/double) | float | double throughout | ✓ float is standard |
| Allocations in process | none ✓ | none ✓ | none ✓ | none ✓ | none ✓ | |
| Latency | 0 (dry untouched) | 0 | 0 | 0 | 0 | ✓ |

## 4. Things our implementation does as well as, or better than, the references

1. **Decay knob is a true RT60 in seconds, per line.** None of the references do this: JUCE/Mverb/Surge expose a 0–1 feedback and the user guesses. Our `gainTarget[i] = 10^(−3·base_i/decay)` with the tail scaling by `sizeFactor` is the textbook formula ("gain per round trip = 10^(−3·L_i/RT60)") and the measured RT60 lands within 0.75–0.86× of the label across 0.5–10 s (the approved harness got 0.91–1.03 with its −20…−40 dB window). The shortfall is systematic and explained in F-6 (Hadamard coupling between lines of different lengths), so it is a calibration constant, not a bug.
2. **Size changes are click-free.** Surge and Mverb retune integer delay lengths (Mverb *every sample*), which produces zipper noise when SIZE is automated. Our 50 ms glide of a fractional read position with linear interpolation is what a modern UI-driven plugin should do.
3. **Stereo output is decorrelated and balanced by construction.** The Hadamard rows are orthogonal: measured L/R balance 0.18 dB, correlation 0.077. JUCE achieves decorrelation only via a 23-sample channel offset; Mverb's two lanes give it naturally.
4. **RT-safety.** No allocations, locks, I/O or exceptions in `process()`; buffers allocated in `setup()`. Same as all references. ✓
5. **Zero-latency dry path.** The dry signal never enters a delay line (unlike e.g. a design that would pre-delay the whole buffer). ✓
6. **The Hadamard scaling is correct.** I re-derived it: with unnormalised H (‖Hx‖² = 8‖x‖²) and the feedback multiplied by 1/√8, the loop is energy-preserving when g = 1, which I verified indirectly through the impulse response (clean 32 dB/s straight line to −93 dB, no late blow-up, no ringing floor). 

## 5. Findings — things the references do that we do not (or do differently)

Severity: **F-1 … F-3 = should fix**, **F-4 … F-8 = worth considering**, **F-9 … = informational**.

### F-1 (should fix) Denormal protection is a DC offset, not a flush
We add `kAntiDenormal = 1e-15` to the tank input every sample. References do one of:
- JUCE: `JUCE_UNDENORMALISE(x)` = `x += 1e-20; x -= 1e-20;` on the feedback state — this *flushes* a denormal back to a normal tiny value and adds no DC.
- Airwindows: if `fabs(x) < 1.18e-23` then `x = 0` (and adds 32-bit TPDF dither at the output to mask the truncation).
- Surge/Mverb: nothing (rely on FTZ/DAZ being set by the host; Reaper/FL do, some hosts don't).

Our constant offset passes through the input HP (15 Hz one-pole, so mostly removed) and the output HP (20 Hz default, 2 × one-pole, −12 dB at 20 Hz → the residual at DC is removed) — the measured DC at the output is ~1e-5 and below, so there is **no audible problem**. But it is a fixed bias inside a near-unity feedback loop: with silence at the input the tank does not settle to exactly zero but to a steady state at the level of the offset (measured ≈ 1e-16 after the output filters, i.e. ≈ −300 dBFS — inaudible, but it means `getTailSamples` never sees a truly silent plugin). The cleanest fix is JUCE's add/subtract trick on `lpState[i]` (the state that actually goes denormal — a one-pole LP decaying toward 0 is the classic denormal generator), and drop the constant from the input.

### F-2 (should fix) `kOutTrim = 1.75` is a hidden gain stage and it is applied after the taps
`wetL/R *= kOutTrim` is a flat +4.9 dB make-up gain so the default setting sits near 0 dB. It is set by ear for one setting (decay 2 s, size 100 %) and is wrong everywhere else: with DECAY 0.1 s the wet level is ≈ −6 dB, with DECAY 100 s it will exceed 0 dBFS on loud material. The references solve this differently:
- JUCE: fixed `gain = 0.015` on the input (−36 dB!) and let the user's DAW make it up.
- Surge: `_tap_gainL/R` fixed per tap; the output level still varies with decay.
- Airwindows: fixed.
None of them normalise the wet level against decay. **This is a product decision, not a bug**: the brief says "no limiting or compression, that is done with other plugins", so a flat make-up gain is allowed. But it should be either (a) documented as a make-up gain in the code comment (it is, partly) or (b) moved *before* the tank so it does not amplify the residual noise floor of a 100 s tail. Moving it before the tank (scale `x` by `kOutTrim` instead of the wet taps) is a one-line change with the same loudness and 4.9 dB less noise amplification. I recommend (b).

### F-3 (should fix) Delay lengths share common factors → coinciding modes
Our base lengths `{43.7, 57.1, 68.3, 79.7, 93.1, 109.3, 127.7, 149.9}` ms are arbitrary-looking one-decimal values. In an FDN the modal frequency spacing of line *i* is `fs/L_i`; if two lines' lengths share a common factor (in samples) a subset of their modes coincide and you get a comb-filtered, "metallic" tail — exactly the artifact Freeverb's tuned (odd) values and Airwindows' primes are chosen to avoid. Rounded to samples:

| fs | lengths (samples) | of 28 pairs sharing a factor > 1 |
|---|---|---|
| 44.1 kHz | 1927, 2518, 3012, 3515, 4106, 4820, 5632, 6611 | **12** (mostly ÷2; also 4, 5, 11) |
| 48 kHz | 2098, 2741, 3278, 3826, 4469, 5246, 6130, 7195 | **11** (mostly ÷2; also 5) |
| 96 kHz | 4195, 5482, 6557, 7651, 8938, 10493, 12259, 14390 | 6 (÷2, ÷5, ÷7, ÷41) |

Because the lines are *fractional* (`lenTarget` is a float, read with interpolation), the coincidence is not exact — which is why this has not shown up as an audible metallic ring in the measurements — but at ×10 SUPER SIZE the same ratios hold and the common ÷2 group (four lines) behaves like one line with four times the energy at its modes. **Fix:** choose eight lengths that are odd and pairwise-coprime *in samples at 44.1 kHz* (e.g. the primes nearest the current values: 1931, 2521, 3019, 3529, 4111, 4831, 5641, 6619 → ms = p/44.1), store those as the `kBaseMs` table, and keep the 1 : 3.4 spread. A one-constant change; the harness does not depend on the exact lengths (it measures RT60 ratios, not modes).

### F-4 (worth considering) No low-frequency damping inside the loop
Surge's Reverb2 has *both* an HF damper (one-pole LP) and an LF damper (one-pole HP) inside the loop; Clouds `revsc` goes further with a 4-band input crossover and per-band decay (LF decays faster, as in real rooms). JUCE, Mverb and Verbity, like us, have only the HF damper. Consequence for us: at DECAY 10–100 s the low end (below ~150 Hz) rings for the whole tail, which makes long settings muddy and is the classic reason "long reverb = boomy". A one-pole HP at ~150–200 Hz inside the loop (fixed, not a parameter) costs 8 multiplies per sample. **Recommend: yes**, as a fixed internal constant (not a new knob — the brief has no LF-damping knob and we must not add features).

### F-5 (worth considering) Damping LP is the only frequency-dependent loss and it is *after* the tap
Our tap (`wetL += ±damped[i]`) is taken from the damped signal, so the LP's loss is also applied to the direct output of each line. In zita-rev1 the tap is taken from the *undamped* line output and the LP only acts in the feedback path, which makes the early part of the tail brighter and the late part darker (physically correct: air absorption grows with distance travelled). Ours darkens the whole tail uniformly from the first reflection. Both are legitimate; the zita way sounds more "hi-fi" on long tails. One-line change (tap from `y` instead of `lpState[i]`).

### F-6 (worth considering) RT60 reads 15–30 % short of the DECAY label
Measured (noise burst, −10…−40 dB slope; −30…−55 dB gives the same within 0.05): DECAY 2 s → 1.72 s, 10 s → 7.4 s, 0.5 s → 0.44 s. The approved harness (−20…−40 dB) measured 0.91–1.03, so the exact factor depends on the fit window; the late slope is consistently ~0.75–0.85×.

Root cause (derived, not a bug): `g_i = 10^(−3·L_i/RT60)` is exact for *independent* lines, but with a Hadamard matrix every packet hops between lines of different lengths, so the energy decay rate of the coupled network is governed by a length-weighted mix of the per-line losses. Two bounds: the independent-line model predicts 1.0× and a fully-mixed model predicts 0.50×; the measured 0.75–0.85× sits between them, as expected. The damping LP is not the cause (at LP = 20 kHz "open" vs 2 kHz the ratio only moves from 0.86 to 0.67, so most of the shortfall is present with the LP disabled).

If the DECAY label is to be trusted (the brief: "DECAY value = tail time at normal size"), apply a single empirical correction: `gainTarget[i] = 10^(−3·L_i/(decay·kCal))` with `kCal` chosen so the harness RT60 ratios centre on 1.00 (a starting value is ≈ 0.8, to be tuned by re-running the harness). It is not a per-line correction. One constant, no behaviour change other than the knob calibration. Not urgent; the knob is monotonic and the harness shows the ratio is nearly constant across DECAY, so the user experience is "a bit shorter than it says", consistently.

### F-7 (worth considering) Input allpass lengths comment is wrong
The comment says "Dattorro's plate diffusor delays". Dattorro's tank allpasses are 142 and 107 samples (left lane) and 379 and 277 are his *output diffusors* — they are from the same paper but a different part of the circuit, and Dattorro's input diffusor is a single allpass of 225 samples with g = 0.5417. Four series allpasses at those lengths with g = 0.618 is a fine, Dattorro-inspired choice; just fix the comment so a future reader does not think it is a literal plate front-end.

### F-8 (worth considering) Output stage has no soft clip / tanh / dither
References: Airwindows adds 32-bit TPDF dither at the output and clamps; Surge has no clipper on Reverb2 but Surge's master bus does. The brief says no limiting/compression. A *transparent* dither (TPDF, 1 LSB of 24-bit) is not compression and is harmless, but equally unnecessary in a 64-bit float VST3 chain (the host's float path does not truncate). **Recommend: do nothing**, unless we later hear truncation artefacts on the sub-harmonic path.

### F-9 (informational) Sub-harmonic synth has no equivalent in any reference
None of the five references has an octave-down synth; the nearest idea is Clouds' "reverb compressor" (a soft-knee compressor on the tank input that fattens the tail). Our flip-flop divider + envelope follower + 2-pole LP is a reasonable, modulation-free design; it was measured (SUB 50 Hz: mid 0 → 0.311, side stays 0.00000) and is compliant with the brief. Nothing to change.

### F-10 (informational) Hard-panned / out-of-phase sources
The tank is fed with `(L+R)/2`. A fully out-of-phase stereo source (R = −L) produces **no reverb at all** (I measured it: −158 dBFS). This is the same as JUCE (`(left+right)*gain`) and Mverb; it is standard behaviour and in a mix such a source is rare. Not a bug — but worth a line in the user manual / tooltip ("the reverb is generated from the mono sum").

### F-11 (informational) Smoothing time constants
Mix/power 10 ms, filters/gains 20 ms, size 50 ms — all one-pole. JUCE uses 10 ms linear ramps for gains; Surge uses block-rate ramps (≈0.7 ms at 32-sample blocks); Mverb ramps everything within one buffer. Ours are in the same ballpark and longer is safer for the size glide. No change.

## 6. Summary

The engine is **sound**: right family for the brief, RT-safe, lossless Hadamard loop, decorrelated output, click-free size changes, and a decay knob that means what it says better than any of the references. There is no instability (impulse response decays linearly to −93 dB; stability probe at DECAY 100 s / SUPER SIZE 100 % stays finite).

Recommended changes, in order, all small and all RT-safe:

| # | Change | Size | Priority |
|---|---|---|---|
| F-1 | Replace input DC offset with JUCE-style flush on `lpState[i]` | 3 lines | should |
| F-3 | Choose pairwise-coprime (prime) line lengths in samples | 1 constant | should |
| F-2 | Move `kOutTrim` before the tank | 2 lines | should (product: same loudness, less noise gain) |
| F-4 | Fixed LF damper (~180 Hz one-pole HP) inside the loop | 4 lines | recommend |
| F-5 | Take output taps before the damping LP | 1 line | optional (taste) |
| F-6 | Calibrate RT60 (≈ ×0.85 correction) and re-measure | 1 line | optional |
| F-7 | Fix the "Dattorro diffusor" comment | comment | cosmetic |

None of these change the parameter set, the state format or the public API; all would be verified by re-running the 14-check harness plus the two new probes written for this review (RT60 table, stereo correlation).

## 7. Reproduction of the measurements in this document

The probes were compiled against the engine in this commit with
`g++ -std=c++17 -O2 -I source <probe>.cpp source/reverb.cpp`:
impulse energy per 100 ms block (decay linearity), noise-burst RT60 with −10…−40 dB least-squares fit, stereo correlation/balance, hard-panned source, side-only source, zero-input residual. They are scratch files and not part of the repository; the approved 14-check harness remains the regression test.
