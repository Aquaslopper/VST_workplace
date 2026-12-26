# YoinReverb — design note (design gate, written before any DSP code)

New plugin, one PR. This note is the §5 design gate record
(`docs/agent-workflow.md`), the §7 parameter record
(`docs/parameter-rules.md`), and the audio-safety case
(`docs/audio-safety.md` §2). It may tighten the repo rules, never weaken them.

## 1. Fixed inputs (not decisions)

- **Background art**: the supplied 1000×667 background image, used byte-for-byte
  as the editor background (`assets/background.png`). Measured paper panels:
  three verticals x 92–356 / 368–632 / 644–908, y 87–495; wide panel
  x 81–919, y 505–615; thin strip x 7–992, y 628–658; wood-bar label
  x 16–121, y 7–43. Editor is fixed at 1000×667 so the art maps 1:1.
- **Layout template**: the supplied layout image. Three columns =
  I Registration Notch (Pre-Delay, Early Level, Edge→Soft slider),
  II Bokashi in Code (Wash, Decay, Size knobs + FDN×16 diagram),
  III Absorbency of Paper (Damping High/Mid/Low sliders, Harmonics knob,
  Modulation Depth/Rate, Dry knob / MIX / Wet knob), bottom strip =
  Twelve Cards title + card row. Control positions in the editor follow
  this template proportionally (top banner, knob/label placement, slider rows).
- **Twelve cards**: exact crops of the supplied 2268×279 strip. Detected
  frame (dark border runs): card *i* outer frame x = 25+186*i … 196+186*i
  (172 px), y = 9…272 (264 px). Crops are lossless, unaltered pixels; no card
  art is invented or redrawn. Left-to-right identity (traditional order,
  matching the image): 01 Matsu, 02 Ume, 03 Sakura, 04 Fuji, 05 Ayame,
  06 Botan, 07 Hagi, 08 Susuki, 09 Kiku, 10 Momiji, 11 Yanagi, 12 Kiri.
- **FDN×16 diagram**: exact crop of the supplied layout image,
  (455,249)–(577,407), 123×159, placed inside column II.
- **Canvas**: fixed 1000×667 editor (§1 above). No resizing, so control
  placement cannot drift from the template at other window sizes.

## 2. Topology (per sample, stereo in/out, mono also supported)

```
in ─ sanitise/clamp ─┬─ dryGain ────────────────────────────────┐
                     └─ preDelay ring (0–200 ms, wet path only)
                          ├─ early taps (24) ─ Edge one-pole LP ─┐
                          └─ stereo Schroeder allpass chains (4+4)
                               blend by Wash ─ sum/diff ─► injection ┐
                                                                      ▼
   reads (16 prime lines, cubic, modulated) ─► DC block 15 Hz ─► Low HP ─►
   Mid peaking cut ─► High LP ─► output taps (wet)     product = damped × g_i
        ─► soft-clip (ceiling 0.5, Harmonics drive, gain-normalised)
        ─► Hadamard/4 scattering ─► + injection ─► sanitise ─► write ring
out = clamp[−2,2]( dryGain·in + wetGain·(early + fdnOut) )     §7 final guard
```

- **Pre-delay** delays only the wet path; dry is sample-aligned (latency 0),
  so the transient keeps its edge (design brief §I).
- **Early reflections**: 24 taps (12 L/R pairs) in an 80 ms-class ring,
  times scaled by Size and the card's early scale, per-tap amplitude decay
  with time, alternating signs, R taps offset (ITD) from L. The Edge control
  is one shared one-pole LP after the tap sum (geometric cutoff map, §4).
- **Diffusers**: nested Schroeder allpasses, prime delays at 44.1 kHz
  L {149,223,379,563}, R {167,241,401,557} samples, fixed g = 0.72 at all
  rates (delays scale with sr/44100). Wash is a convex blend
  `(1−w)·dry + w·chain` (weights sum to 1: never boosts).
- **FDN**: 16 lines, prime lengths at 44.1 kHz (verified prime, pairwise
  coprime): {1259,1373,1493,1613,1733,1861,1973,2099,2213,2333,2459,2579,
  2693,2819,2939,3061} samples (28.6–69.4 ms). Effective length =
  base × (sr/44100) × Size × cardRatio_i × (1+mod_i), read with 4-point
  Lagrange cubic, result clamped to the min/max of its four taps
  (non-boosting, `DSP_RULES` §5). Size/card changes glide the read
  position (per-sample one-pole, no clicks, no length jumps).
- **Scattering**: Sylvester Hadamard H16 scaled by 1/4 — orthogonal,
  norm-preserving, signs ±1 (card sign flips are diagonal ±1 similarities,
  still orthogonal).
- **Injection**: diffused sum s=(L+R)/2 with ±1/4 vector (norm 1), plus
  stereo difference at half weight with an orthogonal sign vector.
- **Modulation**: per-line asynchronous wandering LFOs (two detuned sines
  per line, fixed irrational-ish ratio table [DESIGN]), depth =
  ±1.2 % of line length × Mod Depth × card multiplier (≤ ±2.4 %). Phase state is `double`, advanced once per sample
  (B1: survives block boundaries). Depth 0 = exactly static lengths.

Loop order follows `DSP_RULES` §1 adapted to the FDN: read → DC block →
band damping → soft-clip(`damped × g_i`) → Hadamard mix + input → write.
The soft-clip bounds the **product**, ceiling 0.5 (−6 dBFS class, §2 rule).

## 3. Safety case (audio-safety §2)

### 3.1 Gain/energy map — every path with gain, no hidden makeup

| Stage | Gain bound | Note |
|---|---|---|
| Input sanitiser | clamp to [−2,2]; non-finite/huge → clamp or 0 | hostile input cannot enter |
| Dry | 0…1 (100 % = exactly 1) | no makeup |
| Pre-delay read | ≤ max tap (clamped cubic) | non-boosting |
| Early sum | Σ\|amp\| normalised to 0.85, × EarlyLevel ≤ 1 | peak ≤ 0.85·\|in\| |
| Edge LP | one-pole LP, \|H\| ≤ 1 | |
| Diffuser blend | convex (weights sum 1); allpass \|H\| = 1 | |
| FDN injection | vector norms ≤ 1 (sum) / 0.5 (diff) | |
| In-loop DC block / Low HP | one-pole HP, \|H\| ≤ 1 | 15 Hz always present |
| In-loop Mid cut | RBJ peaking, gain 0…−12 dB at 400 Hz, Q 0.9 | \|H\| ≤ 1 (cut only) |
| In-loop High LP | one-pole LP, \|H\| ≤ 1 | |
| Decay gain g_i | 10^(−3·d_i/RT60) ∈ (0, 0.9914] | see §3.2 |
| Loop soft-clip | 0.5·tanh(drive·p/0.5)/drive, \|out\| < \|p\|, slope(0)=1 | gain-normalised saturator |
| Hadamard | orthogonal, norm 1 | |
| Ring write | sanitised clamp [−2,2] | |
| FDN output taps | ±1/4 vector, norm 1 (uncorrelated reads) | worst-case coherent peak bounded by ring clamp + final clamp |
| Wet / final | Wet ≤ 1; final hard clamp [−2,2] | §7 guard, **no** master tanh/limiter |

No gain above unity exists anywhere except paths whose documented bound is
≤ 1. There is no hidden makeup, AGC, or master limiter.

### 3.2 Loop-energy argument

Small-signal loop operator per frequency = Hadamard (norm 1) ∘ diag(g_i·W_i(f))
∘ soft-clip (slope ≤ 1 everywhere for the gain-normalised tanh) ∘ sign flips
(norm 1). Hence spectral loop gain ≤ max_i g_i · max_f |W_i(f)|.
W is a cascade of sections each with |H| ≤ 1 (one-pole HP/LP; peaking **cut**
only — verified ≤ 1 over frequency in the test plan by construction of the
RBJ cut formulas), so max|W| ≤ 1 + ε with ε from coefficient rounding only.
g_i is maximal for the shortest line at Size 50 %, card ratio 0.88, RT60 = 10 s:
d = 12.6 ms ⇒ g = 10^(−3·0.0126/10) = **0.9914 < 1**. Every other setting is
lower. Therefore effective loop gain < 1 at every frequency, setting, and
sample rate: no self-oscillation, no sustained narrowband plateau; the loop
soft-clip additionally bounds stored magnitude for large signals regardless
of small-signal analysis. Filter/ring states are range-sanitised to [−2,2]
on every write with the `!(v ≥ −c && v ≤ c)` form (safe under `/fp:fast`,
§7 — no `isnan` reliance). All buffers zero-initialised in `prepareToPlay`.

### 3.3 Assumptions and downstream clause

Supported: 44.1–192 kHz, mono/stereo equal in/out, any block size including
0 and oversized, float and double `processBlock`. The plugin guarantees the
digital bounds in §3.1; it cannot control downstream monitor/PA gain or
transducers (audio-safety §0). Hostile/corrupt state and automation are
clamped at load and per block.

### 3.4 Worst cases (all measured in the headless suite, §5)

Defaults; all-min / all-max; max Decay+Size+Wash+Harmonics+Wet; each card at
extremes; damping all-0 and all-100; excitations: impulse, sines
30 Hz–15 kHz, noise burst, DC step, ±1.9 FS and ±10 hostile inputs, silence
after excitation; automation fuzz; corrupt state; zero/oversized blocks;
mono/stereo; float/double; 44.1/48/96/192 kHz; re-prepare = fresh.

Pass criteria fixed **before** running: peak ≤ 2.0 always; post-excitation
tail decays to RMS < −60 dBFS in the final window of a 14 s max-RT render and
no windowed RMS rise > 3 dB after the first 50 ms of silence; tail DC mean
< 1e−3; no NaN/Inf; Dry=100/Wet=0 bit-exact dry; partition invariance
(32…4096 vs 512) < 1e−5 abs; re-prepare renders bit-exact vs fresh.

### 3.5 Residual risks / not proven by headless tests

GUI/editor behaviour and real-host (DAW) interaction are stubbed headless;
pluginval strictness 10 in CI owns VST3 validation. Allocation-freedom of
`processBlock` is trapped directly in the suite (counting `operator new`
armed around the callback after a warm-up block) **and** by construction.
Listening character needs a DAW check.

## 4. Parameter record (§7 — one definition per value, basis tags)

IDs are v1 (`ParameterID(id,1)`), frozen. XML root tag `yoinreverb`.
Attributes (string/value-from-string + label) are built once per unit
family in the processor (template-plugin pattern); the editor never
duplicates a range/default/curve — it reads parameters and their text.

| ID | Name (unit) | Type, range, step | Default (basis) | Mapping (basis/reason) | DSP meaning / neutral | Smoothing |
|---|---|---|---|---|---|---|
| predelay | Pre-Delay (ms) | Float 0–200 ms, 0.1 | 12 ms [DESIGN: typical musical pre-delay] | skew centre 40 ms [DESIGN: fine resolution 0–40 ms]; power skew, not log (§3.1) | wet-path delay; 0 ms = current sample (write-then-read) | one-pole τ=20 ms [DESIGN] |
| earlylevel | Early Level (%) | Float 0–1, 0.001 | 0.35 [DESIGN] | linear; % text | scales 24-tap sum; 0 % = exact silence of early path | τ=20 ms |
| edge | Edge (%) | Float 0–1, 0.001 | 0.50 (template centre [DESIGN]) | linear in %; text Edge/Centre/Soft at ends | early LP cutoff fc = min(0.45·sr, 18000 Hz)·(800/18000)^edge [DESIGN endpoints]; \|H\|≤1 | τ=20 ms |
| wash | Wash (%) | Float 0–1, 0.001 | 0.65 [DESIGN] | linear in % | convex dry↔diffuser blend; 0 % exact dry, 100 % full chain | τ=20 ms |
| decay | Decay (s) | Float 0.3–10 s, 0.01 | 2.8 s [DESIGN] | skew centre 2.0 s [DESIGN: fine low decays] | RT60; g_i = 10^(−3·d_i/RT60) with d_i nominal seconds; g_i ≤ 0.9914 (§3.2) | RT τ=50 ms, gain τ=15 ms |
| size | Size (%) | Float 50–200 %, 0.5 | 100 % [DEF anchor: 100 % = nominal] | linear in % | length scale raw/100 clamped [0.5,2]; 100 % exact nominal | τ=50 ms read-glide |
| damphigh | Damp High (%) | Float 0–1, 0.001 | 0.45 [DESIGN] | linear in % | in-loop LP cutoff 0.45·sr → 2500 Hz (geometric); 0 % = max legal cutoff, recorded (not bypass) | τ=20 ms, coeffs per block |
| dampmid | Damp Mid (%) | Float 0–1, 0.001 | 0.20 [DESIGN] | linear in % | in-loop peaking cut 0…−12 dB @ 400 Hz Q0.9 [DESIGN freq/Q]; 0 % = exactly 0 dB (A=1 branch coefficients) | τ=20 ms, coeffs per block |
| damplow | Damp Low (%) | Float 0–1, 0.001 | 0.15 [DESIGN] | linear in % | in-loop HP cutoff 15 → 300 Hz (geometric); trims loop lows | τ=20 ms, coeffs per block |
| harmonics | Harmonics (%) | Float 0–1, 0.001 | 0.15 [DESIGN] | linear in % | Mineral soft-clip drive 1+3h into ceiling-0.5 tanh, ÷drive; 0 % = safety clip only (slope 1 at origin, near-linear ≪ 0.1) — recorded, not claimed exact-linear | τ=20 ms |
| moddepth | Mod Depth (%) | Float 0–1, 0.001 | 0.25 [DESIGN] | linear in %; depth in destination unit = % of line length (§4 table) | max deviation 1.2 % of length × depth × cardMul (≤ 2.4 %) [DESIGN]; 0 % exact static | τ=20 ms |
| modrate | Mod Rate (Hz) | Float 0.05–5 Hz, 0.01 | 0.35 Hz [DESIGN] | skew centre 0.5 Hz [DESIGN] | per-line rate = rate × ratio_i table [DESIGN]; phase `double` | τ=20 ms |
| dry | Dry (%) | Float 0–1, 0.001 | 1.00 [DEF: unity anchor] | linear in % | dry gain; 100 % exact unity, 0 % exact silence (parallel topology, §6 exception recorded) | τ=20 ms |
| wet | Wet (%) | Float 0–1, 0.001 | 0.80 [DESIGN: headroom with dry sum at load] | linear in % | wet gain (early+FDN); 0 % exact wet silence | τ=20 ms |
| card | Card (choice) | Choice, 12 items | index 0 [DESIGN: first card] | discrete; crossfaded via morph τ=400 ms | macro-topology (§5); never a half-state | discrete + morph |

Smoothing uses per-sample one-pole smoothers (state `double`), targets read
once per block via cached parameter objects (`get()`/`getIndex()`),
with per-parameter range guards (hostile values fall back to defaults). Discrete card switches at block
boundaries; every continuous consequence morphs — no stepped resonant state.

## 5. Twelve Cards — macro-topology table [DESIGN, recorded here]

Per card: length scale, early scale, Wash add, damping adds (H/M/L),
modulation multiplier, Harmonics add; per-line ratio = cardScale ×
(0.92 + 0.16·hash01(card,line)) (integer hash in code, deterministic);
sign flips from the same hash. All adds clamp the effective parameter to
its legal range in DSP (documented internal clamp = part of the mapping).
Brief mandates honoured: Jan Matsu tightens lengths, lifts HF damping
(negative add), crisp early; Nov Yanagi opens Wash (+0.35), doubles
modulation, darkens HF (+0.30).

| Card | len | early | wash+ | dampH+ | dampM+ | dampL+ | mod× | harm+ |
|---|---|---|---|---|---|---|---|---|
| 01 Matsu | 0.88 | 0.80 | −0.10 | −0.25 | −0.05 | −0.05 | 0.6 | 0.00 |
| 02 Ume | 0.92 | 0.90 | −0.05 | −0.10 | 0.00 | −0.02 | 0.8 | 0.02 |
| 03 Sakura | 1.00 | 1.00 | +0.05 | 0.00 | 0.00 | 0.00 | 1.0 | 0.05 |
| 04 Fuji | 1.02 | 1.05 | +0.15 | +0.05 | +0.05 | +0.03 | 1.2 | 0.05 |
| 05 Ayame | 0.98 | 0.95 | +0.10 | +0.02 | +0.08 | +0.02 | 1.1 | 0.03 |
| 06 Botan | 1.08 | 1.10 | +0.10 | +0.08 | +0.05 | +0.08 | 0.9 | 0.12 |
| 07 Hagi | 1.04 | 1.00 | +0.05 | +0.10 | +0.08 | +0.05 | 1.3 | 0.06 |
| 08 Susuki | 1.12 | 1.15 | +0.20 | +0.12 | +0.10 | +0.10 | 1.4 | 0.15 |
| 09 Kiku | 1.06 | 1.10 | +0.08 | +0.05 | +0.12 | +0.06 | 1.0 | 0.08 |
| 10 Momiji | 0.95 | 0.85 | 0.00 | +0.05 | +0.10 | +0.08 | 1.2 | 0.08 |
| 11 Yanagi | 1.05 | 1.20 | +0.35 | +0.30 | +0.15 | +0.20 | 2.0 | 0.10 |
| 12 Kiri | 1.10 | 1.10 | +0.12 | +0.15 | +0.08 | +0.12 | 0.9 | 0.18 |

## 6. RT, state, editor, compatibility

- **RT safety**: all rings/states allocated in `prepareToPlay` only; the
  callback does arithmetic with preallocated storage, no alloc/lock/I/O/
  exceptions, `ScopedNoDenormals`, bus-enabled check, cached parameter
  objects read once per block. No per-block work depends on block size.
- **State**: XML root `yoinreverb`, attributes = parameter IDs storing
  normalised values (DeepVerb-archive pattern), range-checked and clamped
  on load; corrupt input degrades to clamped/default values, never a blast.
  `getProgramName` = `"Default"`, `getNumPrograms` = 1, unique code `Yoin`,
  manufacturer `Aplp`, `JUCE_VST3_CAN_REPLACE_VST2=0`,
  `JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0`, `supportsDoublePrecision`.
- **Editor** (`YoinReverbEditor.h/.cpp`, custom design explicitly requested):
  subclasses the shared `BasePluginEditor(CustomPanel{})` base (J8X-archive
  pattern), keeping its HardwareLookAndFeel and — critically — its
  `showContextMenuForParameter` DAW context menu (host menu + Reset to
  Default) on **every** slider and on the card strip (right-click). Sliders
  are native `juce::Slider`s (rotary/linear) bound manually to parameters
  with begin/end change gestures, double-click-default, listener sync on
  the message thread (`refreshMeters` hook). No APVTS anywhere (repo ban);
  DSP lives in `PluginProcessor.cpp` (templated float/double engine), so
  the headless harness branch for non-APVTS plugins applies unchanged.
- **Layout**: §1; labels follow the template (PRE-DELAY right of its knob,
  WASH/DECAY/SIZE tags on the knobs, EDGE/SOFT at the slider ends,
  HIGH/MID/LOW at the damping sliders, DRY/MIX/WET at the output pair,
  twelve clickable cards with the active card vermillion-outlined).
  The thin strip shows the last-touched parameter value (host text) and
  the active card name. The base preset bar is hidden (fixed single
  program; no preset UI in the template).

## 7. Test plan (headless, `tests/tests.cpp` in this folder)

XenoKoi-pattern host + Yoin-specific audits: parameter inventory
(ranges/defaults/skew centres/endpoints) against §4; state round-trip
(bit-exact re-render) and corrupt state; neutral-point exactness
(dry bit-exact at Wet=0, early window silence at Early=0, pre-delay onset
shift, Wash/Decay/Size/Damping/Harmonics/Modulation/Card effects each
measured, not assumed); safety matrix of §3.4 (peak/RMS/DC/decay gates,
hostile inputs, automation fuzz, all-settings endpoints); B1 partition
invariance, B2/B3 rate behaviour at 44.1–192 kHz, B4 zero/oversized blocks,
mono/stereo, float/double agreement, reset-equals-fresh,
allocation trap inside `processBlock`. Run via
`tools/headless-test/build.sh` with `TESTS=plugins/YoinReverb/tests/tests.cpp`
(suite stays inside the plugin folder per task rules; build artefacts are
the harness's gitignored output). CMake + pluginval remain the CI gates;
editor GUI behaviour is not covered headless (honest limit, §3.5).
Local verification beyond the harness: both `YoinReverbEditor.cpp` and
`PluginProcessor.cpp` syntax-checked clean (`-Wall -Wextra`,
`-fsyntax-only`) against the pinned JUCE 8.0.18-security headers — this
caught and fixed real editor API errors. A full CMake build could not run
in the authoring sandbox (no pkg-config / X11 / freetype development
headers; JUCE module discovery stops there), so the Windows CI build and
pluginval strictness-10 run are the remaining gates, not yet proven.
