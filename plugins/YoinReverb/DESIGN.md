# YoinReverb — design note (written before any DSP `.cpp`, per `docs/agent-workflow.md` §5)

New-plugin design gate. The algorithm, parameter mapping, safety case and
test plan below were fixed from the task description and the supplied
`background.png` / `layout.png` / `12cards.png` templates **before**
implementation. Every numeric value that no source fixes is tagged
`[DESIGN]` here; it is not presented as a standard. Basis tags follow
`docs/parameter-rules.md` §1 (`[JUCE]`, `[DEF]`, `[REPO]`, `[SRC]`,
`[DESIGN]`).

## 1. Identity and templates (no invention)

- Plugin folder: `plugins/YoinReverb/`, product name `YoinReverb`,
  `PLUGIN_CODE Yoin` (unique in this repo), XML root tag `yoinreverb`,
  parameter IDs below at version hint 1. These are frozen once shipped
  (`docs/parameter-rules.md` §2.3).
- `assets/background.png` and `assets/cards.png` are byte-identical copies
  of the supplied uploads (sha256 verified against `/tmp/arena-coding-uploads/`
  at copy time: background `bf87d066…`, cards `0305cca9…`). No card art is
  generated, redrawn or substituted.
- Editor window is 1000×667 px, the exact pixel size of `background.png`,
  drawn 1:1. Cream rectangles measured in that image (torn edges ±3 px):
  three section rectangles x=91..355 / 367..631 / 645..906, y=90..493;
  wide card rectangle x=83..919, y≈505..614; thin label rectangle
  y≈630..655; small title tab x≈22..121, y≈8..42 on the wood header.
  Controls are placed inside those rectangles at the positions shown in
  `layout.png`; the thin rectangle carries the section title
  "THE TWELVE CARDS · MACRO-TOPOLOGY MORPHING" and the current card readout.
- The twelve cards in `cards.png` (2268×279) were measured, not guessed:
  card *i* source rect is `x = 25 + 186·i, y = 9, w = 172, h = 264`
  (0-based from the left in the strip) — a 14 px cream gap separates cards;
  the last card ends at x=2242 with a 25 px right margin. Order left→right
  is the standard Hanafuda month order and matches the plants visible in
  the supplied art; the task text names January Matsu, August Susuki and
  November Yanagi explicitly, which anchors the identification:

  | # | Month | Card (visible plant) |
  |---|---|---|
  | 0 | January | Matsu — pine |
  | 1 | February | Ume — plum |
  | 2 | March | Sakura — cherry |
  | 3 | April | Fuji — wisteria |
  | 4 | May | Ayame — iris |
  | 5 | June | Botan — peony |
  | 6 | July | Hagi — bush clover |
  | 7 | August | Susuki — pampas grass |
  | 8 | September | Kiku — chrysanthemum |
  | 9 | October | Momiji — maple |
  | 10 | November | Yanagi — willow |
  | 11 | December | Kiri — paulownia |

## 2. Signal flow (task description, section by section)

Stereo engine, mono duplicated to stereo internally, mono output =
dry + (wetL+wetR)/2. Dry path is immediate and unfiltered (no plugin
latency is reported; wet arrival is later by design).

```
in ─┬─ dryLevel ───────────────────────────────────────────────┐
    │                                                          ├─ sum ─ clamp ±2.0 ─ out
    └─ pre-delay ring ─┬─ early-reflection lattice (24 taps) ─┤
                       │        (one-pole LP per tap, Edge–Soft)
                       └─ input diffusers (4 Schroeder allpass
                          stages per channel, Wash blend)
                              └─ 16-line FDN ──────────────────┘
                                   read → DC block → in-loop damping
                                   → ×decayGain → mineral sat →
                                   safety soft-clip → Hadamard ÷4
                                   → write (+ input injection)
```

### I. Registration notch (pre-delay + early reflections)

- Pre-delay: stereo ring buffer, read delay = `Pre-Delay` (0–250 ms),
  wet entrance only. Dry remains immediate so the transient keeps its edge.
- Early reflections: discrete 24-tap lattice, 12 taps per channel.
  Tap times (ms, left) are uneven `[DESIGN]`
  4.7, 9.3, 14.1, 19.8, 26.3, 33.6, 41.9, 51.2, 61.7, 73.1, 85.4, 98.6,
  scaled by `Size`; right times add a per-tap ITD offset from
  ±0.2–0.6 ms `[DESIGN]` (alternating sign, clamped ≥ 0.5 ms).
  Tap gains (magnitudes, alternating sign) sum to 0.85 per channel
  `[DESIGN]`: 0.2118, 0.1733, 0.1348, 0.1059, 0.0770, 0.0481, 0.0337,
  0.0241, 0.0173, 0.0116, 0.0077, 0.0048 — so the ER bus peak for a single
  impulse is ≤ 0.85× input. Each tap has its own one-pole low-pass state;
  its cutoff is set by `Edge–Soft`: −100 % = 14 kHz (crisp "edge"),
  0 % = 6 kHz (nominal, musical centre `[DESIGN]`), +100 % = 1.2 kHz
  ("soft"), geometric interpolation, always clamped ≤ 0.45·SR `[REPO §7]`.

### II. Bokashi (diffusers + sixteen-block FDN)

- Input diffusers: 4 series Schroeder allpass stages per channel,
  delays (samples at 44.1 kHz) L `[DESIGN]` 157, 277, 397, 557;
  R 173, 307, 409, 587 (all prime, geometrically spaced). Each stage uses
  the magnitude-1 form `y[n] = x[n−D] − g·x[n] + g·y[n−D]`, `|g| = 0.7`,
  cascaded. `Wash` blends **once, at the cascade output**:
  `out = (1−w)·x + w·cascade(x)` — blending into every stage instead
  would compound the direct-path attenuation to `(1−w)^4` (−11 dB at
  Wash 60 %; measured during development and rejected). At `Wash = 0`
  the result is **exactly** the input (`(1−0)·x + 0·y = x`, with the
  cascade still running so re-enabling does not glitch); |H| ≤ 1 for
  every blend (convex combination of two unit-magnitude responses).
  Card `washScale` multiplies the blend, clamped to [0, 1] in the DSP
  (documented narrower clamp, `parameter-rules.md` §2.4).
- FDN: 16 delay lines. Base lengths (samples at 44.1 kHz) `[DESIGN]`:
  1249, 1327, 1439, 1543, 1657, 1777, 1901, 2039, 2179, 2339, 2503, 2687,
  2879, 3089, 3313, 3547 (28.3–80.4 ms). All sixteen are prime, hence
  pairwise coprime (verified in the headless suite) — the task's
  "mutually prime" requirement. Lengths are defined in seconds
  (`prime/44100`) and converted at the host rate in `prepare()`, so the
  *times* are rate-invariant (bar B2); exact integer primality holds at
  the 44.1 kHz voicing reference (bar B3).
  Effective lap time = base × (`Size`/100) × card `sizeScale`, product
  clamped to [0.4, 2.8] `[DESIGN]` (never engages for table values:
  max table product is 2.0 × 1.35 = 2.7).
- Scattering: normalised 16×16 Sylvester–Hadamard matrix (entries ±1/4,
  generated by `(−1)^popcount(i&j)`), applied as an orthonormal transform:
  total energy is preserved exactly in exact arithmetic (test verifies
  H·Hᵀ = 16·I for the ±1 integer matrix).
- Input injection `[DESIGN]`: lines 0–7 receive diffused L × 0.5,
  lines 8–15 receive diffused R × 0.5 (per-sample injected energy
  Σ = 2(L²+R²)). Injection is outside the feedback path, so it does not
  enter the loop-gain proof; its value (with the output calibration
  below) was set from the measured wet level: at defaults, sustained
  −12 dBFS noise gives wet-only RMS ≈ 0.29× the input RMS (−11 dB),
  and gate G4 still passes at the worst corner. 0.25/line was measured
  during development and rejected as ≈ 12 dB too quiet.
- Output taps (from the damped reads, before the feedback product)
  `[DESIGN]`: wetL coefficients ±0.30 on lines 0–7, ±0.17 on lines 8–15;
  wetR mirrored (0.17 / 0.30), then a fixed wet calibration 0.80
  `[DESIGN]` (in the gain map below; verified against gate G4, not a
  hidden makeup — it is a named constant ≤ 1). Tap-vector norms:
  √(8·0.30² + 8·0.17²) ≈ 0.975. The fixed sign patterns are balanced
  (8 positive / 8 negative) and decorrelated from every Hadamard row
  (max normalised row correlation 0.35, checked in the headless suite):
  an alternating sign pattern would coincide with one Hadamard row and
  collapse the tap sum onto a single modal component (−27 dB wet level
  on noise, measured — that pattern was measured and rejected during
  development, before the thresholds below were re-confirmed).

### III. Absorbency (in-loop damping)

Per line, in series, always running (no stale-state bypass):
DC blocker one-pole highpass at 15 Hz `[REPO DSP_RULES §3]` →
`Low` trim one-pole highpass, cutoff geometric 20→180 Hz `[DESIGN]` →
`Mid` one-pole lowpass, 12 kHz→800 Hz `[DESIGN]` →
`High` one-pole lowpass, 16 kHz→1.6 kHz `[DESIGN]`, every cutoff
clamped ≤ 0.45·SR. Amount 0 % is the mild end of each mapping (not an
exact bypass — recorded here so no test claims otherwise). Each stage is
a one-pole with magnitude ≤ 1 at all frequencies, so the cascade
magnitude is ≤ 1 for **every** slider combination — this, not a parallel
band recombination, is what makes the loop-energy proof in §4 hold
unconditionally. Card damping offsets are added to each amount before
clamping to [0, 1] (table in §5).

### IV. Tremor of the hand (modulation + mineral)

- Per line, two-sine drifting LFO (phases in `double`, ticked once per
  sample — partition-invariant, bar B1): `lfo = 0.6·sin(φ1) + 0.4·sin(φ2)`,
  φ rates = `Rate` × ratios from the golden-ratio sequence
  `r_i = 0.91 + 0.37·frac(i·0.6180339887)` and `0.37·r_i + 0.11` `[DESIGN]`.
  Jitter = `Depth` × card `modScale` × 3 % of lap time `[DESIGN]`
  (at Depth 100 %, card scale 1), hard-clamped to 8 % of lap time and to
  a read delay ≥ 4 samples. At `Depth = 0` the jitter term is exactly 0.
- Read interpolation is a four-point **cubic B-spline**: weights
  `(1−μ)³/6`, `(3μ³−6μ²+4)/6`, `(−3μ³+3μ²+3μ+1)/6`, `μ³/6`.
  All weights are ≥ 0 and sum to 1 for μ∈[0,1] (min weight 0, verified
  numerically), so a read never exceeds the largest stored sample and
  |H| ≤ 1 — this is the non-boosting interpolation `DSP_RULES.md` §5
  mandates, and the reason a plain Catmull–Rom cubic (which can
  overshoot) is *not* used inside the feedback loop. Read positions are
  clamped ≥ 2 samples from the write head so all four taps are valid.
- Mineral pigment (`Harmonics`): asymmetric soft-clip
  `f(p) = (tanh(drive·p + off) − tanh(off)) / drive` with
  `drive = 1 + 3h`, `off = 0.18h`, h = effective harmonics amount
  ∈ [0, 1]. Properties (used in §4): f(0) = 0 exactly; slope
  `sech²(drive·p + off)` ≤ 1 everywhere; |f| ≤ (1+tanh(off))/drive ≤ 1;
  the quadratic term of the shifted tanh produces even-order harmonics,
  as described. At h = 0 the stage is bypassed **by branch** — exactly
  linear (`parameter-rules.md` §4, Drive row). h is clamped ≤ 1 after
  card `satScale`.
- Safety soft-clip (always in loop, `DSP_RULES.md` §§1–2): piecewise,
  exact identity for |p| ≤ 0.35, then `sign·(0.35 + 0.15·tanh((|p|−0.35)/0.15))`,
  bounding the feedback product to ≤ 0.5 with slope ≤ 1 (continuous
  slope 1 at the knee). This bounds `delayed × feedback` itself, as
  `DSP_RULES.md` §2 requires, and is *not* on the master output.

### V. The Twelve Cards (macro-topology morphing)

The `Card` parameter is a continuous morph position 0–11 (interval
0.01), not a stepped mode: the task text requires collage blending of
topologies, and a stepped Choice cannot express a blend between two
cards. Clicking a card in the editor sets the exact integer; dragging
across the strip (or automating the parameter) moves continuously.
Topology at position *p* is the linear interpolation of the eight
fields below between cards ⌊p⌋ and ⌊p⌋+1 — a convex combination of two
bounded safe topologies, hence itself bounded (safety argument in §4).
End points are exact: at an integer position the card's own row applies.

Card topology table `[DESIGN]` — Jan/Nov/Aug directions are taken from
the task text (Jan: tight lengths, lifted (reduced) HF damping, crisp
ER; Nov: diffusers open, modulation deep, HF damping dark; Aug: the
text's "infinite, heavily saturated tail" is realised as the table's
finite maximum decayScale 1.50 × satScale 1.40 — a literally infinite
tail would fail the decay gate in `audio-safety.md` §3 and is not built).
The remaining cards' seasonal characters are per-card design decisions
recorded here, each field within the DSP clamps in §2/§4.

| Card | size | decay | dHigh | dMid | dLow | mod | wash | erBright | erScale | sat |
|---|---|---|---|---|---|---|---|---|---|---|
| Jan Matsu | 0.75 | 0.70 | −0.35 | −0.10 | −0.10 | 0.40 | 0.60 | +0.40 | 1.00 | 0.50 |
| Feb Ume | 0.85 | 0.85 | −0.20 | −0.05 | −0.05 | 0.60 | 0.80 | +0.25 | 0.95 | 0.70 |
| Mar Sakura | 0.95 | 1.00 | −0.05 | 0.00 | 0.00 | 0.80 | 0.90 | +0.10 | 0.95 | 0.80 |
| Apr Fuji | 1.05 | 1.10 | +0.10 | +0.05 | 0.00 | 1.10 | 1.05 | −0.05 | 0.90 | 0.90 |
| May Ayame | 1.00 | 1.05 | 0.00 | −0.05 | +0.05 | 1.00 | 1.00 | +0.05 | 0.95 | 0.85 |
| Jun Botan | 1.10 | 1.15 | +0.05 | +0.10 | +0.05 | 0.90 | 1.00 | 0.00 | 0.95 | 1.00 |
| Jul Hagi | 1.05 | 1.10 | +0.05 | +0.05 | +0.10 | 1.25 | 1.10 | −0.10 | 0.90 | 0.95 |
| Aug Susuki | 1.35 | 1.50 | +0.15 | +0.10 | +0.05 | 1.30 | 1.20 | −0.15 | 0.85 | 1.40 |
| Sep Kiku | 1.15 | 1.20 | +0.10 | +0.15 | 0.00 | 1.00 | 1.10 | −0.05 | 0.90 | 1.10 |
| Oct Momiji | 0.85 | 0.85 | −0.10 | −0.15 | −0.05 | 0.70 | 0.85 | +0.20 | 0.80 | 0.75 |
| Nov Yanagi | 1.15 | 1.25 | +0.35 | +0.20 | +0.10 | 1.80 | 1.30 | −0.30 | 0.85 | 1.10 |
| Dec Kiri | 1.25 | 1.30 | +0.20 | +0.10 | +0.15 | 1.10 | 1.15 | −0.10 | 0.90 | 1.20 |

## 3. Parameter record (`parameter-rules.md` §7)

All parameters are `AudioParameterFloat`, version hint 1, in groups
I/II/III + Card. Shared conversions are defined **once** in
`PluginProcessor.cpp` (`%`, ms, s/ms, Hz, bipolar %). Smoothing for every
parameter: `juce::SmoothedValue<double>`, 0.05 s linear ramp `[DESIGN]`
(recorded here; PassThrough's 0.02 s is its own record, not inherited),
`setTargetValue()` once per block, `getNextValue()` once per sample
(never per channel). State impact for all: none after first ship
(IDs/ranges/order frozen); corruption handling in §4.

Percent parameters (internal unit = percent 0–100 `[DEF]` ÷100 in DSP):
`early_level` (35 %), `wash` (60 %), `damp_high` (45 %), `damp_mid`
(25 %), `damp_low` (20 %), `harmonics` (15 %), `mod_depth` (30 %),
`dry` (100 %), `wet` (70 %), `size` (100 %). All linear, interval 0.1
(size interval 1), label `%` `[REPO §6]`. Defaults are `[DESIGN]`
musical starting points; `dry = 100 %` is the definitional unity point
`[DEF]`. This is a **parallel-by-design** Dry/Wet topology (two level
knobs as drawn in the layout, "DRY … MIX … WET"), so the §6
"Mix = 100 % on insert" default rule is superseded by the recorded
parallel design: at defaults the dry path is unity and the wet path is
the calibrated tank at 70 %.

| ID | Name / unit | Range, step | Default | Mapping | DSP meaning |
|---|---|---|---|---|---|
| `predelay` | Pre-Delay, ms | 0–250, 0.1 | 20 ms `[DESIGN]` | power skew, centre **25 ms** (JUCE skew 0.30103; 0/.25/.5/.75/1 → 0 / 2.5 / 25 / 96.1 / 250) — fine resolution at short pre-delays `[DESIGN]` reason | wet-entrance delay only |
| `early_level` | Early Level, % | 0–100, 0.1 | 35 % | linear | ER lattice gain (× card erScale, clamped ≤ 1.15 total) |
| `edge_soft` | Edge–Soft, % | −100–+100, 0.1 | 0 % | linear; 0 exact by branch in DSP (nominal 6 kHz table value selected at exactly 0) | ER tap LP cutoff 14 kHz↔1.2 kHz geometric |
| `wash` | Wash, % | 0–100, 0.1 | 60 % | linear | diffuser blend w (× card washScale, clamp [0,1]) |
| `decay` | Decay, s | 0.2–12 s, 0.01 | 2.8 s `[DESIGN]` | power skew, centre **2.8 s** (skew 0.458252; → 0.2 / 0.773 / 2.8 / 6.50 / 12.0) | RT60-ish time: per-line gain `10^(−3·lap/RT60eff)`, RT60eff = Decay × card decayScale, clamp ≤ 18 s. −60 dB = amplitude ×0.001 `[DEF]` per RT60 |
| `size` | Size, % | 50–200, 1 | 100 % | linear | lap-time factor for FDN + ER spacing |
| `damp_high` | Damping High, % | 0–100, 0.1 | 45 % | linear | in-loop LP amount (+card offset) |
| `damp_mid` | Damping Mid, % | 0–100, 0.1 | 25 % | linear | in-loop LP amount (+card offset) |
| `damp_low` | Damping Low, % | 0–100, 0.1 | 20 % | linear | in-loop HP trim amount (+card offset) |
| `harmonics` | Harmonics, % | 0–100, 0.1 | 15 % | linear | mineral amount h (× card satScale, clamp [0,1]); 0 = branch-exact linear |
| `mod_depth` | Depth, % | 0–100, 0.1 | 30 % | linear | jitter fraction of lap time; 0 = exactly no jitter |
| `mod_rate` | Rate, Hz | 0.05–2.00, 0.01 | 0.18 Hz `[DESIGN]` | power skew, centre **0.20 Hz** (skew 0.270238; → 0.05 / 0.0615 / 0.20 / 0.723 / 2.00) | per-line LFO base rate (free-running, not tempo-synced — no sync UI is drawn in the layout) |
| `dry` | Dry, % | 0–100, 0.1 | 100 % `[DEF]` unity | linear | dry gain ÷100 |
| `wet` | Wet, % | 0–100, 0.1 | 70 % `[DESIGN]` | linear | wet-bus gain ÷100 (path pre-calibrated ≤ 1, see §4) |
| `card` | Card, — (name text) | 0–11, 0.01 | 0 (January) `[DESIGN]` — the most contained topology, safe/transparent on load | linear | morph position; integer = exact card row |

Internal clamps narrower than ranges (all documented here per §2.4):
wash blend ≤ 1; jitter ≤ 8 % of lap; h ≤ 1; ER level ≤ 1.15;
lap product ≤ 2.8; RT60eff ≤ 18 s; every filter cutoff ≤ 0.45·SR;
every state clamped to [−2, 2] after a ±100 range sanitiser.

## 4. Safety case (`audio-safety.md` §2)

**Topology and gain map.** No path has gain > 1 anywhere, and there is
no hidden makeup, AGC or master limiter:
dry ÷100 ∈ [0,1]; ER taps Σ|g| = 0.85 × level ≤ 1.15 → ≤ 0.98;
diffuser blend |H| ≤ 1; FDN injection 0.5/line (outside the feedback
path; calibrated wet level, see §II); in-loop damping
cascade |H| ≤ 1 (series one-poles); decay gain per line
`10^(−3·lap/RT60eff)` < 1 (max over the whole parameter/card space:
lap_min = 28.3 ms × 0.5 × 0.75 = 10.6 ms, RT60eff_max = 18 s →
g_max = 10^(−3·0.0106/18) = 0.9959); mineral slope ≤ 1 and |f| ≤ 1;
safety clip slope ≤ 1, output ≤ 0.5; Hadamard ÷4 orthonormal (energy
preserving); output taps norm ≈ 0.975 × wet calibration 0.80;
wet ÷100 ∈ [0,1]. The final `processBlock` guard clamps to
[−2.0, 2.0] `[REPO §7]` — a last-resort numeric clamp in the processor
after the engine, **not** a limiter and unreachable in normal
operation (every upstream path is ≤ ~1.0 except the dry+wet sum of two
≤1 paths driven by an input the sanitiser already clamped to ±2).

**Loop-energy argument.** Per lap, the circulating vector passes:
B-spline read (|H| ≤ 1, positive weights) → DC blocker (|H| ≤ 1) →
damping cascade (|H| ≤ 1) → ×g_i ≤ 0.9959 → mineral (pointwise slope
≤ 1, f(0)=0) → safety clip (pointwise slope ≤ 1, ≤ 0.5) → Hadamard/4
(orthonormal, energy-preserving). By induction on laps with the input
stopped, circulating energy contracts by ≥ g_max² per lap with
lap ≥ 10.6 ms, so any excitation decays to silence with no sustained
tone, plateau or limit cycle at **any** parameter, card-morph or
sample-rate setting; effective −60 dB time ≤ RT60eff ≤ 18 s analytic
bound. The interpolation is inside the loop but before the
clipped product, and its weights are non-negative, so it cannot inject
the overshoot a Catmull–Rom read could (`DSP_RULES.md` §5).
Filter/ring states are sanitised on write
(`!(v ≥ −100 && v ≤ 100)` → 0, then clamped [−2, 2]) — no `isnan`
under `/fp:fast` `[REPO §7]`; all buffers zero-initialised in prepare.

**Assumptions.** Host input is sanitised per sample to [−2, 2]
(non-finite-range samples → 0) before any use. Supported: 44.1–192 kHz
(and any rate the host prepares, capacities derived from the actual
rate), mono/stereo, float and double `processBlock`, zero-length and
oversized blocks (per-sample processing, no block-sized buffers).
Downstream monitor/PA gain and transducers are outside the plugin's
control and are **not** claimed; the plugin guarantees only the digital
bounds above. Latency is 0 samples reported (dry is immediate).

**Transitions.** All continuous parameters are `SmoothedValue<double>`
(0.05 s). Card/size changes move read positions continuously through
the same cubic read — no buffer resizing or state reset on the audio
thread. `prepareToPlay` snaps smoothers to current raw values and
zeroes engine state (reset-equals-fresh, gate G7).

**State.** Manual XML, root `yoinreverb`, one attribute per parameter
ID (raw value). Load: wrong tag → ignored; missing attribute → keep
current; value outside [min, max] (including unparseable) → parameter
default. Corrupt state therefore degrades to silence-safe defaults,
never to a blast. No `APVTS` is used (`AGENTS.md` caution) — parameters
are plain `addParameter` groups with cached `AudioParameterFloat*`.

## 5. Real-time argument

`processSample` uses only preallocated ring buffers and fixed arrays:
no allocation, locks, I/O, exceptions or system calls on the audio
thread. Per-block work (reading raw atomics once, `setTargetValue`)
is hoisted to the processor; per-sample work is arithmetic plus a
bounded number of `exp/pow/tanh` (≤ 4 exp + 16 pow + ≤16 tanh/sample,
branches skip the tanh entirely at Harmonics = 0). No resizing ever
happens in the callback; all capacities are fixed in `prepare()`.
LFO phases and smoother ramps advance once per sample regardless of
host block partitioning (bar B1). The engine is a JUCE-free templated
header (`YoinReverbDSP.h`, stdlib only, `float`/`double` instantiations
with matching state precision); the processor holds one instance of
each and dispatches by buffer type.

## 6. Pre-registered measurement gates (fixed before running)

Thresholds below were written before any render was run. A failing
gate means the DSP constants are fixed — thresholds are never loosened
(`DSP_RULES.md` §6).

- **G1 bounded:** inputs {0 dBFS impulse, −6 dBFS sines 100 Hz/1 k/10 kHz,
  −12 dBFS RMS white noise, 0.5 DC step, ±100 hostile} × settings
  {defaults, each parameter at min and max, all-min, all-max, worst
  corner: Decay max, Size min, Card 7.5, Wash/Harmonics/Depth max,
  damping min} — output always finite, peak ≤ 2.0.
- **G2 decay:** worst corner, impulse then silence: 1 s-window RMS at
  10–11 s < −60 dB relative to the 0–1 s window, and strictly below the
  2–3 s window. (Analytic bound: silence well before 18 s.)
- **G3 DC:** |mean| of the G2 render < 1e−3.
- **G4 sustained:** −12 dBFS RMS noise, 5 s, worst corner: output RMS
  ≤ 0.5 (no near-full-scale plateau; input-driven level only).
- **G5 partition (B1):** 512-sample vs 37-sample blocks (with a Decay/
  Card automation sweep): difference RMS ≤ −80 dBFS.
- **G6 rate (B2/B4):** 44.1/48/96/192 kHz: impulse tail −60 dB time
  within ±20 % across rates; zero-length block no crash; oversized
  8192-sample block (prepared max 512) safe and alive.
- **G7 reset=fresh:** render → `prepareToPlay` again → render:
  difference ≤ −80 dBFS vs a fresh instance.
- **G8 exact neutrals:** Dry 100 %/Wet 0 % ⇒ output == input (bitwise,
  float); Wash 0 ⇒ diffuser blend identity; Harmonics 0 ⇒ mineral
  identity for all tested x; Depth 0 ⇒ jitter exactly 0 (unit level).
- **G9 parameter record:** every ID, range, step, default, label and
  skew centre in §3 verified against the constructed parameters
  (endpoints + `convertFrom0to1(0.5)`), plus FDN primality and
  Hadamard orthonormality (unit level).
- **G10 state:** save→mutate→load renders null vs the saved render;
  corrupt/wrong-tag/out-of-range state loads to defaults and stays
  bounded and alive.
- **G11 allocation trap:** zero heap allocations during engine
  processing after prepare (standalone DSP suite counts `operator new`).
- **G12 layouts:** mono and double-precision renders finite, bounded,
  alive (RMS > 0 for a driven input at defaults).

Explicitly **not** covered by these gates (residual risks): editor
rendering and runtime pluginval validation (headless harness stubs the
GUI — pluginval in Windows CI owns that gate, per
`tools/headless-test/README.md`; a full CMake/VST3 compile+link was
additionally verified locally, see §8); subjective sound and any DAW
listening check (no host in the sandbox); sample rates above 192 kHz
(capacities derive from the actual rate, but only 44.1–192 kHz are
measured).

## 7. Files

- `source/YoinReverbDSP.h` — JUCE-free engine (source of truth for DSP
  constants, card table, tap tables).
- `source/PluginProcessor.h/.cpp` — parameters (§3 record), smoothing,
  float/double dispatch, manual XML state, final ±2 clamp.
- `source/YoinReverbEditor.h/.cpp` — custom editor on the shared
  `BasePluginEditor` CustomPanel base: background/cards art, knob and
  slider placement per `layout.png`, **every** control (including the
  horizontal sliders the shared `placeControl` cannot draw and the card
  strip) routes right-click through
  `BasePluginEditor::showContextMenuForParameter`, giving full DAW
  parameter context menus (host menu + Reset to Default) on all controls.
- `CMakeLists.txt` — PassThrough-derived target plus binary-data assets.
- Headless suite: `tools/headless-test/plugins/YoinReverb/tests.cpp`
  (processor-level, sanctioned by `AGENTS.md` §5 for non-APVTS plugins),
  plus the allocator-trap/unit checks for the DSP header inside the same
  suite where the harness allows. All production code and assets stay
  inside this plugin folder.

## 8. Verification log (2026-12-26)

- **Allpass stage delay exactness:** the Schroeder stage reads `yRing`
  before writing the current output, so the ring's newest sample is
  `y[n-1]`; reading delay `D-1` therefore yields exactly `y[n-D]` and
  the stage is a true magnitude-1 allpass (an earlier `D` read made one
  stage a slightly different rational function). Measured levels changed
  only marginally; all gates re-run green after the fix.
- **Headless DSP suite** (`dsp_tests.cpp`, ASan+UBSan): PASS. Worst-corner
  decay rms 0–1 s = 0.001389, 2–3 s = 0.000040, 10–11 s ≈ 0, DC ≈ 0;
  sustained noise rms = 0.255863 (gate ≤ 0.5), peak 0.609267.
- **Headless processor suite** (`tests.cpp`, 5 fuzz rounds): PASS.
  Parameter record exact (G9); Dry 100 / Wet 0 bit-exact (G8);
  partition diff rms = 0.000000 (G5); state round-trip diff = 0 (G10).
- **Full build:** CMake configure + `YoinReverb_VST3` target compiled and
  linked (Debug, Linux; sandbox X11/ALSA/FreeType headers with stub
  libraries, JUCE 8.0.18-security via FetchContent) with zero warnings
  from plugin sources under JUCE recommended flags; `GetPluginFactory`
  exported. Release/Windows/pluginval remain CI gates.
