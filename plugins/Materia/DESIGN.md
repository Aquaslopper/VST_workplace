# Materia Chain — design note & safety case

New plugin (design note written before any `.cpp`, per
`docs/agent-workflow.md` §5). Concept: a serial four-slot multi-FX whose
slots are **equippable materia orbs**, modelled on the materia systems of
*Final Fantasy VII* (1997) — researched online, all art drawn in code, no
game assets, logos, fonts or sprites are used anywhere.

## Research basis (online sources, accessed 2026-12-27)

- **Window colours.** FFVII's config screen stores one RGB colour per
  window *corner*; the defaults are blue 176 (top-left), blue 128/80
  (off-diagonals) and blue 32 (bottom-right) — the window is a
  four-corner gradient, not a flat colour or a two-stop linear gradient
  (Final Fantasy Wiki, "Menu (Final Fantasy VII)"; Qhimm forums give the
  full RGB triples TL 0/88/176, TR 0/0/80, BL 0/0/128, BR 0/0/32).
  The editor therefore bilinearly interpolates those four corners.
- **Materia colours/types.** Green = Magic, Yellow = Command, Red =
  Summon, Blue = Support, Purple = Independent. Support materia has *no
  effect on its own*; it only modifies the orb in the **linked** slot of
  a joined socket pair (Final Fantasy Wiki, "Materia (Final Fantasy
  VII equipment)"; iTechGuides FF7 materia guide). Materia earns AP
  while equipped, used or not.
- **Linked slots.** Equipment sockets may be single or joined by a bar;
  a Support orb in one socket of a joined pair modifies its partner
  (e.g. Restore + All, Lightning + All). Compatibility is not universal.
- **Limit Gauge.** Fills as the character takes damage / staggers
  enemies; using a Limit Break depletes it (GameFAQs FFVII Remake
  guide; r/FFVIIRemake UI breakdown, which also notes the *original*
  FFVII Limit bar has a rainbow effect at maximum). The editor's full
  gauge shimmers rainbow; activation drains it.

Where the plugin deliberately departs from lore (recorded, not hidden):
orbs are tinted by *element* (red Fire, yellow Bolt, …) rather than by
the game's five category colours, because the category is the
*effect family* here and the element name is what a musician needs;
slots hold any orb type (no support/summon socket restrictions);
"Support link" is a per-pair toggle rather than a blue orb occupying a
socket, so no slot is wasted doing nothing.

## Signal flow

```
in ─ sanitize ±2 ─ HPF ─┬─► Slot 1 ─► Slot 2 ─► Slot 3 ─► Slot 4 ─►┐
                        └─ dry (parallel tap) ──────────────────────┴─ Mix ─ Output ─ clamp ±2
```

Four serial slots, signal left→right, in two pairs (1–2, 3–4). Each slot
is one orb type (Choice, §parameter record):

| Orb | Colour | Effect | Amount means | Time means | Level means |
|---|---|---|---|---|---|
| Empty | — | slot bypassed exactly | — | — | — |
| Fire | red | tanh drive, gain-compensated | pre-gain 0…+24 dB | unused | slot gain 0…125 % |
| Bolt | yellow | feedback delay (canonical loop, `docs/DSP_RULES.md`) | feedback 0…85 % | delay 1…1000 ms | wet level 0…125 % |
| Water | blue | modulated-delay chorus | depth 0…25 ms | LFO 0.05…8 Hz | wet mix 0…100 % (clamped) |
| Wind | teal | 4-stage one-pole allpass phaser | sweep depth 0…1.5 oct | LFO 0.05…6 Hz | wet mix 0…100 % (clamped) |
| Ice | pale cyan | shaped-sine tremolo gate | depth 0…100 % | LFO 0.1…20 Hz | slot gain 0…125 % |
| Earth | brown | bit-crush + sample-&-hold | bits 16…2 | hold 200…20000 Hz | slot gain 0…125 % |
| Holy | ivory | tilt (LF/HF balance) | −12…+12 dB tilt, 50 % = flat | unused | slot gain 0…125 % |

Every non-empty slot ends in a one-pole lowpass ("Tone", 200 Hz…18 kHz).
`Time` is a single physical-unit parameter (ms); per-type rate meanings
use one shared helper (`timeMsToHz`, range-mapped in the log domain over
1…1000 ms) defined once in `PluginProcessor.h` and used by DSP and
editor hint text alike (`docs/parameter-rules.md` §2.1).

### Support links (blue materia, translated)

`link_a` / `link_b` (one per joined pair). When ON **and** the previous
slot of the pair holds an orb, the linked (second) slot is boosted,
FFVII-style: Amount ×1.25 clamped to the type's physical maximum
(so Bolt feedback can never exceed its 85 % design bound — for Bolt the
bonus goes to wet level ×1.25 instead), and Tone ×1.5 clamped to
18 kHz. The boost is applied to the raw value before the per-sample
smoother, so the parameter still means what it says at the knob
(`docs/DSP_RULES.md` §§2, 7) and the change itself is smoothed.

### Limit Break (translated)

Display only (atomics to the editor, never an automatable parameter —
`docs/parameter-rules.md` §2.5). A post-HPF input envelope fills the
gauge (`fill += env·dt·0.9`, passive leak 0.02/s — the gauge persists
like the game's, draining empties over ~50 s of silence). Toggling
`limit_break` while gauge > 0.02 activates Limit Break: gauge drains
at 0.4/s (full gauge ≈ 2.5 s eruption), Fire gains +12 dB pre-gain
(≤ +36 dB total, still gain-compensated), every non-empty slot level
×1.2. All paths smoothed (50 ms boost ramp). Activation is
excitation-bound: it cannot sustain itself — with silent input the
gauge still drains while active and the effect self-disengages at 0.

## Topology & gain map (audio-safety §2.1)

Paths with gain > 1, all written down, none hidden:

- Fire: `tanh(x·g)/tanh(g)`, g ≤ 2^((24+12)/20) ≈ 63. Small-signal gain
  is exactly 1 by the normalisation (at Amount 0 % the branch is
  exactly linear: output = input). Output magnitude ≤ 1/tanh(g)·|tanh|
  < 1.0·(1/tanh(g)) — bounded by `1/tanh(g) ≤ ~1.004` for g ≥ 2, and the
  final clamp covers the rest. This is shaper normalisation, not makeup.
- Holy tilt: HF path gain up to `1 + 1.5·|t| ≤ 2.5` (+8 dB) at full
  tilt, LF gain 1. Documented; final clamp bounds transients.
- Slot Level ≤ 125 % (×1.25), further ×1.2 in Limit Break →
  worst-case slot gain 1.5 (+3.5 dB) per slot, ×4 slots in series before
  the Output control (+24 dB max) — every stage is individually bounded
  and the mandatory final `[-2, 2]` clamp is the last line, per
  `AGENTS.md` §7. No unrequested output limiter/saturation exists.
- Bolt feedback loop: canonical order per `docs/DSP_RULES.md` §1 —
  read → 15 Hz DC blocker → 4.5 kHz band-limit LP → soft-clip of the
  **product** `0.5·tanh(delayed·fb / 0.5)` → sum input → write.
  Effective loop gain ≤ fb ≤ 0.85 at every frequency (DC blocker ≤ 1,
  LP ≤ 1, soft-clip slope ≤ 1), so the loop is strictly lossy at all
  settings, rates and delay times including 1 ms. Delay-time changes go
  through a 25 Hz one-pole (rule §5); interpolation is linear with
  weights summing to 1 (never boosting).
- Water chorus reads the same kind of ring feedforward (no loop).
  Wind allpasses have |H| = 1 per stage; wet/dry mix weights sum to 1.
  Ice gain ∈ [0, 1]·Level. Earth quantiser output ≤ input magnitude
  (+½ LSB quantisation error, bounded by step ≤ 0.5 at 2 bits, covered
  by the final clamp).

## Safety case (audio-safety §2)

1. **Topology/gain map:** above. No hidden makeup, no AGC, no master
   limiter. Defaults never produce a gain jump (default patch ≈ unity
   small-signal).
2. **Loop energy:** Bolt is the only feedback loop; effective loop gain
   ≤ 0.85 < 1 everywhere (argument above). All other slots are strictly
   feedforward or |H| = 1 allpasses mixed with weights summing to 1.
   No self-oscillation is possible at any endpoint.
3. **Assumptions:** inputs are host audio buffers (any finite float is
   sanitised to ±2 before DSP; NaN/Inf/hostile magnitudes become
   clamped/zero — comparisons only, safe under `/fp:fast`); sample
   rates derived in `prepareToPlay` (invalid rates fall back to
   44.1 kHz); mono/stereo, float+double. Downstream monitor gain and
   transducers are outside the plugin's control and not guaranteed.
4. **Worst cases tested** (headless suite): all-min/all-max endpoints
   per parameter, all-max-everything (Fire 100 % + 125 % level ×4 slots
   +24 dB out), 1 ms & 1000 ms delay at max feedback, silence after
   excitation (decay-to-silence gate), hostile input (±1e30, Inf, NaN),
   corrupt/foreign state XML, zero-length and 8192-sample blocks,
   44.1/48/96/192 kHz, mono, double precision, block-partition
   invariance (B1), Limit fill/drain/self-disengage.
5. **Measurements:** `tools/headless-test/plugins/Materia/tests.cpp`
   (ASan+UBSan). Pass criteria were fixed in the suite before the run:
   finite output everywhere, peak ≤ 2.0, no sustained near-full-scale
   plateau (> 5 s at RMS > 1.0 fails), DC-blocked delay tail decays
   below −60 dBFS within 1 s of silence at 10 ms/max-feedback,
   transparency bit-exact at neutral, state round-trip null.

**Residual risks:** GUI/editor path is not covered headless (pluginval
in CI owns it, per harness README); no allocation-trap hook in the
suite (ASan catches the memory errors, pluginval strictness 10 is the
RT gate); Limit Break is intentionally loud-but-bounded — the final
clamp, not taste, is the guarantee; orb-switch transitions crossfade
5 ms from dry after zeroing slot state (one bounded step at the block
boundary, documented in §transitions).

### Transitions
Orb type and support-link changes apply at block boundaries; the slot
state is zeroed and the slot crossfades dry→effect over 5 ms. All
continuous parameters are `SmoothedValue<double>` (20 ms ramps;
Limit boost 50 ms). Sample-rate/layout changes re-prepare and reset
to silence-deterministic state.

## Real-time safety

No allocation, lock, I/O or throw in `processBlock`. All rings/states
are allocated in `prepareToPlay` (sized from the actual sample rate,
1 s per slot channel). Parameters are read once per block via cached
raw pointers (`AudioParameterFloat::get()` / choice `getIndex()`),
smoothed per sample once (not per channel). LFO phases and delay
smoothing advance once per sample, block-size independent (bar B1).
Recursive state is `double`, sanitised by magnitude range checks
(`v >= -2 && v <= 2 ? v : 0` class) after every state write — never
`isnan/isinf` under `/fp:fast`. No APVTS (repo rule for new code);
state is plain XML keyed by parameter ID under root tag
`materiachain`, clamped on load.

## Editor (the FFVII design)

Custom editor on the shared `BasePluginEditor(CustomPanel)` base (so
the repo preset bar, parameter context menus and hardware knobs come
along): full-window bilinear four-corner blue gradient using the
researched default corner colours, white/silver bevel rings, drop-
shadowed white text, materia-socket orb drawings (sphere shading +
element colour + three-letter code), joined-pair link bars that glow
blue when Support is active, and a battle-style bottom window holding
the rainbow-at-full Limit gauge and LIMIT BREAK button. Knobs are the
shared hardware knobs (repo consistency) placed per slot; orb type is
a combo box (a stepped knob would be unusable). All game-looking art
is primitive-drawing code — no Square Enix assets.

## Parameter record (`docs/parameter-rules.md` §7)

Root tag `materiachain`, all IDs version hint 1, frozen on release.
Common per-slot rows (i = 1..4):

| ID | Name/unit | Type | Range + step | Default | Mapping / DSP meaning | Smoothing |
|---|---|---|---|---|---|---|
| `orb_i` | Orb i | Choice | Empty, Fire, Bolt, Water, Wind, Ice, Earth, Holy (order frozen) | 1:Fire 2:Bolt 3:Water 4:Empty [DESIGN preset] | discrete; switch zeroes slot state + 5 ms fade | none — discrete, block boundary |
| `amt_i` | Amount % | Float | 0…100 %, step 0.1 | 35/30/40/50 [DESIGN] | per-type table above; 0 % = clean/linear for Fire & Earth by branch | 20 ms |
| `time_i` | Time ms | Float | 1…1000 ms, step 1 ms | 375/800/800/800 [DESIGN] | power skew, centre 250 ms (interior; finest travel at musical echo times); per-type meaning via `timeMsToHz` | 20 ms (delay time additionally 25 Hz one-pole in-loop) |
| `tone_i` | Tone Hz | Float | 200…18000 Hz, step 1 Hz | 12000 [DESIGN] | power skew, centre 4000 Hz; one-pole LP after the effect | 20 ms |
| `lvl_i` | Level % | Float | 0…125 %, step 0.1 | 90/35/70/80 [DESIGN] | slot gain / wet mix per table | 20 ms |

| ID | Name/unit | Type | Range | Default | Mapping / meaning | Smoothing |
|---|---|---|---|---|---|---|
| `link_a`, `link_b` | Support Link A/B | Bool | on/off | off [DESIGN] | §Support links; bonus applied pre-smoother, clamped | via amt/tone smoothers |
| `hpf` | HPF % | Float | 0…100 % | 0 % = bypassed exactly [DEF neutral] | 0 % branch off; else 10…250 Hz log map one-pole HP | 20 ms |
| `mix` | Mix % | Float | 0…100 % | 100 % [REPO §6 insert default] | parallel dry/wet, exact ends by branch | 20 ms |
| `output` | Output dB | Float | −24…+24 dB, step 0.01 | 0 dB = unity [DEF] | linear in dB (template record basis) | 20 ms |
| `limit_break` | Limit Break | Bool | on/off | off | §Limit Break; gauge is display-only atomics, not a parameter | 50 ms boost ramp |

Skew centres are strictly interior (250 ∈ (1,1000), 4000 ∈
(200,18000)); `convertFrom0to1(0.5)` returns the centre by construction
[JUCE `juce_NormalisableRange.h` 8.0.18-security]. These are power
skews, not logarithmic tapers, and are recorded as such. Changing any
range/skew/default/order after release is a §2.3 state change.

## Test plan

Headless suite per `tools/headless-test/README.md` (non-APVTS path:
`build.sh plugins/Materia`, processor-only compile, editor stubbed):
parameter-record verification (count, IDs, ranges, defaults, skew
centres, choice order), neutral transparency (bit-exact), wet-alive
default patch, per-parameter endpoint renders, fuzz sweep, lifecycle
(rate/block/layout churn), hostile input, state round-trip,
partition invariance, delay decay gate, Limit lifecycle. CMake build
of the VST3 target plus pluginval in CI remain the host gates.
