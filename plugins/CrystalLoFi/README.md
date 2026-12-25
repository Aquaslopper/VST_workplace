# CrystalLoFi

A simple lofi synth: one oscillator per voice (8 voices), a lowpass filter,
an ADSR, and a tape-flavoured master stage (wow/flutter, tape hiss, and
bitcrush with sample-and-hold). The editor recreates the NES Final Fantasy
I/II menu screens 1:1 in spirit and in construction: black windows with the
double white border and corner blocks, an all-caps 5x7 pixel font drawn
block by block, the white glove cursor on the hovered row, NES-palette pixel
crystals, and a bottom text window. No artwork or font files are shipped;
everything is drawn with rectangles at runtime.

## Design notes

- Engine: `source/LofiEngine.h`, templated on `float`/`double` so both
  `processBlock` overloads keep native-precision state (phase and control
  phase are `double` in both). Square/saw use PolyBLEP; the filter is
  `juce::dsp::StateVariableTPTFilter` (lowpass), the envelope `juce::ADSR`.
  Cutoff is clamped to `<= 0.45 * sampleRate` inside the engine.
- Real-time safety: no allocation, locks, or UI access in `processBlock`.
  Parameters are cached atomic pointers read once per block; audible changes
  go through `SmoothedValue` (cutoff/Q 30 ms, master gain 20 ms). Voices are
  a fixed array, stolen oldest-first. Wow/flutter phase and all smoothers
  advance once per sample, so the render is block-size invariant.
- Wow/flutter: 0.6 Hz wow plus 5.3 Hz flutter at 30% of the wow depth,
  applied as a pitch multiplier. 100% = +/-20 cents.
- Crush: bit depth `round(12 - 7 * amount)` (5..12 bits) plus a
  sample-and-hold whose period is defined in seconds
  (`amount^2 * 0.15 ms`), so it means the same thing at every sample rate.
  At exactly 0% the path is bypassed by branch and is bit-exact clean.
- Noise: deterministic xorshift32 tape hiss, 100% = -36 dBFS (gain 0.0158),
  added after the voices and before the master gain/crush.
- Pitch: notes are keyboard-panned gently (low left, high right, max 25%).
  Pitch bend is fixed at +/-2 semitones (design constant; no parameter).
- Output safety (AGENTS.md section 7): every sample is sanitised with a
  bitwise finite check (never `isnan`/`isinf` under `/fp:fast`) and clamped
  to [-2.0, 2.0] at the end of the engine render. There is no hidden limiter
  on the master bus. Filter states that go non-finite reset that voice.
- On-screen keyboard: the editor pushes note events through a fixed-size
  single-producer/single-consumer ring (64 slots, drop-on-full) drained at
  the start of each audio block. No `MidiKeyboardState` locks on the audio
  thread.
- Editor: a custom editor is used instead of the shared `BasePluginEditor`
  because the FF menu-window design is the point of the plugin (explicit
  exception per AGENTS.md section 4). Controls are still native rotated
  APVTS `SliderAttachment`s under the pixel drawing; double-click a row to
  reset it to its default.

## Parameter record

One row per parameter (docs/parameter-rules.md section 7). IDs and the
`crystalLofiState` XML root tag are frozen once shipped. All ranges,
defaults and mappings below are [DESIGN] decisions for this plugin unless a
basis is stated; skews are JUCE power-law skews (`setSkewForCentre`), not
logarithmic tapers.

| ID | Name / unit | Type | Range + step | Default | Mapping | Smoothing |
| --- | --- | --- | --- | --- | --- | --- |
| wave | Waveform | Choice (Triangle, Square, Saw, Sine) | 4 choices, order frozen | Triangle (0) | discrete; crossfaded 128 samples per voice | n/a (discrete) |
| cutoff | Cutoff, Hz | Float | 100..14000 Hz, step 1 Hz | 2400 Hz | power skew, centre 1800 Hz; engine clamps to 20 Hz..0.45*SR | SmoothedValue, 30 ms |
| reso | Resonance, % | Float | 0..100 %, step 0.1 | 12 % | % -> Q exponential: Q = 0.7071 * (6/0.7071)^(pct/100), so 0% is the Butterworth point [DEF/JUCE] and 100% is Q 6.0 [DESIGN] | SmoothedValue, 30 ms |
| attack | Attack, ms | Float | 1..2000 ms, step 0.1 | 30 ms | power skew, centre 50 ms | applied to ADSR at block rate |
| decay | Decay, ms | Float | 1..2000 ms, step 0.1 | 200 ms | power skew, centre 200 ms | applied to ADSR at block rate |
| sustain | Sustain, % | Float | 0..100 %, step 0.1 | 70 % | linear, %/100 in DSP | applied to ADSR at block rate |
| release | Release, ms | Float | 1..4000 ms, step 0.1 | 500 ms | power skew, centre 400 ms | applied to ADSR at block rate |
| wow | Wow, % | Float | 0..100 %, step 0.1 | 30 % | linear; depth = pct * 0.2 cents (max 20 cents) [DESIGN]; 0% is exactly no wobble by branch | per-sample phase, no zipper |
| crush | Crush, % | Float | 0..100 %, step 0.1 | 25 % | linear amount; bits/hold derived in engine notes above; 0% is exactly clean by branch | block-rate switch, held-sample state |
| noise | Noise, % | Float | 0..100 %, step 0.1 | 8 % | linear; gain = pct/100 * 0.0158 (-36 dBFS max) [DESIGN] | block-rate gain |
| volume | Volume, dB | Float | -24..+6 dB, step 0.01 | -6 dB | linear in dB; dB->gain via `Decibels::decibelsToGain` | SmoothedValue, 20 ms |

Time parameters display as `N ms` below 1000 ms and `N.NNS` above; cutoff
displays as `N Hz` below 1000 Hz and `N.NN kHz` above. Both parse back
through `withValueFromStringFunction`.

## Building and testing

The root CMake build discovers this folder automatically
(`plugins/CrystalLoFi/`). For the headless engine test (ASan+UBSan, needs a
JUCE checkout but no windowing system):

```bash
JUCE=/tmp/juceedk   # pinned tag 8.0.18-security, as in the root CMakeLists
g++ -std=c++20 -O1 -g -pthread \
    -fsanitize=address,undefined -fno-sanitize-recover=all -fsanitize=float-divide-by-zero -fno-sanitize=vptr \
    -DNDEBUG -DJUCE_WEB_BROWSER=0 -DJUCE_USE_CURL=0 -DJUCE_DISPLAY_SPLASH_SCREEN=0 \
    -DJUCE_VST3_CAN_REPLACE_VST2=0 -DJUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0 \
    -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1 \
    -I"$JUCE/modules" -Iplugins/CrystalLoFi/source \
    "$JUCE/modules/juce_core/juce_core.cpp" \
    "$JUCE/modules/juce_events/juce_events.cpp" \
    "$JUCE/modules/juce_audio_basics/juce_audio_basics.cpp" \
    tools/headless-test/juce_dsp_partial.cpp \
    plugins/CrystalLoFi/tests/standalone_engine_test.cpp \
    -o /tmp/crystal_lofi_engine_test -ldl
timeout 120s /tmp/crystal_lofi_engine_test
```

Note: `tools/headless-test/juce_dsp_partial.cpp` is only *read* by this
command (it compiles the two JUCE DSP translation units the engine needs);
nothing in this plugin writes outside `plugins/CrystalLoFi/`. The full
host/VST3 validation remains pluginval in CI, as with every plugin here.
