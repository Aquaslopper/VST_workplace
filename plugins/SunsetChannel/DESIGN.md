# Sunset Channel 84 — design note & safety case

Polyphonic "80s anime TV broadcast" instrument. One voice model, six
playable "stations" (channel selector), stereo master FX. Design note per
`docs/agent-workflow.md` §5; safety case per `docs/audio-safety.md` §2.

## Algorithm

- **Voices**: JUCE `Synthesiser` (ordinary host threading; the blueprint's
  lock caveat is accepted and recorded), 8 preallocated voices, one
  `SynthesiserSound` (all notes/channels).
- **Per voice** (`SunsetEngine.h`):
  - *FM stations* (FM Keys, FM Bass): 2-op pair — band-limited sine carrier
    at note pitch, sine modulator at ratio `r ∈ {0.5, 1, 2, 3, 7, 14}`
    (r=14 "tine" default per DX7 E.PIANO 1 recipe: high-ratio modulator,
    fast-decaying index, moderate level). Modulator index envelope:
    exponential decay `state *= exp(-1/(tau·fs))`, `tau = fmDecay`.
    No operator feedback loop (bounded by construction).
  - *Analog stations* (Brass Saw, Chip Square, Glass Tri, Sine Lead): two
    mip-mapped band-limited oscillators (saw/square/triangle tables,
    band = floor(fs·0.45/f)), detuned ±`detune` cents, panned L/R
    (0.85/0.15 cross). Sine = `sin(2πφ)`.
  - One stereo `dsp::StateVariableTPTFilter` (low-pass 12 dB/oct) per voice,
    per-sample cutoff modulation: `cutoff · 2^(3·envAmount·env)`, clamped
    `[20 Hz, 0.45·fs]` (REPO §7).
  - `juce::ADSR` amp envelope; velocity → amplitude (0.4+0.6·v) and FM index
    (tine brightness). Pitch bend ±2 semitones (GM default, fixed).
- **Master** (processor): `dsp::ProcessorChain` — Custom chorus → Reverb → Gain.
  Chorus: `sunset::SoftClipChorus` — modulated delay line with a `tanh`
  soft-clipper on the feedback product **inside the delay loop** (AGENTS
  §7 / DSP_RULES §2); feedback gain hardcoded 0.15 (well below unity, not
  user-exposed), centre delay 25 ms, rate/depth/mix per knob, smoothed
  per-block (50 ms ramp) to prevent zipper on automation. Reverb: internal
  room 0.5 / damping 0.5 / width 1.0, `wetLevel = mix`, `dryLevel = 1.0`
  (parallel send, not wet-only). Final per-sample hard clamp **[−2.0, 2.0]**
  (+6 dBFS) — REPO §7. No hidden limiter, no `tanh` on the master bus.

## State (all preallocated in constructor / prepareToPlay)

Voice phases (wrapped to [0,1)), FM index decay state, ADSR, SVF state,
chorus/reverb internal state, gain smoother, chorus rate/depth/mix
smoothers (50 ms ramp, per-block `setTargetValue`/`getNextValue`). UI transport: scope double
buffer (writer = audio thread, publish index atomic), `activeVoices`,
`lastNote` atomics; UI-keyboard events via fixed 64-entry SPSC ring
(message-thread producer, audio-thread consumer). No allocation, locks,
I/O or `rand()` in `processBlock`.

## Parameter mapping (record, §7 of docs/parameter-rules.md)

All [DESIGN] values are per-plugin decisions recorded here; units/labels
follow AGENTS §6. Basis: JUCE mechanics for ranges/skew semantics; DX7
E.PIANO 1 recipe (thesynthsource.com FM recipe + dx7-patches JSON: tine
modulator ratio 14, fast decay, moderate level) for FM defaults [SRC].

| ID | Type | Range | Default | Notes |
|---|---|---|---|---|
| channel | Choice | FM Keys, FM Bass, Brass Saw, Chip Square, Glass Tri, Sine Lead | FM Keys (0) | station selector; list order = saved state |
| fmRatio | Choice | 1:2, 1:1, 2:1, 3:1, 7:1, 14:1 | 14:1 | FM stations only |
| fmAmount | Float % | 0–100, interval 0.1 | 45% | modulator index depth (0 = pure sine, exact) |
| fmDecay | Float ms | 10–2000, centre 200 | 240 ms | mod index τ |
| cutoff | Float Hz | 40–16000, centre 800 (geometric mean) | 12000 Hz | DSP clamps ≤ 0.45·fs |
| resonance | Float Q | 0.71–8.0, interval 0.01 | 0.71 | Butterworth default; 8 = non-self-oscillating cap [DESIGN] |
| envAmount | Float % | 0–100 | 25% | filter env lift, max +3 octaves |
| detune | Float ct | 0–50, interval 0.1 | 0 | analog stations, ± symmetric |
| attack | Float ms | 0.5–5000, centre 60 | 3 ms | |
| decay | Float ms | 5–5000, centre 300 | 400 ms | |
| sustain | Float % | 0–100 | 70% | |
| release | Float ms | 5–8000, centre 400 | 600 ms | |
| chorusRate | Float Hz | 0.05–10, centre 1.0 | 0.6 Hz | |
| chorusDepth | Float % | 0–100 | 35% | |
| chorusMix | Float % | 0–100 | 40% | |
| reverbMix | Float % | 0–100 | 15% | parallel send; wet level |
| master | Float dB | −24…+6 | 0.0 dB | linear in dB domain |

Skews are JUCE power skews via `setSkewForCentre` (centres strictly
interior); they change knob travel only. Discrete params (channel, ratio)
are Choice, no smoothing; continuous params smoothed (`SmoothedValue` /
JUCE processor internal smoothing). Chorus rate/depth/mix use explicit
`SmoothedValue<float>` (50 ms ramp) to prevent zipper on automation. State
XML root tag `sunsetchannel84`, normalized values per paramID (XenoKoi
pattern).

## Gain staging (honest, audio-safety §1.2)

- Voice out ≤ 1.0 peak per channel pre-FX (osc gains sum ≤ 1.0, FM carrier
  ≤ 1.0), ×amp env ×velocity (≤ 1.0). No makeup.
- Chorus feedback hardcoded 0.15, soft-clipped by `tanh` inside the delay
  loop (bounded product ≤ tanh(0.15) ≈ 0.149 per pass); mix ≤ 1. Reverb
  wet ≤ 1 parallel; master gain ≤ +6 dB → absolute worst path peak < 2.0
  → still caught by the final [−2, 2] clamp. No shaper on the master bus.
- Defaults on load: master 0 dB, modest FX mixes — no gain jump.

## Real-time-safety argument

`prepareToPlay` prepares all voices, SVF, chorus, reverb, gain with
`ProcessSpec{fs, maxBlock, 2}` and resets state; zero-length and oversize
blocks handled by JUCE Synthesiser chunking + block-loop bounds. No
allocations on the audio thread; all parameter reads via plain-parameter
`get()` snapshot once per block (XenoKoi pattern); atomics relaxed. UI
timer 30 Hz drains the scope double buffer and SPSC keyboard ring only on
the message thread. `Synthesiser`'s internal lock accepted (blueprint
caveat recorded above) — ordinary host threading, no host-merge thread
overlap.

## Test plan

`tools/headless-test/plugins/SunsetChannel/tests.cpp` (XenoKoi template):
golden-default aliveness under MIDI notes, wet probe (FX up), endpoints +
fuzz sweeps, sample-rate/block churn incl. 0/oversize, double precision,
hostile MIDI, state round-trip, silence/NaN death detector, peak ≤ 2.0
assert, note-on RMS > 0 and release → decay. CI (pluginval, Windows) owns
GUI/VST3 validation.
