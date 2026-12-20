# Grain Current — editor and audition notes

## Reference and measurements

See [Malström front-panel measurements](MalstromMeasurements.md) for the reference image, coordinates, and layout decisions.

The accent colors identify lane A and lane B, not parameter type. The header shows a saved **Polyphony** setting and a live active-voice count. At the **1110 × 710** minimum editor size, the intended interaction order remains source → modulation → filter/output. Native JUCE `Slider`, `ComboBox`, `Label`, `ProgressBar`, and `MidiKeyboardComponent` provide interaction. JUCE Graphics paints the panel hierarchy, and the existing `HardwareLookAndFeel` draws the controls. Neither the shared code nor another plugin needs to change.

## Sound and signal flow

- **Grain A/B:** Each source scans 24 phase-aligned periodic frames from one of four original spectral banks. Index offsets the scan and Motion advances it independently of pitch (negative reverses; zero freezes). Shift redistributes harmonic weights without changing the MIDI fundamental or the scan speed. This is **spectral-frame synthesis**, not a recreation of Reason's proprietary sample-to-grain process or its library. Bank lookup uses interpolation in time, frame, and spectral shift and reduces the harmonic budget at higher pitches. Hard clipping and folding can still create aliasing.
- **Mod A:** Pitch, Index and Shift. **Mod B:** Motion, Level and Filter. Each can target A, B or both, runs free or at a tempo division (120 BPM fallback), and restarts per note. In One Shot it holds the final value. The Rate knob applies in Free clock mode only. **Mod B → Mod A Depth** varies Mod A’s depth per destination lane; the Mod A **Wheel Depth** control makes MIDI CC1 scale Mod A depth per MIDI channel. Both default to zero. The 4-beat clock choice is fixed at four quarter notes irrespective of time signature.
- **Routing:** `Parallel` sends each shaped source to its own filter and supports stereo width. `B feeds A` filters B, adds source A, shapes the sum and filters it through A; `A feeds B` mirrors the path. The serial routes are centered. Additional routes bypass both processors, sum both sources into one filter, or split the shaper and Filter B into separate stereo lanes. The readout under the routing heading follows the selected path. Drive at 0 dB bypasses shaping. The filter envelope applies to both filters. Each filter offers TPT low-pass, band-pass and high-pass plus positive/negative comb and dry-to-ring AM modes. The comb uses JUCE’s interpolated delay with bounded, saturating feedback. In AM mode, cutoff sets the carrier frequency and resonance sets modulation depth. ADSR settings are captured on note-on, so changes affect subsequent notes.
- **MIDI:** Adjustable 1–16 voices, **six by default**, note velocity, ±2 semitone pitch bend, sustain, all notes off, and all sound off. Lowering the cap immediately retires surplus voices at the next block boundary (released voices first); this can be audible on held sounds. The editor keyboard sends preview notes through a bounded FIFO; it is not used to read host MIDI on the audio thread. The oldest released voice is preferred for stealing, then the oldest held voice. Stealing, discrete table/route/filter changes and hard modulator edges are not crossfaded.
- **JUCE vs. project code:** JUCE supplies the three ADSRs, TPT filters, waveshaper, parameter ramps, MIDI primitives and the editor controls. The preallocated voice allocator, spectral bank, modulation and routing are project code. JUCE `Synthesiser` is deliberately not used in the callback because its voice management uses a lock. The final output is independently guarded at `[-2, 2]`.

## Audition and verification

Windows, from the repository root, with Visual Studio C++/CMake installed:

```powershell
cmake -S . -B build
cmake --build build --config Release --parallel
```

Saved XML from the earlier three-route/three-filter version is migrated. Automation lanes recorded against those earlier normalized choice ranges may need to be re-recorded.

The VST3 and Standalone targets land under `build/plugins/GrainCurrent/GrainCurrent_artefacts/Release/`. Try the on-screen keyboard in Standalone (select an audio device if needed) or use a MIDI track in a VST3 host. Hold a chord and freeze Motion at zero, sweep Index, then move Shift while holding pitch constant. Switch to a serial route and increase Drive; then return to Parallel and sweep Width. Listen at a moderate monitoring level.

Reproduce the unprocessed processor audio demo on Linux:

```sh
mkdir -p build/grain-demo
timeout 150s bash tools/headless-test/build.sh plugins/GrainCurrent
timeout 30s tools/headless-test/build/harness 1 build/grain-demo/Grain-Current.wav
```

The stereo WAV is 12 seconds: **0–4s default chord**, **4–8s vowel/hollow scan with modulation**, **8–12s serial fold-shaper plucks**. There is no normalization, reverb, or post-processing. It exercises the processor and JUCE filters directly but does not test a DAW wrapper or reveal how the editor looks and feels when opened.

Sandbox verification: the sanitizer harness passed with the real TPT filter implementation linked, including the default six-voice limit, changes under load, and loading older state without the new parameter. The editor translation unit was syntax-checked against JUCE `8.0.18-security`. The all-target CMake configure was blocked because the Linux environment lacked `pkg-config` and the desktop/audio development setup. No VST3 validation, Windows build, in-host layout check, or host listening test was completed here.
