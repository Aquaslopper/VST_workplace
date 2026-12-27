# 🏆 Hall of Fame — the archive legends

Finished plugins live in `archive/` for reference (not built by CMake or
CI — only `plugins/` is discovered). These ten earned their plaques, were
released, and now rest here. New inductees must survive the headless
gauntlet *and* be heard in a DAW before a plaque is engraved.

| Inductee | Epitaph |
|---|---|
| **Ridge 6 Synth** (`R6Synth/`) | Six-oscillator polyphonic synthesizer, 16 voices of per-oscillator ladder filters and golden-angle unison. The flagship. |
| **Keks** (`Keks/`) | Two-oscillator subtractive classic with POLY-MOD routing and a walnut-cheeked custom editor. |
| **J8X** (`J8X/`) | Two-VCO polyphonic synthesizer with its own bespoke editor. |
| **PSXVerb** (`PSXVerb/`) | Reverb modeled on the PlayStation SPU, register presets and all — the lo-fi monument. |
| **MaspXT** (`MaspXT/`) | Subtractive synthesizer, hardware-panel manners. |
| **XenoKoi Effect** (`XenoKoi/`) | Stereo multi-effect with sidechain input. Its random "silent death" (a heap out-of-bounds delay tap) is why the ASan/UBSan headless harness exists — the Hall's most useful ghost story. |
| **StepGate** (`StepGate/`) | Tempo-synced 16-step gate with per-step low-pass faders and zero-cross switching. |
| **New York Synth** (`NewYorkSynth/`) | Three-oscillator synthesizer with per-oscillator distortion. |
| **4delayer** (`4delayer/`) | Four independent delay taps. |
| **DeepVerb** (`DeepVerb/`) | Algorithmic plate reverb. |

## Fresh inductee — Class of 2026

### ✨ Materia Chain (`plugins/Materia/` — built, tested, awaiting release)

An equippable materia-orb multi-effect in full Final Fantasy VII menu
dress: four orb slots (Fire drive, Bolt delay, Water chorus, Wind
phaser, Ice gate, Earth crusher, Holy tilt), blue Support links between
joined pairs, and a Limit gauge that fills from hard hits and goes
**rainbow at full** — straight out of the original 1997 game.

It earned this early plaque the hard way, before ever being heard:

- neutral setting is **bit-exact transparent** (max diff 0.0),
- block-partition invariance (64 vs 512) **nulls exactly**,
- the Bolt feedback loop passes the canonical-loop decay gate
  (tail RMS 0.0 after 0.9 s of silence at max feedback),
- hostile input (±1e30, Inf, NaN), foreign state, 1-sample and
  8192-sample blocks, mono, 192 kHz — all survived under ASan+UBSan,
- full parameter fuzz green.

It still lives in `plugins/` where CMake builds it, and moves here only
when its service ends. Until then: *equip orbs, link pairs, fill the
gauge — then break it.*

> "The orb does nothing in the inventory. Equip it, feed it signal,
> and let it earn AP." — Materia Chain manual, p.1 (forthcoming)
