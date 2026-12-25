# YoinReverb — design note and parameter record

Written before any DSP `.cpp` (`docs/agent-workflow.md` §5). This file is
the per-plugin parameter record required by `docs/parameter-rules.md` §7
and the safety case required by `docs/audio-safety.md` §2. All files for
this plugin live in `plugins/YoinReverb/`; the headless suite lives in
`tests/` inside this folder and is built in `/tmp` (see "Test plan").

## What it is

A stereo reverb (`YOIN — REVERB`, 余韻 "lingering resonance") whose sound
and skin follow the supplied mockup and product text 1:1 in structure:

- **I. The Registration Notch** — Pre-Delay (clean stereo buffer) feeding
  a discrete 24-tap early-reflections lattice (cedar / shoji / stone
  lantern, ITD pan spread), with an Edge softness control on the taps.
- **II. Bokashi in Code** — a Wash blend into nested Schroeder all-pass
  input diffusers, then a 16-channel feedback delay network (FDN) with
  mutually prime delay lengths and a normalised 16×16 Hadamard
  scattering matrix. Size scales the delay lengths; Decay sets the
  reverberation time.
- **III. The Absorbency of Paper** — three-band in-loop damping
  (low shelf 120 Hz, mid peaking 1 kHz, high shelf 8 kHz), a Mineral
  Pigment asymmetric soft-clip blend inside the loop, asynchronous
  per-line modulation with cubic (range-clamped) interpolation, and
  the parallel Dry/Wet Mix.
- **V. The Twelve Cards** — a continuous macro-topology morph between
  the twelve Hanafuda month cards. Tapping a card in the editor jumps
  the morph to that card; dragging (Shift = fine) sweeps between
  neighbouring cards. Card coefficients (size / decay / wash /
  high-damping / modulation / early-level multipliers and offsets,
  November = neutral reference) are interpolated in the DSP, so a morph
  is a blend of topologies, never a stepped switch.

## Signal flow (per sample)

Dry path is the sanitised input itself. The wet path is:

1. **Pre-delay ring** (stereo, glide-smoothed read, clamped cubic
   interpolation — see "Interpolation" below). The dry signal is *not*
   delayed: the offset is the musical pre-delay of Section I.
2. **Early reflections**: mono downmix of the pre-delayed signal into a
   history ring; 24 taps (table in the processor header, the single
   source for both DSP and the editor diagram) with per-tap pan law
   and per-tap 1-pole low-pass state (Edge). Tap gains are normalised
   in `prepareToPlay` so each channel's absolute tap gains sum to 1.
3. **Input diffusers**: four Schroeder all-pass stages per channel
   (prime delays 131/197/257/337 samples at the 44.1 kHz reference,
   scaled by sample rate), coefficients `0.30 + 0.45·WashEff`, blended
   `(1−w)·x + w·chain(x)` with an exact branch at `w = 0`. The stages
   always run, so raising Wash never steps a cold filter.
4. **FDN injection**: per-line stereo gains
   `bL_i = ¼·cos θᵢ`, `bR_i = ¼·sin θᵢ`, `θᵢ = i · golden angle`.
5. **Per-line loop** (canonical order, `docs/DSP_RULES.md` §1):
   read (cubic, range-clamped, modulation + size glide) → 1st-order
   15 Hz DC blocker → three-band RBJ damping cascade (coefficients
   computed per sample from the smoothed linear band gains, shared by
   all lines; frequencies clamped to `≤ 0.45·sr` in `prepareToPlay`)
   → Mineral Pigment blend (below) → Hadamard scattering
   (`H[i][j] = (−1)^popcount(i&j)`, scaled by ¼) → multiply by the
   per-line feedback gain `gᵢ` → **soft-clip the feedback product**
   `0.5·tanh(product/0.5)` (ceiling 0.5, §2) → sum with the injection
   and write back, clamped to `[−2, 2]`.
6. **Wet taps**: FDN output is `Σ ¼·cosθᵢ·yᵢ` (L) / `Σ ¼·sinθᵢ·yᵢ`
   (R) over the post-mineral line signals, plus the early reflections
   scaled by Early Level × card early multiplier.
7. **Mix**: `(1−Mix)·dry + Mix·wet` with exact branches at both ends
   (0 % is bit-exact dry for in-range input, 100 % is pure wet), then
   the mandatory final per-sample hard clamp at `[−2.0, 2.0]`
   (`AGENTS.md` §7). No tanh, limiter or gain cut on the master bus;
   every gain above unity is listed in the gain map below (there are
   none on the output path).

Feedback gain from Decay (a parameter must mean what it says,
`DSP_RULES.md` §7): per line,
`gᵢ = 10^(−3·Tᵢ/RT)`, `Tᵢ` = effective line length in seconds,
`RT = Decay × cardDecayMul`, clamped to `[0, 0.99]`. The clamp never
binds inside the legal parameter ranges: the largest legal `gᵢ` is
0.98533 (August card: size 0 %, Decay 8 s, shortest prime), computed
from the tables below and asserted indirectly by the decay-gate test.
`Decay` therefore means the −60 dB time at every size and card.

## Safety case (`docs/audio-safety.md` §2)

### Topology and gain map

Paths with gain > 1: **none** by design. The only elements that can
approach unity are the all-pass diffusers (|H| = 1), the Hadamard
matrix (orthogonal after the ¼ scale, energy preserving), and the
shapers below (slope ≤ 1 everywhere). The mix coefficients sum to 1.
Output gains are ¼-pattern sums (Cauchy–Schwarz-bounded, measured in
the suite) and the `[−2, 2]` final clamp is the last-resort guard, not
a level-setting device.

- **Mineral Pigment** (per line, before scattering):
  `drive = 1 + 2m` (max 3× ≈ +9.54 dB [DEF] into the shaper),
  `asym = 0.25m`, `shaped = (tanh(drive·x + asym) − tanh(asym))/drive`,
  `y = (1−m)·x + m·shaped`, exact branch `y = x` at `m = 0`.
  `|dy/dx| = sech²(drive·x + asym) ≤ 1` and `shaped(0) = 0`, so
  `|shaped(x)| ≤ |x|` (mean-value theorem) and the blend can never
  boost a line signal. The quadratic term of the expansion is the
  even-order harmonic content named in the mockup. The *mandatory*
  product soft-clipper of §2 below is independent of this control.
- **Feedback-product clipper**: `0.5·tanh(product/0.5)`, slope
  `sech²(·) ≤ 1`, magnitude `≤ |product|` and `≤ 0.5`.
- **Damping**: RBJ low-shelf / peaking / high-shelf with *cut* gains
  only (band gains in `(0, 1]`, card offset clamped to `[−18, 0]` dB):
  each section's magnitude response lies between its cut gain and 1
  (Q = 0.7071, the Butterworth point [DEF]), so the cascade magnitude
  is `≤ 1` at every frequency. All biquad states are DF-II transposed
  and clamped to `±2.0` on every write (`DSP_RULES.md` §4).
- **Interpolation**: cubic Catmull-Rom through four stored samples,
  then the result is clamped to `[min, max]` of those four samples.
  The read therefore never exceeds the stored samples in magnitude
  (`DSP_RULES.md` §5) while keeping the cubic shape the product text
  specifies. The pre-delay glide is a 20 Hz 1-pole (§5 range).

### Loop-energy argument

Small-signal loop gain around any line, at any frequency and setting:
`gᵢ ≤ 0.99` (legal max 0.98533) × damping `≤ 1` × mineral slope `≤ 1`
× Hadamard (norm 1) × clipper slope `≤ 1` ⇒ **≤ 0.99 < 1 everywhere**,
including `Decay` max, every card, every size, and sample rates up to
192 kHz (lengths scale in physical units). The DC blocker (15 Hz,
inside every loop) removes the DC that the asymmetric mineral shaper
could otherwise accumulate. No setting self-oscillates; after
excitation stops the tail decays with the −60 dB time set by `Decay`
(≤ 12 s worst case: 8 s × August 1.5), shortened further by damping.

### Assumptions and residual risks

- Supported: mono/stereo, 44.1–192 kHz in physical units (the suite
  also exercises 8 kHz, where the 8 kHz shelf is internally clamped to
  `0.45·sr`); float and double `processBlock`; any block size including
  zero-length and oversized. Mono input is duplicated into both wet
  channels and returned on the single channel from the left wet path.
- Hostile input: every input sample is range-sanitised
  (`v ∈ [−100, 100]` else 0 — a range check, not `std::isnan`, per
  `/fp:fast`), every ring/state write is clamped to `±2.0`, and the
  corrupted-state path degrades to silence or the final clamp, never
  a blast. Loaded state is clamped by the parameter ranges themselves
  (the host stores normalised values; `setStateInformation` re-clamps
  via `convertTo0to1`).
- The plugin cannot control downstream gain or transducers: with the
  host fader at unity the guaranteed digital bound is peak `≤ 2.0`
  (+6 dBFS, the §7 guard) and a decaying tail per the argument above.
  Sustained near-full-scale output is impossible by construction
  (loop gain < 1; silence in ⇒ bit-exact silence out, tested).
- Residual risks, stated honestly: the GUI is stubbed in the headless
  harness (editor drawing and the VST3 wrapper belong to pluginval in
  CI); the two generated texture assets (below) are decorative and are
  never load-bearing for control visibility; the 余韻 logotype uses
  the system sans fallback for CJK glyphs (Satoshi has none) and will
  show `tofu` on a host system with no CJK font.

## State

| State | Where | Precision / guard |
|---|---|---|
| FDN rings ×16 | `std::vector<float>` per line, power-of-two capacity for the actual sample rate (worst legal length × 192 kHz + modulation margin, ≤ 32768 samples/line) | `float`; zero-initialised in prepare; writes clamped `±2` |
| Pre-delay rings ×2, early history ×1, diffuser rings ×16 | same scheme, sized in prepare | `float`, zeroed |
| DC blockers, damping biquads, early tap LPs | per line / per tap `double` | every write range-checked and clamped to `±2.0` |
| Modulation phases ×16 | `double` in `[0, 1)`, deterministic golden-ratio offsets and ±8 % rate detunes, reset in prepare | range-checked wrap once per sample |
| Glide states (pre-delay length, FDN lengths) | `double`, 20 Hz 1-pole | clamped to legal ring range |
| Smoothers | `SmoothedValue<double>` ×14, 20 ms ramps [DESIGN: repo template value], initialised from parameters in prepare | advanced once per sample, shared across channels/lines |

`prepareToPlay` recomputes every capacity/coefficient from the actual
sample rate, zeroes all rings and recursive state, re-initialises the
smoothers from the current parameters and seeds the glides at their
targets, so a re-prepare renders identically to a fresh instance
(tested).

## Parameter record (`docs/parameter-rules.md` §7)

IDs are `ParameterID` string + version hint 1, frozen once shipped.
XML root tag: `yoinreverb`. Every Float carries `withLabel`,
`withStringFromValueFunction` and `withValueFromStringFunction`
(§2.5). Skew centres are strictly interior and were computed from the
pinned `juce_NormalisableRange.h` power-law semantics
(`docs/DSP_RULES.md` §7); the suite asserts
`convertFrom0to1(0.5) == centre` against the real ranges for every
skewed parameter. Defaults marked [mockup] are the values printed on
the supplied artwork, which is the product specification for this UI.

| ID | Name / label / unit | Type | Range + step | Default (basis) | Mapping (reason) | DSP meaning / neutral point | Smoothing |
|---|---|---|---|---|---|---|---|
| `pre_delay` | Pre-Delay / `ms` (`s` ≥ 1000) | Float | 0–200 ms, step 0.1 | 32 ms [mockup] | Power skew, centre 40 ms: 0/¼/½/¾/1 → 0 / 8.0 / 40 / 102.5 / 200 ms. Resolution at musical pre-delays [DESIGN] | Wet-path delay before early/FDN. 0 ms reads 1 sample back (read-before-write floor), documented in code | SmoothedValue 20 ms + 20 Hz glide |
| `early_level` | Early Level / `dB` | Float | −24…0 dB, step 0.1 | −6.0 dB [mockup] | Linear in dB (§4 Gain row) | Early-reflections gain (`10^(dB/20)`, ≤ 1). −24 dB is the quiet floor of the range | SmoothedValue 20 ms |
| `edge` | Edge / `%` | Float | 0–100 %, step 0.1 | 35 % [mockup thumb position, DESIGN] | Linear % | Early-tap LP coefficient `1 − 0.9·edge` (0 % = bright/exact branch, 100 % = soft). Right end of the mockup slider is labelled SOFT | SmoothedValue 20 ms |
| `wash` | Wash / `%` | Float | 0–100 %, step 0.1 | 64 % [mockup] | Linear % | Diffuser blend and stage coefficient `0.30 + 0.45·w`. 0 % branch = undiffused input exactly | SmoothedValue 20 ms (card offset added before clamp) |
| `decay` | Decay / `s` (`ms` < 1 s) | Float | 0.4–8 s, step 0.01 | 3.8 s [mockup] | Power skew, centre 2.5 s: 0/¼/½/¾/1 → 0.4 / 0.98 / 2.5 / 4.86 / 8 s [DESIGN centre] | −60 dB time via `gᵢ = 10^(−3·Tᵢ/RT)` (see safety case); internal clamp `gᵢ ≤ 0.99` never binds legally | SmoothedValue 20 ms (card multiplier applied to the smoothed value) |
| `size` | Size / `%` | Float | 0–100 %, step 0.1 | 55 % [mockup] | Linear % | Length scale `0.55 + 1.15·pct` (× card size multiplier, glide-smoothed). Editor also shows the mockup's room name (display only) | SmoothedValue 20 ms + 20 Hz glide per line |
| `damp_high` | Damping High / `dB` | Float | −18…0 dB, step 0.1 | −3.2 dB @ 8 kHz [mockup] | Linear in dB | In-loop RBJ high-shelf cut at 8000 Hz (clamped ≤ 0.45·sr at low rates). Card offset clamped to [−18, 0] combined | SmoothedValue 20 ms on the linear gain |
| `damp_mid` | Damping Mid / `dB` | Float | −18…0 dB, step 0.1 | −1.0 dB @ 1 kHz [mockup] | Linear in dB | In-loop RBJ peaking cut at 1000 Hz, Q = 0.7071 [DEF] | SmoothedValue 20 ms on the linear gain |
| `damp_low` | Damping Low / `dB` | Float | −18…0 dB, step 0.1 | −0.5 dB @ 120 Hz [mockup] | Linear in dB | In-loop RBJ low-shelf cut at 120 Hz | SmoothedValue 20 ms on the linear gain |
| `mineral` | Mineral Pigment / `%` | Float | 0–100 %, step 0.1 | 28 % [mockup] | Linear % → blend | In-loop asymmetric soft-clip blend (safety case). 0 % is exactly linear by branch | SmoothedValue 20 ms |
| `mod_depth` | Mod Depth / `%` | Float | 0–100 %, step 0.1 | 22 % [mockup] | Linear % in the destination unit (ms): excursion `= pct·1.2 ms` max [DESIGN max] | Per-line asynchronous delay excursion, × card modulation multiplier. 0 % branch = no excursion | SmoothedValue 20 ms |
| `mod_rate` | Mod Rate / `Hz` | Float | 0.05–5 Hz, step 0.01 | 0.42 Hz [mockup] | Power skew, centre 0.5 Hz: 0/¼/½/¾/1 → 0.05 / 0.09 / 0.5 / 1.88 / 5 Hz [DESIGN centre] | Modulation LFO rate; per-line detune ±8 % [DESIGN] | SmoothedValue 20 ms, phase advanced once per sample |
| `mix` | Mix / `%` | Float | 0–100 %, step 0.1 | 62 % [mockup; parallel reverb topology — the §6 100 % insert default does not apply to a send-style reverb, stated here per §4 Mix row] | Linear crossfade | `(1−Mix)·dry + Mix·wet`, both ends exact by branch | SmoothedValue 20 ms |
| `card` | Card / card names | Float | 0–11, step 0.01 | 10 (November, Willow in Rain) [mockup preset] | Linear in card-index units; a Choice would forbid the morph-between-cards behaviour Section V specifies [DESIGN] | Interpolates adjacent rows of the card table below. Text = nearest card name (`"Nov - Willow in Rain"`); value-from-string matches a card name or a number | SmoothedValue 20 ms (the morph itself glides) |

Card table (month order; November is the neutral reference so the
mockup's printed knob values mean exactly what they say at the
default preset). Columns: size multiplier, decay multiplier,
wash offset, high-damping offset (dB), modulation multiplier,
early-level multiplier — all [DESIGN] voicing, bounded as shown and
clamped at use (wash to [0,1] effective, combined high damping to
[−18,0] dB, multipliers as tabled):

| Card | size× | decay× | wash+ | dampHi+ | mod× | early× |
|---|---|---|---|---|---|---|
| Jan Matsu (Pine & Crane) | 0.78 | 0.70 | −0.28 | +4.0 | 0.55 | 1.20 |
| Feb Ume (Plum Blossom) | 0.85 | 0.80 | −0.15 | +2.0 | 0.75 | 1.10 |
| Mar Sakura (Cherry) | 1.00 | 0.95 | +0.02 | +0.5 | 0.90 | 1.05 |
| Apr Wisteria | 1.08 | 1.05 | +0.08 | −1.0 | 1.15 | 0.95 |
| May Iris | 0.92 | 0.88 | −0.05 | +1.5 | 0.85 | 1.10 |
| Jun Peony | 1.15 | 1.15 | +0.10 | −2.0 | 1.25 | 0.90 |
| Jul Lespedeza | 1.05 | 1.00 | +0.05 | −0.5 | 1.00 | 1.00 |
| Aug Susuki (Pampas Grass) | 1.32 | 1.50 | +0.12 | −3.0 | 1.45 | 0.85 |
| Sep Chrysanthemum | 1.10 | 1.10 | −0.10 | +1.0 | 0.70 | 1.05 |
| Oct Maple | 0.98 | 0.92 | −0.18 | +2.5 | 0.80 | 1.15 |
| Nov Willow in Rain | 1.00 | 1.00 | 0.00 | 0.0 | 1.00 | 1.00 |
| Dec Paulownia | 1.22 | 1.28 | +0.18 | −4.0 | 1.65 | 0.80 |

FDN prime base lengths (samples at the 44.1 kHz reference, scaled by
`sr/44100` in prepare): 1559, 1613, 1663, 1741, 1787, 1831, 1907,
1973, 2017, 2089, 2143, 2203, 2273, 2339, 2411, 2473 — verified prime
and distinct at design time; the suite re-verifies primality and
distinctness against the header table. Diffuser prime delays:
131, 197, 257, 337 (same reference).

## Editor (`YoinReverbEditor`, `AGENTS.md` §4 custom-editor path)

The task explicitly requests the unique mockup skin, so the editor is
`YoinReverbEditor : BasePluginEditor` via the shared `CustomPanel`
constructor: `PluginUI` linked, `hasEditor() == true`, shared preset
bar, 30 Hz timer and `HardwareLookAndFeel` knobs/fonts retained.

Because the mockup panels are cream washi, the shared
`ParameterControl` (light-on-dark labels, rotary-only) cannot render
them faithfully. The editor therefore uses file-local
`juce::Slider`-based controls (rotary knobs for Panel I/II/III knobs,
`LinearHorizontal` faders for the mockup's horizontal Edge / damping /
Mix sliders) with ink-on-paper labels — same gesture, double-click
reset and host-sync contract as `ParameterControl`, reimplemented
against the raw parameters (no APVTS). **DAW compatibility:** every
control, including the Twelve Cards morph surface (tap/drag/Shift-fine/
wheel/double-click reset), routes right-clicks to the inherited
`BasePluginEditor::showContextMenuForParameter`, which shows the
host's context menu for that parameter (automation lane, reset, …)
with a Reset-to-Default fallback — the same path the shared editor
uses. Parameter listeners only set an atomic dirty flag; all syncing
happens in `refreshMeters()` on the message thread. No UI call ever
happens on the audio thread; the level strip is fed by the processor's
relaxed atomic peak, once per block.

Layout (canvas 1180×716): walnut header (0–58, logo panel left,
centred title clear of the shared preset bar, sample-rate line drawn
from the processor), Panels I/II/III (66–486), Twelve Cards panel
(494–648) with the cards surface at its right, footer line (656–706):
`INPUT -> DIFFUSER -> FDN16 -> DAMPING -> MOD -> OUTPUT`, the bell
line, and the tap hint. Panel titles, the 24-tap diagram (spikes drawn
from the DSP tap table), the 4×4 hexagon FDN diagram, botanical card
motifs (vector-drawn per month), droplets and the output strip are
painted artwork **behind** the real controls; no painted element
mimics a control (the mockup's ON/AIB/folder buttons are decorative
in the artwork and are deliberately not reproduced as fake switches —
bypass remains the host's).

Assets: `assets/washi_paper.jpg` and `assets/walnut_wood.jpg` were
generated with the image tool for this plugin (prompted as plain
full-frame surfaces, verified by inspection to contain no text or
objects), are embedded via `juce_add_binary_data` in this plugin's
`CMakeLists.txt`, and are drawn as panel/header fills only. If an
image fails to decode the editor falls back to flat colours.

## Test plan (headless, ASan+UBSan) — criteria fixed before the run

Suite: `tests/headless_tests.cpp` (this folder), built in `/tmp`
(the shared harness copied to a `/tmp` root with this plugin folder
symlinked in, so nothing outside `plugins/YoinReverb/` is written):

```bash
mkdir -p /tmp/yoinroot/tools /tmp/yoinroot/plugins
cp -r tools/headless-test /tmp/yoinroot/tools/
ln -sfn "$PWD/plugins/YoinReverb" /tmp/yoinroot/plugins/YoinReverb
TESTS=plugins/YoinReverb/tests/headless_tests.cpp \
  timeout 600s /tmp/yoinroot/tools/headless-test/build.sh plugins/YoinReverb
timeout 600s /tmp/yoinroot/tools/headless-test/build/harness 1
```

Pre-registered pass criteria (thresholds derived above, **not**
adjusted after seeing results; a failure means fixing the DSP):

- Parameter record: IDs, ranges, exact defaults, skew centres
  (`convertFrom0to1(0.5)`), string round-trips; prime table prime and
  distinct; 24 taps monotonic in time, pans in [−1, 1], gains > 0.
- Peak `≤ 2.0 + 1e-6` and finite in every render (all rates
  8–192 kHz, float + double, mono + stereo, zero-length and oversized
  blocks, all-min / all-max endpoints, random automation fuzz,
  hostile NaN/Inf/±1e6 input).
- Mix 0 % bit-exact dry (in-range input); silence in ⇒ bit-exact
  silence out under full random automation.
- Pre-delay 50 ms (early at floor, decay min): output exactly 0
  before 40 ms. Early reflections isolated before the shortest FDN
  return (size 0 % ⇒ 19.4 ms at 44.1 kHz, plus diffuser group delay):
  in the 4–18 ms window (pre-delay 0, edge 0) the first three taps
  (6/10/14.5 ms; the fourth tap at 19 ms coincides with that shortest
  return) appear as peaks in L+R and the window RMS at
  Early Level 0 dB exceeds that at −24 dB by > 8×. Over the full
  4–140 ms span (FDN returns included) at least 20 distinct peaks
  survive in L+R; the exact count of 24 is asserted structurally
  against the tap table. Wash 0→100 %: first-20 ms peak ratio
  < 0.8 (smearing).
- Damping: HF energy ratio (difference-signal/total) in the tail
  with High −18 dB < 0.7 × the ratio at 0 dB.
- Cards: Jan vs Nov, Aug vs Nov and morph-5.5 vs both endpoints all
  differ by > 1 % relative RMS; all bounded.
- **Decay gate** (defaults, and worst case Aug/`decay` 8/Wash 100/
  Mineral 100/ModDepth 100/ModRate 5/Size 100/all damping 0 dB):
  impulse render 6.5 s at 44.1 kHz; RMS(5.5–6.0 s) < 0.12 ×
  RMS(0.2–0.7 s) (analytic worst-case ratio ≈ 0.052 at RT = 12 s),
  and every successive 1 s RMS window from 1 s onward < 0.85 × the
  previous. Tail DC |mean| < 1e-3 over the last 0.5 s (defaults).
- Partition invariance (B1): identical constant-parameter render at
  block sizes 64/512/1024 nulls to < −80 dB relative RMS.
  Reset-equals-fresh (B4): re-prepare renders within 1e-9 of fresh.
  State round-trip: save → load → same parameters and same render.
- Allocation trap: zero heap allocations inside `processBlock`
  (tracer armed around the callback, `docs/realtime-safety-rules.md`).

Honest gaps: GUI stubbed headless (editor/VST3 wrapper untested here;
pluginval in CI owns those); no listening check — character claims in
the product text are voicing decisions, only the bounds above are
measured. The CMake/VST3 build is attempted in `/tmp` on this Linux
sandbox; any environment-only failure (e.g. missing X11 headers) is
reported as such, not papered over.

## Verification record (2026-12-25, sandbox)

- Headless DSP suite (`tests/headless_tests.cpp`, ASan+UBSan, JUCE
  8.0.18-security): **PASS — 423 checks, 0 failures**, including 3 rounds of
  parameter-automation fuzz. Gates exercised: parameter record vs this note,
  Mix-0 bit-exact dry, silence-under-automation bit-exact, pre-delay silence,
  early-tap peaks (measured 6.03/10.02/14.51 ms vs table 6/10/14.5 ms), wash
  transient smearing (onset peak 0.057 crisp -> 0.018 washed), in-loop HF
  damping darkening (tail HF ratio 0.676 -> 0.194 at -18 dB), decay gates
  (defaults and worst case; tail RMS < 1e-5 of gate by 5.5 s, successive
  1 s windows < 0.85x, tail DC ~0), card morph audibility, modulation/mineral
  audibility, worst-case boundedness at 8/44.1/96/192 kHz (peak <= 0.42),
  hostile NaN/Inf/overrange input with recovery (float and double), DC step
  (settled wet mean 0.2506 vs analytic 0.25 feedforward expectation; post-step
  silence tail mean 0.000000), B1 partition invariance (blocks
  1/7/64/512/1024/4099, float+double), oversized/zero blocks, B4
  reset-equals-fresh (<= 1e-9), state round-trip incl. corrupt data, zero heap
  allocations in processBlock, mono, bus-disabled, rate/layout switch,
  endpoint renders (min-endpoints peak 1.0000 = dry passthrough at Mix 0%).
- Editor: `YoinReverbEditor.cpp` object-compiles clean against real JUCE
  8.0.18 headers, including a header replicated byte-for-byte in format from
  juceaide's `ResourceFile::writeHeader` output
  (`extern const char* washi_paper_jpg; const int washi_paper_jpgSize = ...;`
  inside namespace `YoinReverbAssets`). Undefined symbols in the object are
  exactly those two data pointers, defined by the generated BinaryData
  translation unit in a real build.
- Full CMake/VST3 build was **not** run in the sandbox: no system cmake,
  pkg-config, X11 or freetype headers exist there, and juceaide itself needs
  juce_gui_basics/X11 to build. The CMakeLists mirrors the OssuaryDelay
  precedent plus `juce_add_binary_data`; first full build must happen on a
  developer machine / CI (pluginval there too).
