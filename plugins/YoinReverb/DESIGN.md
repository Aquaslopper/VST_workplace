# YoinReverb — design note (written before any DSP code, per docs/agent-workflow.md §5)

New plugin, no existing sound/state to preserve. DSP lives in
`source/PluginProcessor.{h,cpp}` (JUCE-coupled, `addParameterGroup()` +
plain `AudioParameterFloat`, manual XML state — **no APVTS**, per the
AGENTS.md caution; **no JUCE-free DSP header**, per AGENTS.md §5: agents
must not introduce either on their own). Custom design lives in
`source/YoinReverbEditor.{h,cpp}` (explicitly requested unique design;
subclasses `BasePluginEditor(CustomPanel{})` and places every control
with `placeControl()` or the equivalent right-click-routed custom
slider/card components, so DAW right-click context menus work on every
control — see §6 below).

Sound specification (user-supplied prose, followed literally):
I Registration Notch (pre-delay + 24-tap early reflections),
II Bokashi in Code (Schroeder input diffusers + 16-line prime-length FDN
with Hadamard scattering), III Absorbency of Paper (in-loop 3-band
damping), IV Tremor of the Hand (asynchronous per-line modulation,
cubic interpolation, mineral soft-clipping before the matrix),
V Twelve Cards (hanafuda macro-topology morphing).

## 1. Topology and per-sample order

```
in -> sanitise -> Pre-Delay (stereo, 0-300 ms)
                -> Early Reflections (own stereo ring, 24 taps, per-tap LP blend)
                -> Input diffusers (4 Schroeder allpasses/ch, Wash crossfade)
                -> split to 16 FDN inputs (Hadamard rows 0/1, gain 0.5/4 .. see below)
FDN lap (per line i, canonical DSP_RULES §1 order):
  1. read (JUCE DelayLine<double, Lagrange3rd>, modulated delay)
  2. DC blocker (1st-order highpass, 15 Hz: complementary one-pole pair
     HP = x - lp, bilinear coeff a = 2g/(1+g), g = tan(pi*fc/sr), own
     clamped state — the direct form of JUCE's FirstOrderTPT lowpass;
     that primitive is not in the headless harness's DSP partial
     (tools/headless-test/juce_dsp_partial.cpp compiles only DelayLine
     + StateVariableTPTFilter) and this PR may not write outside the
     plugin folder, so an own-state blocker is used and recorded here)
  3. 3-band damping (labelled "band-limiting" in DSP_RULES §1):
       Low : convex blend toward StateVariableTPTFilter highpass 160 Hz, Q=0.7071
       Mid : convex blend toward (SVF lowpass 900 Hz + SVF highpass 900 Hz) notch, Q=0.7071
       High: convex blend toward SVF lowpass 6500 Hz, Q=0.7071   (all fc clamped <= 0.42*sr)
  4. feedback product = damped *decayGain_i (RT60 formula, §3)
  5. Mineral shaper (Harmonics; gain-normalised, magnitude-limited, §3)
  6. Hadamard scattering (4 orthogonal variants, convex blend across cards, §4)
  7. soft-clip the feedback product: kCeiling*tanh(x/kCeiling), kCeiling = 0.5
  8. sum FDN input injection, write to ring (states sanitised/clamped, §2)
FDN out = Hadamard rows (output vectors) of damped line signals, gain 1/4 each
wet = EarlyRefs + FDNout ; out = Dry*dry + Wet*wet ; final clamp [-2, 2]
```

JUCE primitives are used for delay lines, the DC blocker and all
damping filters. Hand-written code is limited to composites JUCE does
not provide: the 16×16 Hadamard scattering/blending, the Schroeder
delay-allpass recurrence, the 24-tap early-reflection read-off (own
stereo ring with the same 4-point Lagrange formula JUCE's DelayLine
uses, because JUCE's single `popSample` read-pointer cannot do 12
taps/line from one buffer), card-table blending, and modulation.
No manual biquads, no manual oscillators (modulation waves are
`std::sin` shape evaluations from persisted phase accumulators).

## 2. Safety case (docs/audio-safety.md §2) — written before implementation

### 2.1 Gain/energy map (every gain > the trivial path, and every bound)

| Stage | Gain / bound | Why it cannot create net energy |
|---|---|---|
| Input sanitise | clamp [-2, 2]; non-finite -> 0 (bitwise exponent test, below) | hostile input bounded before any state |
| Pre-delay / ER ring reads | Lagrange pointwise \|out\| <= 1.25 * max stored (weight sum at mu=0.5) | feedforward only; stored values clamped (below) |
| Diffuser allpasses | \|g\| in {0.55, 0.62, 0.58, 0.66} < 1; stored y clamped [-2, 2] | delay recurrence is a contraction for bounded input; \|H\|=1/stage |
| FDN read (Lagrange3rd) | freq. magnitude <= 1.0 (scan §2.3) | cubic as specified, never boosts spectrally |
| DC blocker | 1st-order HP, \|H\| <= 1 | complementary one-pole pair |
| Damping blends | each convex blend of signals with \|H\| <= 1 => \|H\| <= 1 (scan §2.3) | triangle inequality; no shelf boost possible (cuts only, Q=0.7071) |
| Decay gain g_i | 10^(-3*T_i/RT60eff) in (0, 0.9972] (§2.2) | < 1 at every freq/rate/setting by construction |
| Mineral shaper | \|out\| <= \|in\| exactly, by explicit magnitude limiter branch | non-expanding for every sample, any Harmonics value |
| Hadamard blend | operator norm <= 1 (convex combo of orthogonal scaled matrices) | variants are column-permuted/sign-flipped Sylvester Hadamard /4 |
| Loop soft-clipper | 0.5*tanh(x/0.5): \|out\| <= \|x\| and <= 0.5 | DSP_RULES §2 ceiling 0.5 (its stated 0.35-0.5 range) |
| FDN input injection | 0.5 * (row0.xL + row1.xR)/4, \|inj\| <= 0.5 for sanitised input | rows orthonormal => energy-preserving injection |
| FDN output | (1/4) * sum_i s_i*damped_i | worst-case triangle bound 8.0 (uncorrelated programme is far below; measured §5) |
| Early reflections | per-ch \|out\| <= EarlyLevel * 1.87 * \|predelayed\| (sum \|tap gains\| = 1.87) | feedforward taps |
| Dry / Wet | each 0..100 % (<= 1.0); no make-up gain anywhere | honest staging: no gain > 1 exists outside final clamp |
| Final guard | per-sample hard clamp [-2.0, 2.0] | AGENTS.md §7; no tanh/limiter on master bus |

State ceiling: every state we write (ring samples, allpass history,
early-reflection LP states, filter *outputs* before use) is sanitised
to [-2.0, 2.0] (DSP_RULES §4 ceiling <= 2.0). JUCE filter internal
states cannot be clamped directly; their inputs are bounded as above
and their poles are stable (Q=0.7071 / first-order TPT), so states are
bounded, and every filter output is sanitised before use. Sanitation
never uses `std::isnan/isinf` (Release is `/fp:fast`, AGENTS.md §3/§7):
bitwise exponent test `(bits & 0x7ff0...0) < 0x4060...0` (|x| < 128 and
finite), then clamp. Zero-initialised rings/filters in `prepareToPlay`.

### 2.2 Loop-energy argument

With coefficients frozen (modulation and amounts vary slowly; the
pointwise bounds below hold per sample regardless):

loopGain_i(w) <= |H_read| * |H_dc| * |H_damp| * g_i * 1(mineral) * 1(Hadamard) * 1(softclip slope)
              <= 1 * 1 * 1 * g_i <= gmax < 1 for all w, settings, sample rates.

`g_i = 10^(-3*T_i/RT60eff)`, T_i = effective line time in seconds
(prime length scaled by sr/44100, Size, card ratio; modulation subtracts
at most the depth clamp 2.0 ms), RT60eff clamped to [0.2, 20] s (§3).
Worst case: Tmin = 1277/44100*0.35(scale clamp) - 0.002(mod) = 0.00814 s,
RT60eff = 20 s => gmax = 10^(-3*0.00814/20) = 0.9972 < 1.
Absolute bound (hostile/unfrozen): ring write <= 0.5 (softclip) + 0.5
(injection) = 1.0; reads <= 1.25; all stored states <= 2.0; output is
finally clamped to [-2, 2]. No path to a full-scale blast exists even
if a quasi-static assumption is violated; the measured decay gates (§5)
cover the sustained-limit-cycle question the freq. argument cannot.

There is no intentional self-oscillation, no infrasonic/ultrasonic
emphasis (HP 15 Hz in every lap + HP 160 Hz low-damping path; damping
and Lagrange HF droop remove HF per lap; measured §5). Downstream
assumption the plugin cannot control: gain/monitors after the DAW
master; the plugin guarantees the digital bounds above only.

Assumptions: mono or stereo bus (input==output layout), any host block
size incl. 0 and oversized, sr 8000-192000 tested (host may use others;
all physical constants derive from sr in prepareToPlay, 44.1 kHz is the
voicing reference for prime lengths), float and double processBlock
(both run the same double engine; float<->double conversion at the
boundary only), parameters always in range after smoothing (raw values
clamped at load, §3), corrupt state degrades to clamped/default values.

### 2.3 Numeric scans recorded (python, stdlib only, before coding)

- JUCE SVF (pinned 8.0.18-security formulae simulated sample-accurately,
  sine steady-state, Q=0.7071): |LP|, |HP| <= 1.0000 at all probed
  frequencies; |LP900 + HP900| (notch) <= 1.0000, null at 900 Hz
  (0.0000), probed 10 Hz..21 kHz.
- 4-point Lagrange fractional delay, mu = 0..1 step 0.05,
  f = 0..Nyquist step ~22 Hz @44.1 kHz: max|H| = 1.0000 (at DC) for
  every mu; pointwise weight-sum max 1.25 at mu=0.5 (used for the
  absolute read bound above).

## 3. Parameter record (docs/parameter-rules.md §7) — all [DESIGN] values recorded here

Common assets: all `AudioParameterFloat`, ParameterID version 1, group
IDs `registration`/`bokashi`/`absorbency`/`cards`, XML root `yoinreverb`
(stores normalised values; load: bitwise-sane check then clamp [0,1],
DeepVerb pattern). Smoothing: every continuous parameter
`SmoothedValue<double>`, ramp 0.05 s [DESIGN: zipper-free yet
responsive on the FDN; the 0.02 s in PassThrough is that plugin's own
record, not inherited], `setTargetValue` once per block from one
`get()` load per parameter, `getNextValue()` once per sample (shared
ramp advanced once per sample, never per channel). No discrete
parameters, hence no discrete crossfade rule applies; card weights are
continuous floats by design (morphing).

| ID | Name (unit) | Range, step | Default (basis) | Mapping (reason) | DSP meaning / neutral |
|---|---|---|---|---|---|
| predelay | Pre-Delay (ms) | 0-300, cont. | 14 [DESIGN typical musical predelay] | power skew, centre 40 ms; skew 0.344010; conv@0/.25/.5/.75/1 = 0/5.3/40/130.0/300. Fine control where predelay is musically used. | stereo delay before ER/FDN only (dry undelayed, reported latency 0 — predelay is wet-path timing, not latency). 0 = no delay |
| early_level | Early Level (%) | 0-100 | 40 [DESIGN] | linear (% is the destination) | ER sum scale. 0 = ER silent |
| early_tone | Early Tone (%) | 0-100 | 35 [DESIGN] | linear | per-tap blend direct->1-pole LP (EDGE 0% bright .. SOFT 100% dark). Editor: horizontal EDGE-SOFT slider |
| wash | Wash (%) | 0-100 | 65 [DESIGN] | linear | crossfade predelayed -> 4-stage Schroeder cascade/ch. 0 = exact direct (blend branch) |
| decay | Decay (s) | 0.2-20.0 | 2.8 [DESIGN hall RT60] | power skew, centre 2.8 s; skew 0.341423; conv = 0.2/0.54/2.8/8.73/20.0. Display ms <1 s else s. | RT60 -> g_i above. RT60eff = clamp(decay*cardScale, 0.2, 20) — internal clamp = range bounds, recorded |
| size | Size (%) | 50-200 | 100 [DEF % neutral: 100% = 1.0x exactly] | linear | FDN length scale = pct/100 * cardScale * perLineFactor, clamped [0.35, 2.75] (recorded internal clamp; allocation sized from it) |
| damp_high | Damping High (%) | 0-100 | 45 [DESIGN air absorption] | linear | blend toward LP6500/Q.7071. 0 = neutral branch |
| damp_mid | Damping Mid (%) | 0-100 | 20 [DESIGN] | linear | blend toward notch900. 0 = neutral branch |
| damp_low | Damping Low (%) | 0-100 | 25 [DESIGN mud trim] | linear | blend toward HP160. 0 = neutral branch |
| harmonics | Harmonics (%) | 0-100 | 15 [DESIGN delicate] | linear | Mineral Pigment shaper amount; drive = 1+2h, asym = 0.12h inside tanh, /drive, blended (1-h)*u + h*shaped, magnitude-limited to \|u\|. 0 = exactly linear by blend construction |
| mod_depth | Mod Depth (%) | 0-100 | 30 [DESIGN] | linear (% display per AGENTS §6) | depth = pct/100 * 2.0 ms * cardScale, clamped [0, 2.0] ms (destination-unit max, recorded), further clamped so read delay >= 3 samples. 0 = no modulation (offset exactly 0) |
| mod_rate | Mod Rate (Hz) | 0.05-3.0 | 0.35 [DESIGN slow drift] | power skew, centre 0.35 Hz; skew 0.303243; conv = 0.05/0.08/0.35/1.19/3.0 | per-line rate = rate * cardScale * perLineFactor[16] (§4) |
| dry_level | Dry (%) | 0-100 | 100 [REPO §6 insert anchor] | linear | dry gain pct/100 (100 -> exactly 1.0) |
| wet_level | Wet (%) | 0-100 | 100 [REPO §6; parallel Dry/Wet topology is by design, hence two gains] | linear | wet gain pct/100 |
| card01..card12 | Card Matsu/Ume/Sakura/Fuji/Ayame/Botan/Hagi/Susuki/Kiku/Momiji/Yanagi/Kiri (%) | 0-100 each | 0 [neutral topology] | linear | convex-blend weights, §4. All zero = neutral branch (offsets exactly 0, matrix variant 0) |

All ranges/defaults/skews above are [DESIGN] decisions recorded here
with reasons (no source fixes reverb knob values); units/labels/skew
mechanics follow [REPO] AGENTS §6 + [JUCE] `juce_NormalisableRange.h`
( centres strictly interior, verified by the headless suite calling
`convertFrom0to1(0.5)`). FDN prime lengths @44.1 kHz (verified prime,
distinct, 28.96-98.62 ms): 1277, 1459, 1627, 1861, 2039, 2251, 2437,
2671, 2843, 3067, 3307, 3517, 3697, 3917, 4129, 4349. Diffuser delays
@44.1 k: 149, 239, 397, 571 samples (prime). ER taps @44.1 k (24):
L 84,163,260,392,560,763,1010,1310,1671,2086,2562,3144;
R 115,194,313,454,657,869,1160,1460,1865,2298,2809,3435 samples;
gains 0.38,-0.30,0.25,-0.20,0.16,-0.13,0.11,-0.09,0.07,-0.06,0.045,-0.035
(sum |g| = 1.87/ch); tap LP fc = clamp(7000 * (84/tapDelay)^0.25, .., 0.42sr)
[DESIGN: farther bounces darker]. Per-line mod factors: rate
{1.00,1.31,0.83,1.47,0.71,1.19,0.97,1.61,0.89,1.23,0.77,1.39,1.07,0.67,1.53,0.91},
depth {0.70..1.00, deterministic list in code} [DESIGN asynchronous,
incommensurate-ish; phase offsets i*0.618034 cycles].

## 4. Twelve Cards — macro-topology table

Cards in strip order (image-exact artwork, §6): 01 Matsu/Pine,
02 Ume/Plum, 03 Sakura/Cherry, 04 Fuji/Wisteria, 05 Ayame/Iris,
06 Botan/Peony, 07 Hagi/Bush Clover, 08 Susuki/Pampas Grass,
09 Kiku/Chrysanthemum, 10 Momiji/Maple, 11 Yanagi/Willow,
12 Kiri/Paulownia. (11 = November Yanagi and 08 = August Susuki match
the prose anchors; 12 by deck order/image.)

Each card = offsets blended convexly (weights = smoothed card values,
normalised by their sum when > 0, else the neutral branch; the morph
*amount* is clamp(sum of weights / 100%, 0, 1) and lerps every offset
between neutral and the normalised blend, so a single card at 50% is
halfway from neutral and topology changes are continuous):
sizeScale, decayScale, washAdd(pts), earlyScale, earlyToneAdd(pts),
dampHighAdd, dampMidAdd, dampLowAdd(pts), modDepthScale, modRateScale,
mineralAdd(pts), matrixVariant (cardIndex % 4), and per-line length
factor 1 + 0.025*(((card*7 + line*3) % 5) - 2) in [0.95, 1.05]
(deterministic integer pattern, recorded). Every blended result is
clamped to its parameter range (recorded in §3); matrix variants are
Hadamard with column permutation step {5,11,3,7}[v]*j + v (mod 16) and
column sign ((j>>v)&1) ? -1 : +1 — permutations/signs of an orthogonal
matrix stay orthogonal (verified by construction; renders §5).

| Card | size | decay | wash | early | tone | dHi | dMid | dLo | modD | modR | mineral | Reason (prose/image) |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 01 Matsu | 0.78 | 0.85 | -20 | 1.25 | -20 | -25 | 0 | 0 | 0.5 | 0.8 | 0 | prose: Jan tightens, HF damping lifts, ER crisp/architectural |
| 02 Ume | 0.85 | 0.90 | -10 | 1.10 | -10 | -10 | 0 | 0 | 0.7 | 0.9 | 0 | cold hard plum branch, defined edges |
| 03 Sakura | 1.00 | 1.05 | +10 | 1.00 | 0 | -5 | -10 | 0 | 1.0 | 1.0 | +10 | blossom bloom, slight saturation |
| 04 Fuji | 1.08 | 1.00 | +15 | 0.95 | +5 | +10 | 0 | +5 | 1.3 | 0.9 | +5 | hanging wisteria sway |
| 05 Ayame | 0.92 | 0.90 | -15 | 1.10 | -15 | -5 | 0 | 0 | 0.8 | 1.1 | 0 | iris blades: sharp, clear |
| 06 Botan | 1.12 | 1.10 | +5 | 0.90 | +5 | +5 | +10 | +15 | 0.9 | 0.8 | +15 | heavy peony, humid, saturated |
| 07 Hagi | 1.05 | 1.05 | +15 | 0.95 | +5 | +5 | 0 | +5 | 1.2 | 1.3 | +5 | summer bush clover in rain |
| 08 Susuki | 1.30 | 1.50 | +20 | 0.85 | +10 | +15 | 0 | +5 | 1.4 | 1.0 | +40 | prose: Aug moon/pampas, long heavily saturated tail |
| 09 Kiku | 1.00 | 1.00 | -5 | 1.05 | -10 | -15 | -5 | 0 | 0.9 | 1.0 | +5 | autumn chrysanthemum, crisp bright |
| 10 Momiji | 0.88 | 0.80 | +5 | 1.10 | -5 | 0 | 0 | -10 | 0.9 | 1.0 | +5 | prose: autumn maple courtyard, tight dry ER |
| 11 Yanagi | 1.18 | 1.20 | +35 | 0.80 | +15 | +35 | +5 | +10 | 2.0 | 0.7 | +10 | prose: Nov diffusers wide, weeping modulation, dark tail |
| 12 Kiri | 0.95 | 0.95 | 0 | 1.05 | -15 | -20 | 0 | -5 | 0.8 | 1.1 | 0 | paulownia leaves, bright light |

Editor interaction (recorded): click card = solo (100%, others 0);
Shift+click = toggle that card 0/100 (blend/collage); right-click =
host context menu for that card parameter. All via
`beginChangeGesture/setValueNotifyingHost/endChangeGesture`.

## 5. Pre-registered measurements (thresholds fixed HERE, before any run)

Headless suite: `plugins/YoinReverb/tests/YoinReverbTests.cpp`
(user instruction: no writes outside the plugin folder; run with
`TESTS=plugins/YoinReverb/tests/YoinReverbTests.cpp ./tools/headless-test/build.sh plugins/YoinReverb`
— the harness build dir is the repo's gitignored artifact dir).

- T1 decay gate, defaults: 0.5 s noise burst (amp 0.5) then silence;
  RMS in [7,8] s < 1e-4 and peak in last 1 s < 1e-3.
- T2 endpoints: defaults, all-min, all-max, damp 0 / damp 100,
  harmonics 100, each card solo, all cards 100 — impulse+sine+noise
  renders: all finite, peak <= 2.0 everywhere; RMS last 1 s of 6 s
  render < 5e-3 for configs with RT60eff <= ~4.2 s; max-decay config
  (Decay 20 s): RMS[1,2]s > 4 * RMS[10,12]s in a 12 s render (decay,
  no plateau).
- T3 DC: 0.8 DC step 2 s then silence; |mean of last 1 s| < 1e-3
  (defaults and Harmonics 100).
- T4 neutrals exact: Wet 0/Dry 100 => output == input sample-exact
  (amp-0.5 sine, float path); Dry 0/Wet 0 => exact silence.
- T5 partition invariance (B1): static params, 1 s noise render at
  block 64 vs 777 vs 4096 (fresh instances): max diff < 1e-6.
- T6 reset-equals-fresh (B4 prep bar): after excitation, re-prepare;
  impulse render vs fresh instance max diff < 1e-9 (double path).
- T7 rate/block/layout (B2/B4): sr {8000, 44100, 48000, 96000, 192000}
  x {mono, stereo} x {float, double} x block {0,1,17,512,8192}:
  finite, peak <= 2.0, alive (RMS > 1e-4 driven at defaults).
- T8 automation fuzz: deterministic PRNG, 2000 blocks x 512 @44.1k,
  all 26 params re-randomised per block, sine input: finite,
  peak <= 2.0; separate sine-440 sweep phase: max per-sample jump
  < 0.25 (click tripwire).
- T9 state: modified-state round-trip render diff < 1e-9 (double);
  corrupt state (999 / negative / NaN attributes) leaves normalised
  params finite in [0,1] and renders bounded.
- T10 parameter record: 26 automatable params; per ID range/default
  exact vs §3; skew centres via convertFrom0to1(0.5); prime table all
  prime + distinct.
- T11 allocation trap: ASan cumulative allocated-bytes counter must
  not move across 20 processBlock calls (realtime-safety SHOULD).
- T12 hostile/switch audit: NaN/Inf/+-1000 input samples in an
  oversized 16384-sample block (prepared max 512) stay finite and
  <= 2.0 peak, then decay to < 5e-3 RMS in the last second of a 4 s
  silence render; same-instance rate (44.1k->48k) and layout
  (stereo->mono->stereo) switches stay bounded and alive; a card at
  50% renders measurably between neutral and 100% (amount ramp).

## 6. Layout (exact templates, editor 1000x667 = background pixels)

`assets/yoin_background.png` is the user's background verbatim
(byte-identical copy, renamed only because JUCE BinaryData identifiers
cannot start with a digit for `12cards.png`-style names;
`assets/yoin_twelve_cards.png` likewise byte-identical, sliced into
12 equal 189x279 cells — no card artwork invented or redrawn).
Slab geometry measured from the background (parchment runs):
wood bar y0-47 (title tab x15-125), vertical slabs
x[92-358] x[368-632] x[643-907], y93-493; wide slab y505-605;
thin strip y630-656. Editor draws the background full-bleed, three
dark panels inset 12 px in the vertical slabs (parchment title strips
carry the layout.png texts verbatim: I. THE REGISTRATION NOTCH /
PRE-DELAY & EARLY REFLECTIONS; II. BOKASHI IN CODE / DIFFUSER &
SIXTEEN-BLOCK FDN with a painted 4x4 hexagon "FDN x16" diagram;
III. ABSORBENCY OF PAPER / DAMPING & TEXTURE; bottom THE TWELVE CARDS /
MACRO-TOPOLOGY MORPHING), controls placed as in layout.png
(I: PRE-DELAY, EARLY LEVEL knobs + EDGE-SOFT horizontal slider;
II: WASH, DECAY, SIZE knobs + FDN diagram; III: DAMPING HIGH/MID/LOW
horizontal sliders, HARMONICS knob, MODULATION DEPTH/RATE mini-knobs,
MIX DRY/WET knobs; bottom: the 12 card thumbnails).
Knobs via `placeControl()` (right-click menu built in); the four
horizontal sliders and the card strip are plugin-local components
whose right-click also routes to
`BasePluginEditor::showContextMenuForParameter()` (DAW compatibility),
with host-automation sync via dirty-flag + the base editor's 30 Hz
timer (`refreshMeters()`), never from the audio thread.
Fixed-size editor (no resize): all state is per-sample, so no
block-size-dependent layout or DSP path exists (B1).

## 7. CMake / plugin identity

Target `YoinReverb`, PLUGIN_CODE `Yoin` (unique, >=1 uppercase),
PRODUCT_NAME `YoinReverb`, manufacturer code reused `Aplp`,
`JUCE_VST3_CAN_REPLACE_VST2=0`,
`JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0`, PluginUI linked,
`hasEditor() == true`, `createEditor() -> new YoinReverbEditor(*this)`,
`getNumPrograms() == 1`, `getProgramName() == "Default"`,
double-precision supported, `getTailLengthSeconds() == 20.0`
(max RT60eff clamp). BinaryData: `yoin_background.png`,
`yoin_twelve_cards.png` in `assets/`.

Residual risks / honest limits: quasi-static modulation assumption in
§2.2 (covered by absolute bounds + T1/T2/T8 measurements); JUCE filter
internal states not directly clampable (bounded inputs/outputs);
downstream gain uncontrolled; headless harness does not test the GUI
or VST3 wrapper (pluginval in Windows CI owns those; local sandbox has
no cmake/X11, so the CMake build is a CI gate, reported as such).
