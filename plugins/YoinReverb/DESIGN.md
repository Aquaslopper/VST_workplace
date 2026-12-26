# YoinReverb — design note, safety case and parameter record

Written before any DSP code (agent-workflow §5). This note is the binding
design for `plugins/YoinReverb/`. Where it conflicts with AGENTS.md,
docs/audio-safety.md, docs/DSP_RULES.md or docs/parameter-rules.md, those
documents win. All files for this plugin live inside `plugins/YoinReverb/`.

## 1. What this plugin is

YoinReverb (*余韻*, "lingering resonance") is a stereo FDN reverb VST3
(Windows target, hosts FL Studio and other VST3 hosts) whose sound model is
damp washi paper receiving ink: pre-delay and early reflections set the
registration, nested all-pass diffusers (bokashi) smear the attack, a
sixteen-line feedback delay network with mutually prime lengths and an
orthogonal Hadamard scattering matrix forms the late field, three-band
in-loop damping (paper absorbency) darkens the tail per lap, asynchronous
per-line modulation and a mineral soft-clip give the tail its hand-made
drift and pigment thickness, and twelve Hanafuda cards morph the whole
macro-topology. Every stage below is implemented; none is decorative.

Signal chain (wet path only; dry is summed at the end, §3.4):

    in ─ sanitise ─┬─ dry ────────────────────────────────────────┐
                   └─ Pre-Delay ─ Early lattice (24 taps) ─┐      │
                        excitation = predelayed + early    │      │
                        Wash blend ─ 4× Schroeder APF/ch ──┤      │
                        16-line FDN loop (§3.2) ─ taps ────┴─ wet ─┤
                                                              Dry/Wet
    out = safetyClamp(dryGain*dry + wetGain*(early + fdnTap))  (§3.4)

Early reflections both leave the wet output directly and excite the late
field (the printed keyblock lines also carry ink). The FDN field hexagons
in Panel II are live telemetry from the sixteen delay lines (§6), not art.

## 2. Topology, per-sample order and gain map

### 2.1 Registration notch (Panel I)

- **Pre-Delay** (wet only): stereo ring, max 250 ms, linear interpolation
  (convex weights, cannot boost). Read-delay target smoothed by a
  one-pole (τ = 30 ms, the 15–30 Hz class of DSP_RULES §5) in double
  state, advanced once per sample for both channels.
- **Early lattice**: 24 taps (12 per channel), uneven times (base
  1.3 ms … 83.9 ms at 44.1 kHz as fractions of prime-ish spacings),
  opposite-side ITD offsets of 0.1–0.6 ms, signs and magnitudes decaying
  with tap order; per-channel absolute gain sum = 0.721. Tap times scale
  with Size and with the card early-time scale. Each tap has a one-pole
  low-pass whose cutoff follows **Early Soft** (log sweep 16 kHz → 900 Hz,
  clamped ≤ 0.45·sr). Interpolation is linear (non-boosting).
- **Early Level** is a true level control in dB (§3/§6 of the parameter
  record): gain = 10^(dB/20), range −60…+6 dB. It is the only gain above
  unity in the plugin (+6 dB = ×1.998 on the early sum, open-loop, i.e.
  not inside any feedback path; worst-case early contribution ≤ 1.44× the
  input peak before the final guard, reached only if every tap peaks
  simultaneously, which the sparse tap times prevent in practice and the
  headless gates bound by measurement).

### 2.2 Bokashi stage and the sixteen-block FDN (Panel II)

- **Wash**: excitation is diffused by four nested Schroeder all-passes
  per channel (base delays 131, 181, 241, 331 samples at 44.1 kHz,
  scaled by sr; |g| < 1 stages, magnitude 1) and blended convexly at the
  cascade output: `diffused = (1−w)·excitation + w·apf(excitation)`,
  w = Wash/100 smoothed per sample (τ = 50 ms). At Wash 0 % the excitation
  is bit-exact; at 100 % transients are fully smeared. A convex blend of
  two signals has frequency magnitude ≤ 1.
- **FDN**: 16 delay lines. Base lengths at 44.1 kHz (Size 100 %, January
  card, before modulation):
  1163, 1249, 1327, 1409, 1511, 1601, 1699, 1801, 1907, 2017, 2111, 2237,
  2357, 2467, 2593, 2707 samples — all prime, pairwise coprime
  (verified by trial division and gcd in the headless suite; also exact
  at 44.1 kHz only — scaling with sample rate, Size and card ratios
  rounds to near-coprime lengths elsewhere, an accepted and recorded
  limitation).
- **Decay → loop gain** (per line, recomputed from smoothed values):
  `g_i = 10^(−3 · D_i / (Decay · cardDecayMul))`, `D_i` = effective line
  length in seconds, hard-clamped to ≤ 0.995 (an internal clamp narrower
  than the parameter range, recorded here per parameter-rules §2.4).
  Decay therefore means RT60 in seconds for every line at every setting;
  no warping hides a different meaning.
- **Scattering**: Sylvester Hadamard matrix H16 normalised by 1/4
  (‖H/4‖ = 1, energy preserving). Injection uses two orthogonal ±1 rows
  with gain 1/4, so injected energy equals L²+R² per sample. Output taps
  use two further orthogonal rows /4. Wet taps are taken from the raw
  delay-line reads; the feedback vector is scattered back into all lines.

Per-sample canonical loop order (DSP_RULES §1), line i:

    1. read v_i (cubic B-spline fractional read, §3.3, async modulation)
    2. DC blocker: 1-pole high-pass at 15 Hz (double state)
    3. damping cascade (§3.1 Absorbency): three convex one-pole mixes
    4. product p_i = damped_i · g_i · cardSign_i
    5. mineral soft-clip of the **product** (§3.2), ceiling 0.5
    6. Hadamard scatter + injection, sanitised write to the ring

### 3.1 Absorbency of paper (Panel III, first row)

Three sliders set per-lap absorption amounts (100 % → mix ceilings
0.90 / 0.85 / 0.90, [DESIGN] so a lap always transmits ≥ 10 %):
Low = mix toward `x − LP220(x)`, Mid = mix toward `LP1800(x)`,
High = mix toward `LP6500(x)`, cascaded in Low→Mid→High order.
Each stage is a convex mix `(1−a)·x + a·f(x)` with |f| ≤ 1, and a
one-pole LP or its complement has |H| ≤ 1 at every frequency, so the
cascade magnitude is ≤ 1 at every frequency (triangle inequality;
the suite also brute-forces the cascade on a frequency grid).
At 0 % a stage is exactly `x`. All filter states are double, sanitised
to [−2, 2] on every write (DSP_RULES §4 ceiling), cutoffs ≤ 0.45·sr.

### 3.2 Mineral pigment (Harmonics) and the safety clip

The product in step 4/5 above is always bounded by a static soft-clipper
(DSP_RULES §2 mandates this inside every feedback loop, independent of
any musical control):

    d     = 1 + 3h                     (h = Harmonics/100, card-adjusted)
    C     = 0.5 for p ≥ 0, 0.5·(1 − 0.30h) for p < 0   (asymmetric ceiling)
    shaped = (C/d) · tanh(d·p/C)

Properties (h ∈ [0,1], proved here before coding):
|shaped| ≤ 0.5 (the DSP_RULES ceiling band 0.35–0.5) for both signs;
slope = sech²(d·p/C) ≤ 1 everywhere, and slope at p = 0 is exactly 1
for every h — so the clip never shortens the small-signal tail, and
the loop gain of §3 stays ≤ g_i ≤ 0.995 with no exceptions.
At h = 0 the clip reduces to `0.5·tanh(2p)`: a safety clip only, **not**
a linear pass-through, recorded as such in the parameter record.
The lowered negative ceiling is the mineral asymmetry: it generates
even-order harmonics on loud in-loop material only, which is the point
of the control. (An earlier additive even term was rejected at design
review for attenuating small signals per lap; this form does not.)

### 3.3 Tremor of the hand (modulation)

Each line has its own double-precision LFO phase, advanced once per
sample at `ModRate · (0.63 + 0.74·hash_i)` Hz (asynchronous ratios),
wander = 0.7·sin(φ) + 0.3·sin(2.7φ + offset_i) ∈ [−1, 1].
Maximum deviation = ModDepth(effective) × 1.0 ms [DESIGN].
Reads use the cubic **B-spline** interpolator: weights are all ≥ 0 and
sum to 1, so the read never exceeds the largest stored neighbour
(non-boosting, DSP_RULES §5). Read lengths are clamped inside the ring
with a 2 ms + 4 sample margin allocated at prepare.

### 3.4 Dry/Wet and the output guard

Dry and Wet are **separate parallel gains** (the template shows two
knobs labelled DRY and WET around MIX), not a crossfade law:

    out_ch = safetyClamp( dryLin·in_ch + wetLin·(early_ch + fdnTap_ch) )

Defaults Dry 100 % / Wet 80 % (parallel by design, parameter-rules §4
Dry/Wet row). At Dry 100 % / Wet 0 % the output is the input bit-exactly
for any finite input inside [−2, 2] (verified by test). The final
per-sample guard is the AGENTS.md §7 hard clamp to **[−2.0, 2.0]** with
range-check sanitisation (NaN-pattern values become 0, never propagated).
There is **no** tanh, limiter or AGC on the master output — saturation
exists only inside the FDN loop (§3.2). This is the hidden-limiter trap
that has sunk earlier attempts; the suite asserts the Dry100/Wet0 path
is bit-exact, which no master saturator could pass.

### 3.5 The Twelve Cards (Panel IV)

Card A and Card B are Choice parameters (the twelve supplied cards,
January Matsu … December Kiri, in order). **Morph** blends the two card
field vectors convexly: fields(m) = (1−m)·A + m·B, so Morph 0 % is
exactly Card A and 100 % exactly Card B (suite-verified bit-exact).
The blended target is then smoothed per sample (one-pole, τ = 400 ms,
double state) so switching or automating cards never clicks — this is
the macro-topology morphing of the template title. Card fields:
global length scale, per-line length deviation, early-time scale,
damping offsets (H/M/L), wash offset, modulation multiplier,
harmonics offset, decay multiplier, per-line sign flips (smoothed
through zero, which only lowers loop gain mid-transition).

Card table (all [DESIGN], Jan/Nov/Aug anchored by the supplied text,
the rest a seasonal interpolation between them):

| # | Card | len | earlyT | damp H/M/L adds | wash | mod× | harm | decay× | intent |
|---|------|-----|--------|-----------------|------|------|------|--------|--------|
| 1 | Jan Matsu | 1.00 | 0.90 | −.25/−.10/−.05 | −.10 | 0.6 | −.05 | 0.80 | tight, bright, crisp ER (text §V) |
| 2 | Feb Ume | 1.00 | 0.92 | −.15/−.05/0 | −.05 | 0.7 | 0 | 0.85 | plum sparkle |
| 3 | Mar Sakura | 1.03 | 0.95 | −.10/0/+.05 | 0 | 0.8 | +.05 | 0.90 | cherry bloom |
| 4 | Apr Fuji | 1.06 | 0.98 | −.05/+.05/+.05 | +.05 | 0.9 | +.05 | 0.95 | wisteria drape |
| 5 | May Ayame | 1.08 | 1.00 | 0/+.05/+.10 | +.05 | 1.0 | +.05 | 1.00 | iris, balanced |
| 6 | Jun Botan | 1.10 | 1.02 | 0/+.10/+.10 | +.10 | 1.1 | +.10 | 1.05 | peony weight |
| 7 | Jul Hagio | 1.12 | 1.05 | +.05/+.10/+.15 | +.10 | 1.2 | +.10 | 1.10 | bush-clover drift |
| 8 | Aug Susuki | 1.15 | 1.08 | −.35/−.05/+.10 | +.15 | 1.3 | +.20 | 1.40 | moon + pampas: long bright saturated tail (text §V) |
| 9 | Sep Kiku | 1.12 | 1.05 | −.10/+.05/+.05 | +.10 | 1.2 | +.10 | 1.15 | chrysanthemum fullness |
|10 | Oct Momiji | 1.05 | 0.92 | −.05/+.10/+.15 | +.05 | 1.0 | +.05 | 1.00 | maple courtyard, tight dry ER |
|11 | Nov Yanagi | 1.18 | 1.15 | +.30/+.20/+.20 | +.25 | 2.0 | +.10 | 1.25 | willow rain: wide diffusers, deep drift, dark tail (text §V) |
|12 | Dec Kiri | 1.10 | 0.98 | −.15/0/+.10 | 0 | 0.9 | +.15 | 1.20 | paulownia bells, bright long ring |

Per-line length deviation amount per card: Jan 0.00 (exact primes at
reference), Feb .01, Mar .02, Apr .02, May .03, Jun .03, Jul .04,
Aug .04, Sep .04, Oct .03, Nov .06, Dec .03 [DESIGN]. Sign flips are
deterministic per (card, line) from an integer hash; January is the
identity (all +1) so the reference configuration is exactly the prime
table above.

## 3. Loop-energy argument (audio-safety §1.3/§2)

At every frequency, setting and sample rate the feedback loop gain is

    |loop| = |DCblock| · |damp cascade| · g_i · |clip slope| · ‖H/4‖ ≤ 1·1·0.995·1·1 < 1

- DC blocker: 1-pole HP, |H| ≤ 1.
- Damping cascade: convex mixes of |H| ≤ 1 one-poles → ≤ 1 (§3.1).
- g_i ≤ 0.995 by formula and clamp (§2.2); card sign |s| ≤ 1.
- Soft-clip slope ≤ 1 (§3.2, proved coefficients).
- Hadamard/4 is orthogonal (energy preserving); interpolation weights
  are convex (B-spline) or linear, so reads/writes never inject energy;
  the injection matrix preserves input energy exactly (§2.2).

Hence no frequency can sustain itself: every lap attenuates by at
least 0.995 in the worst (zero-damping, Decay max, Size min) corner,
and the tail must decay to silence — the decay gate in §5 measures
exactly this corner. No path in the plugin has gain > 1 except
Early Level ≤ +6 dB on the open-loop early sum (§2.1) and the
documented Dry+Wet parallel sum (§3.4), both outside every loop and
both bounded by the final [−2, 2] guard. No hidden makeup, AGC or
master limiter exists anywhere.

## 4. Parameter record (parameter-rules §7; AGENTS.md §6)

Conventions: Level in dB, time in ms (Pre-Delay) or s (Decay), rate in
Hz, amounts in % — displayed by custom text functions in the processor
(the single conversion point). No APVTS (repo ban): plain
AudioParameterFloat/Choice with cached pointers, read once per block
with range guards (raw values are atomic in actual units), smoothed
inside the engine per sample. IDs/root tag frozen once shipped:
XML root `yoinreverb`, ParameterID version 1 for every parameter.
Defaults marked [DESIGN] are this plugin's recorded decisions with the
reason in the last column; ranges follow the cited basis tags.

| ID | Name (unit) | Type | Range / step | Default [basis] | Mapping / skew centre | DSP meaning & smoothing |
|----|-------------|------|--------------|-----------------|-----------------------|-------------------------|
| predelay | Pre-Delay (ms) | Float | 0–250 ms, 0.1 | 12 ms [DESIGN: short default breath of ma] | setSkewForCentre(25 ms), interior; curve §4.1 | wet-only delay; one-pole τ30 ms in engine |
| earlylevel | Early Level (dB) | Float | −60…+6 dB, 0.1 | −12 dB [DESIGN] | linear in dB (definitional) | 10^(dB/20) on early sum; one-pole τ20 ms |
| earlysoft | Early Soft (%) | Float | 0–100 %, 0.1 | 30 % [DESIGN] | linear | tap LP cutoff log 16 kHz→900 Hz, ≤0.45 sr; τ50 ms |
| wash | Wash (%) | Float | 0–100 %, 0.1 | 65 % [DESIGN] | linear | convex APF blend w; τ50 ms |
| decay | Decay (s) | Float | 0.2–12.0 s, 0.01 | 2.8 s [DESIGN] | setSkewForCentre(2.8 s) = default, interior | per-line g_i formula §2.2, clamp ≤0.995; τ100 ms |
| size | Size (%) | Float | 50–200 %, 0.1 | 100 % [DESIGN] | setSkewForCentre(100 %), interior | scales FDN lengths + early times; τ100 ms |
| damphigh | Damp High (%) | Float | 0–100 %, 0.1 | 45 % [DESIGN] | linear | mix ≤0.90 toward LP6500; τ50 ms |
| dampmid | Damp Mid (%) | Float | 0–100 %, 0.1 | 20 % [DESIGN] | linear | mix ≤0.85 toward LP1800; τ50 ms |
| damplow | Damp Low (%) | Float | 0–100 %, 0.1 | 15 % [DESIGN] | linear | mix ≤0.90 toward HP220; τ50 ms |
| harmonics | Harmonics (%) | Float | 0–100 %, 0.1 | 15 % [DESIGN] | linear | mineral h in §3.2; 0 = safety clip only; τ50 ms |
| moddepth | Mod Depth (%) | Float | 0–100 %, 0.1 | 25 % [DESIGN] | linear | max deviation = eff·1.0 ms (destination unit ms, parameter-rules §4); τ50 ms |
| modrate | Mod Rate (Hz) | Float | 0.05–4.0 Hz, 0.01 | 0.35 Hz [DESIGN] | setSkewForCentre(0.35 Hz) = default, interior | per-line async rates §3.3; τ50 ms |
| dry | Dry (%) | Float | 0–100 %, 0.1 | 100 % [REPO §6 parallel design] | linear | parallel gain; τ20 ms |
| wet | Wet (%) | Float | 0–100 %, 0.1 | 80 % [DESIGN] | linear | parallel gain; τ20 ms |
| card_a | Card (choice) | Choice | Jan Matsu … Dec Kiri (12, order fixed) | Jan Matsu [DESIGN §V] | discrete; applied at block boundary into τ400 ms card smoothers | fields blend §3.5 |
| card_b | Card B (choice) | Choice | same 12 | Nov Yanagi [DESIGN §V] | discrete; as above | fields blend §3.5 |
| cardmorph | Morph (%) | Float | 0–100 %, 0.1 | 0 % [DESIGN: exact Card A at load] | linear | convex A→B field blend; τ400 ms card smoothers |

### 4.1 Skew curves (JUCE setSkewForCentre semantics, verified)

convertFrom0to1 at knob positions 0 / .25 / .5 / .75 / 1:
Pre-Delay (0–250 ms, centre 25): 0, 2.5, 25, 96.1, 250 ms.
Decay (0.2–12 s, centre 2.8): 0.20, 0.77, 2.80, 6.50, 12.0 s.
Size (50–200 %, centre 100): 50, 66.7, 100, 145.1, 200 %.
Mod Rate (0.05–4 Hz, centre 0.35): 0.050, 0.073, 0.350, 1.405, 4.000 Hz.
Centres are strictly interior (skew ≠ 1, no endpoint centre);
the centre sits where fine control matters (the defaults).

### 4.2 Editor mapping (template-exact)

1000×667 editor, supplied `background.png` drawn 1:1 as the ground
(byte-identical asset: md5 9aeb9e56df9410723adf576da138c6cd for the
background and be986a46370a205c433713bf2461ce89 for the card strip,
verified against the supplied uploads at authoring time).
Cream panels detected in the artwork: I x90–358, II x367–633,
III x643–909 (y≈89–495), IV x80–920 y505–615, thin strip y629–658.
Panel I: Pre-Delay + Early Level knobs with side tabs, Early Soft
horizontal slider between EDGE/SOFT end labels (layout.png).
Panel II: Wash/Decay/Size knobs down the left; right side is the
FDN×16 field — 16 hexagons, one per delay line, filled from that
line's real measured level (processor publishes 16 relaxed-atomic
line levels per block; editor ballistics at the shared 30 Hz timer).
Panel III: Damping HIGH/MID/LOW horizontal sliders, Harmonics knob,
Modulation DEPTH/RATE knobs, Dry/Wet knobs around the MIX label.
Panel IV: Twelve Cards title tab, Morph slider under it, and the
twelve supplied cards as exact crops of the supplied strip
(x = 25 + 186·i, y = 9, 172×264 each — no invented art). Click a card
= Card A, Shift-click = Card B, right-click (Shift for B) opens the
shared DAW parameter context menu (host menu + Reset to Default via
BasePluginEditor::showContextMenuForParameter); every knob and
horizontal slider routes right-click the same way through the
shared ParameterControl / editor HSlider components.
Plugin name on the top-left washi tab of the wood strip; the thin
bottom strip shows Card A / Card B / Morph state and the interaction
hint. Shared preset bar sits in the top wood strip (base-class layout).

## 5. Pre-registered headless gates (plugins/YoinReverb/tests/tests.cpp)

Thresholds fixed here **before** any run; a failure means the DSP is
fixed, never the threshold (DSP_RULES §6). Excitations: impulse,
white noise, sines 30 Hz–15 kHz, DC step, hostile ±1000/NaN/Inf
segments. Settings: defaults, all-min, all-max-Dry/Wet-up corner,
every card, damping extremes. Paths: mono/stereo, float/double,
44.1/96/192 kHz, zero-length and 16384-sample blocks.

- G1 parameter record: every ID/name/range/default/skew-centre/unit/
  choice-order equals §4 exactly; state round-trip re-render bit-exact;
  corrupt state (garbage/truncated/wrong root/out-of-range) clamps safe.
- G2 neutrals: Dry100/Wet0 bit-exact dry; Dry0/Wet0 silence; Morph
  0 % = Card A only and 100 % = Card B only (bit-exact vs A==B renders);
  Early −60 dB at least 50 dB below Early 0 dB early-only render.
- G3 bounded: peak ≤ 2.0 and finite at every corner/excitation/rate;
  sustained-noise worst-corner RMS ≤ 0.80 (input RMS 0.5, 5 s);
  allocation trap: zero allocations inside processBlock after prepare.
- G4 decay: impulse at Decay-max corner (Aug card, Size 50 %, damping
  0 %, Harmonics 100 %): final 1 s window of a 25 s render < −55 dBFS
  RMS and ≥ 40 dB below the first tail window; after automation fuzz
  (Decay then returned to minimum, as a user would) 6 s of silence
  decays below −60 dBFS; tail DC mean < 1e-3. Effective-decay check:
  at Size 100 % / January, the measured broadband T60 (1 s windows,
  damping off) lies within 0.55–1.45× of Decay × cardDecayMul
  (probe values, pre-calibration: 2.8 s → 2.18 s measured vs 2.24 s
  nominal; 6 s → 4.53 s vs 4.8 s — fractional-read loss is < 10 %).
- G5 invariance: constant-parameter renders bit-exact across block
  sizes 1…16384 (B1) and zero-length blocks; reset-equals-fresh
  bit-exact; physical-time behaviours (pre-delay shift, decay gain,
  damping) agree across 44.1/96/192 kHz within ±3 dB (B2/B3).
- G6 balance: uncorrelated noise L/R RMS within 1 dB at defaults and
  for Jan/Aug/Nov cards; dual-mono input L/R within 0.5 dB. (Guards the
  historical H·H stereo-collapse bug: taps must be dense orthogonal
  rows over all 16 lines, never a second Hadamard of the mix vector.)
- G7 audibility of controls (each must measurably do its job):
  Pre-Delay 0→100 ms shifts wet onset by 100 ± 3 ms; Damp High 100 %
  cuts an 8 kHz tail ≥ 6 dB more than 0 %; Damp Low 100 % cuts a 60 Hz
  tail ≥ 6 dB more; Decay 6 s tail energy at 3–4 s exceeds Decay 0.5 s
  by ≥ 10 dB; Wash 0→100 % lowers impulse crest (peak/RMS, first 30 ms)
  by ≥ 3 dB; Harmonics 100 % raises 2nd-harmonic level of a loud
  200 Hz tail tone ≥ 6 dB over Harmonics 0 %; Mod Depth 0 vs 100 %
  renders differ by ≥ 5 % relative RMS at equal settings; each card
  changes the render vs January at equal settings (except B at Morph 0).
- G8 prime table: the 16 base lengths in the processor header are all
  prime and pairwise coprime (gcd = 1).
- G9 damping magnitude grid: |cascade| ≤ 1.0 on a 10 Hz–20 kHz log grid
  × amount corners (analytic in test, mirrors §3.1 construction).
- G10 hostile recovery: after NaN/Inf/±1000 segments the state is not
  poisoned — a following clean impulse render matches a fresh instance
  within the decay tolerance after ≥ 2 s of silence.

Honest limits: the headless harness stubs the GUI; pluginval on
Windows CI owns VST3/editor validation. Listening character in a DAW
is unverified here. Downstream monitor/PA gain and transducers are
outside the plugin's control; the plugin guarantees only the digital
bounds above (peak ≤ 2.0 by §3.4, loop gain < 1 by §3, decay by G4).

## 6. Measured results (sandbox, 2026-12-26)

Headless ASan+UBSan suite (`plugins/YoinReverb/tests/tests.cpp` via the
repo harness with the TESTS override): 433 checks, 0 failures, plus
extra fuzz rounds. Key measurements: sustained worst-corner noise RMS
0.13 (gate 0.80); stereo balance ≤ 0.15 dB; Harmonics 2nd-harmonic rise
≈ 18 dB at 100 %; effective T60 ratios 0.97 / 0.94 of nominal;
partition invariance bit-exact; zero allocations in processBlock;
Dry100/Wet0 bit-exact. Editor and processor syntax-compiled clean
(-Wall -Wextra) against the pinned JUCE 8.0.18-security headers with
the shared-editor stubs (this caught and fixed four real API errors).
**Not verified in this sandbox:** full CMake/VST3 build and pluginval
strictness 10 (no cmake/pkg-config/X11/freetype dev libraries here;
CMake configure stops at JUCE's pkg-config module discovery) and live
GUI/DAW behaviour. Windows CI owns those gates; treat them as pending,
not passing. Listening character is likewise unverified.
