# YoinReverb — design note (written before DSP code, `docs/agent-workflow.md` §5)

New plugin, no existing sound/state to preserve. Parameter IDs, ranges,
skews, defaults and choice order below are frozen at first ship
(`docs/parameter-rules.md` §2.3); XML root tag `yoinreverb` v1.
No APVTS (repo caution, `AGENTS.md` top): plain `addParameter()` with
cached raw pointers, manual XML state. DSP lives in
`source/PluginProcessor.{h,cpp}`; the unique layout lives in
`source/YoinReverbEditor.{h,cpp}` (subclass of shared `BasePluginEditor`,
`CustomPanel{}`), exactly as instructed. All files stay inside
`plugins/YoinReverb/`; the headless suite is `tests/tests.cpp` in this
folder and is compiled/run from `/tmp` with the repo harness machinery
pointed at it (no repo file outside this folder is created by this work;
harness build artefacts are git-ignored and removed).

## Layout (exact, from the supplied templates)

Editor is 1000×667 (the supplied `background.png` size, drawn full-bleed).
Measured washi panels in that image: tall panels x 92–356, 368–632,
645–907 at y 89–494; wide panel x 82–918 at y 506–614; thin strip
x 8–990 at y 629–657; wood strip across the top (shared preset bar sits
there, `YOIN` is drawn on the small top-left label x 19–121, y 12–42).

- **I. The Registration Notch** (panel 1): `PRE-DELAY` knob, `EARLY LEVEL`
  knob below it, horizontal `EDGE … SOFT` slider at the panel bottom.
- **II. Bokashi in Code** (panel 2): `WASH`, `DECAY`, `SIZE` knobs down the
  left; drawn 4×4 hexagon diagram labelled `FDN ×16` on the right.
- **III. Absorbency of Paper** (panel 3): `DAMPING` heading with three
  horizontal sliders `HIGH` / `MID` / `LOW`; `harmonics` knob;
  `MODULATION` strip with `DEPTH` and `RATE` knobs;
  `DRY` knob, the word `MIX` between the knobs, `WET` knob
  (two level knobs — there is no third mix knob in the template).
- **The Twelve Cards** (wide panel): title tab, `Morph` horizontal slider,
  and the exact supplied 12-card strip (2268×279, twelve 189-px slots,
  Jan→Dec left to right: Matsu, Ume, Sakura, Fuji, Ayame, Botan, Hagi,
  Susuki, Kiku, Momiji, Yanagi, Kiri). Click a card = Card A,
  Shift-click = Card B; `Morph` blends A→B. The thin bottom strip shows
  the current A/B card names and that hint.
- Knobs/sliders that `BasePluginEditor::placeControl` can render are placed
  through it (shared `ParameterControl`: host-synced, double-click reset,
  and **right-click → host context menu** via
  `showContextMenuForParameter`). `placeControl` cannot render a horizontal
  slider, so the four horizontal sliders (Edge, Damping ×3, Morph) are a
  small editor-local `juce::Slider` subclass that reproduces the same
  contract by hand: normalised 0–1 range bound to the parameter,
  `begin/endChangeGesture`, `setValueNotifyingHost`, double-click return
  to default, parameter-listener sync, and right-click →
  `showContextMenuForParameter`. The card strip likewise routes
  right-click to the card parameter's host context menu. DAW right-click
  compatibility is therefore identical for every control.

## Signal flow (per sample)

```
in ─┬─ dry gain ─────────────────────────────────────────────┐
    └─ pre-delay (stereo, wet path only; dry onset untouched)│
         ├─ mono sum → early buffer (100 ms) → 24 taps ─┐    │
         └─ 4 nested Schroeder allpasses /ch → Wash blend ─┐  │
                                                           ▼  ▼
                                          FDN ×16 (Hadamard) ── wet sum
out = dry·in + wet·(early + fdn), final hard clamp [−2, 2]
```

1. **Pre-delay**: stereo ring, linear interpolation (weights ≥0, sum 1 →
   never boosts, `docs/DSP_RULES.md` §5). 0–200 ms, smoothed glide.
2. **Early reflections**: mono ring (max 100 ms); 24 fixed taps generated
   in `prepareToPlay` from `t_i = 2.0 + 3.1·i + 0.9·((7i) mod 4) ms`,
   gain ∝ exp(−t_i/28 ms) normalised to sum 1, pan_i = 0.85·sin(2.39996·i)
   with equal-power L/R law (ITD is the per-tap delay spread itself),
   one one-pole lowpass state per tap. `Edge` moves the shared tap
   lowpass cutoff exponentially 16 kHz (EDGE, crisp) → 900 Hz (SOFT).
   Feedforward only — cannot sustain.
3. **Input diffusers**: 4 series Schroeder allpasses per channel,
   delays 3.1 / 5.7 / 11.3 / 23.9 ms, coefficient g = 0.55 (allpass ⇒
   |H| = 1). `Wash` crossfades dry→diffused input to the FDN
   (0 % is exactly the un-diffused input by the blend formula).
4. **FDN**: 16 lines, base lengths the 16 distinct primes
   1163, 1249, 1321, 1361, 1423, 1493, 1543, 1613, 1693, 1741, 1801, 1871,
   1933, 1993, 2069, 2111 samples at 44.1 kHz (26.4–47.9 ms, mean 37.4 ms).
   At other rates/sizes the lengths scale in physical time (ms), so the
   sample counts are prime only at the 44.1 kHz / 100 % reference —
   recorded honestly here rather than claimed universally.
   Effective length_i = base_i · Size% · cardSizeScale, smoothed.
   Readout: cubic Lagrange fractional delay, output clamped to
   [min,max] of its 4 neighbours (never boosts a stored sample, §5),
   plus per-line wandering modulation (below).
   Per line, in `DSP_RULES` canonical order: read → sanitise →
   1st-order DC blocker (15 Hz) → 3-band damping (below) →
   Hadamard mix (Sylvester H16 × 0.25, orthogonal/unitary) →
   × RT feedback gain → in-loop soft-clip (below) → + input injection
   (0.25·Hadamard columns of diffused L/R) → clamp ±2 → write.
   Outputs: rows 0/1 of H16 × 0.25 over the damped line signals.
   Mono is a centre source: it feeds column 0 only and reads row 0 only
   (duplicating mono into column 1 would cancel odd injections and read
   only even lines — a near-null mode measured at ~10× too-fast decay).
5. **Modulation**: per line phase (double) advancing once per sample
   (block-size invariant), rate = RateHz × (0.71 + 0.37·frac(i·0.618034)),
   signal 0.7·sin φ + 0.3·sin(2.13φ + i) ∈ [−1,1]; deviation =
   Depth% · cardModScale · 0.4 % of that line's length (max ≪ length,
   read pointer always behind the write pointer with margin).
6. **Damping (in-loop, per line)**: cascade one-poles lp1 (700 Hz),
   lp2 (cascade, 6000 Hz). low = lp2, mid = lp1−lp2, high = x−lp1
   (components sum to x exactly). Gains: low 1−0.50·dL, mid 1−0.60·dM,
   high 1−0.55·dH, each ∈ [0.4, 1]. The grid computation in `prepare`
   (256 log-spaced points, 20 Hz–20 kHz) mirrors an offline brute force
   over the full gain box at 44.1/48/96/192 kHz (|H_damp| ≤ 1.033
   worst case in that box, 1.000 at 44.1/48 kHz); per block the RT gain
   is capped by 0.99/|H_damp|_max over the grid (below), keeping the
   small-signal loop gain ≤ 0.99 at every frequency.
7. **Mineral saturation / safety soft-clip (in-loop, always on)**:
   p = HadamardOut · gRT; y = (C/d)·tanh(d·p/C), C = 0.5 (−6 dBFS,
   `DSP_RULES` §2 ceiling class), d = 1 + 3·Harmonics01.
   Slope ≤ sech²(·) ≤ 1 everywhere, small-signal slope exactly 1
   (gain-normalised shaper), ceiling C/d ≤ 0.5. At Harmonics 0 % this is
   the mandatory safety clip only — deliberately *not* bit-linear,
   because §7/DSP_RULES §2 outrank the "0 % exactly linear" drive
   convention; recorded here as the reason.
8. **RT gain from Decay**: Decay is an RT60 in seconds [DEF] of the
   least-damped band. Formula gain g = 10^(−3·T_mean/RT60) with T_mean
   the mean effective line length (physical seconds); the applied
   pre-damping gain is min(g / maxBandGain, 0.99/|H_damp|_max) — the
   division anchors the stated RT60 at the least-damped band (other
   bands decay faster, HF fastest: the intended darkening), the
   second term is the documented internal safety clamp (§2.4) that
   bounds the *effective* loop gain ≤ 0.99 at every frequency.
   Pre-damping gain can exceed 1 only together with band gains < 1
   whose product the cap bounds. Card decay scaling clamps effective
   RT60 to [0.1, 12] s before the formula.

## Gain / energy map (audio-safety §2.1 — no path exceeds unity except the
## documented final clamp, which is a guard, not gain)

| Path | Max gain | Bound |
|---|---|---|
| dry | Dry% ≤ 1.0 | exact unity at 100 % |
| pre-delay readout | 1.0 | linear interp, weights sum 1 |
| early taps | Early%·card ≤ 1.2, tap gains sum 1 | feedforward |
| allpass diffusers | 1.0 | \|H\|=1; Wash blend convex |
| damping | ≤1.033 worst freq. (gain box) | measured grid, see above |
| Hadamard | 1.0 norm | orthogonal ×0.25 |
| FDN loop | pre-gain × \|H_damp\| ≤0.99 by cap, clip slope ≤1 | effective loop ≤0.99 ∀ settings/rates; pre-gain alone may exceed 1 only with damping <1 |
| injection / output rows | 0.25 factors | unitary matrix |
| wet | Wet% ≤ 1.0 | after the unitary factors, no makeup |
| card morph | convex blend of card vectors | clamped to param ranges |
| final | clamp ±2.0 | no tanh/limiter on master (§7) |

## Safety case (audio-safety §2/§3)

- **Assumptions**: supported 44.1–192 kHz, mono/stereo in=out,
  any block size incl. 0/oversized; float and double `processBlock`;
  input sanitised per sample (`!(−100≤x≤100) → 0`, then clamped ±2 —
  NaN-safe under `/fp:fast`, never `isnan`). Plugin cannot control
  downstream monitor gain — the guarantee here is digital only.
- **Loop argument**: §above. Every circulating write is sanitised,
  clamped ±2, DC-blocked, damped, and soft-clipped on the feedback
  product. Effective small-signal loop gain < 1 at all frequencies,
  settings, rates; large-signal slope only decreases (tanh). Early and
  diffuser paths are feedforward/unitary. No self-oscillation by
  construction; no resonant filters (Q n/a); cutoffs ≤16 kHz < 0.45·SR.
- **Worst cases measured by `tests/tests.cpp` (criteria fixed here,
  before the run)**: defaults; all-min / all-max endpoints; max
  Decay×Size×card-morph with min damping; Harmonics 100 %; impulse,
  sine, noise, DC-step and hostile ±10/NaN-pattern inputs (finite
  pattern via range check); silence-after-excitation decay gate:
  after a 0.5 s burst ends, output RMS in the final second ≤ −60 dB
  rel. burst peak and still falling, with the render length ≥ 1.5× the
  effective RT60 after the burst (6 s at defaults, 16 s at all-max),
  peak ≤ 2.0 always, output DC |mean| ≤ 1e-3 on
  silence-after-impulse, no sustained plateau; Dry 100/Wet 0
  nulls to dry within 1e-4 (pre-delay is wet-only); block-size
  partition invariance (64 vs 512 null < −80 dB); 44.1k vs 96k
  same-setting bounded + decaying; zero-length block; state
  save→load→same render; corrupt state (garbage XML / out-of-range
  values) → clamped safe defaults, bounded output.
- **Transitions**: all continuous params smoothed (below); card
  changes crossfade via 100 ms one-pole smoothing of the card vector;
  no allocation in `processBlock` (all rings allocated in prepare);
  `reset` on re-prepare zeroes all state.
- **Residual risks**: un-audible-by-design differences at extreme
  corners (RT cap), cubic-interp neighbour clamping, prime lengths
  only exact at the reference rate/size (all recorded above).
  GUI/VST3 hosting is pluginval's gate in CI, not claimed here.

## Parameter record (`docs/parameter-rules.md` §7) — all [DESIGN] unless noted

Common: `AudioParameterFloat` v1, `withLabel`,
`withStringFromValueFunction`/`withValueFromStringFunction` mirroring the
editor text, continuous (interval 0) except where noted. Smoothing:
**S1** = `SmoothedValue<double>` 0.02 s (gains/damping/wash/harmonics —
the PassThrough-verified ramp, adopted as this plugin's [DESIGN] record);
**S2** = 0.05 s (pre-delay, size, decay, edge, mod depth/rate — delay-time
glides, DSP_RULES §5); card vector 0.1 s one-pole crossfade; choices
discrete, crossfaded through that card smoothing. All read once per block
via cached raw atomic pointers.

| ID | Name (unit) | Range / step | Default | Mapping | DSP meaning / neutral |
|---|---|---|---|---|---|
| pre_delay | Pre-Delay (ms) | 0–200 ms, int. 0.1 | 10 ms | power skew, centre 25 ms (fine low-end resolution) | wet-only delay; 0 ms exact |
| early_level | Early Level (%) | 0–100 % | 40 % | linear | × tap sum; 0 % exact silence of early path |
| edge | Edge (%) | 0–100 % | 30 % | linear | 0=EDGE 16 kHz … 100=SOFT 900 Hz tap LP |
| wash | Wash (%) | 0–100 % | 55 % | linear | dry↔diffused blend; 0 % exact un-diffused |
| decay | Decay (s) | 0.2–8 s, int. 0.01 | 2.8 s | power skew, centre 2.0 s | RT60 [DEF]; gRT formula above |
| size | Size (%) | 50–150 % | 100 % | linear (centre=midpoint) | scales all FDN lengths in ms |
| damp_high | Damping High (%) | 0–100 % | 45 % | linear | high band gain 1−0.55d |
| damp_mid | Damping Mid (%) | 0–100 % | 25 % | linear | mid band gain 1−0.60d |
| damp_low | Damping Low (%) | 0–100 % | 15 % | linear | low band gain 1−0.50d |
| harmonics | Harmonics (%) | 0–100 % | 0 % | linear | drive d=1+3d into in-loop clip; 0 %=safety clip only (see §7 above) |
| mod_depth | Depth (%) | 0–100 % | 35 % | linear | ×0.4 % of line length; 0 % exact static reads |
| mod_rate | Rate (Hz) | 0.05–2.5 Hz, int. 0.01 | 0.35 Hz | power skew, centre 0.4 Hz | × per-line incommensurate factor |
| dry | Dry (%) | 0–100 % | 100 % | linear | dry gain; 100 % exact unity |
| wet | Wet (%) | 0–100 % | 80 % | linear | wet gain; 0 % exact dry-only out |
| card_a | Card A (choice) | Jan Matsu…Dec Kiri (12, order frozen) | 0 Jan Matsu | discrete | morph source |
| card_b | Card B (choice) | same list | 10 Nov Yanagi | discrete | morph target |
| card_morph | Morph (%) | 0–100 % | 0 % | linear | 0 % exact Card A (branch), 100 % exact Card B |

Skew curves (convertFrom0to1 at 0/.25/.5/.75/1): pre-delay
0/3.1/25/84.4/200 ms; decay 0.2/0.62/2.0/4.44/8 s; rate
0.05/0.10/0.40/1.14/2.5 Hz. Centres strictly interior (JUCE §3.2).

## The twelve cards (macro-topology vectors, [DESIGN] with reasons)

Fields: sizeScale, washΔpp, earlyScale, edgeΔpp, dampH/M/LΔpp,
modScale, decayScale, harmonicsΔpp. Effective values are clamped to the
parameter ranges; morph blends A→B convexly. Jan eve (tight, lifted HF
damping, crisp early) and Nov Yanagi (wide wash, deep mod, dark HF) are
the two the supplied text describes; the rest follow the same fields by
seasonal character (small/dry ↔ large/wet, bright ↔ dark).

| # | Card | size | washΔ | early | edgeΔ | dHΔ | dMΔ | dLΔ | mod | decay | harmΔ |
|---|---|---|---|---|---|---|---|---|---|---|---|
| Jan | Matsu (Pine) | .85 | −5 | 1.10 | −20 | −20 | −5 | 0 | .80 | .90 | 0 |
| Feb | Ume (Plum) | .80 | −10 | 1.15 | −25 | −25 | −10 | 0 | .70 | .80 | 0 |
| Mar | Sakura (Cherry) | 1.00 | +5 | 1.00 | −5 | −10 | 0 | 0 | 1.00 | 1.00 | +5 |
| Apr | Fuji (Wisteria) | 1.05 | +10 | .95 | +5 | −5 | +5 | +5 | 1.10 | 1.05 | +5 |
| May | Ayame (Iris) | .95 | 0 | 1.05 | −10 | −5 | 0 | +5 | .90 | .95 | 0 |
| Jun | Botan (Peony) | 1.15 | +10 | .90 | +10 | +5 | +5 | +10 | 1.20 | 1.10 | +10 |
| Jul | Hagi (Bush Clover) | 1.10 | +15 | .85 | +15 | +10 | +10 | +5 | 1.30 | 1.05 | +5 |
| Aug | Susuki (Pampas) | 1.30 | +20 | .80 | +20 | +15 | +10 | +10 | 1.40 | 1.25 | +15 |
| Sep | Kiku (Chrysanthemum) | 1.00 | +5 | 1.00 | 0 | −10 | −5 | 0 | 1.00 | 1.00 | +10 |
| Oct | Momiji (Maple) | .90 | −5 | 1.10 | −10 | 0 | +5 | +5 | .90 | .95 | +5 |
| Nov | Yanagi (Willow) | 1.10 | +25 | .90 | +25 | +25 | +15 | +10 | 1.80 | 1.15 | +5 |
| Dec | Kiri (Paulownia) | 1.20 | +10 | .95 | +5 | +5 | +15 | +15 | 1.10 | 1.20 | +10 |

## Test plan

`tests/tests.cpp` (in this folder, run via the harness machinery from
`/tmp`): parameter-record audit (IDs, ranges, defaults, skew centres,
choice order), neutrals (Wet 0 null, Morph 0/100 exactness, Wash 0,
Depth 0), safety/decay gates above, endpoints + all-max combo,
hostile input, corrupt state, zero/oversized blocks, partition
invariance, 44.1/96 kHz, mono. CMake configure/build for all targets
attempted; any unavailable dependency reported honestly (GUI/VST3
validation remains pluginval in CI per `tools/headless-test/README.md`).
