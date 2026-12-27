# Korn — design note, parameter record, safety case

Korn is a stereo **granular feedback engine**: the input is recorded into a
2-second ring buffer, short windowed grains are scheduled out of that buffer,
and the grain sum is mixed back to the output while a bounded copy is fed back
into the buffer. It covers the range from a grainy delay (low density, short
grains, no feedback) to a dense shimmering cloud (high density, pitch shift,
high feedback) and adds a **Freeze** hold that stops the record head so the
captured buffer loops forever.

The engine is JUCE-free (`source/KornDSP.h`, standard library only, templated
on `float`/`double`) so the headless suite compiles it with plain `g++`. The
`PluginProcessor` shell owns the parameters, the editor and the XML state.

## 1. Topology and gain map

Per sample, per channel (L/R), with `SampleType` = `float` or `double`:

```
input x[n]
  |--(dry, weight 1-mix)-------------------------------------------->+
  |                                                                   |
  +--> ring buffer (2.0 s)                                            |
        |  grains: read at writePos - Time + spray jitter,            |
        |  advance by rate = 2^(Pitch/12), Hann window, pan           |
        v                                                             |
      wet = sum(grains)                                               |
        |                                                             |
        +--(wet DC blocker, 12 Hz)--> softClip(wet * Feedback)         |
        |        |                                                    |
        |        +--(loop DC blocker, 12 Hz)--> damping LPF -->+      |
        |                                                       |      |
        |                                                       v      |
        |                                              record = x + fb  |
        |                                                       |      |
        +--(wet DC blocker, 12 Hz)------------------------------+      |
                                                                    v
                    out = clamp(x*(1-mix) + wetDC*mix, -2, +2) <-----+
```

* Every grain is a Hann-windowed read of the ring buffer. Grain amplitude is
  normalised by `1/sqrt(max(1, Density * SizeSeconds))` so the grain sum does
  not grow without bound as density rises (see §2 loop-energy argument).
* `softClip(v) = 0.5 * tanh(2v)` bounds the feedback product to **±0.5**
  (`-6 dBFS`). It is applied to the product `wet * Feedback`, immediately
  before the loop filters and the write back, per `DSP_RULES.md` §2.
* The loop contains a 1st-order 12 Hz DC blocker and a damping one-pole LPF
  (`Damp` maps 20 kHz → 400 Hz logarithmically), per `DSP_RULES.md` §1/§3.
* `Freeze` stops the write head and all writes: the buffer holds and grains
  keep reading it. No feedback is written while frozen (the loop is open), so
  freeze is a bounded, user-held loop, not an autonomous oscillator.
* The final per-sample clamp is **[-2.0, +2.0]** (`+6 dBFS`), with an explicit
  magnitude sanitiser before it (`/fp:fast` makes `isnan`/`isinf` unusable).

### Gain map (every gain > 1 or shaper)

| Path | Gain | Note |
|---|---|---|
| Grain sum | ≤ 1 (RMS), ≤ 0.5·√overlap coherent | normalised by `1/√max(1, overlap)` |
| `softClip` | slope 1 at 0, asymptotically ±0.5 | bounds the loop product |
| Loop DC blocker | ≤ 1 (highpass) | 12 Hz |
| Damping LPF | ≤ 1 (lowpass) | 400 Hz–20 kHz |
| `Feedback` | 0 … 1 | physical loop gain, never warped |
| Dry/wet mix | ≤ 1 | linear crossfade, exact at both ends |
| Output clamp | ±2.0 | last-resort numeric guard, not a limiter |

There is **no hidden makeup gain and no output limiter**. The grain
normalisation is a loss (it never boosts), and it is written out here.

## 2. Loop-energy argument

The circulating path is `buffer -> grains -> wetDC -> softClip(wetDC*Fb) ->
dcBlock -> dampingLPF -> record -> buffer`.

* Grain-sum RMS gain: with `amp = 1/√max(1, overlap)` and `overlap` uncorrelated
  grains, the RMS of the sum is `≈ 0.5 · √overlap · amp = 0.5` for `overlap ≥ 1`
  and `≤ 1` for sparse grains. The coherent (DC/mean) component grows with
  `√overlap` but is removed by the in-loop 12 Hz DC blocker.
* `softClip` slope at the origin is 1 and decreases monotonically; its output is
  bounded by ±0.5.
* The DC blocker and the damping LPF each have gain ≤ 1.
* Therefore the effective loop gain is `≤ 0.5 · Feedback ≤ 0.5` for dense clouds
  and `≤ 1 · Feedback ≤ 1` for a single isolated grain. With `Feedback ≤ 0.95`
  the worst case is strictly below unity, and the Hann re-windowing on every
  pass (RMS gain ≈ 0.5) adds further loss. The loop **decays**; it cannot
  self-oscillate. `Freeze` opens the loop entirely.

## 3. Parameter record (`docs/parameter-rules.md` §7)

All parameters are `AudioParameterFloat` except `freeze`
(`AudioParameterBool`). IDs carry version hint `1` and are frozen on release.
Labels/units follow `AGENTS.md` §6. Skew values are JUCE power-law skews whose
centre is the musically important value (`DSP_RULES.md` §7 semantics).

| ID | Name | Type | Range | Default | Mapping | Smoothing |
|---|---|---|---|---|---|---|
| `size` | Size | Float | 10 … 400 ms | 80 ms | power skew 0.40 (centre ≈ 79 ms) | 20 ms linear ramp |
| `density` | Density | Float | 1 … 60 Hz (grains/s) | 12 | power skew 0.40 (centre ≈ 11.4) | 20 ms linear ramp |
| `time` | Time | Float | 10 … 1500 ms | 150 ms | power skew 0.30 (centre ≈ 158 ms) | 20 ms linear ramp |
| `pitch` | Pitch | Float | −12 … +12 st | 0 | linear, interval 0.1 | 20 ms linear ramp |
| `spray` | Spray | Float | 0 … 100 % | 10 % | linear | 20 ms linear ramp |
| `spread` | Spread | Float | 0 … 100 % | 50 % | linear | 20 ms linear ramp |
| `damp` | Damp | Float | 0 … 100 % | 50 % | linear | 20 ms linear ramp |
| `feedback` | Feedback | Float | 0 … 95 % | 20 % | linear | 20 ms linear ramp |
| `mix` | Mix | Float | 0 … 100 % | 100 % | linear | 20 ms linear ramp |
| `freeze` | Freeze | Bool | off / on | off | discrete | hard hold (see below) |

Basis tags: ranges/defaults are **[DESIGN]** (no source fixes a granular
engine's musical range); `%`, `ms`, `st` units and the dB/delay conventions are
**[DEF]**/`AGENTS.md` §6; skew mechanics are **[JUCE]** (`8.0.18-security`).
`mix` default 100 % is a recorded [DESIGN] decision: Korn is a parallel-by-design
effect (the wet path replaces the dry), and 100 % is the transparent "all
effect" end. `feedback` stops at 95 % (below the unity bound of
`DSP_RULES.md` §7) so the loop is strictly decaying at every setting.

**DSP meaning / neutral points.** `mix = 0 %` is exactly the dry input by a
branch (`1 - mix == 1`, `mix == 0`). `feedback = 0 %` writes nothing back.
`freeze` is a hard hold: while frozen the write head does not advance and no
sample is written, so the buffer content is bit-identical from one block to the
next; the transition is click-free because the grain output is a continuous
windowed read of a held buffer. Grain parameters are sampled at grain spawn
(control rate), so a knob move never restarts a running grain.

**Internal clamps (equal to the parameter ranges, so no hidden narrowing).**
`size` 10–400 ms, `density` 1–60, `time` 10–1500 ms, `pitch` −12…+12,
`spray`/`spread`/`damp`/`feedback`/`mix` 0–1. The ring buffer is 2.0 s, so
`time + spray` always has valid data to read (positions wrap).

**State impact.** New plugin, first release: XML root tag `korn`, parameter IDs
above. No migration needed.

## 4. Real-time safety

* All allocation happens in `prepare()` (`std::vector` ring buffers, window
  table, grain pool is a fixed `std::array`). `process()` contains no `new`,
  `malloc`, `push_back`, `std::string`, lock, I/O, exception or `rand()`.
* Random numbers come from a deterministic 32-bit xorshift seeded in `reset()`,
  so renders are reproducible and block-size independent.
* Grain scheduling is sample-accurate and relative (`samplesToNextSpawn_`
  decremented once per sample), so control phase survives block boundaries
  (audit bar B1). Grain parameters are derived once per spawn, not per sample.
* Parameter changes are smoothed with per-sample linear ramps (`double` state)
  over 20 ms [DESIGN]; the damping coefficient is refreshed every 16 samples.
* All state writes are sanitised with explicit range checks and the output is
  clamped to ±2.0. `prepare()`/`reset()` leave the engine silent and
  deterministic; `reset()` equals a fresh engine.

## 5. Test plan (headless, `tools/headless-test/plugins/Korn/tests.cpp`)

Standalone pure-C++ ASan+UBSan suite against `KornDSP.h` (no JUCE needed):

1. **Endpoints / defaults**: every parameter at min, max and default renders
   finite, bounded output (peak ≤ 2.0), including `freeze` on and
   `feedback = 95 %`.
2. **Impulse + burst**: impulse response bounded; a 0.5 s burst followed by
   silence decays below −60 dBFS within the documented tail (10 s) with
   `freeze` off.
3. **DC**: a DC step input leaves output DC mean ≈ 0 (threshold 1e-3).
4. **Block invariance (B1)**: block sizes 1, 7, 512, 4096 null against the
   512-sample render to −80 dB.
5. **Rate sanity (B2/B4)**: 44.1 / 96 / 192 kHz all render finite, bounded
   audio; zero-length and oversized blocks do not crash or allocate.
6. **Hostile input**: NaN / ±1e30 / full-scale square waves stay finite and
   bounded; state sanitises instead of propagating.
7. **Reset equals fresh**: `reset()` reproduces a never-used engine exactly.
8. **Allocation trap**: `process()` performs no heap allocation.

## 6. Measured results (2026-12-27, g++ 12.2, ASan+UBSan)

Headless suite: **36 passed, 0 failed** (exit 0). Key measurements:

* **Decay to silence (defaults)**: 0.5 s noise burst (RMS 0.0658) followed by
  silence; last-1s RMS 1.6e-40 (−240 dB, FTZ-flushed denormals). The loop
  decays well inside the 10 s tail.
* **Decay to silence (worst case)**: `feedback = 95 %`, `damp = 0 %`,
  `time = 1500 ms` — decays to exactly 0.0 in the last second. The loop-energy
  argument of §2 holds at the maximum feedback setting.
* **Block invariance (B1)**: block sizes 1, 7 and 4096 null against 512 with
  max diff **0.000e+00** (bit-exact, not just below −80 dB).
* **Rate sanity (B2/B4)**: 44.1 kHz peak 0.3501 / RMS 0.0749; 96 kHz peak
  0.3639 / RMS 0.0784; 192 kHz peak 0.3545 / RMS 0.0848 — all finite, bounded,
  non-silent. Zero-length and oversized (8192-sample) blocks are safe.
* **Freeze**: after a 0.5 s fill (RMS 0.0935), 1 s of silence with freeze held
  renders RMS 0.0982 — the held buffer sustains, bounded.
* **DC**: DC step input leaves output DC mean < 1e-3 (the in-loop 12 Hz
  blocker works).
* **Hostile input**: NaN / ±Inf / ±1e30 / full-scale square waves produce
  finite, bounded output (sanitiser + ±2.0 clamp).
* **Mono**: mono input folds down (wet averaged) to bounded, non-silent mono.
* **Allocation trap**: `process()` performs zero heap allocations.
* **Double precision**: `Engine<double>` smoke test (48 kHz, feedback 90 %,
  pitch +7 st) renders finite, bounded output (peak 0.4503).

## 7. Residual risks / assumptions

* The plugin cannot control downstream monitor/headphone gain; it guarantees
  only the digital bounds above (peak ≤ 2.0, no DC plateau, decaying loop).
* `Freeze` is an intentional, user-held loop: it sustains while held and is
  bounded (peak ≤ 2.0, RMS bounded by the grain normalisation). It is the
  musical equivalent of a freeze pedal, not an autonomous tone, and it opens
  the feedback loop.
* The GUI/editor and VST3 validation are owned by `pluginval` in CI; the
  headless suite covers the DSP only.
