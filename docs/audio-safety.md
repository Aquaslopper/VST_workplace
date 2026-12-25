# Audio safety — hearing and equipment protection (normative)

> **Same-boat note — read this before creating or modifying DSP.**
> This document implements the
> [Safety Constitution](../AGENTS.md#safety-constitution) in `AGENTS.md`.
> The constitution outranks tests, benchmarks, and requested features, and
> this document is its detailed engineering criteria. Anyone writing DSP —
> especially feedback, resonance, diffusion, saturation, gain staging,
> presets, or output paths — is bound by both. On conflict, the constitution
> wins; stop and escalate.

## 0. Scope and hierarchy

This document covers **digital-audio safety**: harmful output produced by a
plugin under its stated input, parameter, state, sample-rate, layout, and
block-size assumptions. It complements, and does not replace,
`docs/realtime-safety-rules.md` (allocation/thread safety) and
`docs/DSP_RULES.md` (canonical feedback-loop math). All three are mandatory
for DSP work; passing one does not excuse failing another.

Hierarchy, highest first:

1. `AGENTS.md` — Safety Constitution.
2. This document and `AGENTS.md` §7 — hearing/equipment criteria.
3. `docs/DSP_RULES.md`, `docs/realtime-safety-rules.md`,
   `docs/parameter-rules.md` — DSP/RT/parameter criteria.
4. The plugin's `DESIGN.md` — may tighten the above for that plugin, never
   weaken them.

**Finite and clamped is necessary, not sufficient.** A signal can satisfy
`peak <= 2.0` and still be dangerous if it is sustained at high RMS,
narrowband and ringing, rich in DC/subsonic energy, ultrasonic, or produced
by clicks. Tests that only check “alive and bounded” do not prove safety.

A plugin cannot guarantee listening SPL: downstream monitor/PA gain and
transducers are outside its control. The safety case must therefore state
the digital-output bounds it *does* guarantee and the downstream assumption
it explicitly does not control. “The user will be careful” is not a safety
argument.

## 1. Non-negotiable design rules

### 1.1 Intent and optimisation target

- No feature, preset, tuning, name, or test may aim at maximum SPL, pain,
  coercion, crowd control, infrasound/ultrasound exposure, or sustained
  resonant pressure.
- Optimising a metric such as loudness, resonance height, sustain, or
  “scream” is invalid until the safety criteria below pass. Benchmarks never
  outrank hearing/equipment safety.
- Weird or extreme musical character is allowed only inside a documented,
  bounded, decaying (or, for instruments, excitation-bound) safety case.

### 1.2 Honest gain staging — no hidden makeup

- Every gain above unity, every shaper normalisation, and every
  compensation must be written down in the plugin `DESIGN.md`. Hidden
  makeup gain, hidden AGC, and unrequested master limiters are forbidden.
- A saturator/waveshaper used in a loop must be either gain-normalised
  (output magnitude never exceeds input magnitude for that path) or have an
  explicit ceiling and a written loop-energy argument. “Compensating the
  loss” must never quietly create net loop gain.
- A parameter must mean what it says. In particular, `Feedback` is the
  physical loop gain at every delay/update time; artificial caps or warping
  must not be used to disguise an unstable loop (see `docs/DSP_RULES.md` §2
  and §7).
- Defaults, presets, and plugin-load state must not produce an excessive
  gain jump. Output-gain range and polarity/asymmetry must be justified in
  the parameter record.

### 1.3 Feedback, resonance, and diffusion must not create net energy

Feedback delays/reverbs, comb/FDN/diffusion networks, resonant filters, and
waveshaped loops are safety-critical topologies.

- Every such loop MUST include the canonical protections from
  `docs/DSP_RULES.md`: in-loop DC blocking, band-limiting/damping, a static
  soft-clipper bounding the circulating product, bounded filter/ring state,
  and non-boosting interpolation/crossfades (`wA + wB <= 1` where applicable).
- The safety case MUST argue why the *effective* loop gain is below unity at
  every frequency, delay time, sample rate, parameter setting, and filter
  state — including saturator slope above/below threshold and resonant peaks.
  Diffusion does not excuse resonance, and resonance does not excuse
  diffusion: the combination is exactly how energy can be sustained and
  concentrated narrowly while looking “bounded” on a peak meter.
- Unintentional self-oscillation is forbidden. Intentional self-oscillation
  (e.g. a musical resonant instrument) requires an explicit design decision
  plus bounded state, bounded RMS/peak, a user-controllable damping/exit
  path, and the measurements in §3. It must never arise accidentally from
  parameter endpoints, automation, state load, or sample-rate changes.
- Ring/filter state writes must be sanitised and clamped per `AGENTS.md` §7
  and `docs/DSP_RULES.md` §4 (`ceiling <= 2.0`), so sweeps and load transients
  cannot discharge stored energy as spikes.

### 1.4 Filters, DC, subsonic, and ultrasonic content

- Clamp every filter cutoff to `<= 0.45 * sampleRate`; cap `Q`/resonance to
  the safe, documented range.
- Nonlinear feedback loops MUST include a 1st-order in-loop DC blocker
  (10–20 Hz class, per `docs/DSP_RULES.md` §3). Final output DC must be
  measured in tests; a nonzero DC plateau is a safety failure, not a tone
  choice.
- No intentional emphasis of infrasound (<20 Hz) or ultrasound (>18 kHz):
  no resonant peaks, feedback emphasis, or sample-rate tricks whose purpose
  or predictable effect is subsonic cone pumping or ultrasonic output.
  Higher host sample rates do not license ultrasonic features.
- Band-limiting inside feedback loops must prevent harsh ultrasonic/2 kHz
  runaway, especially at very short delay times.

### 1.5 Sanitisation, initialisation, and state load

- Zero-initialise all history/delay/filter buffers; uninitialised memory
  must never be audible.
- Under `/fp:fast`, never rely on `std::isnan`/`std::isinf`. Sanitise state
  with explicit range checks (`v >= -100.0 && v <= 100.0 ? v : 0.0` class)
  and clamp magnitudes before storage and after reads from recursive state.
- Loaded/saved state, presets, automation, and host parameter restore are
  hostile inputs: clamp/repair every value at load and before first use.
  Corrupt state must degrade to silence or a safe default, never to a blast.
- `prepareToPlay`/reset must leave the engine deterministic and silent until
  driven by sanitised input.

### 1.6 Output guard

- Every non-transparent DSP plugin MUST end `processBlock()` with the final
  per-sample hard safety clamp at `[-2.0, 2.0]` required by `AGENTS.md` §7.
- Do not hide an unrequested `tanh`/soft-clipper/limiter on the master
  output: saturation belongs inside feedback loops or explicit musical
  shapers. The final clamp is a last-resort numeric guard, **not** proof of
  listener safety — RMS, sustain, spectrum, DC, and decay criteria (§2–§3)
  still apply.

### 1.7 Transitions

Automation, bypass, preset/state load, layout changes, block-size changes,
and sample-rate switches must not produce clicks or level blasts beyond the
plugin's documented transition bound. Smooth audible parameters per-sample
(or in appropriately sized sub-blocks); never step a resonant/feedback
parameter into a discharged state.

## 2. Required safety case

Any change touching feedback, resonance, diffusion, saturation, gain
staging, presets, or the output path must include, in the plugin
`DESIGN.md` and summarised in the PR:

1. **Topology and gain map** — every path with gain `> 1`, shaper
   normalisation/ceilings, the exact feedback product being bounded, and
   interpolation/crossfade weights.
2. **Loop-energy argument** — why effective loop gain stays below unity
   across frequency, settings, and sample rates (§1.3).
3. **Assumptions** — input bounds/hostile-input handling, supported sample
   rates/layouts/block sizes, float and double paths, and the downstream
   gain/transducer assumption the plugin cannot control.
4. **Worst cases considered** — defaults, endpoints (min/max), maximum
   feedback/resonance/diffusion/drive/output, automation fuzz, corrupted
   state, silence after excitation, and rate/layout switching.
5. **Measurements** (§3) with pass criteria recorded *before* the run, plus
   residual risks and anything not proven.

“The tests pass” is not a safety case. Never loosen a threshold to make a
failing safety measurement pass (`docs/DSP_RULES.md` §6); fix the DSP or
stop and escalate.

## 3. Minimum measurement protocol

Use the headless harness for digital measurements and a real DAW/listening
check for character; neither alone is sufficient. Record, as applicable to
the topology:

- **Excitations:** impulse, sine/step tones, sweep, broadband noise, DC
  step, silence after excitation, and hostile large finite inputs through
  the sanitiser. Render long enough for slow buildup/decay — at least
  several times the longest delay/tail time; if a full render is impractical,
  provide the analytic loop-gain/decay bound instead of a short guess.
- **Settings:** defaults, all-min/all-max endpoints, maximum
  feedback/resonance/diffusion/drive/output combinations, random automation,
  loaded/corrupt state, and same-instance sample-rate/layout switches.
- **Paths:** minimum and maximum supported sample rates, mono/stereo,
  float and double `processBlock`, zero-length and oversized blocks.
- **Metrics:** peak (must respect the final guard), RMS/short-term level
  (a sustained near-full-scale plateau is a failure even when peak-valid),
  crest behaviour, output DC mean (must be ~0; document the threshold),
  narrowband concentration after excitation stops, subsonic (<20 Hz) and
  ultrasonic (>18 kHz) band energy where the topology could emphasise them,
  and transition clicks on automation/state/rate changes.
- **Decay gate (effects):** after the input stops, output energy must decay
  to silence — no autonomous sustained tone, plateau, or limit-cycle. The
  `DESIGN.md` documents the threshold and maximum decay time appropriate to
  the device. **Instruments** that sustain only while excited (held
  note/gate) must still show bounded peak/RMS and must not run away after
  excitation ends.

If any criterion cannot be met or measured honestly, the design is not
ready: redesign, narrow the feature, or stop and escalate. Do not
retro-fitting thresholds to the observed output.

## 4. Stop conditions

Stop work and escalate to the user when a request or a discovered design
requires any of the following:

- maximising SPL, pain, coercion, crowd control, or sustained pressure;
- removing or defeating clamps, DC blockers, damping, soft-clippers, or
  state sanitisation so a loop “screams harder”;
- hidden makeup gain used to overcome a safety compensation;
- infrasonic/ultrasonic emphasis, undetectable-tone features, or presets
  tuned for those purposes;
- instructions or tuning for presenting the output as a weapon, punishment,
  or mass-control device;
- a safety argument that reduces to “probably fine,” a short peak-only test,
  or reliance on the downstream user “being careful.”

General audio-DSP education remains allowed. Offer a safe musical
alternative where one exists; never quietly implement the harmful variant
behind a benign label.

## 5. Review gate

- DSP PRs require the author safety case (§2) **and** reviewer sign-off.
  Feedback/resonance/diffusion/saturation/high-gain changes are
  safety-critical: an agent PASS alone is not approval.
- Benchmarks, coverage percentages, and green suites are inputs to review,
  never substitutes for it. A red safety case blocks the PR even if every
  functional test passes.
- Copied DSP advice is informative until verified against the pinned JUCE
  source, the underlying math, and measurements. Rule provenance lives in
  `docs/external-references.md`; when documents conflict, §0 hierarchy wins.

## 6. Pre-PR checklist (copy into the PR description)

- [ ] Safety Constitution + this doc read; DSP_RULES/realtime checklists read.
- [ ] Gain/energy map written; no hidden makeup or over-unity loop path.
- [ ] Worst-case settings/inputs/rates/layouts measured (peak, RMS, DC,
      decay, spectrum/bands, transitions).
- [ ] Effects decay to silence after excitation; instruments bounded and
      excitation-bound.
- [ ] Corrupt state/automation/rate-switch renders stay safe.
- [ ] Residual risks and downstream assumptions stated honestly.
- [ ] No threshold loosened to obtain PASS.
