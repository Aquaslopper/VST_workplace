# YoinReverb — Design Note

Status: **draft for user review.** Implementation exists and passes the headless suite.
The design gate (`docs/agent-workflow.md` §5) is met only after the open questions in §9
are answered. Values tagged **[DESIGN]** are per-plugin decisions with no external source.
Values tagged **[OPEN]** are placeholders the user has not specified.

Basis tags follow `docs/parameter-rules.md` §1: **[REPO]**, **[SRC]**, **[DESIGN]**, plus
**[DEF]** for definitions and **[JUCE]** for framework mechanics.

---

## 1. Scope

- New stereo VST3 reverb, `plugins/YoinReverb/`, PLUGIN_CODE `Yoin`, manufacturer `Aplp`.
- Parallel dry/wet design (`AGENTS.md` §6 allows this when parallel by design; the mix is
  defined in §5, parameters `Dry` and `Wet`).
- **No APVTS.** Parameters are plain `juce::AudioParameterFloat` / `AudioParameterChoice`
  objects added with `addParameter`. Adding an APVTS requires explicit user instruction
  (`AGENTS.md` §4/§5). If the user wants one, stop and ask first.
- Custom editor: the layout uses a 12-card strip and an FDN graphic, which the shared
  controls do not cover. This is permitted by `AGENTS.md` §4 for custom controls. Shared
  `HardwareLookAndFeel` is still used for knobs and sliders.

## 2. Conflict resolution: the twelve cards

The description says the twelve cards "dynamically reconfigure parameters" for macro-topology
morphing. The instructions forbid inventing mappings beyond the description. The description
names **no** card-to-parameter values, so the resolution is:

1. Cards are a **topology selector**, not a set of hidden knob values. Each card names one
   configuration of the *structural* choices the description does name: the FDN cross-feed
   matrix (paired vs full Hadamard), the FDN length scale, and the Edge / Wash / Harmonics /
   High-damping / Modulation-depth multipliers.
2. The **numeric values** in the card table (§6) are **[OPEN] placeholders**. They were chosen
   to make the cards audibly distinct so the morph can be tested. They are not user-specified.
   Keep them, replace them, or delete the morph; see §9, question 1.
3. Card names are the twelve hanafuda-style labels read from the supplied image. The
   plant-to-month association is from visual identification of the images, not from a source.
4. Card switching is a morph: every card-driven value is smoothed and the matrix choice is
   crossfaded. No card switch is a hard jump in the audio path.
5. The two selectors are `Early Card` and `Tail Card`, so the early and late morphs can differ.

## 3. Signal flow

```
input L/R
  -> Pre-Delay (0–200 ms, Lagrange3rd delay line)
  -> Early reflections: 24 taps, L/R offset (ITD), shared Edge low-pass, Early Level
  -> Wash diffuser: 4 nested Schroeder all-passes (per channel, delays 4.7/6.1/8.3/10.9 ms)
  -> 16-line FDN feedback loop (see §4)                       ← tail
  -> Dry/Wet mix: dry * Dry + wet * Wet (linear sum, no compensation)
  -> output clamp to [-2.0, 2.0]
```

Feedback-loop order inside each FDN line (per `docs/DSP_RULES.md`): read (Lagrange3rd, wandering)
→ DC blocker (15 Hz) → band-limit (12 kHz) → low cut → mid cut → high cut → soft clip (in-loop
clipper, §4) → cross-feed matrix → write.

## 4. FDN loop

- **16 lines** with prime-based lengths. Base lengths `kBasePrimeMs` = 23.1 … 75.9 ms,
  each rounded to the next prime number of samples. **[DESIGN]** the values; the prime-ness
  is [DEF].
- **Size** scales all lengths by `0.5 + Size`, i.e. 0.5×–1.5×. **[DESIGN]** range.
- **Cross-feed matrix:** each steady-state matrix is orthogonal. Card `tailCross = 0` selects
  eight 2×2 Hadamard pairs; `tailCross = 1` selects the full 16-point Hadamard. Card changes
  crossfade between the two outputs (convex blend, non-expansive). **[DESIGN]**: an earlier
  version used `αH + (1−α)I`, which is only a contraction and made the decay run too fast
  (≈−2.5 dB/lap for the −1 eigenmodes, measured). Orthogonal matrices fix this.
- **Decay** is mid-band RT60 (1 kHz). It is realised by the per-line loop gain set from the
  line's delay length. Tested: one Decay length gives −57 to −70 dB at 1 kHz for both matrix types.
- **In-loop soft clipper ("Mineral Pigment"):** asymmetric `tanh` with separate positive and
  negative ceilings; positive ceiling `kLoopCeiling` = 0.5 (−6 dBFS) **[DESIGN]**. Harmonics applies asymmetry: the negative ceiling is
  `0.5 × (1 − 0.3 × Harmonics)` **[DESIGN]** (depth 0.3 is a DESIGN value). Every feedback
  loop has a soft clipper (`docs/DSP_RULES.md`).
- **Damping, inside the loop, cut-only:**
  - Low: subtract `cutLow × lowpass(250 Hz)`, cutLow = 0.5 × DampLow.
  - Mid: subtract `cutMid × bandpass(1 kHz, Q 0.71)`, cutMid = 0.5 × DampMid.
  - High: subtract `cutHigh × (x − lowpass(4 kHz))`, cutHigh = 0.5 × DampHigh × card HF multiplier, clamped to [0, 1].
  All cut amounts are in [0, 0.5], so the damping never boosts and never reaches unity gain.
  **Deviation:** the description says "low shelf / mid contour / high shelf". The code is
  cut-only subtraction, not shelving boosts. See §8.
- **Asynchronous wandering LFO:** each line has two sine LFOs (phase offsets 0.37·i, 1.13·i),
  mixed 1 : 0.5. Read pointers are offset by `Depth × 2 ms × wander`, clamped to
  [2 samples, max read]. Interpolation is Lagrange3rd (cubic) **[JUCE]**. Depth max 2 ms **[DESIGN]**.
  Rate range 0.05–2.0 Hz, default 0.3 Hz **[DESIGN]**.
- **Bounds:** every state is sanitised (`sanitiseState`) against NaN/Inf; all filters are
  TPT one-poles/bandpass with cutoff ≤ 0.45·SR (`AGENTS.md` §7).

## 5. Parameter records (`docs/parameter-rules.md` §7)

All parameters are plain JUCE parameter objects. None uses APVTS. IDs are version 1.

| ID | Label / unit | JUCE type | Range, step | Default (basis) | Mapping | DSP meaning | Smoothing |
|---|---|---|---|---|---|---|---|
| `predelay` | Pre-Delay / ms | Float | 0–200 ms, 0.1 | 20 ms **[DESIGN]** | power skew, centre 20 ms **[DESIGN]** | delay before early reflections; 0 = no delay | linear, 20 ms **[DESIGN]** |
| `early_level` | Early Level / dB | Float | −60…0 dB, 0.1 | −12 dB **[DESIGN]** | linear dB | gain of early reflection cluster | linear, 20 ms **[DESIGN]** |
| `edge` | Edge / % | Float | 0–100 %, 1 | 50 % **[DESIGN]** | linear % | 0 % = hard, 100 % = soft; low-pass 18 kHz → 2.5 kHz, geometric, on early taps and the loop Edge filter | linear, 20 ms **[DESIGN]** |
| `wash` | Wash / % | Float | 0–100 %, 1 | 50 % **[DESIGN]** | linear % | all-pass diffuser wet amount (multiplied by card multiplier) | linear, 20 ms **[DESIGN]** |
| `decay` | Decay / s | Float | 0.2–10 s, 0.01 | 2 s **[DESIGN]** | linear | mid-band RT60 (1 kHz) of the loop | linear, 20 ms **[DESIGN]** |
| `size` | Size / % | Float | 0–100 %, 1 | 50 % **[DESIGN]** | linear % | FDN length scale 0.5×–1.5× | linear, 20 ms **[DESIGN]** |
| `damp_high` | Damp High / % | Float | 0–100 %, 1 | 50 % **[DESIGN]** | linear % | high cut amount in loop (4 kHz split; cut ≤ 0.5 before card multiplier) | linear, 20 ms **[DESIGN]** |
| `damp_mid` | Damp Mid / % | Float | 0–100 %, 1 | 50 % **[DESIGN]** | linear % | mid (1 kHz BP) cut amount | linear, 20 ms **[DESIGN]** |
| `damp_low` | Damp Low / % | Float | 0–100 %, 1 | 50 % **[DESIGN]** | linear % | low (250 Hz) cut amount | linear, 20 ms **[DESIGN]** |
| `harmonics` | Harmonics / % | Float | 0–100 %, 1 | 25 % **[DESIGN]** | linear % | asymmetry of in-loop clipper (depth 0.3) | linear, 20 ms **[DESIGN]** |
| `mod_depth` | Depth / % | Float | 0–100 %, 1 | 25 % **[DESIGN]** | linear % | read wander, 0–2 ms | linear, 20 ms **[DESIGN]** |
| `mod_rate` | Rate / Hz | Float | 0.05–2.0 Hz, 0.01 | 0.3 Hz **[DESIGN]** | power skew, centre 0.3 Hz **[DESIGN]** | LFO frequency | linear, 20 ms **[DESIGN]** |
| `dry` | Dry / % | Float | 0–100 %, 1 | 100 % **[DESIGN]** | linear % | dry gain (linear sum) | linear, 20 ms **[DESIGN]** |
| `wet` | Wet / % | Float | 0–100 %, 1 | 30 % **[DESIGN]** | linear % | wet gain (linear sum) | linear, 20 ms **[DESIGN]** |
| `early_card` | Early Card | Choice | 12 names, in order | Matsu (index 0) **[DESIGN]** | discrete | early-stage card (§6) | card crossfade, 20 ms **[DESIGN]** |
| `tail_card` | Tail Card | Choice | 12 names, in order | Matsu (index 0) **[DESIGN]** | discrete | tail-stage card (§6) | matrix crossfade, 20 ms **[DESIGN]** |

Smoothing ramp times (20 ms) are **[DESIGN]** and are not repo constants.
Neutral points: `Dry = 0 %, Wet = 0 %` is silence; `Damp*=0`, `Harmonics=0`, `Depth=0`, `Wash=0`
produce no damping, no asymmetry, no wander, and no all-pass diffusion respectively. These are
tested under the endpoint suite (§7).

Card names are in order: Matsu, Ume, Sakura, Fuji, Ayame, Botan, Hagi, Susuki, Kiku, Momiji,
Yanagi, Kiri. **[OPEN]** the order (see §9).

## 6. Card table (placeholder values — OPEN)

| # | Card | Early Wash × | Edge +% | Tail length × | Matrix | High cut × | Mod depth × | Harm +% |
|---|---|---|---|---|---|---|---|---|
| 0 | Matsu | 0.5 | 20 | 0.85 | pair | 0.0 | 0.5 | 0.5 |
| 1 | Ume | 0.7 | 10 | 0.92 | pair | 0.0 | 0.8 | 0.8 |
| 2 | Sakura | 1.3 | −10 | 1.05 | full | 1.0 | 1.0 | 1.2 |
| 3 | Fuji | 1.2 | −5 | 1.20 | full | 1.0 | 1.1 | 1.5 |
| 4 | Ayame | 1.0 | 0 | 1.10 | full | 1.0 | 0.9 | 1.0 |
| 5 | Botan | 1.0 | −15 | 1.00 | full | 1.0 | 1.2 | 0.8 |
| 6 | Hagi | 1.1 | −5 | 0.95 | full | 1.0 | 1.2 | 1.3 |
| 7 | Susuki | 0.8 | −10 | 1.30 | full | 1.0 | 0.7 | 0.6 |
| 8 | Kiku | 0.9 | 0 | 1.00 | pair | 1.0 | 1.0 | 1.0 |
| 9 | Momiji | 0.6 | 15 | 0.90 | pair | 0.0 | 1.1 | 0.9 |
| 10 | Yanagi | 1.6 | −10 | 1.10 | full | 1.0 | 1.6 | 2.0 |
| 11 | Kiri | 0.9 | 0 | 1.00 | pair | 0.0 | 0.9 | 1.0 |

Every value above is **[OPEN]**: no source or description gives it. The table is in the code as
`kCards` and is labelled as a placeholder there. Do not present it to the user as the card
design. The final mapping needs the user's values (§9, question 1).

Note on the "Tail length ×" column: it multiplies the FDN length scale, so the card choice also
changes the perceived size. Combined values (slider × card) are clamped with `jlimit` where the code
multiplies them (cut amounts to [0, 1], Harmonics to [0, 1], modulation depth to [0, 4 ms]).

## 7. Real-time safety argument

- Audio thread: no allocation, no locks, no string work. Parameters are read once per block
  through cached atomic pointers. Strings are only used in the parameter display callbacks,
  not on the audio thread.
- Buffers: all DSP state is zero-initialised in `prepareToPlay`; delay lines are sized by
  `prepare`, not in the process loop.
- Feedback bounded by: soft clipper in every loop; DC blocker; cutoff ≤ 0.45·SR; loop gain
  from Decay with orthogonal matrices (§4); loop states outside ±100 or non-finite are reset to 0
  by `sanitiseState`; the output is hard-clamped to [−2.0, 2.0] and non-finite samples become 0
  (`sanitiseInput`) (`AGENTS.md` §7).
- Denormals: `juce::ScopedNoDenormals` at the top of the processing path.
- Card switching is smoothed and crossfades matrices; no allocation during a switch.

## 8. Known deviations from the description

| Described | Implemented | Reason / status |
|---|---|---|
| 24-tap **lattice** with ITD and low-pass shadowing | 24-tap tapped delay, L/R offset ITD, one shared Edge low-pass on the cluster; no per-tap shadowing | Simpler; a lattice would need a per-tap structure the description does not specify. **OPEN** (§9, question 3) |
| Damping: low shelf, mid contour, high shelf | Cut-only subtraction: low-pass cut at 250 Hz, bandpass cut at 1 kHz, high cut at 4 kHz | Shelves need a boost path that the framework's filter types do not provide directly. Cut-only keeps the loop gain bounded. **OPEN** (§9, question 4) |
| Edge (soft/hard slider) | Maps to cutoff 18 kHz → 2.5 kHz | Mapping values are **[DESIGN]** |
| Harmonics | Asymmetry of the in-loop clipper | Mapping is **[DESIGN]** |
| 16-channel FDN with Hadamard | Yes, with paired/full choice per card | Card-driven switch is **[DESIGN]** (§2) |

## 9. Open questions for the user

1. **Card values.** The card-to-parameter values in §6 are not from your description. Should I
   keep them as a placeholder, replace them with your values, or remove card-driven values and
   keep only the Early/Tail card selectors with a fixed topology?
2. **Card order.** Are the twelve card names and their order (Matsu … Kiri) correct, and is the
   plant-to-card association right? I identified the plants from the image; the source does not
   name them.
3. **Lattice.** Do you want a true 24-tap lattice (per-tap all-pass/shadow structure), or is the
   current tapped delay with ITD acceptable?
4. **Damping shape.** The description says shelves and a mid contour. The current code is
   cut-only. Do you want boost-capable shelves (with a stricter bound on loop gain), or is cut-only
   acceptable?
5. **APVTS.** The design assumes no APVTS. Confirm this, or explicitly ask for one.
6. **Default values.** All defaults are **[DESIGN]** (e.g. Decay 2 s, Wet 30 %). Confirm or give
   your values.

## 10. Test plan and status

Headless suite: `plugins/YoinReverb/tests/tests.cpp`, built with `tools/headless-test/build.sh`
(ASan / UBSan, Linux g++). Current result: **ALL PASSED**.

Covered: parameter record and endpoints; silence and decay gate; **decay as mid-band RT60**
(two Decay lengths, both matrix types); worst-case bounds (full-scale noise peak 1.17, half-scale
1.05, both within the guard); hostile input; block-size invariance; float / double agreement;
sample-rate switches; card morphing under the allocation trap; state round trip; damping section
magnitude bounds (cut-only, ≤ 1.0); parameter automation path.

**Not verified:**
- GUI: the editor compiles (`-fsyntax-only` against JUCE 8.0.18) but has not been rendered or
  checked against `layout.png` in a display.
- VST3 build via root CMake: CMake is not installed in this sandbox, and no X11/freetype
  development headers are available.
- DAW right-click context menu: not tested.
- pluginval: not run.
