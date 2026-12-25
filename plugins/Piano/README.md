# Piano — design note & parameter record

Sample-free piano instrument for the shared hardware UI: additive synthesis
with stiff-string inharmonicity, per-partial decay, hammer-noise attack,
pitch-based stereo placement, sustain pedal, and a Schroeder reverb.
The DSP lives entirely in `source/PianoDSP.h` (JUCE-free engine, plain g++
testable); `source/PluginProcessor.h/.cpp` is the APVTS/MIDI shell. The editor
is the shared `BasePluginEditor(*this)`, which turns the three parameter
groups below into hardware columns.

## Algorithm

- **Voice**: 16 preallocated voices, up to 24 partials per note,
  `f_n = n·f0·√(1 + B·n²)` with `B = 1e-4·(261.63/f0)²` clamped to
  `[1e-7, 1e-2]` (low strings stretch, high strings near-harmonic). Partials
  above `0.45·SR` are dropped. Amplitudes `k^-α` (α from Brightness),
  RMS-normalised so every note has the same energy, scaled by `velocity^1.5`.
  Each partial decays independently: `τ_n = Sustain·τScale/(1 + 0.7·(n-1))`,
  `τScale = clamp((261.63/f0)^0.25, 0.5, 1.5)`.
- **Sustain is bounded**: a note's decay time constant is capped at
  `kMaxNoteTauSeconds = 1.3 s`, so the longest audible tail is about 12 s,
  as on an acoustic grand with the pedal down. Without this cap the low
  strings ring for minutes. A voice is freed once its fundamental decays below
  `kInaudibleAmp = 1e-4` (−80 dBFS), which is what makes the tail finite and
  lets an idle engine return to exact digital silence.
- **Phases** are deterministic hash values (no RNG state per voice). Sines come
  from a 4096-entry table with linear interpolation — `std::sin` per partial
  per sample is too slow for a 16×24 voice bank.
- **Hammer**: lowpassed xorshift noise burst, 8 ms decay, scaled by
  Hammer × velocity. The burst injects DC into the reverb combs, so the reverb
  return is DC-blocked (10 Hz one-pole highpass).
- **Damper / pedal**: note-off starts a release envelope with the `Release`
  time constant; CC64 holds pedalled notes; CC120/123 release all. Voice
  stealing prefers the quietest releasing voice, else the oldest.
- **Stereo**: equal-power pan from pitch (A0 left → C8 right); a mono bus sums
  the voices instead of panning them.
- **Master tone**: one-pole lowpass, cutoff `2000·9^Brightness` Hz, applied to
  the dry sum.
- **Reverb**: stereo Schroeder (4 combs + 2 allpasses per channel, Freeverb
  delays scaled by Reverb Size). Comb feedback is the soft-clipped *product*
  `feedback·delayed` with a 10 Hz DC blocker and a 2 kHz damping lowpass inside
  the loop (DSP_RULES §§1–3); allpass gain 0.5 is unconditionally stable and
  state-guarded. Parallel topology: dry is always present, Reverb Mix is the
  wet level, so the default 25 % is a subtle room. The reverb is only fed while
  a voice is sounding; its ring-out budget is the comb T60 derived from the
  feedback gain (`kCombFeedback = 0.7`), and the comb bank is cleared when it
  expires.
- **Safety**: every recursive state (phase, amplitude, envelopes, filter and
  reverb states) is `double` and bitwise/magnitude sanitised (`boundedState`) —
  never `std::isnan`, which `/fp:fast` can elide. The engine clamps its own
  output to `[-2.0, 2.0]` per sample, and `processInternal()` re-applies the
  same guard as the last operation before returning (AGENTS.md §7). No hidden
  limiter on the master bus; the only soft-clipper is inside the comb feedback
  loops, as DSP_RULES §2 requires.

## Real-time safety

No allocation, lock, I/O, exception, or system call on the audio thread —
verified by a test that traps `operator new` between `prepare` and the end of
block processing. All buffers (sine table, reverb delays) are allocated in
`prepareToPlay`. MIDI is parsed from the raw `MidiMessageMetadata` bytes into
the preallocated voice pool: no `MidiMessage` construction and no
`juce::Synthesiser` lock, which is the lock-free alternative the synth
blueprint permits. Continuous controls (Volume, Brightness, Reverb Mix) are
one-pole smoothed per sample (20 ms); note-level controls (Hammer, Sustain,
Release, Tuning) are snapshotted once per block. The engine adds its output to
the host buffer rather than overwriting it (synth blueprint) and accepts
zero-length and oversized blocks without allocating. Recursive state is
`double` on both the float and double paths. `DenormalGuard` pins FTZ/DAZ
inside `Engine::process` so the JUCE-free path behaves like the hosted one.

## Parameter record

Basis tags follow `docs/parameter-rules.md` §1: `[JUCE]` traced to the pinned
JUCE 8.0.18-security source, `[DEF]` AGENTS.md §6 default, `[DESIGN]` decision
recorded here with its reason.

| ID | Name / label / unit | Type | Range + step | Default | Mapping | DSP meaning | Smoothing |
|---|---|---|---|---|---|---|---|
| `volume` | Volume, `dB` | Float | −24…+24 dB / 0.01 | 0 dB `[DEF]` | linear in dB, exact 0 dB neutral | master gain `10^(dB/20)`; engine additionally clamps to ±2.0 (§2.4 safety bound, not a user limit) | one-pole, 20 ms |
| `tuning` | Tuning, `cents` | Float | −50…+50 / 0.1 | 0 `[DEF]` | linear, exact 0 neutral | multiplies new-note `f0` by `2^(cents/1200)`; read per note-on, so it affects the next note | none — applied at note-on |
| `brightness` | Brightness, `%` | Float | 0…100 / 1 | 50 % `[DESIGN]` | linear | partial rolloff α 2.5→0.8 and master LP cutoff 2→18 kHz; 50 % is a warm, mid-dark grand | one-pole, 20 ms |
| `hammer` | Hammer, `%` | Float | 0…100 / 1 | 50 % `[DESIGN]` | linear | attack-noise level `Hammer × vel × 0.35`; 0 % removes the noise burst entirely | none — applied at note-on |
| `sustain` | Sustain, `s` | Float | 0.5…10 / 0.01 | 4.0 s `[DESIGN]` | power skew, centre 4.0 s `[JUCE setSkewForCentre]` | decay time constant of the reference pitch C4, then `τScale` per pitch and capped at 1.3 s; 4 s gives a natural grand decay at C4 | none — applied at note-on |
| `release` | Release, `s` | Float | 0.05…2 / 0.01 | 0.4 s `[DESIGN]` | power skew, centre 0.4 s `[JUCE setSkewForCentre]` | damper envelope time constant after note-off or pedal-up; 0.4 s is a medium damper | none — applied at note-off |
| `reverb_mix` | Reverb Mix, `%` | Float | 0…100 / 1 | 25 % `[DESIGN]` | linear | wet level in a parallel topology, dry always present; 0 % is dry | one-pole, 20 ms |
| `reverb_size` | Reverb Size, `%` | Float | 0…100 / 1 | 50 % `[DESIGN]` | linear | comb/allpass delay scale 0.5×…1.5× | none — discrete, applied at block boundary |

Skew curves (measured from `NormalisableRange::convertFrom0to1` on the pinned JUCE
8.0.18-security source, printed so reviewers can see the actual mapping, §5.3):
`sustain` maps 0 / 0.25 / 0.5 / 0.75 / 1 → 0.50 / 1.79 / 4.00 / 6.78 / 10.00 s and
`release` → 0.05 / 0.11 / 0.40 / 1.01 / 2.00 s. Both centres are strictly
interior and are deliberately not the linear midpoints (5.25 s, 1.025 s), so
the knob gives the finest control where decay and damper time actually matter.

Every parameter also carries `withLabel` and both
`withStringFromValueFunction` / `withValueFromStringFunction` so the host and
the editor show and parse the same text; JUCE returns a *normalised* value from
`getValueForText` (`juce_AudioParameterFloat.cpp`, tag `8.0.18-security`), and
the plugin converts through it correctly.

**State impact:** none — first release. XML root tag `piano`, all IDs version
hint 1, no migration. Changing any ID, range, or the root tag later needs a
version bump, migration, and an old-state test (`docs/agent-workflow.md` §4).

**Groups:** Master (volume, tuning), Piano (brightness, hammer, sustain,
release), Reverb (reverb_mix, reverb_size) — three columns in `BasePluginEditor`.

**Signal conversions, defined once:** `% ↔ unit` is `v·0.01`; `dB ↔ gain` is
`10^(dB/20)`; MIDI velocity is `v/127`; CC64 pedal is down at ≥ 64.

## Build

Windows, per the repo README: `cmake -S . -B build -G "Visual Studio 17 2022" -A x64`
then `cmake --build build --config Release`. The target is `Piano`
(`PLUGIN_CODE Pian`, VST3 only, `Instrument Synth`, MIDI input on).

## Test plan and coverage

Verified in this workspace, all under ASan+UBSan, all passing:

- **DSP engine** (plain g++, JUCE-free `PianoDSP.h`): held note audible and
  bounded; release and pedal tails decay to exact digital silence; 32-note
  chord bounded at 2.0 with voice stealing; mono path; 44.1/48/96/192 kHz;
  float/double paths agree; parameter endpoints; hostile NaN/Inf params;
  reset-equals-fresh; note range extremes; idle silence.
- **Block-rate audit**: partition invariance against a 512-sample render for
  blocks 1, 7, 32, 64, 100, 1024, 4096 (exact null); rate invariance in
  physical units; zero-length, null-pointer and oversized (4096) blocks;
  allocation trap on the audio path.
- **Processor shell** (real JUCE 8.0.18-security headers, headless): MIDI
  note-on/off, velocity-0 note-off, other channels, CC64 pedal, CC120/123,
  malformed and truncated MIDI ignored; additive host buffer; mono layout;
  hostile state blobs; rate/block/prepare/reset churn; `[-2, 2]` guard at the
  very end of `processBlock`; double precision; zero-length block.
- **Parameters**: IDs, ranges, defaults, dB/cents/s/% labels, power skew
  centred on the defaults, text↔value round trips including junk input, three
  named groups, `piano` XML root tag, tail length.

Coverage gaps that remain, per AGENTS.md §5:

- **CMake build not run here.** This sandbox has no `pkg-config` binary and no
  X11 development headers, and JUCE's own `juceaide` tool cannot compile
  without them, so `cmake -S . -B build` fails during JUCE configuration
  before reaching this plugin (a minimal `pkg-config` shim got as far as
  building `juceaide`, which then failed on `#include <X11/Xlib.h>`). The
  plugin's own CMakeLists was validated by parsing it against stubbed JUCE
  commands and by checking every argument name against the pinned JUCE
  8.0.18-security `JUCEUtils.cmake`. **The Windows CI build plus pluginval is
  the gate for the VST3 binary and the editor.**
- **The repo's shared headless suite was not extended.** AGENTS.md §5 asks for
  `tools/headless-test/plugins/Piano/tests.cpp`, but the request was explicit
  that nothing may be written outside `plugins/Piano/`. The suites above were
  therefore run from a temporary directory and are not checked in; they should
  be added there by whoever reviews this.
