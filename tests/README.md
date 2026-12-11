# New York Synth — audio audit, December 2026

Two open PRs (#28 "Balance … zero limiters" and #29 "Rescue … real distortion") both
passed CI (Windows build + pluginval strictness 10), yet the plugin did not survive
being played. This document records what was actually measured, how, and what this
branch changed.

**Why CI missed it:** the build only proves the plugin compiles and is a valid VST3.
Nothing in the pipeline ever rendered a sample. `pluginval` does not measure level,
headroom, DC or whether a knob does what its label says.

## How the measurements were made

`tests/audio_regression.py` extracts the **real** `DistStage::process`,
`TptSvf::process` and `Pressure5Bus::process` bodies (plus `Voice` state) from
`plugins/NewYorkSynth/source/PluginProcessor.cpp` / `.h`, compiles them into a
JUCE-free harness with `g++`, renders 24-bit WAVs through a copy of the actual
`processAudio` chain, and asserts on the results with the Python standard library.
Nothing is re-implemented — the harness compiles the same source text the plugin ships.

## What the two PRs actually did

Both wrote detailed PR bodies claiming measured calibration. Rendering the plugin
contradicts the claims in the bodies:

| claim in the PRs | measured |
|---|---|
| "#28/#29 are balanced and headroom-safe" | default 4-note chord **clips 52k–95k samples** (1–2 s of continuous clipping in a 6 s render); peak pinned at 0.00 dBFS, crest factor 3.5–5 dB (a square wave) |
| "#28 auto-gain-trimmed all 7 DistStage models" | no trim exists in the code at all; the models differ by **+30 to −13 dB** at identical settings (Amp +30 dB, Tape/Mech −13 dB) |
| "#29 restored real distortion on every mode" | true, the circuit models are back — and they are **wildly level-inconsistent**, which is why the output then pins the rail |
| "Flt Drive is a soft clipper again, not a +17.6 dB volume knob" | `v0 * (1 + drive*3.5) / (1 + 0.22|x|)` measures **+17.6 dB at Drive 100 %** on real signal: the PR body describes the bug it left in |
| "Gain Red is the only limiter, nothing mid-chain tames signal" | true, but the signal reaching Gain Red is 20–30 dB hotter than 0 dBFS |
| "DSP harness: 12/12 checks" (#29) | the checks cover shape/DC/NaN — none of them measures level, headroom or clipping |

Additional defects found by measurement and fixed on this branch:

1. **FM model was a DC generator.** `fmState = 0.45·fmState + 0.55·sin(π·(x·gain + fmState·fb))`
   is a feedback loop whose only fixed point is a constant. A −26 dBFS sine in produced a
   constant −0.006 out (−18 dB of non-signal); quiet notes vanished.
2. **Bit model died at high Drive.** `levels = 1.5 + (1−d)·22` rounds a −26 dBFS signal to
   zero at Drive ≥ 0.7 (a legitimate quantizer zero, but it needs the level headroom).
3. **Wavefolder was a square wave on loud chords.** `sin(1+24d · x · 1.55)` at full drive
   clips to ±1 for any input above ~0.03, i.e. no fold texture at all; its output level was
   also inverted vs. input level (+10 dB quiet, −9 dB loud).
4. **One voice already clipped.** Native output was ~+7 dBFS per voice; 8 voices reached
   ~+24 dBFS. `Gain Red` at 0 dB (the factory setting) does not limit.
5. **DC.** Asymmetric models + Pulse waves leaked DC; also the two mix paths (shaped/blended)
   were DC-blocked inconsistently.
6. **NY Parallel bus was a full-power compressor on the audible path.** Airwindows Pressure5
   has +8.3 dB of built-in makeup, and the return was added on top of the dry signal at
   weight up to 1.0 — so the compressor itself was the loudest thing in the patch.
7. **Level-vs-amplitude bugs.** Amp model: +8 dB on a quiet note and −10 dB on a full chord at
   the same knob setting (soft-clipping the drive signal). Same inversion in FM and Fold.
8. **#29's "red label" UI hack** coloured the Bus Drive label red by parameter ID in shared UI
   code (deleted here).

## What this branch does

Keeps #29's circuit models (they are good, and #28 had replaced them with `pow(u, p)`) and
fixes the audio path around them:

- **Per-model level calibration** (`kTrimDb[7][5]`): static trims measured at five points of
  Drive, interpolated per sample. No clamps, no limiting. All seven models now sit within
  ±8 dB of each other (Mech is the warm outlier).
- **FM rewritten**: level-tracked phase modulation. Unity at Drive 0, denser as Drive rises,
  no DC fixed point, no dead zone at low Drive.
- **Fold normalized**: input- and output-normalised fold so level tracks the player; fold
  count still rises with Drive.
- **Amp and Bit models** get the re-parameterised gain staging described above.
- **Held-note headroom**: one voice peaks ≈ −12 dBFS, 8-note chord ≈ −3 dBFS, zero clipping.
  Vol (up to +12 dB) is how you push it hot; Gain Red remains the only limiter.
- **Flt Drive**: input drive + matched post-gain (+0.6 dB at 100 %), so it saturates instead
  of being a volume knob.
- **DC**: blockers inside the stage (shaped signal) and at the very end of the chain (5 Hz).
- **NY Parallel**: compressor driven at a calibrated -8 dB, Smile EQ trimmed to unity, return
  scaled 0→0.55 under the dry signal (0→100 % solo by 100 %). Bus Drive is unity-matched.
- **Removed** the red-label UI hack from `shared/source/BasePluginEditor.cpp`.

## Results (same 6 s performance, `tests/renders/`)

| render | peak | RMS | crest | clipped samples | DC |
|---|---|---|---|---|---|
| `main.wav` | 0.00 dBFS | −3.8 | 3.8 dB | 95,391 | −42 dB |
| `pr28.wav` | 0.00 dBFS | −4.0 | 4.0 dB | 87,777 | −34 dB |
| `pr29.wav` | 0.00 dBFS | −5.2 | 5.2 dB | 52,567 | −50 dB |
| `fixed.wav` | −4.4 dBFS | −20.9 | 16.5 dB | **0** | −59 dB |

The older renders are a near-square wave pinned at 0 dBFS; `fixed.wav` is a waveform with
dynamic range, playable dynamics (quiet 0.35-velocity note vs. full-velocity stab) and no
clipping at any setting the regression harness tests.

## The regression harness

`python3 tests/audio_regression.py plugins/NewYorkSynth/source` renders and asserts:
headroom for 1/4/8 notes, crest factor, DC, per-model level consistency, and that Drive /
Saturation / Flt Drive / Bus Drive / NY Parallel are not unlabelled volume knobs, and that the
FM model still produces signal at every Drive. It runs in CI after pluginval. It needs a C++
compiler (`g++` or `$CXX`), no other dependencies.
