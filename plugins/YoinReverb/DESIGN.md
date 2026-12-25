# YoinReverb — design note and parameter record

Written before any `.cpp` (`docs/agent-workflow.md` §5). This file is the
per-plugin parameter record required by `docs/parameter-rules.md` §7 and
the safety case required by `docs/audio-safety.md` §2. All files for this
plugin live in `plugins/YoinReverb/`; the headless suite lives in
`tests/` inside this folder and is built/run with outputs in `/tmp`
(see "Test plan").

> Image-generator note: the reference mock's walnut/washi textures were
> to be generated artwork, but the image generator failed in this
> environment. The editor therefore draws the washi fibres, walnut
> grain, ink washes and twelve card motifs procedurally in `paint()`
> (deterministic, no binary assets), keeping all text exact.

## What it is

A stereo algorithmic reverb, "damp paper receiving ink", in a custom
washi/woodblock skin matching the reference mock 1:1 in layout:
walnut header, three washi panels (I Registration Notch, II Bokashi
FDN, III Absorbency of Paper), the twelve Hanafuda cards strip (V), and
the signal-flow footer. Unique layout lives in
`YoinReverbEditor.cpp/.h` on the shared `BasePluginEditor` CustomPanel
path (`PluginUI` linked, shared preset bar in the header, shared
rotary/linear slider painting via `HardwareLookAndFeel`).

### I. Registration notch — pre-delay & 24-tap early reflections

Dry input enters a stereo pre-delay ring (read position glide-smoothed
with a 20 Hz 1-pole, `docs/DSP_RULES.md` §5). The pre-delayed signal
passes a 15 Hz wet-path DC blocker (dry path untouched), then splits:

- **Early reflections**: a second stereo ring holds the pre-delayed
  signal; 24 fixed uneven taps (2.7–103.7 ms, table in the processor)
  are read with linear interpolation (weights sum to 1 — never boosts),
  each through a per-tap 1-pole low-pass "shadow" whose coefficient
  follows `Edge` and tap distance, panned with constant-power gains
  and a ±0.35 ms ITD offset from tap pan. Tap gains are normalised in
  `prepareToPlay` so each channel's absolute tap gains sum to 1.
- **Late field**: the diffused pre-delayed signal (below).

### II. Bokashi — input diffusers & sixteen-block FDN

- **Input diffusers**: three Schroeder all-passes per channel in
  series (2.9 / 4.7 / 7.9 ms class delays, pow2 rings), coefficient
  `g = 0.8 · Wash` (0 = transparent pure-delay cascade, 0.8 = dense
  smear). `|g| < 1` always; output state clamped to ±2.
- **FDN**: 16 delay lines whose lengths at the 44.1 kHz voicing
  reference (audit bar B3) are the distinct primes
  1103, 1229, 1373, 1531, 1709, 1913, 2137, 2389, 2671, 2971, 3331,
  3719, 4159, 4649, 5189, 5791 samples (25.0–131.3 ms), scaled by
  sample rate and the `Size` parameter. Read positions are modulated
  per line (below) and read with Catmull-Rom cubic interpolation
  clamped to the min/max of its four neighbours, so a read can never
  exceed the stored samples (§5 non-boosting even for cubic).
- **Hadamard matrix**: Sylvester ±1 construction, normalised by 1/4
  (orthogonal, energy-preserving). Input is injected through two
  matrix columns (L/R patterns); wet taps are two fixed dense sign
  rows over all 16 lines of the clipped feedback vector (round-3
  correction: tapping that vector with Hadamard rows again collapses
  each tap to a single line because H·H = 16I; the sign rows used are
  mutually orthogonal and every line contributes to both taps, bound
  unchanged at 0.75·0.25·16·0.5 = 1.5).
- **Decay gains**: per line
  `g[i] = 10^(-3 · len[i] / (T60 · sr))`, len in samples at the
  current size, T60 the effective decay. The 16 gains are smoothed
  directly (`SmoothedValue<double>` ramp, targets recomputed per
  block) so the applied gains are partition-invariant.

### III. Absorbency of paper — in-loop 3-band damping

Inside every FDN loop, after the mandatory DC blocker, a parallel
3-band network: `low = LP120(x)`, `mid = LP1000(x) − LP120(x)`,
`high = x − LP1000(x)`, recombined with band gains
`10^(dB/20)` from the three Damping parameters (dB ≤ 0, gains ≤ 1;
at 0/0/0 dB the network is algebraically the identity). Because the
filters sit in the loop, attenuation compounds per trip and the tail
darkens as it decays. Band states are clamped to ±2 (§4 ceiling).

### IV. Tremor of the hand — modulation & mineral pigment

- Each FDN line has its own LFO phase (golden-ratio initial offsets,
  per-line rate factors 0.73–1.61 × `Mod Rate`), a slow two-sine
  "willow drift" waveform normalised to ≤ 1. Offset excursion is
  `depthFraction · len[i]` with
  `depthFraction = (ModDepthEff/100) · 0.030` [DESIGN: ±3 % of line
  length at 100 %; doubled in round 3 after measurement showed the
  ±1.5 % excursion was inaudible at default depth]. Phases are
  `double`, advanced once per sample.
- **Mineral Pigment** (in-loop, per line, before the Hadamard matrix
  as described): with `p = pigment`, `drive = 1 + 7p` (round 2;
  was `1 + 3p`),
  `shaped = tanh(drive·(x + 0.35·p·x²))/drive` blended
  `(1−p)·x + p·shaped`,
  then magnitude-limited to `|x|`. The `x²` term inside the tanh is
  the even-order (asymmetric) component; the magnitude limit makes
  `|out| ≤ |x|` hold by construction, and at `p = 0` the output is
  exactly `x` by branch. Zero input gives exactly zero.

### V. The twelve cards — macro-topology morphing

A `Choice` parameter (order frozen, see record). Each card scales/
offsets the effective decay, size, wash, high damping, early level
and modulation depth; effective values are clamped to the documented
internal domains. Card changes are discrete, applied at the block
boundary into 500 ms macro smoothers (`SmoothedValue<double>`), so
morphs never step. Card table (decay ×, size ×, wash +%, dampHigh
+dB, dampMid/dampLow +dB (0 except Jun −0.5/−0.5, Aug −0.5/0,
Nov −1.0/−0.5), early +dB, modDepth ×):

| Card | Month motif | decay | size | wash | dampH | early | mod |
|---|---|---|---|---|---|---|---|
| Jan Matsu | Pine & Crane | 0.55 | 0.70 | −20 | +3.0 | +3 | 0.6 |
| Feb Ume | Plum Blossom | 0.70 | 0.80 | −10 | +1.5 | +2 | 0.8 |
| Mar Sakura | Cherry Blossom | 0.90 | 0.95 | 0 | +0.5 | 0 | 1.0 |
| Apr Fuji | Wisteria | 1.00 | 1.00 | +10 | −0.5 | 0 | 1.3 |
| May Ayame | Iris | 0.95 | 0.90 | +5 | 0 | −1 | 1.1 |
| Jun Botan | Peony | 1.15 | 1.05 | +15 | −1.0 | −2 | 1.4 |
| Jul Hagi | Bush Clover | 1.10 | 1.00 | +10 | −0.5 | −1 | 1.2 |
| Aug Susuki | Pampas Grass | 1.60 | 1.35 | +20 | −2.0 | −3 | 1.2 |
| Sep Kiku | Chrysanthemum | 1.00 | 1.10 | +5 | +1.0 | 0 | 0.9 |
| Oct Momiji | Maple | 0.85 | 0.90 | −5 | +0.5 | +2 | 1.0 |
| Nov Yanagi | Willow in Rain | 1.25 | 1.15 | +25 | −3.0 | −2 | 2.0 |
| Dec Kiri | Paulownia | 1.30 | 1.20 | +15 | −1.5 | −1 | 1.5 |

Default card: **Nov Yanagi** (index 10) [DESIGN: the reference preset
"Willow in Rain"; deep diffusion, dark tail, strong drift].

## Signal flow & canonical loop order (per sample)

1. Sanitise input (range check `−100…100`, else 0 — never
   `std::isnan` under `/fp:fast`), write to pre-delay ring after
   reading it (20 Hz glide). Dry tap is the sanitised input.
2. Wet-path DC blocker (15 Hz) on the pre-delayed signal.
3. Split: early-tap ring (write now), input diffusers (3 all-passes).
4. Read all 16 FDN lines (cubic, neighbour-clamped) **before** any
   write this sample.
5. Per line: DC blocker (15 Hz) → 3-band damping → states clamped
   ±2 → Mineral Pigment → multiply by decay gain `g[i]`.
6. Hadamard matrix (×1/4, orthogonal) → **soft-clip the feedback
   product vector**, `0.5·tanh(z/0.5)` (ceiling 0.5 = −6.02 dBFS,
   `docs/DSP_RULES.md` §2) → sum input injection → clamp write to
   [−2, 2] → write all 16 lines.

   Adaptation note: §1's single-loop order maps onto the FDN as
   steps 5–6; the product being bounded is the whole feedback vector
   (decay gain already applied), clipped immediately before the sum
   and write-back, never amplified after clipping.
7. Wet = early sum (FIR, `Early Level` gain) + `0.75 ·` dense-sign-row tap
   taps of the clipped feedback vector. Output =
   `(1−Mix)·dry + Mix·wet`, both ends exact by branch (Mix 0 % is
   bit-exact dry for |dry| ≤ 2; Mix 100 % kills the dry term
   exactly), then the mandatory final per-sample hard clamp
   [−2.0, 2.0] (`AGENTS.md` §7). No tanh/gain cut on the master bus.

## Safety case (`docs/audio-safety.md` §2)

**Gain/energy map — every path with gain > 1 or a shaper:**
early-path gain (`Early Level` effective −70…+12 dB after card
offset, applied to an FIR tap sum whose per-channel absolute gains
sum to 1; FIR ⇒ cannot sustain past input + 104 ms), injection gain
2.0 into the tank, wet-tap scale 0.75 (hard bound |wet_L| ≤
0.75·|Σ (±¼·fb_j)| ≤ 0.75·16·¼·0.5 = 1.5, since every
|fb_j| ≤ 0.5 by the tanh ceiling), the mineral shaper (≤ |x|
by construction, above) and the mandatory feedback clipper
(≤ 0.5, derivative ≤ 1). No other gain exceeds unity; there is no
hidden makeup, AGC or master limiter.

**Loop-energy argument.** With no input, every stage is exactly
zero at zero (all-pass ring, blockers, shaper, clipper all pass 0),
so silence is a fixed point (tested bit-exact). For nonzero signals
the circulating vector passes, per trip: damping (band gains ≤ 1,
states/output clamped ±2), mineral (|out| ≤ |in| per element ⇒
Euclidean norm non-increasing), decay gains
`g[i] ≤ 10^(−3·len_min/(T60_max·sr))`: `len_min` ≥ 1103 samples
scaled to the current rate × sizeEff ≥ 0.10 ⇒ len/(T60·sr) ≥
(1103/44100·0.10)/12 ≈ 2.08e−4 ⇒ `g[i] ≤ 0.9986 < 1` at every rate,
size, decay and card (T60 clamped ≤ 12 s), Hadamard (orthogonal ⇒
norm-preserving), feedback clipper (|out| ≤ |in| and ≤ 0.5). The
parallel damping split can transiently decorrelate components, but
its states and output are hard-clamped to ±2 and the downstream
decay+clipper ceiling bounds tank feedback elementwise to 0.5;
writes are clamped to ±2, reads cannot exceed stored samples
(linear weights sum to 1; cubic neighbour-clamped). Hence no
setting, automation path or sample rate (44.1–192 kHz tested,
8 kHz fuzz) yields net loop energy ≥ 1, and absolute levels are
bounded independently of the argument by the write clamp, the
clipper ceiling, the wet-tap bound (≤ 1.5) and the final [−2, 2]
guard. Unintentional self-oscillation is impossible by the
zero-input fixed point plus sub-unity decay.

**Assumptions.** Hostile finite inputs are sanitised per sample
(±100 range check, else 0) and every write/tap/final stage is
magnitude-clamped, so a ±1e6 or NaN/Inf sample (as float) degrades
to silence/clamped values, never a blast. Supported layouts mono/
stereo (mono duplicated internally, wet averaged back). Float and
double `processBlock` share the float engine. Downstream listening
SPL depends on monitor/PA gain and transducers, which this plugin
cannot control and does not claim to bound; the digital bounds
above are what is guaranteed.

**Worst cases measured** (thresholds fixed here, before runs):
defaults; all-min / all-max endpoints; decay 12 s × Aug card ×
size 120 % × wash 100 % × damping 0 dB × pigment 100 % noise;
1 ms-class short lines via size 20 % × Jan card; DC step 0.5 at
Mix 100 % (settled |mean| ≤ 0.05 required); silence after impulse
with decay 0.5 s / Mar card (peak in the last 0.5 s of a 4 s render
< 1e−3 required); hostile NaN/Inf/±1e6 input then recovery sine
(RMS > 0.05 required); automation fuzz at 8/44.1/96/192 kHz;
corrupt/truncated state (ignored); rate/layout switching on one
instance; zero-length and oversized blocks. Peak ≤ 2.0 in every
render. No threshold may be loosened to pass (`DSP_RULES.md` §6);
if a measurement fails, the DSP is fixed or the design escalates.

**Transitions.** All continuous parameters are smoothed per sample
(§2.2 of parameter-rules): base parameters 20 ms
`SmoothedValue<double>`, card macros 500 ms, pre-delay glide 20 Hz
1-pole. Discrete card changes enter only through the macro
smoothers. `prepareToPlay` re-initialises every smoother from the
current parameter values and zeroes all rings/states, so
re-prepare is bit-identical to a fresh instance (tested).

## State

| State | Where | Guard |
|---|---|---|
| FDN rings ×16, early ring ×2, pre-delay ring ×2, all-pass rings ×6 | `std::vector<float>` pow2 capacity, allocated in `prepareToPlay` for the actual rate | zero-filled at prepare; writes clamped ±2 |
| DC blockers (wet ×2, FDN ×16), damping LP ×32, early tap LP ×48, all-pass is stateless given rings | per-channel/line `double` | writes clamped ±2.0 (`DSP_RULES.md` §4) |
| LFO phases ×16 | `double` in [0, 1) | wrapped per sample; range-checked to 0 on corruption |
| Smoothers | `SmoothedValue<double>` ×~25 | 20 ms base / 500 ms macros, init from params in prepare |
| Decay gains ×16 | `SmoothedValue<double>` targets per block | targets from clamped effective decay/size |

## Real-time safety argument

No allocation/lock/I/O/throw in `processBlock`: all buffers are
allocated and zeroed in `prepareToPlay`; the per-sample loop is
fixed arithmetic (16 cubic reads ≈ 64 ring reads, Hadamard 16×16
sign sums, ≤ 2 tanh per line) with no heap-touching calls.
Parameters are read once per block (`AudioParameterFloat::get()` =
atomic load) and pushed into smoothers once per block; each
smoother advances once per sample, shared across channels.
`ScopedNoDenormals` and the bus-enabled check open every block.
UI telemetry is one relaxed atomic peak store per block. Zero-
length blocks advance nothing. Partition invariance (B1) holds
because every smoothed trajectory is advanced per sample and, in
the test, params are settled before capture (the same pattern as
OssuaryDelay); LFO/glide state updates are per-sample state
functions, independent of block partitioning.

Internal constants: DC blockers 15 Hz (§3 range 10–20 Hz); pre-
delay glide 20 Hz (§5 range 15–30 Hz); feedback clipper ceiling
0.5 (−6.02 dBFS, §2 range); filter-state ceiling ±2.0 (§4);
sanitise band ±100 (§7 pattern); wet tap scale 0.75, injection
2.0 [DESIGN gain staging, measured in the suite: injection
2.0/tap 0.75 chosen after the first impulse render put the
0.1–0.35 s tail peak at 0.003 — a level bug in the gain
staging, fixed in the DSP; the 0.01 audibility threshold and
all safety thresholds were left unchanged]; FDN modulation
excursion 1.5 % of line length at 100 % depth [DESIGN];
all-pass delays 2.9/4.7/7.9 ms [DESIGN, musical diffusion times,
scaled by rate in prepare]; meter scale: full bar at +6 dBFS
(peak 2.0) [DESIGN, display only].

## Parameter record (`docs/parameter-rules.md` §7)

IDs are `ParameterID` string + version hint 1, frozen once shipped
(§2.3). XML root tag: `yoinreverb`. Every Float carries
`withLabel`, `withStringFromValueFunction` and
`withValueFromStringFunction` (§2.5). Skew centres are strictly
interior and asserted against the real `NormalisableRange` objects
in the suite; curves below were computed from the pinned JUCE
power-law (§3.1) — a skew is **not** a log taper.

| ID | Name / unit | Type | Range + step | Default (basis) | Mapping (reason) | DSP meaning / neutral | Smoothing |
|---|---|---|---|---|---|---|---|
| `predelay` | Pre-Delay / `ms` | Float | 0–100 ms, 0.1 | 32 ms [DESIGN: reference mock] | Power skew centre 30 ms: 0/¼/½/¾/1 → 0 / 9.0 / 30 / 60.7 / 100 ms. Fine control at short, transient-clearing times [DESIGN] | Wet-path delay before early+late engines; dry untouched. 0 ⇒ read at ~4-sample minimum guard | 20 Hz glide 1-pole + per-block target |
| `early` | Early Level / `dB` | Float | −60…+6 dB, 0.1 | −6.0 dB [DESIGN: reference mock] | Linear in dB (§4 Gain row) | Gain on normalised 24-tap FIR sum. Floor −60 dB is a true off (round-3 correction: the −24 dB floor stayed audible, illogical for a level trim). Effective after card offset clamped [−70, +12] dB | dB smoothed 20 ms; card offset smoothed 500 ms; converted to gain per sample |
| `edge` | Edge / `%` | Float | 0–100 %, 0.1 | 40 % [DESIGN: mock slider ≈40 %] | Linear % | Early-tap LP softness: 0 % ⇒ coefficients 1 (exact identity per tap), 100 % ⇒ darkest shadow. Higher = softer (mock "SOFT" end) | Coefficient smoothed 20 ms |
| `wash` | Wash / `%` | Float | 0–100 %, 0.1 | 64 % [DESIGN: reference mock] | Linear % → all-pass coeff 0…0.8 [DESIGN] | Input diffuser density. Effective after card offset clamped [0, 100] % | % smoothed 20 ms; card offset 500 ms; combined per sample |
| `decay` | Decay / `s` | Float | 0.5–12 s, 0.1 | 3.8 s [DESIGN: reference mock] | Power skew centre 3.0 s: 0/¼/½/¾/1 → 0.5 / 1.04 / 3.0 / 6.60 / 12 s. Resolution in musical tail range [DESIGN] | T60 for per-line gains `10^(−3·len/(T60·sr))`. Effective ×card clamped [0.5, 12] s | Gains smoothed directly, 20 ms, with targets following the 500 ms card-decay smoother |
| `size` | Size / `%` | Float | 20–120 %, 0.1 | 55 % [DESIGN: reference mock "MEDIUM HALL"] | Linear % (uniform travel) | Scales all FDN lengths (55 % = washi medium hall voicing). Effective ×card clamped [10, 150] % | `SmoothedValue<double>` 20 ms |
| `damphigh` | Damping High / `dB` (@ 8 kHz in editor) | Float | −12…0 dB, 0.1 | −3.2 dB [DESIGN: reference mock] | Linear in dB | High-band (>1 kHz) in-loop gain. Effective +card clamped [−18, 0] dB | dB smoothed 20 ms; card offset 500 ms; converted per sample |
| `dampmid` | Damping Mid / `dB` (@ 1 kHz) | Float | −12…0 dB, 0.1 | −1.0 dB [DESIGN: reference mock] | Linear in dB | Mid-band (120 Hz–1 kHz) in-loop gain, card offset clamped [−18, 0] dB | dB 20 ms; card offset 500 ms; converted per sample |
| `damplow` | Damping Low / `dB` (@ 120 Hz) | Float | −12…0 dB, 0.1 | −0.5 dB [DESIGN: reference mock] | Linear in dB | Low-band (<120 Hz) in-loop gain, card offset clamped [−18, 0] dB | dB 20 ms; card offset 500 ms; converted per sample |
| `pigment` | Mineral Pigment / `%` | Float | 0–100 %, 0.1 | 28 % [DESIGN: reference mock] | Linear % → blend/drive `1+3p` [DESIGN] | In-loop soft-clip blend (above). 0 % exactly linear by branch | `SmoothedValue<double>` 20 ms |
| `moddepth` | Mod Depth / `%` | Float | 0–100 %, 0.1 | 22 % [DESIGN: reference mock] | Linear % of destination (line length) | LFO excursion = depthEff/100 × 1.5 % of each line. 0 % ⇒ offset exactly 0 by branch. Effective ×card clamped [0, 150] % | `SmoothedValue<double>` 20 ms |
| `modrate` | Mod Rate / `Hz` | Float | 0.05–4 Hz, 0.01 | 0.42 Hz [DESIGN: reference mock] | Power skew centre 0.5 Hz: 0/¼/½/¾/1 → 0.05 / 0.101 / 0.5 / 1.65 / 4 Hz. Slow drift travel [DESIGN] | Base rate of the 16 asynchronous line LFOs | `SmoothedValue<double>` 20 ms, advanced once/sample |
| `mix` | Mix / `%` | Float | 0–100 %, 0.1 | 62 % [DESIGN: reference mock; reverb is parallel by design, hence not the §6 100 % insert default — recorded exception] | Linear crossfade | `(1−Mix)·dry + Mix·wet`; both ends exact by branch | `SmoothedValue<double>` 20 ms |
| `card` | Card / choice text | Choice | Jan Matsu, Feb Ume, Mar Sakura, Apr Fuji, May Ayame, Jun Botan, Jul Hagi, Aug Susuki, Sep Kiku, Oct Momiji, Nov Yanagi, Dec Kiri (12, order frozen) | Nov Yanagi (index 10) [DESIGN, above] | Stepped; macro table above | Macro-topology morph via 500 ms smoothers; clamps above | Discrete at block boundary into macro smoothers |

State impact: none beyond the new frozen IDs and XML root tag.

## Editor

`YoinReverbEditor : BasePluginEditor` (CustomPanel). Rotary
controls use the shared `placeControl` (right-click host context
menu, double-click reset, 30 Hz param sync all inherited).
Horizontal sliders (Edge, three Damping rows, Mix) are thin custom
`juce::Slider` subclasses in the editor TU that mirror the shared
control contract exactly — normalised 0–1 range, drag gestures,
double-click return to default, param-listener dirty flag synced
from the editor's 30 Hz timer, and popup-menu modifier routed to
`showContextMenuForParameter` **before** any drag handling — then
painted by the shared `HardwareLookAndFeel` linear-slider drawing.
The twelve cards are custom components: tap sets the `card`
parameter with a proper gesture, Shift+drag scrubs through cards
for fine morphing (mock footer), right-click opens the same host
context menu for the card parameter. All painting (washi panels,
walnut header, waveform strips, FDN honeycomb diagram, card
motifs, footer signal flow) is message-thread `paint()` behind
the controls; CJK glyphs from the mock are omitted because the
embedded Satoshi faces have no CJK coverage (would render as
tofu) — the romaji wordmark and blossom branch carry the header.
Peak telemetry is one relaxed atomic store per block read by
`refreshMeters()`.

## Test plan (headless, ASan+UBSan)

Suite: `tests/headless_tests.cpp` (this folder). Built with the
shared harness machinery but all build outputs under `/tmp`
(replicating `tools/headless-test/build.sh` steps manually — same
sources `juce_core`, `juce_events`, `juce_audio_basics`,
`tools/headless-test/juce_ap_headless_partial.cpp`,
`juce_ap_editor_partial.cpp`, `PluginProcessor.cpp`, suite;
probe-link then auto-stub GUI symbols; no repo files outside
`plugins/YoinReverb/` are written). This sandbox (2 cores/4 GiB)
cannot run build.sh's 8-way parallel build, so the replica
compiles sequentially with JUCE at `-O0 -g0` and the
processor/suite at `-O1 -g0` (sanitizers identical):

```bash
timeout 900s bash /tmp/yoin-build2.sh   # scratch replica of build.sh, outputs in /tmp/yoin-harness
timeout 600s /tmp/yoin-harness/harness 1
```

Result recorded 2026-12-25: PASS, 304 checks, 0 failures
(worst-case peaks 0.95 @44.1 kHz / 0.88 @96/192 kHz, default
settings peak 0.50, settled wet DC mean 0.00000, decay-gate tail
2.5e-28, 0 allocations in `processBlock`). Editor and processor
translation units also compile warning-clean against the real
(non-stub) JUCE headers. The CMake GUI build was configured in
`/tmp` and stops at JUCE's own `juceaide` needing `X11/Xlib.h`
(absent in this sandbox, no root to install dev packages) —
a system-dependency gap, not a plugin error; Windows CI owns
the full build + pluginval.

Coverage: parameter record (endpoints, exact defaults, skew
centres and curve values, choice order/default, string
round-trips); impulse response (early tap timing, FDN onset,
tail decay, silence-after-excitation gate); Mix 0 % bit-exact
dry; silence-in bit-exact zero at max textures; DC behaviour at
Mix 100 % (settled mean ≤ 0.05); every parameter audibly changes
a render (no dead knobs); card morph difference; worst-case
boundedness at 44.1/96/192 kHz; hostile NaN/Inf/±1e6 input and
recovery; block-size partition invariance (B1) and zero-length/
oversized blocks (B4); 8–192 kHz fuzz (B2); float + double paths;
mono; prepare/reset-equals-fresh; state round-trip incl. card;
corrupt state ignored; allocation trap in `processBlock`;
sample-rate/layout switching on one instance.

Honest gaps: the harness stubs the GUI — editor drawing, card
hit-testing and the VST3 wrapper are **not** covered headless
(pluginval/CI on Windows owns those). The CMake GUI build needs
X11/ALSA dev libraries that this sandbox lacks; if unavailable it
is reported, not silently skipped.

## Round 2 revisions (visual fidelity + knob strength)

- **Font:** subset of Noto Serif JP SemiBold (`assets/YoinMinchoSubset.ttf`,
  96 KB, OFL — see `assets/OFL-NotoSerifJP.txt`) embedded via `YoinAssets`
  binary data. Covers ASCII, `• — › → × ·`, and the kanji 余韻花札 the
  Satoshi faces lack (previously tofu). `inkFont()` uses it when loaded.
- **Knob discs:** flat grey circles replaced with concentric, jittered
  ink-wash washes behind the shared rotary knobs.
- **Text geometry:** custom sliders no longer show JUCE value text boxes;
  Panel II/III label rects respaced so value+unit captions cannot collide.
- **Cards:** motifs redrawn as richer vector recreations of the traditional
  hanafuda artwork (crane, warbler, swallow, deer, moon, boar, paulownia
  bells…), following the supplied reference sheet colours; the scan itself
  is not embedded.
- **Waveform:** Panel I strip now plots the real processed output from a
  lock-free 2048-sample ring buffer in the processor (`copyWaveform()`),
  refreshed at 30 Hz — JUCE has no built-in signal waveform view, so this
  is the standard ring-buffer + timer-repaint pattern.
- **Wash strengthened:** 4 diffuser stages (2.9/4.7/7.9/12.5 ms), coefficient
  `0.9·smoothstep(wash+card)` (was linear 0.8 over 3 stages). Test
  relative-difference 1.30 → 1.46.
- **Mineral Pigment strengthened:** drive `1+7p` (was `1+3p`), asymmetry
  `0.35·p·x²` (was 0.25). Still magnitude-limited by the in-loop
  `0.5·tanh(z/0.5)` feedback clipper, so the §7 bound is unchanged.
  Test relative-difference 0.45 → 0.66.
- **Verification (round 2):** headless suite PASS 304/304 (also with
  `fuzz rounds=2`); worst-case peaks 0.7687 @44.1k / 0.8133 @96k /
  0.8145 @192k; decay-gate last-0.5s peak 4.3e-28; settled DC −0.00000.
  Editor + processor compile clean against real JUCE 8.0.18-security
  headers. Full CMake GUI build still requires X11 dev headers absent
  from the sandbox (`juceaide` fails on `X11/Xlib.h`) — not a plugin error.

## Round 3 revisions (post-review audit: stereo collapse, inert-seeming controls, fake field)

Found by measurement probe (stereo/damping/modulation/ER renders) after
the reviewer reported a left-collapsed image, inaudible damping and
modulation, illogical ER floor, and a decorative >16-hexagon field:

- **Wet-tap collapse (root DSP bug):** taps applied Hadamard rows to the
  already-Hadamard-mixed feedback vector; H·H = 16I collapsed each tap
  to one line (lines 0/1 only audible, mono sources 1.7× louder on L,
  thin metallic tail masking damping/modulation). Fixed with two dense
  orthogonal sign rows over all 16 lines (bound unchanged, 1.5).
  Mono-in balance now 0.87 L/R; stereo correlation ≈ 0.00.
- **Modulation:** excursion factor 0.015 → 0.030. Default-depth (22 %,
  0.42 Hz) render difference vs depth 0: 0.32 → 0.46–0.58.
- **Early Level:** range −24…+6 → −60…+6 dB (default −6 unchanged), so
  the floor is a true off (pre-FDN window RMS at −60 dB is 0.2 % of the
  −6 dB value). Pre-release correction recorded above.
- **Damping verified by DFT band measurement at defaults** (card-neutral,
  decay 6 s, tail window): Damphigh −3.2 dB cuts 8 kHz by ratio 0.09,
  Dampmid −1.0 dB cuts 1 kHz by 0.28, Damplow −0.5 dB cuts 60 Hz by
  0.48 (at the 120 Hz crossover itself the cut is diluted by the mid
  band sharing the crossover frequency, ratio 0.81 — standard parallel
  3-band behaviour). With the dense taps the cuts are audible against
  the full tail instead of two lines.
- **Editor field is now real:** exactly 16 hexagons (4×4 topology grid,
  row/column cross-feed links), one per line, fill/size from the line's
  measured RMS and centre offset from its measured modulation deviation,
  published per block by the processor (`getLineLevel`, `getLineModDev`).
  Panel I waveform splits L/R into separate half-strips. Fonts raised
  throughout (minimum caption 12 px).
- **Regression tests added** (`testStereoDampingModErLogic`): mono-in
  balance within ±3 dB, stereo decorrelation |corr| < 0.35, damping at
  defaults cuts each band (DFT ratios above), modulation at defaults
  rel-diff > 0.20, ER floor effectively off. Suite: PASS 325/325
  (also fuzz ×2); worst peaks 0.83 @44.1k / 0.80 @96k / 0.83 @192k;
  decay gate 4.2e-28; settled DC 0.00000.
