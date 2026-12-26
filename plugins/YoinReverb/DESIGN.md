# YoinReverb — design note, safety case, and parameter record

New plugin (design gate: `docs/agent-workflow.md` §5, written before any
`.cpp`). Implements the supplied Hanafuda/washi design verbatim:

- Background art: the supplied washi/indigo `background.png` (copied
  byte-identical to `assets/background.png`, md5-verified), used as the
  full editor background. Measured panel geometry (1000×667 source):
  vertical parchment panels x 91–356 / 368–633 / 644–908, y 87–495;
  wide panel x 80–919, y 505–615; thin strip x 7–993, y 628–658;
  wood bar y 0–~48 with title tab x 18–121.
- Twelve cards: the supplied `12cards.png` strip (copied byte-identical
  to `assets/twelve_cards.png`), drawn as twelve equal slices
  (2268×279, slice width 189 px). No card artwork is invented, redrawn,
  or substituted. Left-to-right order is the standard hanafuda month
  order Jan→Dec; this matches the three cards named in the design text
  (Jan Matsu/pine, Aug Susuki/pampas, Nov Yanagi/willow).
- Layout (from the supplied layout mock, red annotation boxes removed):
  I. Registration Notch (Pre-Delay knob, Early Level knob,
  Edge↔Soft horizontal slider); II. Bokashi (Wash, Decay, Size knobs,
  hex-lattice "FDN ×16" graphic drawn procedurally); III. Absorbency
  (Damping High/Mid/Low horizontal sliders, Harmonics knob,
  Modulation Depth/Rate knobs, Dry/Wet Mix knobs);
  IV. wide bottom panel: "The Twelve Cards — Macro-Topology Morphing"
  title at left, the twelve clickable cards to its right. The thin
  bottom strip shows the currently drawn card name.
- Unique editor lives in `source/YoinReverbEditor.{h,cpp}` subclassing
  the shared `BasePluginEditor` CustomPanel (keeps the shared preset
  bar and `showContextMenuForParameter` host context menu). Every
  control — rotary knobs, horizontal sliders and the twelve cards —
  implements the DAW right-click context menu (host menu + Reset to
  Default), double-click-to-default where applicable, host-automation
  sync via `AudioProcessorParameter::Listener`, and gesture-wrapped
  `setValueNotifyingHost` writes. No APVTS (AGENTS.md caution).

## Signal flow (per sample)

```
in ─sanitise─► pre-delay (0–300 ms, dry path NOT delayed)
               ├─► early reflections: 24 taps total (12 L + 12 R),
               │   uneven prime-ish ms spacings, per-tap 1-pole LP
               │   shadowing set by Edge↔Soft, summed × Early Level
               └─► input diffusers: 4 Schroeder allpasses/channel
                   (bypassed exactly at Wash 0 %)
                   ─► 16-line FDN:
                        read (cubic, neighbour-clamped) ─► DC blocker
                        (15 Hz) ─► 3-band in-loop damping
                        (250 Hz / 4 kHz 1-pole crossovers)
                        ─► × feedback gain g_i ─► mineral soft-clip
                        ─► Hadamard scattering (orthonormal, per-card
                           permutation/signs) ─► + injection ─► write
                   ─► tank output taps (+ early sum) × Wet
out = Dry×in + Wet×wet ─► final clamp [-2, 2]
```

Canonical loop order (`docs/DSP_RULES.md` §1) is followed per FDN line,
extended by the energy-neutral Hadamard scatter between the soft-clip
and the input sum: read → DC blocker → band damping → soft-clip of
the feedback product `(damped × g_i)` → scatter → sum input → write.

Implemented description behaviours:

- Pre-delay buffer: clean delayed feed to the wet architecture only.
- Early reflections: 24 taps (12 per channel), uneven spacings, ITD
  stereo placement, gentle LP shadowing (Edge = bright/unshadowed,
  Soft = shadowed) via a per-tap one-pole blend.
- Input diffusers: nested Schroeder allpasses; Wash 0 % is an exact
  branch bypass, Wash scales the allpass coefficients.
- FDN: 16 mutually prime delay lengths (prime sample counts at
  44.1 kHz, scaled in physical ms by sample rate, Size and card).
  Hadamard mixing is orthonormal for every card (row/column
  permutations and sign flips of a Walsh matrix); energy-neutral.
- In-loop 3-band damping inside every line: Low section
  `x − l·LP250(x)`, Mid section `x − m·(LP4k(x) − LP250(x))`,
  High section `(1−h)·x + h·LP4k(x)`; coefficients capped per band (High ≤ 0.55,
  Mid/Low ≤ 0.30 — a line circulates 15–35×/s, so larger per-lap
  coefficients kill the tail in <1 s regardless of Decay; measured)
  from the Damp sliders plus per-card offsets (clamped, see record).
- Asynchronous modulation: one drifting sine LFO per line (incommensurate
  rate ratios, spread phases), cubic fractional-delay interpolation
  clamped to the neighbour range (non-boosting, `wA+wB ≤ 1` class guard:
  Lagrange weights sum to 1 and the result is clamped to
  `[min,max]` of the four taps). Read index is additionally clamped
  with ≥4-sample margins from both ring ends.
- Mineral saturation ("Harmonics" knob): inside the loop, just before
  the Hadamard scatter. Mandatory safety soft-clip is always present:
  `soft(v) = 0.45·tanh(v/0.45)` (ceiling 0.45 ≈ −6.9 dBFS, inside the
  DSP_RULES 0.35–0.5 window), slope 1 at origin, a contraction at every
  level. Harmonics blends toward a driven version
  `0.45·tanh(3.5·v/0.45)/3.5` (convex blend of two contractions is a
  contraction). Recorded deviation: the clipper is symmetric (odd
  harmonics). An asymmetric/even-order shaper was rejected because its
  slope exceeds unity on one side, which would break the contraction
  argument below; safety (§7) outranks the prose adjective.
  Consequently Harmonics 0 % is the minimum-setting of the mandatory
  loop clipper, not an exactly-linear bypass — recorded here per
  `parameter-rules.md` §4 ("voiced dirty at minimum is legitimate if
  recorded"). The mandatory clipper wins over the exact-linear
  preference because DSP_RULES §2 makes it non-negotiable.
- Twelve Cards: a Choice parameter. Changing the card morphs a
  parameter vector (size/t60/damping/wash/modulation/early/edge/
  harmonics multipliers, table in `YoinReverbDSP.h`) with an 800 ms
  one-pole morph and 20 Hz delay-time glides, so no click or level
  jump occurs. Delay lengths, damping curves and the Hadamard
  permutation/sign pattern all change with the card.

## Gain / energy map (audio-safety §2.1) — no hidden makeup

- Dry gain ∈ [0,1], Wet gain ∈ [0,1]. No gain above unity anywhere:
  ER tap gains sum |g| ≤ 1.6 per channel × Early Level ≤ 1 × card
  early multiplier ≤ 1.15 (documented feedforward sum, state is an FIR
  tap bank — cannot accumulate).
- FDN injection: pre-tank gain 1.0, then an orthonormal
  (¼·Walsh) injection of `[diffL, diffR, 0…]` — vector norm preserved.
- Tank output taps: ¼·Walsh rows with per-tap variation ∈ [0.7, 1.0],
  with no additional trim (norm-preserving).
- Every ring/filter state write is sanitised: non-finite or
  |v| > 100 → 0 (range-comparison form, safe under `/fp:fast`), then
  clamped: FDN writes to [−2, 2] (DSP_RULES §4 ceiling ≤ 2.0),
  feedforward lines to [−100, 100].
- Final per-sample hard clamp [−2.0, 2.0] (AGENTS.md §7), the only
  output-stage nonlinearity. No master tanh/limiter.

## Loop-energy argument (audio-safety §2.2)

Effective loop gain per circulation, per frequency, per line:

`|H_loop| ≤ |H_damp| · g_i · |soft'| · |H_DC| ≤ 1 · g_i · 1 · 1`, with
strict inequality `g_i ≤ gmax < 1` at every setting:

- Damping cascade magnitude ≤ 1 for all slider settings and sample
  rates (verified numerically on a dense frequency grid in the test
  suite; Low/High sections are ≤1 by the triangle/Re(1/LP) argument,
  Mid section verified — max |H| = 1.0 at DC on the grid).
- `g_i = 10^(−3·T_i/T60eff)`, `T_i` = actual line time (≥ 6.1 ms at the
  extreme corner: shortest base line 28.5 ms × Size 25 % × smallest card
  sizeMul 0.85),
  `T60eff ≤ 6.0 s × 1.6 (Aug card) = 9.6 s` ⇒
  `gmax ≈ 0.9956 < 1` (computed over all lines/cards in the test suite). Decay is a *time* parameter
  (seconds, §6); the loop gain is derived from it, is used as computed
  (no hidden warp, no AGC), and is clamped to ≤ 0.999 as a documented
  internal guard that never engages inside the legal parameter/card
  space (worst legal value ≈0.9956).
- Soft-clip slope ≤ 1 everywhere (tanh form), Hadamard is orthonormal
  (norm-preserving), interpolation cannot exceed neighbour range.
  Hence total circulating energy strictly decreases every lap at every
  frequency, delay time, sample rate and card. No autonomous
  sustained tone, plateau or limit cycle is possible; the only
  sustaining input is the (sanitised) input signal itself.

Assumptions (audio-safety §2.3): finite input sanitised to
|v| ≤ 100 (beyond → 0); sample rates 8000–192000 Hz renders tested
(physical-unit design, 44.1 kHz voicing reference); mono (duplicated)
and stereo, float and double paths; zero-length and oversized blocks.
Downstream monitor/PA gain and listening level are outside the
plugin's control and are not claimed safe by this document; the
guaranteed digital bounds are peak ≤ 2.0 and decay-to-silence after
excitation stops at every setting.

Worst cases considered: defaults; all-min / all-max endpoints;
max Decay × min Size × Aug card (longest T60, highest g) with all
damping at 0 % and Harmonics at 0 % and 100 %; DC step input; full-scale
and |v|=100 constant input; NaN/Inf/1e30 samples; random automation
sweeps; corrupt/foreign state XML; sample-rate and block-size churn;
card switch mid-tail; zero-length and 65536-sample blocks.

## Pre-registered measurement criteria (recorded before the run)

From `docs/audio-safety.md` §3, thresholds fixed here in advance —
never loosened to pass (DSP_RULES §6):

1. Peak ≤ 2.0 and finite at every test, every rate (44.1k–192k),
   block size (0, 1, 7, 64, 512, 1024, 65536), layout (mono/stereo),
   precision (float/double engine).
2. Decay gate: after excitation stops, at the worst-case corner above
   (T60eff 9.6 s), output RMS over the final 1 s of a 25 s silence
   render < 1e-3 and final-second peak < 0.01; at defaults, final
   1 s RMS < 1e-3 after 8 s of silence. No sustained plateau.
3. Output DC: |mean| over the final 1 s after a DC-step excitation
   < 1e-3.
4. No allocation during `processBlock` (allocation counter in the
   standalone suite; engine allocates only in `prepare`).
5. Partition invariance (B1): identical renders at block sizes
   64/512/1024 and irregular splits null to < 1e-6 (float) — the
   engine advances every smoother/LFO/delay state per sample, never
   per block, so renders are block-size independent by construction.
6. Reset-equals-fresh: after `reset()`, renders bit-match a fresh
   instance.
7. Every parameter audibly does something (min vs max renders differ);
   neutrals exact: Dry 100 % + Wet 0 % settled ⇒ output == sanitised
   input; Dry 0 % + Wet 0 % ⇒ exact digital silence.
8. Damping cascade |H(f)| ≤ 1 + 1e-6 on a dense grid for slider
   corners/defaults at 22.05k–192k; Hadamard rows orthonormal
   (12 cards); base delay lengths prime.
9. Corrupt state (garbage bytes, wrong root tag, out-of-range values)
   never crashes and always yields clamped/default values and bounded
   audio. State round-trip: save → disturb → load → same parameter
   values and same render.

Residual risks / honest gaps: the standalone suite tests the JUCE-free
engine; the processor/headless harness tests parameters/state/layouts
with the editor stubbed (GUI never instantiated headless). Full GUI
interaction and VST3 host validation are pluginval/CI's gate, plus a
real-DAW right-click-context-menu check that cannot be automated here.
Listening/SPL safety downstream of the DAW master is out of scope as
stated above.

## Parameter record (parameter-rules.md §7)

All values [DESIGN] unless tagged otherwise; reasons recorded per row.
IDs and XML root tag `yoinreverb` are frozen on release (§2.3).
Smoothing: continuous params use per-sample one-pole smoothers in the
engine (25 ms tau class, snapped in `prepare`); card morph 800 ms;
delay glides 20 Hz one-pole (DSP_RULES §5); the Choice is discrete —
never smoothed — its topology vector is morphed instead.

| ID | Name / label / unit | Type | Range + step | Default | Mapping | DSP meaning |
|---|---|---|---|---|---|---|
| `predelay` | Pre-Delay, ms | Float | 0–300 ms, 0.1 ms | 20 ms [DESIGN: short musical onset gap] | power skew, centre 50 ms (interior; fine low-end resolution for onset shaping) | Wet-path delay only; dry undelayed, no reported latency |
| `early_level` | Early Level, % | Float | 0–100 %, 0.1 | 35 % [DESIGN: ER under tail at load] | linear | × ER tap sum (card ≤ ×1.15) |
| `edge` | Edge, % (0 % = Edge, 100 % = Soft) | Float | 0–100 %, 0.1 | 50 % [DESIGN: midpoint neutral] | linear | Softness = v/100 (+ card offset, clamped): per-tap LP blend 3.5 kHz |
| `wash` | Wash, % | Float | 0–100 %, 0.1 | 65 % [DESIGN: diffused, transient still readable] | linear | Allpass coefficients ×0.85·v/100 (+card, clamped); exact bypass at 0 (blend-in over the first 5 %, states keep running) |
| `decay` | Decay, s | Float | 0.20–6.00 s, 0.01 s | 1.80 s [DESIGN: mid hall RT60] | power skew, centre √12≈1.095 s (geometric midpoint, interior) | T60eff = v × card t60Mul; gᵢ = 10^(−3Tᵢ/T60eff) ≤ 0.999 guard |
| `size` | Size, % | Float | 25–300 %, 1 % | 100 % (unity [DEF] scale) | power skew, centre 100 % (interior; fine resolution at small sizes) | Delay-length scale v/100 × card sizeMul |
| `damp_high` | Damp High, % | Float | 0–100 %, 0.1 | 35 % [DESIGN] | linear | h = 0.55·clamp(v/100+card) HF blend |
| `damp_mid` | Damp Mid, % | Float | 0–100 %, 0.1 | 20 % [DESIGN] | linear | m = 0.30·clamp(...) mid subtraction |
| `damp_low` | Damp Low, % | Float | 0–100 %, 0.1 | 10 % [DESIGN: gentle LF trim] | linear | l = 0.30·clamp(...) LF blend |
| `harmonics` | Harmonics, % | Float | 0–100 %, 0.1 | 20 % [DESIGN: subtle mineral] | linear | Blend to driven soft-clip × card harmMul; 0 % = mandatory clipper minimum (recorded above) |
| `mod_depth` | Mod Depth, % | Float | 0–100 %, 0.1 | 18 % [DESIGN: subtle drift] | linear | ×1.5 ms max offset × card modMul, per-line clamp ≤30 % of line time; 0 % exact branch |
| `mod_rate` | Mod Rate, Hz | Float | 0.05–5.00 Hz, 0.01 | 0.40 Hz [DESIGN: slow wander] | power skew, centre 0.5 Hz (geometric midpoint √(0.05·5), interior) | Per-line LFO base rate × incommensurate ratios |
| `dry` | Dry, %, 0–100 | Float | 0–100 %, 0.1 | 100 % [REPO §6 insert default] | linear | × sanitised input |
| `wet` | Wet, %, 0–100 | Float | 0–100 %, 0.1 | 70 % [DESIGN: parallel-by-design two-knob mix; audible but not overwhelming on load] | linear | × (ER + tank taps) |
| `card` | Card (choice) | Choice | Jan Pine … Dec Paulownia (order frozen) | index 0 Jan Pine [DESIGN: safe/crisp reference] | discrete; 800 ms morph of topology vector | See card table in `YoinReverbDSP.h` |

Skew centres are all strictly interior and are verified in the
headless processor suite (`convertFrom0to1(0.5) == centre`).

## Test plan

- `tests/tests.cpp` — standalone JUCE-free engine suite (ASan+UBSan,
  compiled to /tmp with plain g++): §criteria 1–8 above at engine level.
- `tests/processor_tests.cpp` — JUCE headless harness suite (compiled
  to /tmp with the repo's pinned-JUCE partial sources, editor stubbed):
  parameter ranges/defaults/skew centres, endpoints, state round-trip
  and corrupt state, layouts/precisions, rate/block churn (§9).
- Editor and processor translation units compiled warning-clean
  (-Wall -Wextra) against the pinned JUCE 8.0.18-security headers.
- Full CMake VST3 link was attempted in the sandbox and is blocked by
  missing system dependencies (pkg-config, X11/freetype/alsa dev
  packages are absent and cannot be installed here); no `.so` was
  produced in this environment. This is a coverage gap, not a pass:
  the Windows CI/pluginval build remains the link + host-validation
  gate for the editor path.
