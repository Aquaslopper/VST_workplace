# J8X control audit

## Scope and method

Audited all 64 processor parameter IDs against their editor bindings and DSP reads. A deterministic headless probe compares two settings of every parameter using a patch that enables its relevant signal path. A change in output demonstrates that a parameter can affect that test patch; it does not establish that every position or combination sounds correct. Selector endpoints and every interaction have not been exhaustively tested. GUI interaction, audio perception and comparison to a reference instrument have not been verified in a DAW.

## Findings and changes

- **VCO modulation destination:** the switch previously muted oscillator audio rather than directing pitch modulation. It now selects which oscillator receives the pitch modulation while both oscillators remain in the mixer. Tests isolate each oscillator and check both routing and audio preservation.
- **Resonance:** the two-pole setting previously read the four-pole feedback state, and the input was boosted with resonance. Feedback now uses the selected pole, both stage pairs remain up to date when the slope changes, feedback is bounded below self-oscillation, and resonance gain is compensated inside the filter. This changes the resonance sound. Automated chord and automation sweeps at default master level cover both slopes and 44.1/96 kHz; they cannot guarantee loudness safety for every patch, master setting or effect combination.
- **Pitch and filter bend:** MIDI pitch wheel changes inside a host block now affect pitch and filter at the event sample rather than the following block. A mid-block pitch test was added.
- **Phaser:** zero effect depth now produces the dry signal instead of the tone-filtered signal. Fuzz no longer applies its bias twice. Effect tone no longer changes reverb damping when the effect is bypassed.

## Control groups and conditional behaviour

| Group | Controls checked | Conditions / notes |
| --- | --- | --- |
| VCO modulation | LFO depth, envelope depth, destination, pulse width, PWM mode | Pitch depth requires a modulation source; pulse width requires a pulse waveform. |
| Oscillators and mixer | Waveform, range, cross modulation, levels, HPF, VCO-2 low, sub, fine and sync | Sub range is used in VCO-2 low-frequency mode; sync requires two audible oscillators at different frequencies to be obvious. |
| VCF and VCA | Cutoff, resonance, slope, envelope amount and selection, LFO amount, key follow, level and VCA LFO | Envelope/LFO depths require their sources. Filter key follow depends on note played. |
| Envelopes and LFO | Both ADSRs, key follow, ENV-1 polarity, LFO waveform, rate and delay | ENV-1 is audible only when routed to pitch or filter. Key follow depends on note. ENV-2 controls amplitude. |
| Performance | Chorus, portamento time/on, arpeggiator on/rate/range/mode, assigner, tuning, volume, bend pitch/filter, modulation rise/VCO/VCF | Portamento needs successive notes; arpeggio range/mode need sufficient time and held notes; bend controls need pitch-wheel input; modulation controls need mod-wheel input. |
| Effects | Type, tone and depth; delay type, time and level; reverb type, time and level | Effect tone/depth need an active effect; wet effects need nonzero level. Some delay types intentionally use fixed short times. |

## Taper and balance

The existing normalized ranges were retained to avoid changing the meaning of saved parameter values and host automation. The harness checks every continuous range for finite, monotonic mappings and verifies that representative frequency and time controls have finer resolution at the low end. Linear percent, semitone, cents and dB controls retain their existing scales. These checks do not establish that every taper is musically ideal.

The resonance sweep checks finite output and peak below 0.9 at the default master setting for its tested eight-note chords and automation. The final emergency guard remains at ±2.0; it is not a normal listening-volume limiter. High master gain, effects, presets and other parameter combinations can still be loud. Keep monitors and headphones at low volume when testing.

## Outstanding

- Full VST3 build, pluginval and GUI/DAW testing of the current local changes.
- Listening tests, spectral and loudness measurements across the full control ranges and combinations, including all selector positions, automation and extreme settings.
- Isolate the J8X-related shared UI changes from other plugins, and build/test those plugins as requested separately.
- The J8X rename and these fixes are local and were not pushed to the existing pull request at the time of this audit.
