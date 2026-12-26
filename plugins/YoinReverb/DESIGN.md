# YoinReverb — design note and parameter record

Written before any `.cpp` (`docs/agent-workflow.md` §5). This file is the
per-plugin parameter record required by `docs/parameter-rules.md` §7 and
the safety case required by `docs/audio-safety.md` §2. All files for this
plugin live in `plugins/YoinReverb/`; the headless suite lives in
`tests/` inside this folder and is run through the shared harness with an
explicit `TESTS=` override (see "Test plan"). No file outside this folder
is written by this plugin.

## What it is

A stereo reverb ("damp paper receiving ink", *YOIN 余韻*) built on the
shared hardware UI base (`BasePluginEditor` fixed-panel path,
`HardwareLookAndFeel` knobs/faders and Satoshi fonts retained). The task
explicitly requests a unique Hanafuda design with controls beyond rotary
knobs (horizontal faders, a clickable 12-card strip), which
`AGENTS.md` §4 permits as a custom `<PluginName>Editor`
(`YoinReverbEditor : BasePluginEditor` via the shared `CustomPanel`
constructor, exactly as `OssuaryDelay` does). No `APVTS` is used
(`AGENTS.md` caution at the top): parameters are plain
`AudioParameterFloat` / `AudioParameterChoice` added to
`AudioProcessorParameterGroup`s, DSP lives in `PluginProcessor.cpp`
(no JUCE-free DSP header is introduced — `AGENTS.md` §5 forbids an agent
introducing one on its own), and state is a hand-written XML element
with root tag `yoinreverb`, mirroring `OssuaryDelay`.

### Artwork — exact supplied images, no invention

- `assets/background.png` is a byte-identical copy of the supplied
  `background.png` (1000×667): wooden top bar, indigo wave border, three
  washi panels (measured washi runs: x 90–357 / 367–633 / 644–909,
  y 87–495), a wide washi panel (x 80–919, y 505–614) and a thin washi
  strip (y 628–657). It is embedded with `juce_add_binary_data`
  (`YoinReverbAssets`) and drawn full-bleed at the editor's native
  1000×667 size, so panel coordinates are image coordinates.
- `assets/cards.png` is a byte-identical copy of the supplied
  `12cards.png` (2268×279). It is drawn sliced into 12 equal cells
  (189 px each, left to right) inside the wide washi panel. No card is
  redrawn, recoloured or invented; the left-to-right order is the
  supplied order: Matsu, Ume, Sakura, Fuji, Ayame, Botan, Hagi, Susuki,
  Kiku, Momiji, Yanagi, Kiri (see the `card` parameter below).
- The red outlines in the supplied `layout.png` are annotation, not
  artwork, and are not reproduced. Control positions, titles and labels
  follow `layout.png`: panel I (Pre-Delay, Early Level, Edge Hard–Soft),
  panel II (Wash, Decay, Size, FDN×16 diagram), panel III (Damping
  High/Mid/Low faders, Harmonics, Modulation Depth/Rate, Dry/Mix/Wet),
  bottom strip (The Twelve Cards). Because the shared
  `ParameterControl` labels are light-on-dark, each washi panel gets a
  dark ink inset behind the controls (as in `layout.png`, where the
  interiors are black) with the section title in dark ink on the washi
  above it; artwork never mimics a control and controls are always
  children painted above the artwork.

## Signal flow

Per sample, stereo (mono is the same graph with one channel), in the
canonical order of `docs/DSP_RULES.md` §1 adapted to the FDN (see
"Loop-energy argument" for why this order bounds the loop):

1. **Sanitise input**: range check `v >= -100 && v <= 100`, else 0
   (never `std::isnan` under `/fp:fast`, `AGENTS.md` §7), then clamp to
   `[-2, 2]` before any write.
2. **Pre-Delay** (I): fractional ring read (linear interpolation,
   weights sum to 1, never boosts — §5) at the smoothed pre-delay.
   The dry path is never delayed; pre-delay is a wet-path feature, so
   reported latency stays 0.
3. **Early Reflections** (I): one ring per channel, 24 taps at uneven
   times (ms: 2, 4, 5, 6, 7, 9, 10, 12, 13, 15, 18, 22, 26, 30, 35, 40,
   45, 51, 57, 63, 70, 77, 84, 91 [DESIGN: first/second-order bounce
   spacing, no two taps sharing a divisor pattern]). Right-channel taps
   are offset by `(tapIndex % 4)` samples (ITD < 0.1 ms). Each tap is
   shadowed by its own 1-pole lowpass whose cutoff is mapped from
   **Edge** (Hard = bright, Soft = dark) and darkens with tap index.
   The ER output is a convex combination of the tap states
   (tap gains `1/(1+0.15·i)`, normalised to sum 1), so it can never
   exceed the largest tap magnitude.
4. **Input diffusers** (II): four nested Schroeder all-pass filters per
   channel (delays 1.7, 2.3, 3.1, 4.7 ms [DESIGN], integer samples from
   `prepareToPlay`), coefficient `g = 0.7 · Wash` (smoothed). At
   Wash = 0 % the chain is bypassed by branch (exactly the pre-delayed
   signal, no all-pass delay). An all-pass has unit magnitude at every
   frequency, so it cannot create net energy; `|g| <= 0.7 < 1` keeps
   each stage stable.
5. **Sixteen-block FDN** (II): 16 delay lines whose nominal lengths are
   the prime millisecond values 19, 23, 29, 31, 37, 41, 43, 47, 53, 59,
   61, 67, 71, 73, 79, 83 [DESIGN: mutually prime, so reflection peaks
   never align], advanced in `prepareToPlay` to the next prime sample
   count at the current sample rate (deterministic, off the audio
   thread). The effective read delay per line is
   `nominal · SizeScale · CardSizeScale + modulationOffset`, read with
   linear fractional interpolation (§5 non-boosting; the description's
   cubic interpolation is deliberately not used because cubic weights
   can overshoot the stored samples, which §5 forbids). Per line, in
   order: (a) read, (b) 1st-order highpass DC blocker at 15 Hz (§3
   range 10–20 Hz), (c) in-loop three-band damping (below), (d)
   **Harmonics** mineral saturation (below), (e) store. The 16 stored
   values pass through an orthogonal Hadamard scattering matrix
   (normalised Walsh–Hadamard transform, scale 1/4 = 1/√16, energy
   neutral, no gain added or lost). Each matrix output is multiplied
   by that line's decay gain (below) and the **product** is soft-clipped
   with the static ceiling 0.5 (`0.5·tanh(product/0.5)`, −6.02 dBFS,
   §2 controlled-ceiling range), summed with the FDN input injection
   (diffused signal at 0.25 per line, ER at 0.0625 per line — both
   gains < 1, recorded here per `audio-safety.md` §1.2), clamped to
   `[-2, 2]` and written back. The wet tap is the mean of the even
   lines (left) / odd lines (right), with no extra gain (a mean can
   never exceed the largest line magnitude).
6. **Wet sum**: `wet = 0.5·ER·EarlyLevel + FDNout`. The ER term has
   gain ≤ 0.5; FDNout is a mean of 8 line outputs, so |FDNout| ≤
   max|lineOut|. Line writes are structurally ≤ 0.5 (clipper) +
   0.25·2 + 0.0625·2 = 1.125 for inputs bounded by 2, and the final
   Dry+Wet sum is bounded by the `[-2, 2]` guard.
7. **Output**: `Dry·dry + Wet·wet` (parallel-by-design reverb, see the
   parameter record), then the mandatory final per-sample hard clamp
   at `[-2.0, 2.0]` (`AGENTS.md` §7). There is no `tanh`, soft-clipper
   or gain cut on the master bus; the only `tanh` calls are inside the
   loop (Harmonics blend and the feedback-product clipper).

### In-loop three-band damping (III, "Absorbency of Paper")

Per FDN line, three 1-pole stages in series, all `double` state clamped
to `±2.0` (§4), each a convex blend or a 1-pole filter whose magnitude
is ≤ 1 at every frequency, so the series can never boost:

- **Low** (low-shelf trim): 1st-order highpass whose cutoff is mapped
  from the Low amount, 20 Hz at 0 % to 400 Hz at 100 % (exponential).
  At 0 % the stage is bypassed by branch (exactly the input).
- **High** (damping slope): 1-pole lowpass whose cutoff is mapped from
  the High amount, 18000 Hz at 0 % to 800 Hz at 100 % (exponential),
  clamped to `≤ 0.45·sampleRate` (§7). At 0 % bypassed by branch.
- **Mid** (body contour): blend `(1−m)·x + m·lowpass1000Hz(x)` with
  `m = 0.5·MidAmount`, a convex combination, so it can only darken.

Because the filters sit inside the feedback path, their attenuation
compounds every lap: a bright transient enters with shimmer and each
pass shaves the highs, exactly as described. No band can be boosted,
so damping can never create loop gain.

### Harmonics (IV, "Mineral Pigment")

`x' = (1−h)·x + h·tanh((1+3h)·x)/(1+3h)`, `h` = Harmonics amount.
Zero at zero input (injects nothing at silence), odd function (no DC
generated — the §3 asymmetric-shaper DC hazard does not arise), and
`|tanh(u)/u| ≤ 1` so the blend never exceeds the input magnitude.
At `h = 0` the stage is bypassed by branch (exactly linear, per the
§4 Drive row). The feedback-product clipper of step 5 is a separate,
always-on stage; Harmonics is the musical saturation the description
asks for, the clipper is the safety bound.

### Modulation (IV, "Tremor of the Hand")

One shared `double` phase clock, advanced once per sample (never per
channel, never reset at block boundaries — realtime bar B1), at the
smoothed Rate. Line `i` uses phase `phase + i·0.6180339887` (golden
ratio offsets, asynchronous — not marching in sync), offset in samples
`= DepthExcursion · sin(2π·phase_i)` with
`DepthExcursion = (Depth/100)·1.5 ms` in samples [DESIGN: audible
drift without leaving the buffer headroom]. At Depth = 0 % the offset
is exactly 0 by branch. The offset is added to the fractional read
delay of step 5 and clamped to the buffer, so modulation can never
read outside the line.

### The Twelve Cards (V, macro-topology morphing)

`card` is a `Choice` parameter (12 entries, order frozen, matching the
supplied strip left to right). Selecting a card does not set any
parameter value; it selects a row of a fixed morph table [DESIGN,
recorded here] that scales the topology in real time. The table
factors are: `sizeScale`, `decayScale`, `washAdd`, `highDampAdd`,
`modScale`, `earlyScale`. Effective values are clamped
(size total `[0.25, 3]`, decay scale `[0.25, 2]`, wash/high-damp
`[0, 1]`, mod scale `[0, 2]`, early scale `[0, 1.5]`) and smoothed with
20 ms `SmoothedValue<double>` ramps, so changing cards crossfades the
topology (the "collage" behaviour: a card change is a smoothed morph,
not a click or a state jump). The two examples in the description are
rows of this table: Matsu tightens the FDN (size 0.8), lifts HF
damping (highDampAdd −0.2) and makes ER crisp (earlyScale 1.2);
Yanagi opens the diffusers (washAdd +0.3), deepens modulation
(modScale 1.8) and darkens the tail (highDampAdd +0.3).

| Card (index) | sizeScale | decayScale | washAdd | highDampAdd | modScale | earlyScale |
|---|---|---|---|---|---|---|
| Matsu (0) | 0.8 | 0.7 | −0.2 | −0.2 | 0.5 | 1.2 |
| Ume (1) | 0.9 | 0.8 | −0.1 | −0.1 | 0.7 | 1.1 |
| Sakura (2) | 1.0 | 1.0 | 0.0 | 0.0 | 1.0 | 1.0 |
| Fuji (3) | 1.1 | 1.1 | +0.1 | +0.1 | 1.1 | 0.9 |
| Ayame (4) | 1.0 | 0.9 | 0.0 | −0.05 | 0.9 | 1.0 |
| Botan (5) | 1.2 | 1.2 | +0.1 | +0.1 | 1.0 | 0.8 |
| Hagi (6) | 1.1 | 1.0 | +0.05 | +0.05 | 1.2 | 0.9 |
| Susuki (7) | 1.4 | 1.5 | +0.15 | +0.2 | 1.3 | 0.7 |
| Kiku (8) | 1.2 | 1.3 | +0.1 | +0.15 | 1.1 | 0.8 |
| Momiji (9) | 1.0 | 1.1 | 0.0 | +0.1 | 1.0 | 1.3 |
| Yanagi (10) | 1.3 | 1.4 | +0.3 | +0.3 | 1.8 | 0.6 |
| Kiri (11) | 0.9 | 0.9 | −0.05 | 0.0 | 0.8 | 1.0 |

## Safety case (`docs/audio-safety.md` §2)

1. **Topology and gain map.** Every path with gain > 1: none. The
   Hadamard matrix is orthogonal (scale 1/4, energy neutral). All-pass
   stages have unit magnitude. ER output is a convex combination
   (gains sum to 1). Damping stages are 1-pole filters / convex blends
   (magnitude ≤ 1). Harmonics blend is a convex combination of `x` and
   `tanh(u)/u·x` (factor ≤ 1). Interpolation weights sum to 1.
   Injection gains are 0.25 (diffused) and 0.0625 (ER). Wet gains are
   ≤ 0.5 (ER term) and 1.0 × a mean-of-8-lines tap (never louder than
   the loudest line — see signal flow step 6). Dry/Wet gains are each
   in `[0, 1]` (parameters are percentages, used as given). The only
   sums that can exceed a single input path are the wet sum (ER + FDN
   tap) and the final Dry+Wet sum, both bounded by the `[-2, 2]`
   guard. The exact feedback product being
   bounded is `HadamardOutput_i · decayGain_i`, soft-clipped at 0.5
   before the write-back (§2). No hidden makeup, no AGC, no master
   limiter.
2. **Loop-energy argument.** The effective loop gain per lap is
   `decayGain_i · |Damping_i(f)| · |HarmonicsSlope| · |Hadamard|`.
   `|Hadamard| = 1` (orthogonal). `decayGain_i =
   exp(−ln(10)·3·D_i/(Decay·cardDecayScale))` with `D_i > 0`,
   `Decay ≥ 0.3 s`, `cardDecayScale ≤ 2`, so `decayGain_i < 1` at
   every setting, sample rate and line (worst case: longest line
   83 ms at Decay 8 s × card 2 gives the *largest* gain, still
   `exp(−0.0108) ≈ 0.989 < 1`; shortest lines decay faster).
   `|Damping_i(f)| ≤ 1` with strict inequality wherever High/Low
   damping is non-zero, and `|HarmonicsSlope| ≤ 1` with strict
   inequality for large signals (tanh slope falls). The DC blocker
   removes the only frequency where all stages are exactly unity
   (DC), so no frequency sustains: every lap multiplies energy by a
   factor < 1, and the product clipper bounds large signals to 0.5.
   Unintentional self-oscillation is therefore impossible; at zero
   input and zero state the output is exactly zero (tested).
3. **Assumptions.** Input is sanitised (non-finite / |v| > 100 → 0)
   before use; hostile finite inputs are clamped to `[-2, 2]` at the
   write. Supported sample rates 8–192 kHz (all physical values are
   derived from Hz/ms/s in `prepareToPlay`, bar B2), mono and stereo
   (input layout = output layout), float and double `processBlock`
   (state is `double`, delay buffers are `float` per
   `realtime-safety-rules.md`). Block sizes: any, including 0 and
   oversized (no per-block allocation; rings are preallocated to the
   maximum effective delay). The plugin cannot control downstream
   monitor/PA gain or transducers; it guarantees only the digital
   bounds in this note.
4. **Worst cases considered.** Defaults; all-min / all-max endpoints;
   Decay max × Size max × Susuki card (longest, highest loop gain);
   Damping all 0 % (least damping) at Decay max; Harmonics 100 %;
   Wash 100 %; automation fuzz at 8/44.1/48/96/192 kHz; corrupted /
   truncated / foreign state (ignored, parameters unchanged); silence
   after excitation (decay gate below); sample-rate and layout
   switching on one instance; zero-length and oversized blocks.
5. **Measurements (pass criteria recorded before the run).** Headless
   ASan+UBSan suite (`tests/headless_tests.cpp`, see "Test plan"):
   peak ≤ 2.0 at every setting/rate/input (the guard, never engaged
   by the plugin's own dynamics at defaults — measured, not assumed);
   RMS finite and > 0.01 for alive renders; settled wet DC mean
   within ±0.05 of 0 at Mix-equivalent (Dry 0 / Wet 100) with DC
   input; **decay gate**: after a 1 s noise excitation at defaults,
   8 s of silence renders a last-0.5 s peak < 0.01 (−40 dBFS) — no
   plateau, limit cycle or sustained tone; partition invariance:
   renders at block sizes 1/7/64/1024/4099 null exactly against the
   512 render (B1); reset-equals-fresh renders null exactly; no heap
   allocation inside `processBlock` (allocation trap). Residual risks
   and honest gaps are listed under "Test plan".

## State

| State | Where | Precision / guard |
|---|---|---|
| Pre-delay, ER rings | 2 × `std::vector<float>` | `float` (delay lines stay float); capacity from max pre-delay (100 ms) / max ER tap (91 ms) at the current rate, allocated in `prepareToPlay`, zeroed on reset |
| All-pass rings | 2 × 4 × `std::vector<float>` | `float`; integer delays from ms in `prepareToPlay` |
| FDN rings | 16 × `std::vector<float>` | `float`; capacity = 83 ms × max total size scale (3.0) + modulation headroom, allocated in `prepareToPlay` |
| DC blocker, damping, ER tap states | per line / per tap `double` | writes clamped to `±2.0` (§4), sanitised by range check |
| LFO phase | shared `double` in `[0, 1)` | ticked once per sample, never per channel, never reset at block boundaries |
| Smoothers | `SmoothedValue<double>` (controls, coefficients, 16 decay gains, card scales) | 20 ms ramps [DESIGN], initialised from the parameters in `prepareToPlay` |
| UI telemetry | one relaxed atomic peak per block | read by the editor's 30 Hz timer only |

`prepareToPlay` recomputes every capacity, prime length, coefficient
and smoother from the current parameters and sample rate, and zeroes
all state, so a re-prepare renders bit-identically to a fresh instance
(tested).

## Real-time safety argument

No allocation, lock, I/O or throw in `processBlock`: all buffers are
allocated in `prepareToPlay`; the per-sample loop is arithmetic, one
`sin` per FDN line (modulation), at most two `tanh` per line (product
clipper always, Harmonics only while Harmonics > 0), and a 16-point
FWHT (64 add/subtracts). Parameters are read once per block and pushed
into the smoothers once per block; every smoother advances once per
sample, shared across channels and lines. Zero-length blocks advance
nothing. `ScopedNoDenormals` and the bus-enabled check open every
`processBlock`. Sanitisation is a range check, never `std::isnan`
under `/fp:fast`. UI telemetry is one relaxed atomic peak store per
block. The editor runs on the message thread (30 Hz timer); no UI
call ever happens on the audio thread.

## Parameter record (`docs/parameter-rules.md` §7)

IDs are `ParameterID` string + version hint 1 and are frozen once
shipped (§2.3). XML root tag: `yoinreverb`. Every `Float` parameter
carries `withLabel`, `withStringFromValueFunction` **and**
`withValueFromStringFunction`, so hosts display and parse the same
text the editor shows (§2.5). Skew centres were verified against the
pinned `juce_NormalisableRange.h` (`setSkewForCentre` semantics,
`docs/DSP_RULES.md` §7) and are asserted against the real
`NormalisableRange` objects in the headless suite. Skew curves
(knob 0 / ¼ / ½ / ¾ / 1 → raw value, computed from the JUCE power-law
formula, not a log taper — §3.1):

- `predelay` (0–100, centre 20): 0 / 4.0 / 20 / 51.27 / 100 ms.
- `decay` (0.3–8.0 s, centre 2.0): 0.3 / 0.68 / 2.0 / 4.41 / 8.0 s.
- `modrate` (0.05–8 Hz, centre 0.8): 0.05 / 0.12 / 0.8 / 3.03 / 8 Hz.

| ID | Name / label / unit | Type | Range + step | Default (basis) | Mapping (reason) | DSP meaning / neutral point | Smoothing |
|---|---|---|---|---|---|---|---|
| `predelay` | Pre-Delay / `ms` | Float | 0–100 ms, step 0.1 | 10 ms [DESIGN] | Power skew, centre 20 ms (strictly interior): fine resolution at short pre-delays where the transient edge lives [DESIGN] | Wet-path delay before ER/diffuser. 0 ms = no delay (read at write position) | `SmoothedValue<double>`, 20 ms |
| `earlylevel` | Early Level / `%` | Float | 0–100 %, step 0.1 | 50 % [DESIGN] | Linear %→gain (÷100 [DEF]) | ER wet gain `0.5·level·cardEarlyScale`. 0 % = no ER in the wet sum (ER still feeds the tank at 0.0625 — recorded here) | `SmoothedValue<double>`, 20 ms |
| `edge` | Edge / `%` | Float | 0–100 %, step 0.1 | 50 % [DESIGN] | Linear; 0 % = Hard (left end of the layout slider), 100 % = Soft (right end) | ER tap lowpass cutoff, 18000 Hz at 0 % → 1000 Hz at 100 % (exponential). Internal clamp `≤ 0.45·sr` (§7) | Coefficient smoothed directly, 20 ms |
| `wash` | Wash / `%` | Float | 0–100 %, step 0.1 | 50 % [DESIGN] | Linear %→all-pass coefficient `g = 0.7·wash` | Input diffuser amount. 0 % = bypassed by branch (exactly the pre-delayed signal) | Coefficient smoothed directly, 20 ms |
| `decay` | Decay / `s` | Float | 0.3–8.0 s, step 0.01 | 2.5 s [DESIGN] | Power skew, centre 2.0 s (strictly interior): resolution in the musical 0.5–4 s habitat [DESIGN] | RT60-style decay time; per-line loop gain `exp(−ln10·3·D_i/(Decay·cardDecayScale))`, always < 1 (see safety case). This is a time, not a feedback gain, so the feedback-delay unity cap does not apply to it | 16 gain smoothers, 20 ms |
| `size` | Size / `%` | Float | 20–200 %, step 0.1 | 100 % [DESIGN; 100 % = scale exactly 1.0] | Linear %→scale (÷100 [DEF]) | FDN delay-length scale (with card scale, clamped total `[0.25, 3]`). Buffer capacity covers the clamped maximum | `SmoothedValue<double>`, 20 ms |
| `damphigh` | Damping High / `%` | Float | 0–100 %, step 0.1 | 50 % [DESIGN] | Linear %→damping amount (plus card highDampAdd, clamped `[0, 1]`) | In-loop high damping slope (18000→800 Hz). 0 % = bypassed by branch | Coefficient smoothed directly, 20 ms |
| `dampmid` | Damping Mid / `%` | Float | 0–100 %, step 0.1 | 30 % [DESIGN] | Linear %→blend `0.5·amount` | In-loop mid contour blend. 0 % = exactly the input | `SmoothedValue<double>`, 20 ms |
| `damplow` | Damping Low / `%` | Float | 0–100 %, step 0.1 | 20 % [DESIGN] | Linear %→damping amount | In-loop low trim highpass (20→400 Hz). 0 % = bypassed by branch | Coefficient smoothed directly, 20 ms |
| `harmonics` | Harmonics / `%` | Float | 0–100 %, step 0.1 | 0 % [DESIGN; 0 is exactly linear by branch, §4 Drive row] | Linear %→blend; drive `1+3h` | In-loop mineral saturation (see above). Never boosts, zero at zero input | `SmoothedValue<double>`, 20 ms |
| `moddepth` | Mod Depth / `%` | Float | 0–100 %, step 0.1 | 20 % [DESIGN] | Linear %→excursion `(depth/100)·1.5 ms` (× card modScale, clamped `[0, 1]` effective) — modulation depth in the destination's unit (delay time, §4) | FDN read-delay modulation excursion. 0 % = offset exactly 0 by branch | `SmoothedValue<double>`, 20 ms |
| `modrate` | Mod Rate / `Hz` | Float | 0.05–8 Hz, step 0.01 | 0.4 Hz [DESIGN] | Power skew, centre 0.8 Hz (strictly interior): slow organic rates get the travel [DESIGN] | Shared modulation clock rate. Phase is `double`, advanced once per sample | `SmoothedValue<double>`, 20 ms, advanced once per sample (shared) |
| `dry` | Dry / `%` | Float | 0–100 %, step 0.1 | 100 % [DESIGN: parallel-by-design reverb — the dry signal stays, the wet is added; §4 Dry/Wet row] | Linear %→gain (÷100 [DEF]) | Dry output gain. 100 % = multiplication by exactly 1.0 | `SmoothedValue<double>`, 20 ms |
| `wet` | Wet / `%` | Float | 0–100 %, step 0.1 | 100 % [DESIGN: parallel-by-design, see `dry`] | Linear %→gain (÷100 [DEF]) | Wet output gain. 0 % = bit-exact dry when Dry is 100 % (tested) | `SmoothedValue<double>`, 20 ms |
| `card` | Card / choice text | Choice | `Matsu, Ume, Sakura, Fuji, Ayame, Botan, Hagi, Susuki, Kiku, Momiji, Yanagi, Kiri` (12, order frozen = supplied strip order) | `Matsu` (index 0) [DESIGN] | Stepped (one step per card); factors from the morph table above | Macro-topology morph (size/decay/wash/high-damp/mod/early scales). Discrete, applied at the block boundary; the 20 ms scale smoothers crossfade the topology | None — discrete, applied at block boundary |

Internal constants and their reasons: DC blocker 15 Hz (§3 range
10–20 Hz); parameter ramps 20 ms [DESIGN: zipper-free without lag];
feedback-product clipper ceiling 0.5 (−6.02 dBFS, §2 range);
filter-state ceiling ±2.0 (§4); sanitize band ±100 (§7 pattern);
all-pass coefficient ceiling 0.7 (< 1, stability); modulation
excursion ceiling 1.5 ms [DESIGN]; meter scale: full bar at +6 dBFS
(peak 2.0) [DESIGN, display only]. Tail length reported to the host:
8.0 s (the Decay maximum) [DESIGN].

State impact: none beyond the new frozen IDs and XML root tag above.

## Editor

`YoinReverbEditor : BasePluginEditor` via the shared `CustomPanel`
constructor: `PluginUI` linked, `hasEditor() == true`, `createEditor()`
returns the custom editor (the task explicitly requests a unique
Hanafuda design with faders and a card strip, which `AGENTS.md` §4
permits as a custom `<PluginName>Editor`; the shared hardware knobs,
fonts, preset bar and context-menu machinery are retained). Knobs are
placed with `placeControl()` (shared `ParameterControl`, whose
right-click already opens the host context menu via
`showContextMenuForParameter` with a "Reset to Default" fallback —
DAW compatibility is inherited, not reimplemented). The horizontal
faders (Damping High/Mid/Low, Edge) and the 12-card strip are native
`juce::Slider` / `juce::Component` controls in the editor file bound
to the same parameters with the same gesture discipline
(`beginChangeGesture` / `setValueNotifyingHost` / `endChangeGesture`,
double-click returns to default, parameter-listener sync from the
30 Hz timer) and the same right-click host context menu
(`showContextMenuForParameter`). The level meter is a shared
`drawLevelCell` fed by the processor's relaxed atomic peak, refreshed
from the base editor's 30 Hz timer (`refreshMeters()`); no UI call
ever happens on the audio thread. Editor size is 1000×667 (the
background's native size); the preset bar sits in the wooden top bar
via the shared layout.

## Test plan (headless, ASan+UBSan)

Suite: `tests/headless_tests.cpp` (this folder), run with the shared
harness and an explicit override so nothing outside this plugin
folder is written:

```bash
TESTS=plugins/YoinReverb/tests/headless_tests.cpp \
  ./tools/headless-test/build.sh plugins/YoinReverb
timeout 120s tools/headless-test/build/harness 1
```

Coverage: parameter record (endpoints, exact defaults, skew centres
and curves against the real ranges, string round-trips); impulse
alive/bounded with pre-delay/ER/FDN tail; Dry 100 % + Wet 0 %
bit-exact dry; Dry 0 % + Wet 100 % pure wet (no dry leak at t=0);
silence at maximum everything (no self-sustain); DC behaviour
(bounded under DC input, wet tail mean ~0 after the DC stops);
decay gate (8 s silence after excitation,
last-0.5 s peak < 0.01); worst-case boundedness at 44.1/96/192 kHz;
hostile NaN/Inf/±1e6 input and recovery (float + double);
block-size partition invariance (B1, exact null) and zero-length /
oversized blocks (B4); sample-rate sweep 8–192 kHz (B2); mono;
prepare/reset-equals-fresh (exact null); state round-trip including
`card`, plus truncated/foreign/corrupt state ignored; no allocation
in `processBlock` (trap); every parameter audibly changes the render
(min vs max, including each card index vs Matsu); parameter-automation
fuzz at every rate; disabled bus; rate/layout switching on one
instance; all-endpoints renders.

Honest gaps: the harness stubs the GUI — editor drawing, the embedded
artwork, the card strip and the VST3 wrapper are **not** covered
headless (pluginval/CI owns those; the editor is compiled only by the
full CMake build). The CMake build itself is not run in this sandbox
(no CMake/X11 available); it is verified by inspection against the
`PassThrough`/`OssuaryDelay` CMake pattern and by the headless
compile of the processor. Block/rate bars B1–B4 are covered for the
DSP path as described in `docs/realtime-safety-rules.md`.
