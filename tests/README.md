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

## Round 2: the four defects found by ear (Gain Red / LFO / Tube / Tape)

These were all real, and all four had the same root cause: the distortion models were only
*models* — their behaviour depended on how hot the oscillator happened to be.

### 1. LFO at minimum was never off

`lfo_rate` was `0.05 .. 25 Hz`: there was no off position, and `lfo_cut` defaulted to `0.18`,
so every patch had a 0.05 Hz sine slowly sweeping the cutoff — a sustained note never sat still.

Measured with a held sine note, cutoff mod depth 100 %:

| `lfoRate` | sustain level swing |
|---|---|
| 0.0 (new off) | **0.13 dB** |
| 2.4 (default) | 0.74 dB |

`lfo_rate` now runs `0 .. 25 Hz`, and 0 means exactly that: the phase is frozen and `lfoVal`
is forced to 0, so no pitch and no cutoff modulation reaches the voices. The old wobble that
survived even at rate 0 was not the LFO at all — with sines, no drive, no spread the sustain
is flat to 0.1 dB; the residue came from the wavefolder reacting to its own tracked level.

### 2. Tube and Tape only "changed dB"

Their saturation thresholds were absolute, so with the oscillator Level down they did not
saturate at all — Tube was a linear +18 dB boost and Tape a low-pass disguised as a slew
limiter (its Jiles-Atherton loop reset H to the input every sample, so it had no memory, and
the "slew limit" was a hard 360 Hz filter at 44.1 kHz). The models now see a peak-normalised
input and hand the exact gain back at the output, so Drive changes the *waveform* whatever the
oscillator Level is.

Reproduction of the user's test (osc 2+3 off, only osc 1, sine, Drive 0 → 0.6), harmonic
energy 2nd–16th as a share of total energy:

| model | osc level 8 % | osc level 85 % |
|---|---|---|
| Tube | 15.5 % → **59.8 %** | 15.7 % → **57.2 %** |
| Tape | 15.5 % → **41.0 %** | 15.7 % → **41.8 %** |

THD per model at a low (-30 dBFS) oscillator level, Drive 0.35: Tube 62 %, Tape 33 %,
Mech 23 %, Amp 42 %, Fold 114 %, FM 100 %, Bit 4 %. All seven rise monotonically with Drive.

Two models were genuinely dead and are fixed: **Mech** collapsed to 0.33 % THD at Drive ≥ 0.5
(a deadzone wider than the signal ate it) and **Bit** rounded quiet input to zero at mid Drive.

### 3. Gain Red was off by default and clamped internally

`gain_red` defaulted to `0.0` (no limiter) while the chain hid `kVoiceSumTrim` 0.36 and
`kVoiceFltTrim` 0.21. The limiter also ran *before* Vol, so a positive Vol could slam the DAW
input while the knob claimed to protect it.

- `gain_red` now defaults to **1.0 dB** (on).
- The limiter is the **last** stage, after Vol and the DC blocker.
- `gain_red = 0` is a true bypass: no clamp, no hidden attenuation anywhere.

Measured, Vol +12 dB, all Drive at 100 %:

| | peak | clipped samples |
|---|---|---|
| Gain Red 1 dB (default) | **−1.00 dBFS** | 0 |
| Gain Red 0 dB (bypass) | 0.00 dBFS | 19,269 |

## The regression harness

`python3 tests/audio_regression.py plugins/NewYorkSynth/source` renders and asserts:
headroom for 1/4/8 notes, crest factor, DC, per-model level consistency, and that Drive /
Saturation / Flt Drive / Bus Drive / NY Parallel are not unlabelled volume knobs, and that the
FM model still produces signal at every Drive, that LFO 0 is a static note, that Gain Red's
default holds its ceiling and that 0 dB is a real bypass, and that Tube and Tape add harmonics
to a quiet sine oscillator. It runs in CI after pluginval. It needs a C++ compiler (`g++` or
`$CXX`), no other dependencies.
