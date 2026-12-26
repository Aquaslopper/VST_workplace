# YoinReverb — design note (agent-workflow §5 gate, written before any .cpp)

YOIN (余韻) is a stereo/mono feedback-delay-network reverb built to the
supplied templates: `assets/background.png` (1000×667 panel artwork),
the layout template (three control panels + twelve-cards strip), and
`assets/cards.png` (2268×279, the exact twelve Hanafuda cards).
No artwork was generated or altered: both PNGs are byte-identical
copies of the supplied uploads (md5 verified at copy time).

Scope note: `AGENTS.md`/`docs/agent-workflow.md` §5 asks for this note
in `docs/` or the PR description. The task instruction forbids writing
outside the plugin folder, so this note lives here in
`plugins/YoinReverb/` instead. Nothing outside this folder is created
by this change except (a) the standalone test binary area under `/tmp`
and (b) the headless harness build products the harness itself writes.

## 1. Topology (per sample, canonical DSP_RULES order)

```
in ─sanitise→ Pre-Delay ring ─┬─ Early Reflections (24 taps, ITD, LP shadowing) ─┐
                              └─ Input diffusers (4× Schroeder all-pass, Wash)   │
                                   → mono sum → 16× FDN ──────────────────────────┤ wet
dry = in ─────────────────────────────────────────────────────────────────────────┘
out = dry·DryGain + wet·WetGain → final hard clamp [-2, 2]
```

FDN loop, per line i, exactly `docs/DSP_RULES.md` §1 order:
read (modulated, clamped-weight cubic, see §4 below) → in-loop DC
blocker (1st-order HPF, 15 Hz) → in-loop damping chain
(LOW shelf-down blend, MID one-pole LP blend @900 Hz, HIGH one-pole LP
blend @6.5 kHz; every stage a convex blend, proven ≤1 magnitude in §3)
→ × decay gain g_i (≤0.98, §5) → Mineral Pigment soft saturator
(`tanh(x·k)/k`, k=1+4·amount; **exactly identity by branch at
Harmonics = 0 %**) → mandatory safety soft-clipper bounding the
feedback product, `0.5·tanh(x/0.5)` (ceiling 0.5, the top of the
DSP_RULES §2 range — applied on the product `delayed·feedback`
including the decay gain) → 16×16 Sylvester Hadamard mix (scaled 1/4,
energy-preserving) + input injection (b = Hadamard row 2 /4, ‖b‖=1)
→ magnitude-sanitised write, clamped to [-2, 2].

Early Reflections: 24 uneven taps (3.1–95.3 ms table in the DSP
header), gains `0.82^i` normalised to Σ=1, golden-angle pan per tap
(constant-power weights, ITD ±0.6 ms per tap side), one shared
one-pole LP state per tap/channel whose cutoff is the Edge control
(1200 Hz fully Soft → min(16 kHz, 0.45·sr) fully Edge, exponential).

Diffusers: 4 series Schroeder all-passes per channel, prime delays
337/401/461/557 samples @44.1 kHz (scaled by sr), coefficient
g = 0.15+0.60·Wash (|g|<1 ⇒ all-pass magnitude 1), blended with the
dry diffused input by Wash as a convex mix (Wash=0 is the exact dry
signal by branch).

Modulation: 16 asynchronous LFOs (incommensurate rate ratios,
double phase state), offset ±3 ms·Depth·cardMul per line, applied to
the FDN read positions (never outside the allocated ring margin).

## 2. Gain map (every gain > 1 in the design, AGENTS §7 / audio-safety §1.2)

There is **no hidden makeup gain** anywhere (no AGC, no compensation
that separates from its stated purpose). The gains above unity are
the documented FDN readout ×3.0 below and the user-facing Dry/Wet level knobs
(max +6 dB = ×1.995) — the plugin's own documented level controls,
defaulting to 0 dB / −6 dB so plugin load produces no gain jump.
Everything else is ≤ unity by construction:

| Stage | Gain bound | Why |
|---|---|---|
| Input sanitiser | clamp to [-2, 2], non-finite → 0 | hostile input bound, stated assumption |
| Pre-delay read | linear interp, weights sum 1, both ≥0 | convex ⇒ ≤ max stored |
| Diffuser chain | all-pass |g|<1 ⇒ magnitude 1; Wash blend convex | ≤1 |
| ER taps | Σ tap gains = 1, pan weights ≤1, LP convex | ≤ max stored input |
| FDN decay g_i | ≤ 0.98 (clamped, §5) | <1 always |
| Damping chain | convex blends of LP/HP complements | ≤1 at every frequency (§3) |
| Mineral saturator | tanh(x·k)/k, k≥1 | ≤|x|, slope 1 at 0 |
| Safety soft-clip | 0.5·tanh(x/0.5) | ≤0.5, ≤|x| |
| Hadamard mix | (1/4)·H, H orthogonal ±1 | energy preserving |
| Injection b | row of H/4 | ‖b‖ = 1 |
| FDN outputs | Hadamard rows 0/1, /4, then documented readout gain ×3.0 (+9.5 dB) | readout only — outside the loop, cannot affect stability; compensates the 1/4 injection+readout dilution (measured: without it sustained-noise wet level is −16 dB rel. input, musically inaudible at defaults) |
| Ring writes | clamp [-2, 2] | state ceiling ≤2 (DSP_RULES §4) |
| Final guard | hard clamp [-2, 2] per sample | AGENTS §7, last numeric guard only |

Shaper normalisations: Mineral `tanh(x·k)/k` and safety clip are
both slope-1-at-origin, magnitude-non-increasing — neither needs
makeup compensation and none is applied.

## 3. Loop-energy argument (audio-safety §1.3)

Effective circulating gain per FDN lap, at any frequency and any
parameter setting, is the product of stages each proven ≤1 above,
times g_i ≤ 0.98, through an energy-preserving matrix:

- DC blocker: `y = a·(y₋₁ + x − x₋₁)`, a ∈ (0,1) ⇒ HPF magnitude ≤1.
- LOW blend `x − l·LP900…` uses `(1−l)x + l(x−LP(x))`; `1−LP(z)` for
  the one-pole LP above is a proper first-order HPF with magnitude
  ≤1 (0 at DC, <1 at Nyquist, monotone), and the blend is convex.
- MID/HIGH blends `(1−a)x + a·LP(x)` are convex ⇒ magnitude
  ≤ (1−a) + a·|LP| ≤ 1 by the triangle inequality.
- Mineral and safety clipper are magnitude-non-increasing pointwise.
- Hadamard/4 is orthogonal ⇒ Σ out² = Σ in² exactly.

Therefore circulating energy strictly decreases every lap
(×≤0.98² per line, further reduced by damping ≥ the LOW band and by
the clippers on large signals). No self-oscillation is possible at
any endpoint, automation value, sample rate (all gains derived from
physical units in `prepare`, rates 44.1–192 kHz traced in tests),
or after a state load (all values clamped to the same domains in
`beginBlock`). Interpolation never boosts: linear reads are convex;
the modulated FDN read uses Lagrange-3rd weights with negative
weights clamped to 0 and the remainder renormalised to sum 1
(§4), so it is also a convex combination of stored samples.

## 4. Documented deviation from the prose description

The prose (§IV) asks for "cubic fractional-delay interpolation";
unmodified Lagrange/Thiran cubics have negative lobes and can
overshoot the stored samples, which `DSP_RULES.md` §5 forbids
("interpolation must never boost amplitude"). DSP_RULES wins
(AGENTS hierarchy): the FDN read is a cubic Lagrange kernel whose
negative weights are clamped and renormalised — a non-boosting
cubic, smooth like the described brush-blend, bounded like a convex
mix. This is the only place the prose and the repo rules conflict.

## 5. Decay / Size / delay-length mapping

- Base FDN lengths: 16 mutually prime sample counts @44.1 kHz
  (1549…3271, 35.1–74.2 ms, verified prime; distinct primes are
  pairwise coprime), scaled by sample rate and by Size:
  `scale = 0.6·(1.6/0.6)^Size01 · cardSizeMul` (0 %→×0.6, 100 %→×1.6).
- Decay % → target RT60 by exponential map
  `RT = 0.4 · 50^Decay01 · cardDecayMul` seconds (0 %→0.4 s,
  100 %→20 s), then per line `g_i = min(0.98, 10^(−3·d_i/RT))` with
  d_i the line's (scaled) delay in seconds. Targets are recomputed
  once per block; per-line gains are slewed per sample by one-pole
  smoothers (τ≈47 ms), so automation never steps the loop gain.
  `getTailLengthSeconds()` returns this RT clamped to [0.1, 20].

## 6. The twelve cards (macro-topology morphing)

Cards are toggle `AudioParameterBool`s. Clicking a card in the
editor toggles it; the morph target is the arithmetic mean of the
active cards' factor rows (none active = neutral row), slewed
per-sample by double smoothers. One card = "draw", several =
"collage" (the prose's blend example), none = uncoloured. Factor
rows (sizeMul, washAdd, dampHighAdd, dampLowAdd, modMul, erTimeMul,
edgeAdd, decayMul) are a [DESIGN] table in `YoinReverbDSP.h`, the
single source of truth; January/November/August/October rows follow
the prose literally, the rest follow the same seasonal logic and
are recorded per-row in the header comment. Final morphed values
are clamped to the documented domains (washAdd ±0.3, damping adds
±0.4 then band totals clamped 0–1, modMul 0.4–2.0, erTimeMul
0.75–1.25, edgeAdd ±0.3, decayMul via RT clamp).

Card image tiles are **measured**, not guessed: in `cards.png`
(2268×279) the dark frames repeat at exactly 186 px pitch — outer
left frame x=25+186i, outer right x=196+186i, top frame y=9, bottom
y=272 — so the editor draws source rects `(25+186i, 9, 172, 264)`
from the untouched strip. Left-to-right they are Matsu, Ume,
Sakura, Fuji, Ayame, Botan, Hagi, Susuki, Kiku, Momiji, Yanagi,
Kiri (January…December, standard hanafuda order, matching the
prose's named cards).

## 7. Parameter record (parameter-rules §7; all values [DESIGN] unless tagged)

XML root tag `yoinreverb` (v1). IDs frozen on release. Smoothing:
continuous parameters are double smoothers advanced **once per
sample** (shared across channels), tau ≈8 ms (20 Hz class) for
delay times per DSP_RULES §5, ≈21 ms for gains/amounts, ≈47 ms for
decay gains and card morphs — all [DESIGN] ramp choices recorded
here. Reads: cached typed `AudioParameterFloat*` pointers read via `get()`
(an atomic load in pinned JUCE 8.0.18; APVTS's
`getRawParameterValue` does not exist without APVTS, verified in
the pinned source — same pattern as archive/DeepVerb), once per block. No APVTS (AGENTS caution: not requested, therefore forbidden
for new code).

| ID | Name / unit | Type, range, step | Default | Mapping / DSP meaning |
|---|---|---|---|---|
| pre_delay | Pre-Delay, ms | Float 0–200, 0.1 | 20 ms | power skew, centre 40 ms (interior; fine low end, convert(0.5)=40). Wet-path only delay; smoothed 20 Hz slew. |
| early_level | Early Level, dB | Float −60–0, 0.1 | −12 dB | linear in dB [DEF]; gain=10^(dB/20) per block; −60 dB ≈ ×0.001. |
| edge | Edge, % | Float 0–100, 0.1 | 50 % | linear %; ER LP cutoff 1200 Hz (0 %, Soft) → min(16 kHz, 0.45sr) (100 %, Edge), exponential. Editor slider poles follow the template (EDGE left, SOFT right) so its thumb position is inverted vs the value — documented here, tested via parameter text. |
| wash | Wash, % | Float 0–100, 0.1 | 50 % | linear %; all-pass g=0.15+0.60w and convex blend weight w. 0 % is exact dry by branch. |
| decay | Decay, % | Float 0–100, 0.1 | 55 % | linear % → RT60 exponential map, §5. |
| size | Size, % | Float 0–100, 0.1 | 50 % | linear % → delay scale 0.6–1.6, §5. |
| damping_high | Damping High, % | Float 0–100, 0.1 | 45 % | in-loop LP-blend amount @6.5 kHz. |
| damping_mid | Damping Mid, % | Float 0–100, 0.1 | 30 % | in-loop LP-blend amount @900 Hz. |
| damping_low | Damping Low, % | Float 0–100, 0.1 | 20 % | in-loop HP-blend amount @160 Hz (mud trim). |
| harmonics | Harmonics, % | Float 0–100, 0.1 | 0 % | mineral saturator amount; 0 % exactly linear by branch [SRC bkohagen via parameter-rules]. |
| mod_depth | Mod Depth, % | Float 0–100, 0.1 | 35 % | ±3 ms × depth × cardMul max offset. 0 % = static reads by branch (offset exactly 0). |
| mod_rate | Mod Rate, Hz | Float 0.05–8, 0.01 | 0.4 Hz | power skew, centre 0.6 Hz (interior). |
| dry_level | Dry, dB | Float −60–+6, 0.1 | 0 dB | linear in dB; 0 dB = unity exact [DEF]. |
| wet_level | Wet, dB | Float −60–+6, 0.1 | −6 dB | linear in dB; documented >unity gain only above 0 dB, user-controlled. |
| card_matsu … card_kiri (12) | Card <name>, — | Bool | false | discrete, no smoothing of the bool itself; morph factors slewed. Names: Matsu, Ume, Sakura, Fuji, Ayame, Botan, Hagi, Susuki, Kiku, Momiji, Yanagi, Kiri. |

Layout inventory check (template = parameters, nothing added):
Panel I: Pre-Delay, Early Level, Edge slider = 3. Panel II: Wash,
Decay, Size = 3 (hexagon tiling is artwork). Panel III: Damping
High/Mid/Low, Harmonics, Mod Depth, Mod Rate, Dry, Wet = 8.
Bottom strip: 12 card toggles. Total 26 automatable parameters.
There is deliberately no bypass/output/quality parameter — the
template has none, and bypass is the host's.

String conversion: dB 1-decimal `dB`, ms integer/1-decimal under
10 ms, % integer, Hz 2-decimal; each parameter carries matching
value-from-string parsing (numeric extraction) so hosts show/parse
the same text (parameter-rules §2.5).

## 8. Editor / DAW compatibility

`YoinReverbEditor` (in this folder, per task instruction) derives
from the shared `BasePluginEditor(CustomPanel{})`, so the shared
preset bar and the 30 Hz timer remain, and every control is a
native `juce::Slider`/button bound to its `AudioProcessorParameter`
with begin/end-change gestures. Right-click: every knob, slider
and card forwards `mouseDown` popup events to
`BasePluginEditor::showContextMenuForParameter`, which prefers the
host's own parameter context menu (host context) and falls back to
the shared menu with "Reset to Default" — this is the DAW
compatibility path, identical to the shared editor's mechanism.
Double-click returns each slider to its parameter default
(`setDoubleClickReturnValue`). Cards: left-click toggles with a
gesture, right-click opens the same parameter menu, double-click
resets to the bool default. Custom (paper-styled) controls live in
the editor because the shared `ParameterControl` label colours are
light-on-dark and would be illegible on the washi paper panels;
the binding/gesture/menu semantics are copied from that pattern,
not reinvented. Editor size 1200×800 = background ×1.2 (uniform,
no distortion); panel rects measured from the artwork:
P1 (108,104,320,491), P2 (440,104,320,491), P3 (772,104,320,491),
cards strip (97,606,1007,133), name plate (19,12,127,34)
(b = 1000×667 coords ×1.2).

## 9. Real-time safety summary

No allocation, lock, I/O or throw in `processBlock`: all rings are
allocated in `prepareToPlay` sized from the (clamped) sample rate;
the per-sample loop advances shared smoothers/LFOs once; params
are read once per block from cached atomics; `ScopedNoDenormals`
guards both precision paths; zero-length and arbitrary-size blocks
are handled (no block-sized buffers exist). Recursive state
(phase, smoothers, one-pole states) is `double` in both the float
and double engines; samples/rings follow the template type.
`releaseResources` intentionally retains buffers so a late callback
can never dereference freed storage.

## 10. Assumptions and residual risks (audio-safety §2.3–2.5)

- Supported: 44.1–192 kHz (tests also smoke 8 kHz), mono/stereo,
  any block size incl. 0, float and double `processBlock`.
- Input assumption: finite samples are clamped to [-2, 2] and
  non-finite samples silenced per-sample before any state; a
  sustained hostile full-scale input can therefore produce a
  sustained bounded output — that is input-driven, peak-clamped,
  and decays the moment input stops (decay gate tested).
- Downstream gain (monitors/PA/headphones) is outside the plugin's
  control; the guaranteed digital bounds are: output ∈ [-2, 2]
  always, no self-sustained energy after excitation ends, no
  intended subsonic/ultrasonic emphasis (15 Hz in-loop DC block;
  all filter cutoffs ≤0.45·sr; no resonant peaks — every in-loop
  filter is a ≤1-magnitude blend).
- Not proven headless: editor rendering, host menu integration on
  a real DAW, and the Windows VST3 build/pluginval gate (CI owns
  those; the sandbox here has no CMake/X11 dev stack — see §11).

## 11. Test plan (pre-registered pass criteria, audio-safety §3)

Standalone JUCE-free DSP suite (`tests/dsp_tests.cpp`, g++ ASan+
UBSan, allocation-counting gate around `processBlock`):
impulse/sine/noise/DC-step/hostile excitation; endpoints of every
parameter and all-min/all-max; every card and two collages;
metrics asserted **before** running: finite everywhere, peak ≤2.0,
no sustained plateau (window RMS strictly decaying; tail-second
RMS < 1e-4 after 6 s from a 0.5 impulse at defaults), output DC
|mean| < 1e-3 over the final tail second, B1 block-partition null
(max diff < 1e-6 for 512 vs 37 vs 1 across constant settings, and
the smoother/LFO state is per-sample by construction), B2 rates
44.1/48/96/192 kHz bounded+decaying, B4 zero/oversized blocks,
reset-equals-fresh (≤1e-9), dry neutral bit-exact at Dry=0 dB /
Wet=−∞(gain 0 in the DSP params), every parameter audibly moves
the render (dead-knob check), zero allocations during processing.

Host-wrapper suite (`tests/host_tests.cpp` via
`tools/headless-test/build.sh` with `TESTS=` override, since test
sources must stay in this folder): parameter inventory/ranges/
defaults/skew centres/units vs §7; state round-trip render equality
(<1e-6); corrupt-state safety; mono/stereo; float vs double render
agreement (<1e-3); rate/block churn; seeded automation fuzz —
finite and ≤2.0 throughout, decay after excitation stops.

Honest limits: the harness stubs the GUI. The editor was
additionally syntax-checked in this sandbox with
`g++ -fsyntax-only -Wall -Wextra` against the real pinned JUCE
8.0.18 headers and the real shared `BasePluginEditor.h` (clean,
after fixing the two errors it caught: drawImage source-rect
overload and the TooltipClient pure-virtual). A full CMake link
and pluginval remain unavailable here (no cmake/X11-dev stack in
the sandbox; the target is Windows) — Windows CI owns those gates,
and listening character is a human DAW check. Thresholds above were fixed in
this note before implementation and will not be loosened to pass
(DSP_RULES §6).
