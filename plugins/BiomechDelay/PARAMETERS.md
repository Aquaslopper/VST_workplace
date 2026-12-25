# BiomechDelay Parameter Record

| ID | Label | Group | Range | Default | Unit | Taper / Skew | Basis |
|---|---|---|---|---|---|---|---|
| `time` | Time | Delay Core | `1.0–2000.0` | `375.0` | `ms` (`s` >= 1000 ms) | `setSkewForCentre(250.0)` | Design decision: logarithmic-like control over short comb delays to long echoes |
| `feedback` | Feedback | Delay Core | `0.0–100.0` | `45.0` | `%` | Linear | `docs/DSP_RULES.md` §7 (feedback stops at unity 100%) |
| `spread` | Spread | Delay Core | `0.0–100.0` | `25.0` | `%` | Linear | Design decision: stereo L/R time offset (`0%` mono, `100%` max 28% offset) |
| `lpf` | LPF | Mutation | `200.0–20000.0` | `5500.0` | `Hz` (`kHz` >= 1000 Hz) | `setSkewForCentre(2000.0)` | `AGENTS.md` §6 (log-like frequency knob; clamped <= `0.45 * sr`) |
| `mutate` | Mutate | Mutation | `0.0–100.0` | `30.0` | `%` | Linear | Design decision: blends allpass dispersion (`g <= 0.65`) and ring-mod shift |
| `mod_rate` | Mod Rate | Mutation | `0.05–8.0` | `0.45` | `Hz` (2 decimals) | `setSkewForCentre(0.8)` | Design decision: fine resolution for slow organic LFO rates |
| `mod_depth` | Mod Depth | Mutation | `0.0–100.0` | `20.0` | `%` | Linear | Design decision: pitch-drift depth capped at 12 ms / 25% of base delay |
| `drive` | Drive | Output | `0.0–24.0` | `3.0` | `dB` | Linear | Design decision: saturation drive before `0.45` static feedback ceiling |
| `mix` | Mix | Output | `0.0–100.0` | `35.0` | `%` | Linear | `AGENTS.md` §6 (parallel wet/dry default for delay effect) |
| `output` | Output | Output | `-12.0–12.0` | `0.0` | `dB` | Linear | `AGENTS.md` §6 (`0.0 dB` exact midpoint, transparent default) |
