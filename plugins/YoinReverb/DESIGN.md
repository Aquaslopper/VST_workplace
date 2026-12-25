# YoinReverb — design note, safety case and parameter record

Written before any `.cpp` (`docs/agent-workflow.md` §5). This file is the
per-plugin parameter record required by `docs/parameter-rules.md` §7, and
the safety case required by `docs/audio-safety.md` §2. All files for this
plugin live in `plugins/YoinReverb/`; the headless suite lives in
`tests/` inside this folder.

## Provenance of the design (honest limits)

The task description specifies the sound (pre-delay / 24-tap early
reflections, Schroeder input diffusers under a `Wash` control, a
16-channel prime-length FDN with a Hadamard matrix, in-loop 3-band
damping, asynchronous modulated read pointers with cubic interpolation,
a `Mineral` in-loop saturation, and twelve Hanafuda macro cards) and
asks for a UI matching a reference image 1:1. **No reference image was
present in the task message or the workspace**, and the image generator
was attempted three times and failed each time. This plugin therefore
does **not** claim to match an unseen image. The editor layout below is
recorded as a layout spec derived from the written description (card
deck strip, knob groups, labels, palette); if the original reference
image is supplied later, the editor zone coordinates in
`YoinReverbEditor.cpp` are the single place to adjust. The shared
hardware controls, fonts and preset bar are retained either way
(`AGENTS.md` §4 custom-editor path, explicitly requested by the task:
unique design in `<PluginName>Editor.{h,cpp}`).

## What it is

A stereo algorithmic reverb ("damp washi receiving ink"): dry signal
pauses in a pre-delay buffer, strikes a discrete 24-tap early-reflection
lattice, diffuses through stereo Schroeder all-pass chains, then blooms
in a 16-line Feedback Delay Network (FDN) whose lines scatter through
an orthogonal Hadamard matrix every sample. Every line carries DC
blocking, 3-band damping, `Mineral` saturation and a feedback-product
soft-clipper inside its loop, and its read pointer wanders on its own
slow LFO with tap-clamped cubic interpolation.

Signal flow (per sample, canonical order adapted to the FDN,
`docs/DSP_RULES.md` §§1–5):

1. **Pre-delay** — stereo ring, linear interpolation (weights sum to 1,
   never boosts; §5). Delay `0–200 ms` from the `Pre-Delay` knob. The
   dry path is *not* delayed; pre-delay lives in the wet path only.
2. **Early reflections** — mono sum of the pre-delayed signal feeds one
   ring; 24 taps at fixed physical delays (1.7 ms … 85.3 ms, unevenly
   spaced [DESIGN table in code]), alternating polarity, gains
   `0.09·exp(−i/8.5)` (Σ|g| ≈ 0.76 before the pan law), per-tap 1-pole
   low-pass (brightness falls with tap order), constant-power pan law
   plus an ITD offset of up to 0.6 ms toward the pan side. The lattice input passes through its own 15 Hz DC blocker (it is feedforward, so without one a DC input would reach the output through the tap sum). ER output is
   scaled by the `Early` dB gain (0 to ×2.0, exactly 0 at −48 dB by branch)
   × the card's ER factor and clamped to ±2.
3. **Input diffusers** — two Schroeder all-pass stages per channel
   (prime delays 157/277 samples L, 197/331 R at the 44.1 kHz reference,
   coefficient 0.75). `Wash` crossfades between the dry pre-delayed
   signal (exact by branch at 0 %) and the diffused signal; all-pass
   states run continuously so re-enabling never clicks. All-pass
   magnitude response is flat (energy neutral).
4. **FDN input injection** — the diffused stereo pair is injected into
   all 16 lines through two orthogonal ±1 sign patterns (Hadamard
   basis columns 1 and 2) scaled by 1/4, which preserves
   `L² + R²` energy exactly.
5. **FDN loop, per line i (16 prime lines)** — base lengths are the
   distinct primes 1559, 1613, 1663, 1753, 1823, 1907, 1993, 2053, 2129,
   2213, 2311, 2399, 2473, 2579, 2687, 2791 samples at 44.1 kHz
   (35.4–63.3 ms; primality verified, distinct primes are pairwise
   coprime), scaled by `Size` × card length factor × sr/44100:
   1. Read the ring with Catmull-Rom cubic fractional interpolation,
   **clamped to the min/max of the four taps** — cubic smoothness as
   described for the plugin, but the read can never exceed the stored
   samples (`docs/DSP_RULES.md` §5). JUCE's `DelayLine` Lagrange3rd
   cannot guarantee that clamp (its negative lobes overshoot), which is
   why the rings here are preallocated `float` vectors written only in
   `prepareToPlay`. The read delay also carries line *i*'s asynchronous
   modulation: `depth = Modulation × cardModScale × 3.0 ms` [DESIGN max
   excursion], additionally capped per line at 25 % of that line's own
   length so the shortest lines at minimum Size never rail into the
   clamp, × sin(phase_i), phase_i advancing once per sample at its own
   fixed slow rate (0.13–0.73 Hz, mutually incommensurate [DESIGN]).
   Final read delay clamped to `[2, capacity−3]`.
   2. 1st-order DC blocker, 15 Hz (§3), states clamped to ±2 (§4).
   3. Three-region damping (§III of the description), all inside the
      loop, in **series**: a low shelf at `Low` Hz (the signal minus
      0.45× its 1-pole LP estimate, so the low band is trimmed to ×0.55
      = −5.19 dB/pass [DEF] and bass cannot pool), then two cascaded
      1-pole LP sections at `Damping` Hz giving the mid-body shoulder
      and the high-frequency slope. The series form is deliberate: every
      section has magnitude ≤ 1 at every frequency (one-pole LP; the
      complementary shelf `1 − 0.45·LP`), so their cascade can never
      exceed unity. A parallel band split was measured to bump above
      unity near the crossover (`|B(2−B)| > 1` for a phase-lagged
      one-pole B) and to sustain a clipper-bounded limit cycle at
      maximum decay; the series form removes that path by construction.
      Effective `Low` is clamped to `≤ 0.5 × Damping` and both cutoffs
      to `≤ 0.45·sr` (§7) — an internal clamp narrower than the knob
      ranges, documented per `parameter-rules.md` §2.4. States ±2.
   4. `Mineral` saturation blend (only while > 0, exact linear branch
      at 0 %): `(1−p)·x + p·tanh((1+7p)·x)/(1+7p)` — odd function, never
      boosts, zero at zero input, no DC generated.
   5. Decay gain `g_i = 10^(−3·D_i/T)` with `D_i` the line's current
      delay in seconds and `T = Decay × cardDecayScale` (the −60 dB
      time [DEF]). `g_i ∈ (0, 1)` for every finite setting (see the
      loop-energy argument below). Computed per sample from the
      per-sample smoothed `Decay`, so block size cannot change the
      trajectory (bar B1).
   6. Soft-clip the feedback **product** (§2):
      `0.5·tanh(g_i·x / 0.5)`, static ceiling 0.5 (−6.02 dBFS [DEF]),
      slope ≤ 1 everywhere. No AGC, no parameter warping: `Decay` means
      what it says at every `Size`/card.
6. **Hadamard scattering** — the 16 clipped products pass through a
   Sylvester Hadamard matrix implemented as a 4-stage butterfly
   (64 add/subtracts), scaled by 1/4: orthogonal, norm-preserving
   (energy neither created nor destroyed). Sum with the injection
   vector, clamp the write to [−2, 2], write to the ring.
7. **Wet taps** — even lines summed to L, odd lines to R, each divided
   by √8 (the uncorrelated-sum normalisation), sanitised and clamped
   to ±2. Wet = ER + FDN taps, clamped to ±2.
8. **Mix / Output / guard** — output `(1−Mix)·dry + Mix·wet`, both ends
   exact by branch (0 % bit-exact dry, 100 % pure wet), × Output gain,
   then the mandatory final per-sample hard clamp **[−2.0, 2.0]**
   (`AGENTS.md` §7). No tanh or gain cut hides on the master bus; the
   only `tanh` calls are the in-loop product clipper and `Mineral`.
   Mono buses output the L sum (mix-0 exactness is trivially preserved);
   the FDN still runs in stereo internally from the duplicated input.

### Gain / energy map (every path with gain > 1)

- `Mineral` drive `1+7p` (max 8× ≈ +18.06 dB [DEF]) exists only *inside*
  the shaper argument; the shaper output `tanh((1+7p)x)/(1+7p)` never
  exceeds `|x|`, and the blend with `(1−p)·x` never boosts. [DESIGN curve]
- `Output` up to +12 dB after the mix, before the [−2, 2] guard: the
  only user gain above unity on the master path, as labelled.
- Cubic interpolation: clamped to the tap range, gain ≤ 1 (§5).
- Everything else is ≤ unity by construction except the labelled
  `Early` level itself (≤ ×2.0 = +6 dB, × card ≤ 1.15): Hadamard
  (orthogonal), injection patterns (energy preserving), decay gains
  (< 1, below), damping cascade (shelf ≤ 1, LP sections ≤ 1), and the
  ER tap sum ≈ 0.76 × pan law ≤ 1 before the Early gain.
- Wet-bus worst case before the guard is therefore bounded by the
  ±2 write/state clamps and the 0.5 product-clip ceiling per line;
  sustained-input peaks are *measured* in the suite, not assumed.

### Loop-energy argument (why no self-oscillation, at any setting)

One lap around the FDN is `v → H/4 · clip(g ⊙ damp(v))` plus injection.
`H/4` is orthogonal (spectral norm 1). The product clipper is
nonexpansive and amplitude-capped at 0.5 per line. Damping is a series
cascade whose every section has magnitude ≤ 1 at all frequencies (above),
with states clamped ±2. Interpolation cannot boost (tap clamp). So the
lap gain satisfies
`‖lap‖ ≤ max_i g_i`. With `g_i = 10^(−3·D_i/T)`, `D_i ≥ 1559/44100 ×
0.25 (Size min) × 0.8 (card min) = 7.1 ms` and `T ≤ 12 s × 1.30 (card
max) = 15.6 s`, the largest possible gain is at the longest effective
line, `D = 2791/44100 × 2.0 × 1.20 = 152 ms`, `T = 15.6 s`: `g = 0.935`.
Every lap therefore contracts energy by at least ×0.935 in the worst
corner and far more elsewhere; with the input silent the tail decays
to silence (measured in the suite at default and extreme settings).
The 0.5-ceiling clipper additionally bounds circulating amplitude even
for hostile inputs, and the ±2 write clamp bounds ring content.

### Twelve cards (macro morphs)

`Card` is a 12-way `AudioParameterChoice` (order frozen, §2.3):
Jan Matsu (Pine & Crane), Feb Ume (Plum & Bush Warbler), Mar Sakura
(Cherry & Nightingale), Apr Fuji (Wisteria & Cuckoo), May Shōbu (Iris
& Bridge), Jun Botan (Peony & Butterflies), Jul Hagi (Bush Clover &
Boar), Aug Susuki (Pampas & Moon), Sep Kiku (Chrysanthemum & Sake Cup),
Oct Momiji (Maple & Deer), Nov Yanagi (Willow & Rain), Dec Kiri
(Paulownia & Phoenix). Each card scales six internal quantities —
line-length, decay time, damping Hz, modulation depth, Wash offset,
ER level — per this table [DESIGN; Jan/Nov/Aug rows follow the task
description verbatim in intent: Jan tight/bright/crisp ER, Nov wide
diffusers/deep drift/dark tail, Aug long saturated tail]:

| Card | len | decay | damp | mod | washAdd | early |
|---|---|---|---|---|---|---|
| Jan Matsu | 0.85 | 0.80 | 1.30 | 0.50 | −0.20 | 1.15 |
| Feb Ume | 0.90 | 0.85 | 1.15 | 0.60 | −0.10 | 1.10 |
| Mar Sakura | 0.95 | 0.90 | 1.10 | 0.70 | 0.00 | 1.05 |
| Apr Fuji | 1.00 | 1.00 | 1.00 | 0.80 | 0.05 | 1.00 |
| May Shōbu | 1.00 | 1.05 | 0.95 | 0.90 | 0.10 | 0.95 |
| Jun Botan | 1.05 | 1.10 | 0.85 | 1.00 | 0.15 | 0.90 |
| Jul Hagi | 1.10 | 1.15 | 0.80 | 1.10 | 0.15 | 0.85 |
| Aug Susuki | 1.15 | 1.30 | 0.70 | 1.20 | 0.20 | 0.80 |
| Sep Kiku | 1.05 | 1.00 | 0.90 | 0.85 | 0.10 | 0.95 |
| Oct Momiji | 1.00 | 0.95 | 1.00 | 0.75 | 0.05 | 1.10 |
| Nov Yanagi | 1.20 | 1.25 | 0.45 | 1.90 | 0.30 | 0.65 |
| Dec Kiri | 1.10 | 1.20 | 0.75 | 1.30 | 0.20 | 0.85 |

Card factors are discrete-parameter crossfades: six
`SmoothedValue<double>` factor smoothers ramp 0.5 s [DESIGN] from the
previous card to the new one, advanced once per sample. Length changes
therefore glide (read delays move continuously, never jump).

### State

| State | Where | Precision / guard |
|---|---|---|
| Pre-delay, ER, diffuser, FDN rings | preallocated `float` vectors | float (delay lines stay float, `realtime-safety-rules.md`); sizes from sr in `prepareToPlay` only. FDN capacity = longest prime × Size max (2.0) × card max (1.20) × sr/44100 + modulation headroom + 4 |
| DC blocker, damping, ER tap, all-pass history | `double` states | writes clamped ±2 (§4); sanitised range check before use (§7) |
| Modulation phases (16) | shared `double` in [0,1) | advanced once per sample, never per channel/block |
| Smoothers | `SmoothedValue<double>` ×11 + 6 card factors | 20 ms ramps (card 500 ms) [DESIGN], seeded from parameters in `prepareToPlay` |
| Display telemetry | per-line level peaks + wet L/R peaks, `std::atomic<float>` ×18 | relaxed stores once per block; editor applies ballistics and repaints at 30 Hz |

`prepareToPlay` reallocates for the actual sample rate, zero-fills every
ring, resets all recursive state and phases, and re-seeds every smoother
from the current parameter values, so re-prepare renders bit-identically
to a fresh instance (tested). Reported latency is 0: the dry path is
undelayed and pre-delay exists only inside the wet path.

## Real-time safety argument

No allocation, lock, I/O or throw in `processBlock`: all rings are
allocated in `prepareToPlay`; the per-sample loop is arithmetic plus a
bounded number of `exp`/`tanh`/`sin` evaluations (16 lines). Parameters
are read once per block (`AudioParameterFloat::get()` is the atomic load
in the pinned JUCE source) and pushed into smoothers once per block;
every smoother advances once per sample. Zero-length blocks advance
nothing. `ScopedNoDenormals` and the bus-enabled check open every
`processBlock`. Sanitisation is a range check
(`v >= -100.0 && v <= 100.0`, else 0), never `std::isnan` under
`/fp:fast` (§7). UI telemetry is one relaxed atomic peak store per
block, read by the editor's 30 Hz timer.

## Parameter record (`docs/parameter-rules.md` §7)

IDs are `ParameterID` string + version hint 1, frozen once shipped
(§2.3). XML root tag: `yoinreverb`. Every `Float` parameter carries
`withLabel`, `withStringFromValueFunction` **and**
`withValueFromStringFunction`, so hosts display and parse the same text
the editor shows (§2.5). Skew centres are strictly interior and were
computed from the pinned `juce_NormalisableRange.h` semantics
(`docs/DSP_RULES.md` §7); the suite asserts them against the real
`NormalisableRange` objects, including the ¼/¾ knob-travel values below.

| ID | Name / label / unit | Type | Range + step | Default (basis) | Mapping (reason) | DSP meaning / neutral point | Smoothing |
|---|---|---|---|---|---|---|---|
| `predelay` | Pre-Delay / `ms` | Float | 0–200 ms, step 0.1 | 15 ms [DESIGN] | Power skew, centre 40 ms: 0/¼/½/¾/1 → 0 / 8.0 / 40 / 102.5 / 200 ms. Resolution at short, transient-clearing times [DESIGN]. Not a log taper (§3.1) | Wet-path pre-delay ring delay. 0 ⇒ most recent sample | `SmoothedValue<double>` 20 ms |
| `early` | Early / `dB` | Float | −48…+6 dB, step 0.1 | −5 dB [DESIGN] | Linear in dB (§4 Gain row): gain target `10^(dB/20)` clamped [0, 2.0]; −48 dB is exactly 0 by branch in the mapping, so the lattice can be fully silenced | ER lattice level × card factor (≤1.15 internal); smoother works on the linear gain | 20 ms |
| `size` | Size / `%` | Float | 25–200 %, step 0.1 | 100 % [DEF: unity scale] | Linear in % (a ratio) | Multiplies all 16 prime lengths (× card length). Internal read clamp keeps delays inside capacity | 20 ms |
| `decay` | Decay / `s` | Float | 0.3–12 s, step 0.01 | 3.2 s [DESIGN] | Power skew, centre 2.5 s: 0/¼/½/¾/1 → 0.3 / 0.71 / 2.5 / 6.15 / 12 s. Resolution at musical decay times [DESIGN] | −60 dB time T in `g_i=10^(−3D/T)` (× card factor, effective max 15.6 s; loop still contractive, see above) | 20 ms |
| `wash` | Wash / `%` | Float | 0–100 %, step 0.1 | 70 % [DESIGN] | Linear %→blend; card adds −0.20…+0.30, clamped 0–1 internally (documented clamp) | Diffuser crossfade. 0 % ⇒ exact dry-into-FDN by branch | 20 ms |
| `damping` | Damping / `Hz` (`kHz` ≥ 1000) | Float | 400–18000 Hz, step 1 | 6000 Hz [DESIGN] | Power skew, centre 4000 Hz: 0/¼/½/¾/1 → 400 / 1136 / 4000 / 9509 / 18000 Hz | In-loop damping: two cascaded 1-pole sections at this corner (mid shoulder + HF slope), magnitude ≤ 1 everywhere. Internal clamp ≤0.45·sr and × card factor 0.45–1.30 (documented clamps, §2.4) | Coefficient from smoothed Hz, 20 ms |
| `low` | Low / `Hz` | Float | 20–500 Hz, step 0.1 | 120 Hz [DESIGN] | Power skew, centre 100 Hz: 0/¼/½/¾/1 → 20 / 33.3 / 100 / 248.2 / 500 Hz | In-loop low shelf corner; low band trimmed ×0.55/pass by the complementary shelf. Internal clamp ≤0.5×Damping and ≤0.45·sr (§2.4) | Coefficient from smoothed Hz, 20 ms |
| `modulation` | Modulation / `%` | Float | 0–100 %, step 0.1 | 50 % [DESIGN: clearly audible drift at default, stoppable at 0] | Linear %→depth; max excursion 3.0 ms [DESIGN] × card 0.5–1.9, additionally capped per line at 25 % of the line length (documented internal clamp, §2.4) so reads stay in-ring | Per-line asynchronous delay drift at 0.13–0.73 Hz [DESIGN] (destination unit: ms of delay time). 0 ⇒ exact branch, no drift | Depth 20 ms |
| `pigment` | Mineral / `%` | Float | 0–100 %, step 0.1 | 0 % [DESIGN; 0 is exactly linear by branch] | Linear %→blend; drive `1+7p` (max 8× ≈ +18.06 dB into the shaper [DEF]) [DESIGN curve] | In-loop saturation before the Hadamard. Never boosts, zero at zero input | 20 ms |
| `card` | Card / choice text | Choice | `Jan - Matsu (Pine & Crane)`, `Feb - Ume (Plum & Bush Warbler)`, `Mar - Sakura (Cherry & Nightingale)`, `Apr - Fuji (Wisteria & Cuckoo)`, `May - Shobu (Iris & Bridge)`, `Jun - Botan (Peony & Butterflies)`, `Jul - Hagi (Bush Clover & Boar)`, `Aug - Susuki (Pampas & Moon)`, `Sep - Kiku (Chrysanthemum & Sake Cup)`, `Oct - Momiji (Maple & Deer)`, `Nov - Yanagi (Willow & Rain)`, `Dec - Kiri (Paulownia & Phoenix)` (12, order frozen) | Jan (index 0) [DESIGN] | Stepped, one step per choice | Macro morph table above; crossfade 500 ms | None — discrete, factor smoothers crossfade |
| `mix` | Mix / `%` | Float | 0–100 %, step 0.1 | 35 % [DESIGN: parallel-by-design send-style default for a reverb; §6 insert rule does not apply because the dry path is the point] | Linear crossfade | `(1−Mix)·dry + Mix·wet`, ends exact by branch (0 % bit-exact dry tested, 100 % pure wet) | 20 ms |
| `output` | Output / `dB` | Float | −12…+12 dB, step 0.1 | 0 dB [DEF: unity] | Linear in dB (§4 Gain row) | Post-mix gain before the [−2, 2] guard. 0 dB is exactly ×1.0 | 20 ms |

Internal constants and reasons: DC blocker 15 Hz (§3 range 10–20 Hz);
product-clip ceiling 0.5 (§2 range); damping low trim 0.55; modulation
max 3.0 ms (per-line capped at 25 % of line length) and per-line rates
0.13–0.73 Hz [DESIGN: audible hand-tremor drift without seasick chorus
pitch wobble at musical decays]; parameter ramps 20 ms,
card crossfade 500 ms [DESIGN]; state ceiling ±2.0 (§4); sanitize band
±100 (§7 pattern); all-pass coefficient 0.75 [DESIGN]; ER tap table and
gains [DESIGN, normalised Σ|g| ≈ 0.76]; meter full bar at +6 dBFS
(peak 2.0) [DESIGN, display only].

State impact: none beyond the new frozen IDs and XML root tag above.

## Editor

`YoinReverbEditor : BasePluginEditor` via the shared `CustomPanel`
constructor: `PluginUI` linked, `hasEditor() == true`, `createEditor()`
returns the custom editor (the task explicitly requests a unique
Hanafuda design in `<PluginName>Editor`; `AGENTS.md` §4 permits this
custom-editor path while the shared hardware controls, Satoshi fonts
and preset bar are retained — the same pattern as `OssuaryDelay`).

**DAW / right-click compatibility:** every parameter is placed with
`placeControl()` (shared `ParameterControl`). Its slider intercepts
popup-menu mouse buttons and calls
`BasePluginEditor::showContextMenuForParameter`, which shows the
host-provided parameter context menu when the host supplies one
(`getHostContext()->getContextMenuForParameter`, plus *Reset to
Default*) and falls back to a *Reset to Default* menu otherwise. The
`Card` choice knob takes the same path (stepped slider). No custom
slider, switch or menu code exists in the editor, so right-click
behaviour is identical to the shared base editor on every control.

Layout (920 × 700, header/preset bar from the shared base): a strip of
twelve Hanafuda card paintings across the top (artwork in `paint()`,
behind the controls; the currently drawn card — read from the `card`
parameter on the message thread — is ringed in vermillion and named
under the strip at 14 pt), then two live instruments, then a 6 × 2 grid
of hardware rotary knobs (`PRE-DELAY / EARLY / SIZE / DECAY / WASH /
DAMPING` over `LOW / MODULATION / MINERAL / CARD / MIX / OUTPUT`):

- **Live FDN field** — sixteen hexagons in a ring around a central
  Hadamard node, spokes showing the cross-feed. Each hexagon's fill is
  driven by that delay line's real per-block peak level, published by
  the processor as relaxed atomics (`getLineLevel`) and smoothed with
  editor-side ballistics in the 30 Hz `refreshMeters()`. This is a
  picture of the actual network state, not decoration.
- **Stereo out meters** — per-channel vertical bars with peak-dB
  readouts from the processor's wet L/R peak atomics, so the stereo
  image (or a collapse to one side) is visible at a glance.

Fonts are sized for legibility at these panel sizes (card months
10 pt, panel titles 13.5 pt, hex numbers 12.5 pt bold, meter labels
19 pt bold; knob labels use the shared base editor's sizes). Artwork
(card motifs, moon glow) is drawn in `paint()` behind the child
controls and never mimics a control. Kanji glyphs are deliberately
not drawn: the shared Satoshi fonts are Latin-only in this repo, so
romaji/English labels are used to avoid missing-glyph boxes.

## Test plan (headless, ASan+UBSan)

Suite: `tests/headless_tests.cpp` (this folder), run through the shared
harness with an explicit `TESTS=` override so the suite file stays
inside this plugin folder:

```bash
TESTS=plugins/YoinReverb/tests/headless_tests.cpp \
  ./tools/headless-test/build.sh plugins/YoinReverb
timeout 300s tools/headless-test/build/harness 1
```

Coverage: parameter record (count, endpoints, exact defaults, skew
centres and ¼/¾ curve values against the real ranges, string
round-trips, 12-choice card list/default); pre-delay/ER presence on an
impulse (energy arrives after the pre-delay, silent before it);
mix-0 bit-exact dry; silence-in ⇒ silence-out at 100 % everything
(including every card); DC settle at shortest lines; decay-to-silence
after excitation at default and at max-decay/November settings (RMS in
the final second below a recorded threshold, no plateau, no limit
cycle); per-card renders all bounded and mutually different
(Jan brighter/less modulated than Nov measured on the same probe);
worst-case boundedness at 44.1/96/192 kHz (peak **and** sustained RMS
reported); hostile NaN/Inf/±1e6 input and recovery; block-size
partition invariance (B1, including interleaved zero-length blocks);
zero-length and oversized blocks (B4); sample-rate sweep 8–192 kHz
(B2); float + double paths; prepare/reset-equals-fresh; card-switch
click/boundedness across the crossfade; state round-trip incl. card
index, corrupt/truncated state ignored; automation fuzz at every rate;
mono layout; no-allocation trap inside `processBlock`; stereo balance
(L/R RMS within 3 dB for uncorrelated noise on Jan/Aug/Nov and for
identical-channel input); modulation audibility (0 % vs 100 % tail
relative difference > 0.25); Early-as-dB behaviour (ER-window RMS at
−48 dB < 45 % of −5 dB, at +6 dB > 115 % of −5 dB); damping audibility
(tail HF energy ratio at 400 Hz < 60 % of that at 18000 Hz).

Honest gaps: the harness stubs the GUI — editor drawing, the card
strip painting and the VST3 wrapper are **not** covered headless
(pluginval/CI owns those; right-click behaviour is inherited from the
shared base editor, see above). A full CMake build could not be
completed in the authoring sandbox (CMake configure itself succeeded
in fetching the pinned JUCE, but the sandbox lacks `pkg-config` and
the X11/freetype development headers JUCE's Linux GUI modules need);
both plugin translation units were instead compiled to objects against
the real pinned JUCE headers with `-Wall -Wextra -Wshadow` and no
warnings, and the headless harness compiles `PluginProcessor.cpp` for
real under ASan+UBSan. No listening test was possible in the sandbox.
