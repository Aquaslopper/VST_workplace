# Docs index

| File | Purpose | Read before |
|---|---|---|
| `DSP_RULES.md` | Canonical feedback-delay DSP math (loop order, soft-clip, DC blocking, filter states, interpolation, crossfades, golden-reference) | Any DSP change — **MANDATORY** |
| `audio-safety.md` | Normative hearing/equipment safety criteria (loop energy, gain honesty, DC/bands, decay/RMS/spectrum gates, safety case) linked to the AGENTS.md Safety Constitution | Any DSP/feedback/resonance/gain/output change — **MANDATORY** |
| `realtime-safety-rules.md` | Audio-thread checklist, per-block hoisting, block/rate audit bars, allocation-trap test | Any `processBlock` change — **MANDATORY** |
| `juce-dsp-catalog.md` | JUCE DSP primitives to use before hand-rolling DSP | Writing DSP — **MANDATORY** |
| `parameter-rules.md` | General parameter standard (range / default / skew / mapping) | Parameter work — **MANDATORY** |
| `juce-ui-catalog.md` | JUCE UI components and metering rules | UI work — **MANDATORY** |
| `synth-and-osc-blueprint.md` | Polyphonic synth pattern | Synth work — **MANDATORY** |
| `agent-workflow.md` | Scope, style, warnings, sound/state compatibility, design gate | Any PR — **MANDATORY** |
| `architecture-layers.md` | Include layers, JUCE-free DSP headers, ODR prevention | New files/classes — **MANDATORY** |
| `agent-roles.md` | `dsp-engineer` contract + reviewer checklist | DSP PRs — **MANDATORY** |
| `external-references.md` | Where each rule came from; adopted / adapted / rejected | Questioning a rule |
| `wirbel.md` | Wirbel design note: rotary topology, parameter record, safety case, test plan | Working on the Wirbel plugin |
| `pr-199-audit-dispersion-piano.md` | Audit of the rejected PR #199 (safety findings, rule-by-rule evidence, verified JUCE sources) | Re-opening Dispersion Piano DSP work |
| `PluginModernizePrompt.md` | Archive → `plugins/` modernization task | Modernizing a plugin |
