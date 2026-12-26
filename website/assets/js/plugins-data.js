/*
 * GENERATED FILE — do not hand-edit release facts in here.
 * Built by website/tools/sync_releases.py from website/catalogue.json
 * (deep content) merged with the live GitHub releases (tag/date/download/
 * manual). Edit catalogue.json for wording/parameter tables; publish a
 * GitHub release and this file updates itself (see website/README.md).
 */
window.AQUASLOPPER_DATA = {
  "repoUrl": "https://github.com/Aquaslopper/VST_workplace",
  "releasesUrl": "https://github.com/Aquaslopper/VST_workplace/releases",
  "platform": "Windows · VST3 · 64-bit (also runs in FL Studio)",
  "plugins": [
    {
      "id": "r6-synth",
      "name": "Ridge 6 Synth",
      "tagline": "6-oscillator ladder synthesizer",
      "kind": "Synth",
      "kindBadge": "Instrument · Synth",
      "release": "v11",
      "published": "2026-12-21",
      "releaseName": "RIDGE 6 LADDER - SYNTH //R6S//",
      "download": {
        "file": "R6-Synth.vst3.7z",
        "url": "https://github.com/Aquaslopper/VST_workplace/releases/download/v11/R6-Synth.vst3.7z",
        "sizeMB": "4.0 MB",
        "downloads": 2
      },
      "manual": {
        "file": "Ridge_6_Synth_Manual.pdf",
        "url": "https://github.com/Aquaslopper/VST_workplace/releases/download/v11/Ridge_6_Synth_Manual.pdf",
        "sizeMB": "24.2 MB",
        "downloads": 3
      },
      "image": "https://github.com/user-attachments/assets/0b89c3f4-3377-485b-9e4b-d8aa3e29f0f3",
      "imageLabel": "Editor screenshot — release v11",
      "imageFallback": "assets/img/art/r6-synth.svg",
      "blurb": "A 6-oscillator, 16-voice polyphonic synthesizer: every oscillator gets its own stereo ladder filter and saturation stage, with golden-angle unison, an 8-slot modulation matrix and a fully lock-free, double-precision DSP engine.",
      "highlights": [
        "6 oscillators × discrete stereo ladder filters — up to 96 stereo ladder filters running at full 16-voice polyphony",
        "Per-oscillator 12 dB/oct, 24 dB/oct or bypass, 5 ms click-free crossfades, pre-filter tanh drive up to +24 dB with gain compensation",
        "Golden-angle unison: up to 8 layers per oscillator (48 per voice, 768 total at 16 voices), constant-power stereo spread",
        "Bandlimited wavetable core (saw / pulse / square / triangle, sine, seeded noise) with dynamic band switching and hysteresis",
        "8-slot routing matrix + 4 macros; 4 envelopes (ADSR, AD, peak-hold AHDSR) and 2 BPM-syncable delay-capable LFOs at audio rate",
        "Poly, mono-legato and unison voice modes; click-free voice stealing that preserves phase and filter state",
        "100% lock-free audio thread: zero allocations in processBlock(), raw MIDI parsing, smooth 32- and 64-bit processing"
      ],
      "chips": [
        "6 oscillators",
        "16 voices",
        "Per-osc ladder filters",
        "8-layer unison",
        "Mod matrix",
        "PDF manual"
      ],
      "sections": [
        {
          "title": "Top bar — presets & utilities",
          "rows": [
            [
              "Browser",
              "—",
              "Opens the preset/patch library browser."
            ],
            [
              "◄ ► preset arrows",
              "—",
              "Step to previous / next preset in the current bank."
            ],
            [
              "Preset name",
              "—",
              "Displays the active patch name."
            ],
            [
              "★ Favorite",
              "—",
              "Marks the current patch as a favorite/bookmark."
            ],
            [
              "Save / Save As",
              "—",
              "Stores the current patch (Save As = new name/copy)."
            ],
            [
              "Init",
              "—",
              "Resets the synth to a default (initialized) patch."
            ],
            [
              "Undo / Redo",
              "—",
              "Reverts / re-applies the last parameter change."
            ],
            [
              "A/B slots",
              "—",
              "Dual patch slots for A/B comparing two versions of a sound."
            ]
          ]
        },
        {
          "title": "Oscillators 1–6",
          "note": "One identical strip per oscillator, each with its own filter section. Pitch stack: f = f₀ · 2^((oct + semi + fine/100)/12).",
          "rows": [
            [
              "Waveform",
              "Saw · Pulse · Square · Triangle · Noise · Sine",
              "Selects the raw oscillator waveform from the precomputed bandlimited wavetables (plus pure sine and seeded-PRNG noise)."
            ],
            [
              "Octave",
              "± octaves",
              "Coarse pitch shift in whole octaves."
            ],
            [
              "Semitone",
              "± semitones",
              "Pitch shift in half-steps."
            ],
            [
              "Fine",
              "cents",
              "Fine tuning in cents (100 cents = 1 semitone)."
            ],
            [
              "Level",
              "0–100%",
              "Oscillator output gain into the mixer/filter bus."
            ],
            [
              "Pan",
              "L–R",
              "Stereo balance of the oscillator (constant-power panning)."
            ]
          ]
        },
        {
          "title": "Per-oscillator ladder filters (Filter 1–6)",
          "rows": [
            [
              "Filter type / slope",
              "LPF12 · LPF24 · Bypass",
              "Moog-style ladder topology via juce::dsp::LadderFilter, one stereo filter per oscillator per voice. Mode changes crossfade in 5 ms; muted oscillators' filters sleep to save CPU."
            ],
            [
              "Cutoff",
              "20 Hz – 20 kHz (≤ 0.45 × sample rate)",
              "The −3 dB point where attenuation begins. Tracks key pitch exponentially: exp2((note − 60) · keyTrack / 12)."
            ],
            [
              "Resonance (Q)",
              "scaled pow(x, 0.75) × 0.95",
              "Emphasis at cutoff, shaped to sit just below self-oscillation, with a small resonance-linked +5% makeup gain against the classic ladder bass drop."
            ],
            [
              "Drive",
              "up to +24 dB",
              "Pre-filter tanh saturation with gain compensation (1 / tanh(drive)), smoothly blended in above unity gain."
            ],
            [
              "Key tracking",
              "0–100%, ±4 oct modulation range",
              "How strongly the cutoff follows played pitch (0% = fixed, 100% = 1:1 tracking)."
            ],
            [
              "Modulation",
              "exponential, ±4 octaves",
              "Cutoff, drive and pitch all accept audio-rate modulation from the matrix; glide/pitch changes ramp in 2 ms to avoid phase stepping."
            ]
          ]
        },
        {
          "title": "Mixer",
          "rows": [
            [
              "OSC 1–6 level knobs",
              "0–100%",
              "Per-oscillator fader — final gain before summing."
            ],
            [
              "S (Solo) / M (Mute)",
              "—",
              "Isolates one channel / silences it."
            ],
            [
              "Master level",
              "—",
              "Overall synth output gain."
            ],
            [
              "Output meter",
              "—",
              "Post-fader level meter for clipping/output monitoring."
            ]
          ]
        },
        {
          "title": "Modulation matrix",
          "rows": [
            [
              "Source",
              "LFO · Env · Mod wheel · Aftertouch · Velocity · Macros · Osc sync",
              "The modulator feeding a routing slot."
            ],
            [
              "Amount",
              "bipolar ±",
              "Modulation depth; negative amounts invert the source."
            ],
            [
              "Destination",
              "Level · Cutoff · Drive · Pitch · Hard sync",
              "Per-oscillator or global target parameter."
            ],
            [
              "＋ / ✕",
              "8 slots",
              "Add a routing row / remove it. Control-rate updates every 32 samples; envelopes and LFOs themselves run at full audio rate."
            ]
          ]
        },
        {
          "title": "Envelopes, LFOs & macros",
          "rows": [
            [
              "Env 1–4",
              "ADSR · AD · AHDSR (peak-hold)",
              "Four independent audio-rate envelopes (amp, filter, pitch, aux) with a live shape graph."
            ],
            [
              "Attack",
              "time",
              "Time from note-on to peak level."
            ],
            [
              "Decay",
              "time",
              "Time from peak down to the sustain level."
            ],
            [
              "Sustain",
              "0–100%",
              "Held level while the key is held, after decay."
            ],
            [
              "Release",
              "time",
              "Time from note-off to silence."
            ],
            [
              "LFO 1–2",
              "BPM-syncable, with delay",
              "Periodic modulators routed through the matrix (rate, shape, delay, tempo sync)."
            ],
            [
              "Macros 1–4",
              "—",
              "User-assignable knobs mapped to multiple destinations at once."
            ]
          ]
        },
        {
          "title": "Global — voice & performance",
          "rows": [
            [
              "Polyphony",
              "16 voices",
              "Maximum simultaneous notes."
            ],
            [
              "Voice mode",
              "Poly · Mono Legato · Unison",
              "Voice allocation; mono-legato falls back by note priority on release. Stealing uses 5 ms anti-click/retirement fades and keeps phase + filter state."
            ],
            [
              "Pitch bend",
              "±12 semitones",
              "Pitch-bend wheel range (±12 = one octave)."
            ],
            [
              "Transpose",
              "semitones",
              "Global pitch shift of all notes."
            ],
            [
              "Glide (portamento)",
              "time",
              "Slide time between notes; band transitions are delayed during glides to prevent harmonic stepping."
            ],
            [
              "Unison",
              "1–8 layers / oscillator",
              "Detuned instances stacked per note (1 = off), phases spread by the golden angle (2.399963 rad) to avoid comb filtering."
            ],
            [
              "Detune",
              "0–50 cents · default 12",
              "Pitch spread between unison layers."
            ],
            [
              "Spread",
              "0–100% · default 50%",
              "Constant-power stereo distribution of unison layers (cos/sin with √2 normalization)."
            ],
            [
              "Hard sync",
              "sample-accurate",
              "Cross-oscillator sync with sample-accurate phase-wrap detection."
            ]
          ]
        },
        {
          "title": "Signal flow",
          "note": "OSC 1–6 → per-osc level/pan → ladder filters → mixer (S/M) → master → output, modulated by envelopes / LFOs / mod matrix. Hard safety guard at ±2.0 (+6 dBFS); IEEE-754 bit-level NaN/Inf sanitization safe under /fp:fast.",
          "rows": [
            [
              "Precision",
              "float + double",
              "Templated DSP engines; supportsDoublePrecisionProcessing() = true."
            ],
            [
              "Threading",
              "lock-free",
              "No heap allocation in processBlock(), relaxed-atomics for parameters and metering."
            ]
          ]
        }
      ],
      "sourceUrl": "https://github.com/Aquaslopper/VST_workplace/tree/main/archive/R6Synth",
      "sourceLabel": "Source: archive/R6Synth (full parameter reference: design/R6-Synth.md)"
    },
    {
      "id": "keks",
      "name": "Keks",
      "tagline": "Vintage two-oscillator synth",
      "kind": "Synth",
      "kindBadge": "Instrument · Synth",
      "release": "v10",
      "published": "2026-12-20",
      "releaseName": "keks - Vintage Synth",
      "download": {
        "file": "Keks.vst3.7z",
        "url": "https://github.com/Aquaslopper/VST_workplace/releases/download/v10/Keks.vst3.7z",
        "sizeMB": "2.5 MB",
        "downloads": 3
      },
      "manual": null,
      "image": "https://github.com/user-attachments/assets/4bec4bd2-1c10-4b9b-a2a8-84fa07a8ac30",
      "imageLabel": "Editor screenshot — release v10",
      "imageFallback": "assets/img/art/keks.svg",
      "blurb": "A vintage-style subtractive synth in the classic mould: oscillators A and B (B syncs to A and can run un-key-tracked), a resonant low-pass with its own envelope, the old-school POLY-MOD section that feeds the filter envelope and oscillator B into pitch and pulse width, plus a wheel-mod LFO — all wrapped in a vintage-drift master stage.",
      "highlights": [
        "Two oscillators: A with saw/pulse + PWM + hard sync; B with saw/triangle/pulse, fine tune, low-freq mode and optional keyboard tracking",
        "POLY-MOD routing: filter-env and osc-B amounts into Freq A, PW A and Filter — the classic vintage modulation trick",
        "LFO & wheel-mod with Saw/Tri/Sq waves routable to either oscillator's frequency/PW and the filter",
        "Separate 4-stage filter and amplifier envelopes, velocity sensitivity, glide",
        "Master section: unison spread, vintage drift, master tune (±100 cents) and a dB-displayed volume",
        "Double-precision capable, hardware-style shared editor, −inf-safe volume taper"
      ],
      "chips": [
        "2 oscillators",
        "Sync + PWM",
        "Poly-mod",
        "Noise mixer",
        "Vintage drift"
      ],
      "sections": [
        {
          "title": "Poly-Mod",
          "rows": [
            [
              "Fil Env",
              "0–100% · default 0%",
              "Amount of the filter envelope fed into the poly-mod summing bus."
            ],
            [
              "Osc B",
              "0–100% · default 0%",
              "Amount of oscillator B (its waveform at audio/lowest-freq rate) fed into the same bus."
            ],
            [
              "Freq A",
              "on/off",
              "Routes the poly-mod bus into oscillator A's frequency."
            ],
            [
              "PW A",
              "on/off",
              "Routes the poly-mod bus into oscillator A's pulse width."
            ],
            [
              "Filter",
              "on/off",
              "Routes the poly-mod bus into the filter cutoff."
            ]
          ]
        },
        {
          "title": "LFO & wheel-mod",
          "rows": [
            [
              "LFO Freq",
              "0.1–25 Hz · default 3.5 Hz",
              "LFO rate, skewed for fine low-end control."
            ],
            [
              "LFO Wave",
              "Saw · Tri · Sq",
              "LFO waveform."
            ],
            [
              "Mod Amt",
              "0–100% · default 0%",
              "LFO/wheel modulation amount."
            ],
            [
              "Freq A / Freq B",
              "on/off each",
              "Route the LFO to oscillator A's / B's frequency."
            ],
            [
              "PW A / PW B",
              "on/off each",
              "Route the LFO to oscillator A's / B's pulse width."
            ],
            [
              "Filter",
              "on/off",
              "Route the LFO to the filter cutoff."
            ]
          ]
        },
        {
          "title": "Oscillator A",
          "rows": [
            [
              "Freq A",
              "−24 to +24 semitones (1 st steps)",
              "Coarse pitch offset for oscillator A."
            ],
            [
              "Saw A",
              "on/off · default on",
              "Sawtooth on/off for oscillator A."
            ],
            [
              "Pulse A",
              "on/off · default off",
              "Pulse on/off for oscillator A (with PW A)."
            ],
            [
              "PW A",
              "5–95% · default 50%",
              "Pulse width of oscillator A's pulse wave."
            ],
            [
              "Sync",
              "on/off · default off",
              "Hard-syncs oscillator A to oscillator B's cycle."
            ]
          ]
        },
        {
          "title": "Oscillator B",
          "rows": [
            [
              "Freq B",
              "−24 to +24 semitones (1 st steps)",
              "Coarse pitch offset for oscillator B."
            ],
            [
              "Fine B",
              "±100 cents · default 0",
              "Fine tuning of oscillator B."
            ],
            [
              "Saw B / Tri B / Pulse B",
              "on/off each · Saw default on",
              "Waveform switches for oscillator B."
            ],
            [
              "PW B",
              "5–95% · default 50%",
              "Pulse width of oscillator B's pulse wave."
            ],
            [
              "Lo-Freq",
              "on/off · default off",
              "Runs oscillator B at low (modulation) frequency instead of keyboard pitch."
            ],
            [
              "Keyboard",
              "on/off · default on",
              "Keys oscillator B to the played note (off = fixed/free-running pitch)."
            ]
          ]
        },
        {
          "title": "Mixer",
          "rows": [
            [
              "Osc A",
              "0–100% · default 78%",
              "Oscillator A level into the filter."
            ],
            [
              "Osc B",
              "0–100% · default 72%",
              "Oscillator B level into the filter."
            ],
            [
              "Noise",
              "0–100% · default 0%",
              "White-noise level into the filter."
            ],
            [
              "Glide",
              "0–2 s · default 0 s",
              "Portamento time between notes."
            ]
          ]
        },
        {
          "title": "Filter",
          "rows": [
            [
              "Cutoff",
              "20 Hz – 18 kHz · default 2.8 kHz",
              "Low-pass cutoff frequency."
            ],
            [
              "Resonance",
              "0–100% · default 18%",
              "Resonance emphasis at cutoff."
            ],
            [
              "Env Amt",
              "±100% · default +35%",
              "Filter-envelope amount (bipolar — negative inverts)."
            ],
            [
              "Key Track",
              "0–100% · default 50%",
              "How much the cutoff follows keyboard pitch."
            ],
            [
              "F Attack",
              "2 ms – 5 s · default 15 ms",
              "Filter envelope attack."
            ],
            [
              "F Decay",
              "5 ms – 8 s · default 0.45 s",
              "Filter envelope decay."
            ],
            [
              "F Sustain",
              "0–100% · default 35%",
              "Filter envelope sustain level."
            ],
            [
              "F Release",
              "5 ms – 8 s · default 0.35 s",
              "Filter envelope release."
            ]
          ]
        },
        {
          "title": "Amplifier",
          "rows": [
            [
              "A Attack",
              "2 ms – 5 s · default 8 ms",
              "Amplitude envelope attack."
            ],
            [
              "A Decay",
              "5 ms – 8 s · default 0.35 s",
              "Amplitude envelope decay."
            ],
            [
              "A Sustain",
              "0–100% · default 78%",
              "Amplitude envelope sustain level."
            ],
            [
              "A Release",
              "5 ms – 8 s · default 0.32 s",
              "Amplitude envelope release."
            ],
            [
              "Velocity",
              "0–100% · default 35%",
              "How strongly note velocity drives the amplifier."
            ]
          ]
        },
        {
          "title": "Master",
          "rows": [
            [
              "Unison",
              "on/off · default off",
              "Stacks detuned voices per note."
            ],
            [
              "Spread",
              "0–100% · default 22%",
              "Stereo spread of the unison stack."
            ],
            [
              "Vintage",
              "0–100% · default 25%",
              "Slow drift/ageing character on the oscillators."
            ],
            [
              "Tune",
              "±100 cents · default 0",
              "Global fine tune, displayed in cents."
            ],
            [
              "Volume",
              "0–100% taper · default 75% (≈ −2.5 dB)",
              "Master volume, displayed in dB down to −inf dB."
            ]
          ]
        }
      ],
      "sourceUrl": "https://github.com/Aquaslopper/VST_workplace/tree/main/archive/Keks",
      "sourceLabel": "Source: archive/Keks"
    },
    {
      "id": "j8x",
      "name": "J8X",
      "tagline": "Hardware-layout vintage polysynth",
      "kind": "Synth",
      "kindBadge": "Instrument · Synth",
      "release": "v9",
      "published": "2026-12-20",
      "releaseName": "J8X ",
      "download": {
        "file": "J8X.vst3.7z",
        "url": "https://github.com/Aquaslopper/VST_workplace/releases/download/v9/J8X.vst3.7z",
        "sizeMB": "2.7 MB",
        "downloads": 2
      },
      "manual": null,
      "image": "https://github.com/user-attachments/assets/1506bd01-965c-4fd0-951e-50b597c9acf5",
      "imageLabel": "Editor screenshot — release v9",
      "imageFallback": "assets/img/art/j8x.svg",
      "blurb": "A two-VCO vintage polysynth rebuilt around a custom hardware-layout editor: PolyBLEP triangle/saw/pulse/square VCOs with cross-mod, sync and PWM (manual, LFO or ENV-1), a −12/−24 dB VCF, dual ADSRs, a Mod LFO, chorus I/II — and a built-in effect/delay/reverb panel that ships bypassed so factory patches keep their balance.",
      "highlights": [
        "VCO-1 + VCO-2 (incl. noise) with 32'/16'/8'/4' ranges, cross-mod, hard sync, sub-range and fine tune",
        "PWM from Manual, the LFO or ENV-1; VCO modulation switchable to VCO-1, Both or VCO-2",
        "VCF with −12/−24 dB slopes, resonance to Q 12, ENV/LFO mod and key follow",
        "ENV-1 (VCA) + ENV-2 ADSRs with polarity/key-follow options; LFO with delay",
        "Arpeggiator (up/down/U&D/random, 1–4 octaves), assigner modes Solo/Unison/Poly-1/Poly-2, portamento",
        "Master chorus I/II, bend pitch/filter, and an FX panel: overdrive/distortion/metal/fuzz/crusher/phaser, tempo-style delays and six reverbs"
      ],
      "chips": [
        "2 VCOs",
        "PolyBLEP",
        "Dual ADSR",
        "Arpeggiator",
        "Chorus I/II",
        "Onboard FX"
      ],
      "sections": [
        {
          "title": "VCO Mod",
          "rows": [
            [
              "LFO Mod",
              "0–100% · default 0%",
              "LFO amount into the VCO modulation bus."
            ],
            [
              "ENV Mod",
              "0–100% · default 0%",
              "ENV-1 amount into the VCO modulation bus."
            ],
            [
              "Switch",
              "VCO-1 · Both · VCO-2 · default Both",
              "Which oscillator(s) the mod bus drives."
            ],
            [
              "Pulse Width",
              "0–100% · default 50%",
              "Manual PWM depth/position."
            ],
            [
              "PWM Mode",
              "Manual · LFO · ENV-1 · default Manual",
              "Source for pulse-width modulation."
            ]
          ]
        },
        {
          "title": "VCO-1 / mixer",
          "rows": [
            [
              "Waveform",
              "Triangle · Saw · Pulse · Square · default Saw",
              "VCO-1 waveform (PolyBLEP anti-aliased)."
            ],
            [
              "Range",
              "32' · 16' · 8' · 4' · default 8'",
              "VCO-1 octave range."
            ],
            [
              "Cross Mod",
              "0–100% · default 0%",
              "VCO-2 audio fed back into VCO-1 waveshaping."
            ],
            [
              "VCO-1 Level",
              "0–100% · default 100%",
              "VCO-1 level into the mixer."
            ],
            [
              "VCO-2 Level",
              "0–100% · default 100%",
              "VCO-2 level into the mixer."
            ],
            [
              "HPF Cutoff",
              "20 Hz – 8 kHz · default 20 Hz",
              "High-pass clearing mud ahead of the VCF."
            ]
          ]
        },
        {
          "title": "VCO-2",
          "rows": [
            [
              "Waveform",
              "Triangle · Saw · Pulse · Noise · default Saw",
              "VCO-2 waveform (index 3 is noise, not square)."
            ],
            [
              "Range",
              "32' · 16' · 8' · 4' · default 8'",
              "VCO-2 octave range."
            ],
            [
              "Low Freq",
              "on/off · default off",
              "Runs VCO-2 at low modulation frequency."
            ],
            [
              "Sub Range",
              "−36 to +36 st · default 0",
              "Independent pitch offset for VCO-2 in semitones."
            ],
            [
              "Fine Tune",
              "±50 cents · default 0",
              "Fine tuning for VCO-2."
            ],
            [
              "Sync",
              "on/off · default off",
              "Hard-syncs VCO-2 to VCO-1."
            ]
          ]
        },
        {
          "title": "VCF",
          "rows": [
            [
              "Cutoff",
              "20 Hz – 20 kHz · default 2 kHz",
              "Filter cutoff frequency."
            ],
            [
              "Resonance",
              "Q 0.5–12 · default 0.7",
              "Resonance emphasis (Butterworth-ish Q scaling in the DSP)."
            ],
            [
              "Slope",
              "−12 dB · −24 dB · default −24 dB",
              "Filter roll-off steepness."
            ],
            [
              "ENV Mod",
              "0–100% · default 0%",
              "Envelope amount into cutoff."
            ],
            [
              "ENV Sel",
              "ENV-1 · ENV-2 · default ENV-1",
              "Which envelope drives the filter."
            ],
            [
              "LFO Mod",
              "0–100% · default 0%",
              "LFO amount into cutoff."
            ],
            [
              "Key Follow",
              "0–120% · default 50%",
              "Cutoff tracking of played pitch."
            ]
          ]
        },
        {
          "title": "VCA / ENV-1",
          "rows": [
            [
              "VCA Level",
              "0–100% · default 100%",
              "VCA output level."
            ],
            [
              "VCA LFO Mod",
              "0 · 1 · 2 · 3 · default 0",
              "LFO routing/depth into the VCA (tremolo-style)."
            ],
            [
              "ENV-1 Attack",
              "1 ms – 5 s · default 5 ms",
              "VCA envelope attack."
            ],
            [
              "ENV-1 Decay",
              "1 ms – 10 s · default 0.2 s",
              "VCA envelope decay."
            ],
            [
              "ENV-1 Sustain",
              "0–100% · default 70%",
              "VCA envelope sustain."
            ],
            [
              "ENV-1 Release",
              "1 ms – 10 s · default 0.2 s",
              "VCA envelope release."
            ],
            [
              "ENV-1 Key Follow",
              "on/off · default off",
              "Scales envelope times with key pitch."
            ],
            [
              "ENV-1 Polarity",
              "Normal · Inverse · default Normal",
              "Inverts the envelope for gating-style patches."
            ]
          ]
        },
        {
          "title": "ENV-2 / LFO",
          "rows": [
            [
              "ENV-2 Attack",
              "1 ms – 5 s · default 10 ms",
              "Second envelope attack (filter/aux duty)."
            ],
            [
              "ENV-2 Decay",
              "1 ms – 10 s · default 0.3 s",
              "Second envelope decay."
            ],
            [
              "ENV-2 Sustain",
              "0–100% · default 80%",
              "Second envelope sustain."
            ],
            [
              "ENV-2 Release",
              "1 ms – 10 s · default 0.3 s",
              "Second envelope release."
            ],
            [
              "ENV-2 Key Follow",
              "on/off · default off",
              "Key-tracking for ENV-2 times."
            ],
            [
              "LFO Waveform",
              "Sine · Triangle · Saw · Square · Random · default Sine",
              "LFO shape."
            ],
            [
              "LFO Rate",
              "0.05–40 Hz · default 4 Hz",
              "LFO speed."
            ],
            [
              "LFO Delay",
              "0–4 s · default 0 s",
              "Fade-in delay before the LFO engages."
            ]
          ]
        },
        {
          "title": "Arp / assign",
          "rows": [
            [
              "Arp On",
              "on/off · default off",
              "Arpeggiator enable."
            ],
            [
              "Arp Rate",
              "1–20 Hz · default 8 Hz",
              "Arpeggiator speed."
            ],
            [
              "Arp Range",
              "1 · 2 · 3 · 4 octaves · default 2",
              "Arpeggio span."
            ],
            [
              "Arp Mode",
              "Up · Down · U&D · Random",
              "Arpeggio direction pattern."
            ],
            [
              "Assigner",
              "Solo · Unison · Poly-1 · Poly-2 · default Poly-2",
              "Voice-assignment mode."
            ],
            [
              "Portamento",
              "0–2 s · default 0 s",
              "Glide time between notes."
            ],
            [
              "Porta On",
              "on/off · default off",
              "Portamento enable."
            ]
          ]
        },
        {
          "title": "Master",
          "rows": [
            [
              "Chorus",
              "Off · I · II · default II",
              "Built-in ensemble chorus (I/II flavours)."
            ],
            [
              "Tune",
              "±50 cents · default 0",
              "Global fine tune."
            ],
            [
              "Volume",
              "−24 to +12 dB · default −6 dB",
              "Master output level."
            ],
            [
              "Bend Pitch",
              "0–12 st · default 2 st",
              "Pitch-bend wheel depth."
            ],
            [
              "Bend Filter",
              "0–4 octaves · default 0",
              "Pitch-bend amount routed to the filter cutoff."
            ],
            [
              "Mod LFO Rise",
              "0–2 s · default 0.1 s",
              "Fade-in time for the master mod LFO (wheel)."
            ],
            [
              "Mod LFO → VCO",
              "0–100% · default 0%",
              "Mod-wheel LFO amount into pitch."
            ],
            [
              "Mod LFO → VCF",
              "0–100% · default 0%",
              "Mod-wheel LFO amount into cutoff."
            ]
          ]
        },
        {
          "title": "Effect / delay / reverb panel (ships bypassed)",
          "rows": [
            [
              "Effect Type",
              "Off · Overdrive · Distortion · Metal · Fuzz · Crusher · Phaser · default Off",
              "Insert distortion/modulation flavour."
            ],
            [
              "Effect Tone",
              "0–100% · default 50%",
              "Effect brightness."
            ],
            [
              "Effect Depth",
              "0–100% · default 0%",
              "Effect intensity/mix."
            ],
            [
              "Delay Type",
              "Delay · Panning Delay · Chorus 1 · Chorus 2 · Flanger · Delay + Chorus",
              "Delay-family programme."
            ],
            [
              "Delay Time",
              "10 ms – 2 s · default 0.35 s",
              "Delay time."
            ],
            [
              "Delay Level",
              "0–100% · default 0%",
              "Delay wet level."
            ],
            [
              "Reverb Type",
              "Ambience · Room · Hall 1 · Hall 2 · Plate · Modulation",
              "Reverb programme."
            ],
            [
              "Reverb Time",
              "0.1–10 s · default 2 s",
              "Reverb decay time."
            ],
            [
              "Reverb Level",
              "0–100% · default 0%",
              "Reverb wet level."
            ]
          ]
        }
      ],
      "sourceUrl": "https://github.com/Aquaslopper/VST_workplace/tree/main/archive/J8X",
      "sourceLabel": "Source: archive/J8X"
    },
    {
      "id": "psxverb",
      "name": "PSXVerb",
      "tagline": "PlayStation 1 SPU reverb, surgically exposed",
      "kind": "Effect",
      "kindBadge": "Fx · Reverb",
      "release": "v8",
      "published": "2026-12-18",
      "releaseName": "PSXVERB FULLY WORKING NOW ",
      "download": {
        "file": "PSX.Verb.vst3.7z",
        "url": "https://github.com/Aquaslopper/VST_workplace/releases/download/v8/PSX.Verb.vst3.7z",
        "sizeMB": "2.3 MB",
        "downloads": 2
      },
      "manual": null,
      "image": "https://github.com/user-attachments/assets/ca599217-ee04-4b71-9b31-e81ef6e0c2dd",
      "imageLabel": "Editor screenshot — release v8",
      "imageFallback": "assets/img/art/psxverb.svg",
      "blurb": "A faithful emulation of the original PlayStation 1 SPU hardware reverb — then every register of the SPU reverb area (1F801DC0h–1F801DFFh) is put on a knob. Where classic emulations lock you to Sony's PsyQ presets (pick “Hall”, get Hall), PSXVerb hands you vWALL, vIIR, the comb volumes, APF offsets/feedback and the cross-channel coupling itself: alien rooms and impossible halls that still carry that unmistakable 16-bit character.",
      "highlights": [
        "True SPU topology: IIR reflections with same-side & cross-channel coupling (mLSAME/mRSAME read from dLSAME/dRSAME), 4-tap comb bank per channel (mLCOMB1-4 / mRCOMB1-4, vCOMB1-4), dual all-pass diffusion (vAPF1/vAPF2)",
        "10 factory presets from the original register sets: Room, Studio Small/Medium/Large, Hall, Half Echo, Space Echo, Chaos Echo, Delay, Default",
        "Every SPU register tweakable: APF offsets (dAPF1/dAPF2), reflection volume (vIIR), wall feedback (vWALL), comb volumes, APF volumes — all signed 16-bit values exposed as parameters",
        "Bonus SPU violence: ADPCM gain-staging emulation (amount/shift/clamp), VX pitch shift ±24 st with Gaussian interpolation, PMON pitch-mod depth + sign wrap, noise-clock controls, an ADSR + sweep section",
        "Reverb clock (22.05 kHz / 11.03 kHz / host), bit-depth (16-bit / 8-bit / float PCM), freeze, stereo tap skew, pre-delay, size, decay scale, mod",
        "Hard ±2.0 (+6 dBFS) safety guard and /fp:fast-safe state sanitization throughout"
      ],
      "chips": [
        "PS1 SPU emulation",
        "10 presets",
        "17+ reverb registers",
        "ADPCM / PMON / VX",
        "Freeze"
      ],
      "sections": [
        {
          "title": "Preset",
          "rows": [
            [
              "Reverb Preset",
              "10 choices · default Hall",
              "Loads a complete original SPU register set (21 RAM-offset registers + 14 reverb knobs). Presets: Room · Studio Small · Studio Medium · Studio Large · Hall · Half Echo · Space Echo · Chaos Echo · Delay · Default."
            ]
          ]
        },
        {
          "title": "ADPCM & pitch (the SPU input path)",
          "rows": [
            [
              "ADPCM Enable",
              "on/off · default off",
              "Engages the emulated SPU ADPCM gain-stage colouration."
            ],
            [
              "ADPCM Amount",
              "0–100% · default 100%",
              "Strength of the ADPCM gain emulation."
            ],
            [
              "ADPCM Shift",
              "AUTO · Shift 0–12 · default AUTO",
              "Fixed ADPCM shift (auto tracks signal level like the hardware predictor)."
            ],
            [
              "ADPCM Clamp",
              "0–100% (0 = OFF) · default OFF",
              "Downward clamp ceiling in dB (−36 dB at 100%) with a soft-to-hard knee."
            ],
            [
              "Pitch Shift (VX)",
              "±24 semitones · default 0",
              "The SPU's VX pitch-shifted playback pitch (0.25×–4×), Catmull-Rom interpolated."
            ],
            [
              "Gaussian Interp",
              "on/off · default on",
              "Gaussian vs. plain interpolation for shifted playback."
            ],
            [
              "Pitch Mod Depth (PMON)",
              "0–100% · default 0%",
              "PMON pitch-modulation depth — the wobbly SPU chorus/vibrato source."
            ],
            [
              "PMON Sign Wrap",
              "on/off · default off",
              "Emulates the hardware sign-wrap quirk in the PMON path (glitch flavour)."
            ]
          ]
        },
        {
          "title": "SPU 16-bit LFSR noise",
          "rows": [
            [
              "Noise Clock Shift",
              "S0–S15 (int) · default S9",
              "Clock division of the emulated SPU 16-bit LFSR noise generator."
            ],
            [
              "Noise Step",
              "4x–15x (int) · default 4x",
              "Noise-generator step multiplier (capped at “7x CAP” above 7x unless Ext Step is on)."
            ],
            [
              "Noise Mix",
              "0–100% · default 0%",
              "Level of the emulated noise mixed into the signal path."
            ],
            [
              "Noise Follow",
              "0–100% · default 50%",
              "How strongly the noise clock follows pitch."
            ],
            [
              "Noise To Reverb",
              "on/off · default on",
              "Feeds the emulated noise into the reverb tank."
            ],
            [
              "Noise Ext Step",
              "on/off · default off",
              "External stepping for the noise generator (releases the 7x cap)."
            ]
          ]
        },
        {
          "title": "Envelope & sweep",
          "rows": [
            [
              "ADSR Enable",
              "on/off · default off",
              "Master gate for the SPU-style ADSR section driving the sweep."
            ],
            [
              "ADSR Exp Mode",
              "on/off · default on",
              "Exponential (hardware-style) vs. linear envelope curves."
            ],
            [
              "ADSR Hold Gate",
              "on/off · default off",
              "Holds the envelope at peak while gated."
            ],
            [
              "Attack",
              "step 0–31 · default step 8 (shown in ms)",
              "SPU ADSR attack stage, quantized like the hardware envelope generator."
            ],
            [
              "Decay",
              "step 0–15 · default step 5 (shown in ms)",
              "SPU ADSR decay stage."
            ],
            [
              "Sustain Level",
              "step 0–15 · default step 8 (≈56%)",
              "SPU ADSR sustain level in 1/16 steps."
            ],
            [
              "Release",
              "step 0–31 · default step 12 (shown in ms)",
              "SPU ADSR release stage."
            ],
            [
              "Sweep Depth",
              "±100% (bipolar) · default 0%",
              "How deeply (and in which direction) the envelope sweeps its target in the SPU emulation."
            ]
          ]
        },
        {
          "title": "Reverb core — the tank",
          "rows": [
            [
              "Reverb Sample Rate",
              "22.05 kHz · 11.03 kHz · Host Rate · default 22.05 kHz",
              "Runs the tank at original PS1 clock rates (or the host rate)."
            ],
            [
              "Reverb Bit Depth",
              "16-bit PCM · 8-bit PCM · 32-bit Float · default 16-bit",
              "Quantization of the tank's internal audio."
            ],
            [
              "Reverb Freeze",
              "on/off · default off",
              "Freezes the tank tail (feedback held, input muted)."
            ],
            [
              "Tank Tone (vIIR)",
              "log-mapped %",
              "The IIR reflection volume — the tank's core feedback tone/colour."
            ],
            [
              "Wall Feedback (vWALL)",
              "−88% to +88% · preset-loaded",
              "Wall-reflection volume coefficient; negative values phase-invert the wall taps."
            ],
            [
              "Stereo Crossfeed",
              "0–100%",
              "Cross-channel coupling amount (same-side taps reading opposite-side delays)."
            ],
            [
              "APF 1 / APF 2 Feedback (vAPF1/2)",
              "0–100% → ≤ 0.92 in DSP",
              "All-pass diffusion feedback for the two late-reverb APFs (capped below unity so the tank always decays)."
            ],
            [
              "APF 1 / APF 2 Time (dAPF1/2)",
              "tap offset",
              "All-pass delay offsets — the diffusion stage spacing."
            ],
            [
              "Pre-Delay",
              "ms",
              "Delay before the tank entrance."
            ],
            [
              "Reverb Size",
              "scale",
              "Scales all tank delay lengths (room size)."
            ],
            [
              "Decay Scale",
              "scale",
              "Scales feedback/decay independently of size."
            ],
            [
              "Low-Cut Frequency",
              "Hz",
              "High-pass inside/around the tank."
            ],
            [
              "Damping Frequency",
              "Hz",
              "Low-pass damping of the circulating tank signal."
            ],
            [
              "Width",
              "0–200% · default 100%",
              "Stereo width of the wet return."
            ],
            [
              "Diffusion",
              "0–100%",
              "Input diffusion amount into the tank."
            ],
            [
              "Mod Rate / Mod Depth",
              "Hz / %",
              "Slow modulation of the tank taps (that wobbly PS1 chorus-in-the-tail)."
            ],
            [
              "Stereo Tap Skew",
              "samples",
              "Offsets left vs. right tap read positions — instant “wrong room” stereo images."
            ]
          ]
        },
        {
          "title": "Input / output",
          "rows": [
            [
              "Input L / Input R",
              "dB console range",
              "Per-channel input gains into the SPU path."
            ],
            [
              "Output L / Output R",
              "dB console range",
              "Per-channel wet output gains."
            ],
            [
              "Dry Level",
              "dB",
              "Dry signal level."
            ],
            [
              "Wet Level",
              "dB",
              "Reverb return level."
            ],
            [
              "Output Gain",
              "dB",
              "Final gain before the mandatory ±2.0 safety clamp."
            ],
            [
              "Mono",
              "on/off",
              "Sums the output to mono."
            ]
          ]
        }
      ],
      "sourceUrl": "https://github.com/Aquaslopper/VST_workplace/tree/main/archive/PSXVerb",
      "sourceLabel": "Source: archive/PSXVerb (+ PsxSpuTables.h register presets)"
    },
    {
      "id": "xenokoi",
      "name": "XenoKoi Effect",
      "tagline": "Bass / space / chorus colour engine with sidechain",
      "kind": "Effect",
      "kindBadge": "Fx · Multi-effect",
      "release": "v5",
      "published": "2026-12-15",
      "releaseName": "XENO KOI EFFECT",
      "download": {
        "file": "XenoKoi.Effect.vst3.7z",
        "url": "https://github.com/Aquaslopper/VST_workplace/releases/download/v5/XenoKoi.Effect.vst3.7z",
        "sizeMB": "2.5 MB",
        "downloads": 2
      },
      "manual": {
        "file": "xenomanual.pdf",
        "url": "https://github.com/Aquaslopper/VST_workplace/releases/download/v5/xenomanual.pdf",
        "sizeMB": "8.8 MB",
        "downloads": 2
      },
      "image": "https://github.com/user-attachments/assets/3097d5f8-8e6d-417f-b468-081a12f71a14",
      "imageLabel": "Editor screenshot — release v5",
      "imageFallback": "assets/img/art/xenokoi.svg",
      "blurb": "A stereo multi-effect built around five hardware-panel sections — Bass, Space, Chorus, Sidechain and Master/Signal. A multiband-style bass processor (shelf + threshold/ratio with mono-bass control) feeds a modulated stereo room (size/decay/diffusion offsets, early reflections, pre-delay, stereo tap offset) and a fully tweakable stereo chorus with per-side delays and phases — all duckable through an external sidechain, with Synergy/Dysergie macro blends and a final limiter.",
      "highlights": [
        "Bass section: boost, shelf frequency/gain trim, threshold + ratio dynamics, attack/release and mono-bass width control",
        "Space section: room size/decay/damping/diffusion offsets around tuned defaults, pre-delay, early reflections, room HP/LP and stereo tap offset (±24 samples)",
        "Chorus section: amount, rate 0.05–5 Hz, depth, independent Delay A/B offsets and Phase A/B (0–360°), chorus HP + return, decoupled mode",
        "Sidechain: threshold (dBFS), amount (dB), attack/release, INT/EXT source and L/Avg/Max/R detector — ducks the wet path musically",
        "Master: input/output trims (−60…+6 dB), Synergy vs. Dysergie macro character knobs, Active latch and Limiter",
        "Ships with a PDF manual (xenomanual.pdf, 8.8 MB)"
      ],
      "chips": [
        "Bass processor",
        "Stereo room",
        "Stereo chorus",
        "External sidechain",
        "PDF manual"
      ],
      "sections": [
        {
          "title": "Bass",
          "rows": [
            [
              "Bass Boost",
              "0–100 (shown 0–20.0 dB) · default 0",
              "Low-shelf boost amount."
            ],
            [
              "Shelf Frequency",
              "70 Hz – 560 Hz (140 Hz × 2^value) · default 140 Hz",
              "Frequency of the bass shelf."
            ],
            [
              "Shelf Gain Trim",
              "−8 to +3 dB · default 0 dB",
              "Fine trim on the shelf gain."
            ],
            [
              "Bass Threshold",
              "0.05–1.0 linear (≈ −26 to 0 dB) · default 0.5",
              "Threshold of the bass dynamics, shown in dB."
            ],
            [
              "Bass Ratio",
              "0–200 (shown 1.0:1 – 5.0:1) · default ×100 = 3.0:1",
              "Compression ratio of the bass processor."
            ],
            [
              "Bass Attack",
              "10–400 (shown ≈5.7–227 ms) · default 100",
              "Bass dynamics attack (editor-scaled display)."
            ],
            [
              "Bass Release",
              "10–400 (shown ≈14–567 ms) · default 100",
              "Bass dynamics release (editor-scaled display)."
            ],
            [
              "Bass Mono",
              "0–100% · default 0%",
              "Mono-izes low frequencies below the shelf."
            ]
          ]
        },
        {
          "title": "Space (room)",
          "rows": [
            [
              "Space",
              "0–100% · default 50%",
              "Overall room/wet character amount."
            ],
            [
              "Room Size Scale",
              "50–150% · default 100%",
              "Scales the tuned room delay lengths."
            ],
            [
              "Feedback Offset",
              "−30 to +25% · default 0%",
              "Offset around the tuned feedback value."
            ],
            [
              "Damping Offset",
              "−20 to +45% · default 0%",
              "Offset around the tuned damping."
            ],
            [
              "Pre-delay",
              "0–90 ms · default 25 ms",
              "Delay before the room entrance."
            ],
            [
              "Diffusion Offset",
              "−25 to +60% · default 0%",
              "Offset around the tuned diffusion."
            ],
            [
              "Early Reflections",
              "0–30% · default 12%",
              "Level of the early-reflection taps."
            ],
            [
              "Room High Pass",
              "100 Hz – 1.6 kHz (200 Hz × 2^value) · default 200 Hz",
              "High-pass of the room return."
            ],
            [
              "Room Low Pass",
              "1.25 kHz – 10 kHz (5 kHz × 2^value) · default 5 kHz",
              "Low-pass of the room return."
            ],
            [
              "Room Low Return Scale",
              "0–200% · default 100%",
              "Scales the low-frequency return of the room."
            ],
            [
              "Stereo Offset",
              "±24 samples · default 0",
              "Offsets the right channel's taps against the left."
            ]
          ]
        },
        {
          "title": "Chorus",
          "rows": [
            [
              "Chorus Amount",
              "0–100% · default 0%",
              "Chorus wet amount."
            ],
            [
              "Chorus Rate",
              "0.05–5 Hz · default 0.6 Hz",
              "Modulation speed."
            ],
            [
              "Chorus Depth",
              "0–150 (shown 0–9.0 ms) · default 100",
              "Modulation depth (editor-scaled display)."
            ],
            [
              "Delay A Offset",
              "−5 to +10 ms · default 0",
              "Static offset of chorus delay A."
            ],
            [
              "Delay B Offset",
              "−10 to +10 ms · default 0",
              "Static offset of chorus delay B."
            ],
            [
              "Phase A",
              "0–360° · default 0°",
              "Modulation phase of side A."
            ],
            [
              "Phase B",
              "0–360° · default 90°",
              "Modulation phase of side B (90° = classic stereo widening)."
            ],
            [
              "Chorus High Pass",
              "100 Hz – 1.6 kHz · default 200 Hz",
              "High-pass of the chorus path."
            ],
            [
              "Chorus Return Scale",
              "0–150% · default 100%",
              "Chorus wet return level."
            ],
            [
              "Decoupled",
              "on/off · default off",
              "Runs the chorus decoupled from the main chain tap."
            ]
          ]
        },
        {
          "title": "Sidechain",
          "rows": [
            [
              "SC Threshold",
              "shown in dBFS · default ≈ −22 dBFS",
              "Detector threshold for the ducking sidechain."
            ],
            [
              "SC Amount",
              "shown in dB (0 to ≈26 dB max) · default 3.3 dB",
              "How much the sidechain ducks the signal."
            ],
            [
              "SC Attack",
              "10–500 ms · default 100 ms",
              "Sidechain detector attack."
            ],
            [
              "SC Release",
              "10–500 ms · default 100 ms",
              "Sidechain detector release."
            ],
            [
              "External Sidechain",
              "INT / EXT · default INT",
              "Uses the plugin's sidechain input bus (EXT) or listens to the input itself (INT)."
            ],
            [
              "SC Detector",
              "L · Avg · Max · R · default Max",
              "Which channel combination drives the detector; pick per stereo behaviour."
            ]
          ]
        },
        {
          "title": "Master / signal",
          "rows": [
            [
              "Input",
              "−24 to +6 dB · default 0 dB",
              "Input drive into the whole chain."
            ],
            [
              "Synergy",
              "0–100% · default 0%",
              "Macro knob blending one character extreme of the tuned processors."
            ],
            [
              "Dysergie",
              "0–100% · default 100%",
              "Opposing macro knob — the Synergy↔Dysergie pair morphs the effect's character."
            ],
            [
              "Output",
              "−60 to 0 dB · default 0 dB",
              "Final output trim."
            ],
            [
              "Active",
              "on/off · default on",
              "Hardware-style latch bypass for the whole effect."
            ],
            [
              "Limiter",
              "on/off · default on",
              "Final safety limiter stage."
            ]
          ]
        }
      ],
      "sourceUrl": "https://github.com/Aquaslopper/VST_workplace/tree/main/archive/XenoKoi",
      "sourceLabel": "Source: archive/XenoKoi (+ PDF manual in release v5)"
    },
    {
      "id": "maspxt",
      "name": "MaspXT",
      "tagline": "WaspXT-clone synth",
      "kind": "Synth",
      "kindBadge": "Instrument · Synth",
      "release": "v6",
      "published": "2026-12-15",
      "releaseName": "MASP XT (WaspXT clone)",
      "download": {
        "file": "MaspXT.vst3.7z",
        "url": "https://github.com/Aquaslopper/VST_workplace/releases/download/v6/MaspXT.vst3.7z",
        "sizeMB": "2.5 MB",
        "downloads": 2
      },
      "manual": null,
      "image": "https://github.com/user-attachments/assets/5233e8bf-c418-48ef-823e-0d65dcc29f2a",
      "imageLabel": "Editor screenshot — release v6",
      "imageFallback": "assets/img/art/maspxt.svg",
      "blurb": "A clone of the Wasp XT's gloriously nasty architecture: two main oscillators plus a third FM/AM source, ring modulation, a six-mode filter (LP, BP, HP, fat LP, LP+notch, double notch), two LFOs with sync/reset, independent amp and filter envelopes, a mod envelope, velocity routing and an output drive stage — the “wasps in a jar” synth, rebuilt in JUCE.",
      "highlights": [
        "OSC 1 + OSC 2 (saw/square/sine/noise, ±36 st coarse, ±100 ct fine) with mixer fader and ring-mod toggle",
        "OSC 3 (saw/square) as an FM/AM sub-source with its own amount, plus pulse width and FM depth",
        "6-mode filter: LP · BP · HP · LP FAT · LP+NT · DBL.NT with cutoff, resonance, env amount and key tracking",
        "LFO 1 routes to OSC 1+2 / Filter / PW; LFO 2 routes to OSC 1 / OSC Mix / Amp — both with delay, sync and reset",
        "Independent Amp Env and Filter Env (linkable), a dedicated Mod Env, velocity → amp/filter",
        "Output tone + drive stage, dual-voice and analog modes, white-noise option"
      ],
      "chips": [
        "3 oscillators",
        "Ring mod + FM",
        "6 filter modes",
        "2 LFOs",
        "Mod envelope"
      ],
      "sections": [
        {
          "title": "Filter",
          "rows": [
            [
              "Filter Mode",
              "LP · BP · HP · LP FAT · LP+NT · DBL.NT · default LP",
              "Filter topology flavour (LED-radio selectable)."
            ],
            [
              "Filter Cutoff",
              "0–100% normalized · default 56%",
              "Cutoff frequency (log-mapped in DSP)."
            ],
            [
              "Filter Reso",
              "0–100% · default 28%",
              "Resonance emphasis."
            ],
            [
              "Filter Env",
              "0–100% · default 58%",
              "Filter-envelope amount into cutoff."
            ],
            [
              "Filter KeyTrk",
              "0–100% · default 45%",
              "Keyboard tracking of the cutoff."
            ]
          ]
        },
        {
          "title": "Oscillators",
          "rows": [
            [
              "OSC 1 Wave / OSC 2 Wave",
              "Saw · Square · Sine · Noise · default Saw",
              "Waveforms for the two main oscillators."
            ],
            [
              "OSC 1 Coarse / OSC 2 Coarse",
              "±36 semitones · default 0",
              "Coarse pitch offsets."
            ],
            [
              "OSC 1 Fine / OSC 2 Fine",
              "±100 cents · defaults 0 / +10",
              "Fine tuning per oscillator."
            ],
            [
              "OSC Mix",
              "0–100% · default 50%",
              "Balance between OSC 1 and OSC 2 (horizontal fader)."
            ],
            [
              "Ring Mod",
              "on/off · default off",
              "Ring-modulates OSC 1 × OSC 2."
            ],
            [
              "OSC 3 Wave",
              "Saw · Square · default Saw",
              "Third oscillator waveform."
            ],
            [
              "OSC 3 Amt",
              "0–100% · default 0%",
              "OSC 3 level as FM/AM sub-source (zero = silent by default)."
            ],
            [
              "Pulse Width",
              "0–100% · default 0% (= 50% square at full left)",
              "Pulse width for square/pulse waves."
            ],
            [
              "FM Depth",
              "0–100% · default 0%",
              "FM amount from OSC 3 into the main oscillators."
            ]
          ]
        },
        {
          "title": "LFO 1",
          "rows": [
            [
              "Amount",
              "0–100% · default 0%",
              "LFO 1 depth."
            ],
            [
              "Rate",
              "0–100% normalized · default 38%",
              "LFO 1 speed (mapped to Hz in DSP)."
            ],
            [
              "Delay",
              "0–100% · default 0%",
              "Fade-in delay before LFO 1 engages."
            ],
            [
              "Wave",
              "Saw · Square · Sine · Noise · default Sine",
              "LFO 1 shape."
            ],
            [
              "Dest",
              "OSC 1+2 · FILTER · PW · default OSC 1+2",
              "LFO 1 destination."
            ],
            [
              "Sync",
              "on/off · default off",
              "Tempo-syncs LFO 1."
            ],
            [
              "Reset",
              "on/off · default on",
              "Restarts LFO 1's phase on each note-on."
            ]
          ]
        },
        {
          "title": "Amp envelope",
          "rows": [
            [
              "Attack",
              "0–100% · default 14%",
              "Amplitude attack time (mapped in DSP)."
            ],
            [
              "Decay",
              "0–100% · default 42%",
              "Amplitude decay to sustain."
            ],
            [
              "Sustain",
              "0–100% · default 72%",
              "Held level while the key is down."
            ],
            [
              "Release",
              "0–100% · default 34%",
              "Release to silence after note-off."
            ]
          ]
        },
        {
          "title": "Filter envelope",
          "rows": [
            [
              "Attack",
              "0–100% · default 12%",
              "Filter envelope attack."
            ],
            [
              "Decay",
              "0–100% · default 38%",
              "Filter envelope decay."
            ],
            [
              "Sustain",
              "0–100% · default 28%",
              "Filter envelope sustain."
            ],
            [
              "Release",
              "0–100% · default 36%",
              "Filter envelope release."
            ],
            [
              "Filter Env Link",
              "on/off · default off",
              "Links the filter envelope timing to the amp envelope."
            ]
          ]
        },
        {
          "title": "LFO 2",
          "rows": [
            [
              "Amount / Rate / Delay",
              "0–100% · defaults 0% / 38% / 0%",
              "LFO 2 depth, speed and fade-in delay."
            ],
            [
              "Wave",
              "Saw · Square · Sine · Noise · default Sine",
              "LFO 2 shape."
            ],
            [
              "Dest",
              "OSC 1 · OSC MIX · AMP · default OSC 1",
              "LFO 2 destination (vibrato, mix wobble or tremolo)."
            ],
            [
              "Sync / Reset",
              "off / on by default",
              "Tempo sync and note-on phase reset for LFO 2."
            ]
          ]
        },
        {
          "title": "Mod envelope & velocity",
          "rows": [
            [
              "Mod Attack",
              "0–100% · default 8%",
              "Dedicated modulation-envelope attack."
            ],
            [
              "Mod Decay",
              "0–100% · default 38%",
              "Modulation-envelope decay."
            ],
            [
              "Mod Amount",
              "−100% to +100% · default 0%",
              "Bipolar depth of the mod envelope."
            ],
            [
              "Mod Dest",
              "PW · LFO 1 AMT · OSC 1 LEVEL · OSC 2 PITCH · default PW",
              "Where the mod envelope strikes."
            ],
            [
              "Vel Amp",
              "0–100% · default 65%",
              "Velocity sensitivity of the amplifier."
            ],
            [
              "Vel Filter",
              "0–100% · default 40%",
              "Velocity sensitivity of the filter."
            ]
          ]
        },
        {
          "title": "Output & options",
          "rows": [
            [
              "Output Tone",
              "0–100% · default 50%",
              "Final brightness tilt."
            ],
            [
              "Output Drive",
              "on/off · default off",
              "Engages the output saturation stage."
            ],
            [
              "Drive Amount",
              "0–100% · default 35%",
              "Output drive intensity."
            ],
            [
              "Output Volume",
              "0–100% · default 72%",
              "Master level."
            ],
            [
              "Dual Voice",
              "on/off · default off",
              "Dual-voice (stacked) mode."
            ],
            [
              "Analog Mode",
              "on/off · default on",
              "Adds analog-style drift/imperfection."
            ],
            [
              "White Noise",
              "on/off · default off",
              "Adds the white-noise source."
            ]
          ]
        }
      ],
      "sourceUrl": "https://github.com/Aquaslopper/VST_workplace/tree/main/archive/MaspXT",
      "sourceLabel": "Source: archive/MaspXT"
    },
    {
      "id": "stringensemble",
      "name": "StringEnsemble",
      "tagline": "Original string machine — strings, organ & brass",
      "kind": "Synth",
      "kindBadge": "Instrument · Synth",
      "release": "v4",
      "published": "2026-12-13",
      "releaseName": "String Ensemple & Step Gate",
      "download": {
        "file": "StringEnsemble.vst3.7z",
        "url": "https://github.com/Aquaslopper/VST_workplace/releases/download/v4/StringEnsemble.vst3.7z",
        "sizeMB": "2.2 MB",
        "downloads": 2
      },
      "manual": null,
      "image": "assets/img/shots/stringensemble.png",
      "imageLabel": "Editor screenshot",
      "imageFallback": "assets/img/art/stringensembles.svg",
      "blurb": "An original string machine in the classic ensemble tradition: a strings section with 16′/8′/4′ stops and slow swell, a pipe-organ section with its own stops and delayed vibrato, and a brass section with a full ADSR and resonant filter — all run through three modulated stereo ensemble taps with adjustable width, mix and polyphony from 1 to 32 voices. The first plugin to use the shared editor's opt-in vertical faders.",
      "highlights": [
        "Three instrument sections — Strings, Organ, Brass — each with 16′/8′/4′ (organ also 2′) register stops mixed like drawbars",
        "Strings swell (attack/release), organ vibrato (rate/depth/delay), brass ADSR + resonant low-pass with envelope drive",
        "Three modulated stereo ensemble taps (rate/depth) with Mix, Width and Volume",
        "Adjustable polyphony: 1–32 voices, default 8; global tune ±50 cents and a Drift control for chorus-like movement",
        "Vintage vertical faders in the shared hardware editor (same host automation/context menus as the rotary controls)",
        "Nyquist-safe octave rolloff, smoothed saturation + dithered output with a hard ceiling"
      ],
      "chips": [
        "String machine",
        "3 sections",
        "Ensemble taps ×3",
        "1–32 voices",
        "Vertical faders"
      ],
      "sections": [
        {
          "title": "Strings",
          "rows": [
            [
              "16′",
              "0–100% · default 44%",
              "Strings sub-octave stop level."
            ],
            [
              "8′",
              "0–100% · default 85%",
              "Strings unison stop level — the core of the sound."
            ],
            [
              "4′",
              "0–100% · default 23%",
              "Strings octave-up stop level."
            ],
            [
              "Attack (swell)",
              "0.005–5 s · default 0.46 s",
              "Slow strings swell-in time."
            ],
            [
              "Release (swell)",
              "0.02–10 s · default 2.8 s",
              "Long strings release tail."
            ],
            [
              "Tone",
              "0–100% · default 49%",
              "Brightness rolloff of the strings section (exponential filter mapping)."
            ]
          ]
        },
        {
          "title": "Organ / global",
          "rows": [
            [
              "16′",
              "0–100% · default 0%",
              "Organ sub-octave stop."
            ],
            [
              "8′",
              "0–100% · default 12%",
              "Organ unison stop."
            ],
            [
              "4′",
              "0–100% · default 0%",
              "Organ octave stop."
            ],
            [
              "2′",
              "0–100% · default 0%",
              "Organ two-octaves-up stop."
            ],
            [
              "Vib Hz",
              "0.1–9 Hz · default 5.1 Hz",
              "Organ vibrato rate."
            ],
            [
              "Vib Amt",
              "0–50 cents · default 5 cents",
              "Organ vibrato depth."
            ],
            [
              "Vib Delay",
              "0–4 s · default 0.55 s",
              "Delay before organ vibrato fades in."
            ],
            [
              "Tune",
              "±50 cents · default 0",
              "Global fine tune."
            ],
            [
              "Drift",
              "0–100% · default 24%",
              "Slow detune drift between voices/sections for ensemble movement."
            ],
            [
              "Voices",
              "1–32 · default 8",
              "Polyphony limit (voice count)."
            ]
          ]
        },
        {
          "title": "Brass",
          "rows": [
            [
              "16′",
              "0–100% · default 0%",
              "Brass sub-octave stop."
            ],
            [
              "8′",
              "0–100% · default 9%",
              "Brass unison stop."
            ],
            [
              "4′",
              "0–100% · default 0%",
              "Brass octave stop."
            ],
            [
              "Attack",
              "0.005–5 s · default 0.65 s",
              "Brass swell-in time."
            ],
            [
              "Decay",
              "0.01–5 s · default 1.2 s",
              "Brass decay to sustain."
            ],
            [
              "Sustain",
              "0–100% · default 62%",
              "Brass held level."
            ],
            [
              "Release",
              "0.02–10 s · default 1.9 s",
              "Brass release time."
            ],
            [
              "Cutoff",
              "60 Hz – 14 kHz · default 920 Hz",
              "Brass low-pass cutoff."
            ],
            [
              "Res",
              "0–100% · default 22%",
              "Brass filter resonance."
            ],
            [
              "Env",
              "0–100% · default 38%",
              "Brass envelope amount into its filter."
            ]
          ]
        },
        {
          "title": "Ensemble",
          "rows": [
            [
              "Rate",
              "0.08–1.2 Hz · default 0.34 Hz",
              "Ensemble modulation (chorus) rate — three taps run at related rates/phases."
            ],
            [
              "Depth",
              "0–100% · default 63%",
              "Ensemble modulation depth."
            ],
            [
              "Mix",
              "0–100% · default 57%",
              "Dry vs. ensemble-processed balance."
            ],
            [
              "Width",
              "0–100% · default 85%",
              "Stereo width of the ensemble output."
            ],
            [
              "Volume",
              "0–100% · default 58%",
              "Output level."
            ]
          ]
        }
      ],
      "sourceUrl": "https://github.com/Aquaslopper/VST_workplace/pull/43",
      "sourceLabel": "Source: PR #43 “Add StringEnsemble VST3 synth…” (v4)"
    },
    {
      "id": "stepgate",
      "name": "StepGate",
      "tagline": "16-step rhythmic gate with per-step tone",
      "kind": "Effect",
      "kindBadge": "Fx · Gate",
      "release": "v4",
      "published": "2026-12-13",
      "releaseName": "String Ensemple & Step Gate",
      "download": {
        "file": "StepGate.vst3.7z",
        "url": "https://github.com/Aquaslopper/VST_workplace/releases/download/v4/StepGate.vst3.7z",
        "sizeMB": "2.2 MB",
        "downloads": 2
      },
      "manual": null,
      "image": "assets/img/shots/stepgate.png",
      "imageLabel": "Editor screenshot",
      "imageFallback": "assets/img/art/stepgate.svg",
      "blurb": "A tempo-synced 16-step rhythmic gate: each step is a latch switch plus its own vertical low-pass fader, so the pattern gates rhythm and tone at once. Zero-crossing switching keeps steps click-free, attack/release/intensity shape the gate, Normal/Invert flips the pattern, and a post-gate feedback delay (18 tempo divisions) throws echoes behind the chopped signal.",
      "highlights": [
        "16 steps, each with on/off latch and an independent low-pass fader (30 Hz–20 kHz, “Open” at maximum)",
        "Tempo divisions 1/2 → 1/64 for the gate rate; zero-crossing latching (max 25 ms wait) so switching never clicks",
        "Attack (0.1–500 ms), Release (0.1–1000 ms) and Intensity (gate depth) shaping",
        "Normal/Invert mode flips the whole pattern",
        "Post-gate delay: amount, 18 tact divisions (1/2D…1/64T), feedback capped at 0.65 for stability",
        "Running step is shown in the editor"
      ],
      "chips": [
        "16 steps",
        "Per-step LP faders",
        "Tempo-synced",
        "Post-gate delay",
        "Zero-cross switching"
      ],
      "sections": [
        {
          "title": "Sequence — steps 1–16",
          "rows": [
            [
              "Step 01–16 (gate)",
              "off · default all off",
              "Latching on/off per step. Only latched steps pass through (or block, in Invert mode)."
            ],
            [
              "LP 01–16 (per-step low-pass)",
              "30 Hz – 20 kHz (“Open”) · default Open 20 kHz",
              "Independent vertical fader per step — the tone of each step changes with the pattern. Switches are zero-cross latched to stay click-free."
            ]
          ]
        },
        {
          "title": "Controls",
          "rows": [
            [
              "Rate",
              "1/2 · 1/4 · 1/8 · 1/16 · 1/32 · 1/64 · default 1/16",
              "Gate sequencer division (steps advance at this tempo rate)."
            ],
            [
              "Mode",
              "Normal · Invert · default Normal",
              "Invert flips which steps pass audio."
            ],
            [
              "Attack",
              "0.1–500 ms · default 12 ms",
              "Gate opening speed (99.9% reached in the displayed time)."
            ],
            [
              "Release",
              "0.1–1000 ms · default 85 ms",
              "Gate closing speed."
            ],
            [
              "Intensity",
              "0–100% · default 75%",
              "Gate depth — how fully “off” steps close."
            ],
            [
              "Delay",
              "0–100% · default 0%",
              "Post-gate delay wet amount."
            ],
            [
              "Delay Tact",
              "18 divisions: 1/2D 1/2 1/2T · 1/4D 1/4 1/4T · 1/8D 1/8 1/8T · 1/16D 1/16 1/16T · 1/32D 1/32 1/32T · 1/64D 1/64 1/64T · default 1/8",
              "Delay rhythmic division (dotted/triplet aware, BPM from host, 120 BPM fallback). Feedback is hard-capped at 0.65."
            ],
            [
              "Max delay",
              "10 s buffer",
              "Internal delay-line ceiling regardless of tact."
            ]
          ]
        }
      ],
      "sourceUrl": "https://github.com/Aquaslopper/VST_workplace/tree/main/archive/StepGate",
      "sourceLabel": "Source: archive/StepGate"
    },
    {
      "id": "newyorksynth",
      "name": "New York Synth",
      "tagline": "Destruction synth — circuit-modeled distortion per oscillator",
      "kind": "Synth",
      "kindBadge": "Instrument · Synth",
      "release": "v3",
      "published": "2026-12-12",
      "releaseName": "NEW YORK SYNTH - Destruction synth",
      "download": {
        "file": "New.York.Synth.vst3.7z",
        "url": "https://github.com/Aquaslopper/VST_workplace/releases/download/v3/New.York.Synth.vst3.7z",
        "sizeMB": "2.5 MB",
        "downloads": 3
      },
      "manual": {
        "file": "NewYorkSynth-Manual.pdf",
        "url": "https://github.com/Aquaslopper/VST_workplace/releases/download/v3/NewYorkSynth-Manual.pdf",
        "sizeMB": "4.1 MB",
        "downloads": 6
      },
      "image": "https://github.com/user-attachments/assets/2d586f63-651a-409e-b305-359f56bb2e8b",
      "imageLabel": "Editor screenshot — release v3",
      "imageFallback": "assets/img/art/newyorksynth.svg",
      "blurb": "A three-oscillator destruction synth built around an Ohmicide-style distortion strip per oscillator: each osc runs its own circuit model — Tube, Tape, Mech, Amp, Fold, FM or Bit — with drive, saturation and bias, because in this synth distortion is the oscillator's personality, not an insert effect. A resonant filter with its own dual drive stages, NY-parallel bus compression flavour and a Haas spread finish the chain. Ships with a PDF manual.",
      "highlights": [
        "3 oscillators (Sine/Tri/Saw/Pulse/Super — a 3-saw detuned stack) each with its own distortion circuit",
        "7 circuit models per oscillator: Tube · Tape · Mech · Amp · Fold · FM · Bit, with Drive, Saturation and Bias (Drive = circuit intensity, Saturation = wet amount — neither is a plain gain)",
        "Filter with Cutoff/Reso/Env, Flt Drive + Clp Drive blend, modes LP24/LP12/BP12/HP12 and key tracking",
        "One shared ADSR + LFO (rate/warp) routable to pitch and cutoff with independent depths",
        "NY-parallel bus: Flavor circuit, Bus Drive, parallel mix, Gain Red — the only limiter in the chain, at the very end",
        "True stereo Haas spread (12–40 ms, M/S-anchored and DC-safe), glide; PolyBLEP/PolyBLAMP bandlimited oscillators"
      ],
      "chips": [
        "3 oscillators",
        "7 distortion circuits",
        "Super saw",
        "NY parallel bus",
        "PDF manual"
      ],
      "sections": [
        {
          "title": "Oscillators 1–3 (identical strip ×3)",
          "note": "Factory defaults (audible distortion out of the box): OSC1 Saw pitch 0¢ fine 0¢ level 85% Tube drive 25% · OSC2 Super +9¢ level 60% Tape drive 30% · OSC3 Saw −12 st −6¢ level 55% Amp drive 20%.",
          "rows": [
            [
              "Wave",
              "Sine · Tri · Saw · Pulse · Super",
              "Oscillator waveform. Super = centre saw + two detuned stereo partners (±1.1%) panned apart."
            ],
            [
              "Pitch",
              "±24 semitones · default per osc",
              "Coarse pitch offset (OSC3 defaults to −12 st)."
            ],
            [
              "Fine",
              "±100 cents · default per osc",
              "Fine tuning."
            ],
            [
              "Level",
              "0–100% · defaults 85 / 60 / 55%",
              "Oscillator level into the filter bus."
            ],
            [
              "Type (circuit)",
              "Tube · Tape · Mech · Amp · Fold · FM · Bit",
              "Per-oscillator distortion circuit model — tube stage with Miller rolloff, tape head-bump, mechanical, amp+cab, wavefolder, FM and bit models, each with its own coupling caps and supply-sag behaviour."
            ],
            [
              "Drive",
              "0–100% · defaults 25 / 30 / 20%",
              "Circuit intensity. Both Drive and Saturation at zero = clean bypass; while active the model always shapes."
            ],
            [
              "Saturation",
              "0–100% · default 0%",
              "Wet amount of the shaped signal (also pushes circuit intensity by half its value)."
            ],
            [
              "Bias",
              "−100% to +100% · default 0%",
              "Asymmetric bias of the distortion stage — shifts the waveshape for even-harmonic grit."
            ]
          ]
        },
        {
          "title": "Filter",
          "rows": [
            [
              "Cutoff",
              "20 Hz – 20 kHz · default 1.8 kHz",
              "Filter cutoff frequency."
            ],
            [
              "Reso",
              "0–95% · default 35%",
              "Resonance."
            ],
            [
              "Env Amt",
              "−100% to +100% · default +35%",
              "Shared-envelope amount into cutoff (bipolar)."
            ],
            [
              "Flt Drive",
              "0–100% · default 0%",
              "Drive into the filter (pre-filter saturation)."
            ],
            [
              "Clp Drive",
              "0–100% · default 0%",
              "Clip-blend drive mixed against the filter drive path."
            ],
            [
              "Mode",
              "LP24 · LP12 · BP12 · HP12 · default LP24",
              "Filter mode and slope."
            ],
            [
              "KeyTrk",
              "0–100% · default 35%",
              "Keyboard tracking of cutoff."
            ]
          ]
        },
        {
          "title": "Envelope & LFO",
          "rows": [
            [
              "Attack",
              "1 ms – 4 s · default 8 ms",
              "Shared envelope attack."
            ],
            [
              "Decay",
              "5 ms – 5 s · default 320 ms",
              "Shared envelope decay."
            ],
            [
              "Sustain",
              "0–100% · default 72%",
              "Shared envelope sustain."
            ],
            [
              "Release",
              "5 ms – 6 s · default 260 ms",
              "Shared envelope release."
            ],
            [
              "LFO Rate",
              "0–25 Hz · default 2.4 Hz",
              "LFO speed."
            ],
            [
              "LFO Warp",
              "0–100% · default 15%",
              "Morphs the LFO shape between sine and a sharpened wave."
            ],
            [
              "To Pitch",
              "−100% to +100% · default 0%",
              "LFO-to-pitch routing amount."
            ],
            [
              "To Cut",
              "−100% to +100% · default 0%",
              "LFO-to-cutoff routing amount."
            ],
            [
              "Pitch Depth",
              "±24 semitones · default 6 st",
              "Master depth scaling for the pitch LFO path."
            ],
            [
              "Cut Depth",
              "±10 octaves · default 3.5 oct",
              "Master depth scaling for the cutoff LFO path."
            ]
          ]
        },
        {
          "title": "NY bus & output",
          "rows": [
            [
              "Flavor",
              "Tube · Tape · Mech · Amp · Fold · FM · Bit · default Tube",
              "Circuit model for the parallel (“New York”) bus compressor-flavour stage."
            ],
            [
              "Bus Drive",
              "0–100% · default 45%",
              "Intensity of the parallel bus circuit."
            ],
            [
              "NY Parallel",
              "0–100% · default 35%",
              "Parallel dry/wet mix of the crushed bus against the clean signal."
            ],
            [
              "Gain Red",
              "0–24 dB · default 1 dB",
              "Makeup/gain reduction at the end of the chain — the plugin's only limiter-style stage."
            ],
            [
              "Vol",
              "−24 to +12 dB · default 0 dB",
              "Output volume."
            ],
            [
              "Spread",
              "0–100% · default 40%",
              "Stereo Haas spread (12–40 ms, M/S-anchored so mono stays compatible)."
            ],
            [
              "Glide",
              "0–500 ms · default 0 ms",
              "Portamento time."
            ]
          ]
        }
      ],
      "sourceUrl": "https://github.com/Aquaslopper/VST_workplace/tree/main/archive/NewYorkSynth",
      "sourceLabel": "Source: archive/NewYorkSynth (+ PDF manual in release v3)"
    },
    {
      "id": "deepverb",
      "name": "DeepVerb",
      "tagline": "Gold-plate algorithmic reverb (FDN)",
      "kind": "Effect",
      "kindBadge": "Fx · Reverb",
      "release": "v1",
      "published": "2026-12-10",
      "releaseName": "4Delay & DeepVerb",
      "download": {
        "file": "DeepVerb.vst3.7z",
        "url": "https://github.com/Aquaslopper/VST_workplace/releases/download/v1/DeepVerb.vst3.7z",
        "sizeMB": "2.5 MB",
        "downloads": 1
      },
      "manual": null,
      "image": "assets/img/shots/deepverb.png",
      "imageLabel": "Editor screenshot",
      "imageFallback": "assets/img/art/deepverb.svg",
      "blurb": "An algorithmic gold-plate reverb built as an 8-line feedback delay network with mutually prime line lengths (29.7–72.4 ms at 44.1 kHz), nested prime-spaced input and tank diffusers, EMT 240-style staggered dispersion all-passes, stereo prime-spaced early reflections with slow plate modulation, and a sidechain-ducked wet path — deep, dense and controllable from pre-delay to low-mono.",
      "highlights": [
        "8-channel FDN tank with mutually prime delay lengths (1310–3191 samples @ 44.1 kHz), input + tank Schroeder diffuser stacks (prime lengths 149–613)",
        "Stereo early reflections: 8 prime-spaced taps per side with staggered L/R pickups and alternating gains",
        "EMT 240-style dispersion all-passes (320/690 Hz L, 245/530 Hz R) and four slow staggered plate LFOs (0.29–0.67 Hz)",
        "Sidechain ducking of the wet path (level, attack/release, ducking depth) plus a Low Mono control that keeps the tail's lows centred",
        "In-loop saturator that stays exactly linear up to ≈+18 dBFS then bends toward a +24 dBFS ceiling — plate warmth without pumping, and the mandatory ±2.0 output guard",
        "10 s tail, full float + double precision"
      ],
      "chips": [
        "8-line FDN plate",
        "Early reflections",
        "Sidechain ducking",
        "Low mono",
        "10 s tail"
      ],
      "sections": [
        {
          "title": "Space",
          "rows": [
            [
              "Pre-Delay",
              "0–500 ms · default 18 ms",
              "Time before the reverb entrance — separates source from tail."
            ],
            [
              "Room Size",
              "1–999 · default 220",
              "Scales the FDN line lengths/diffusers (room dimensions)."
            ],
            [
              "Decay",
              "1–999 · default 280",
              "Tank decay time scale."
            ],
            [
              "Diffusion",
              "0–100% · default 78%",
              "Input diffuser density — smooths the attack into the plate."
            ]
          ]
        },
        {
          "title": "Tone & reflections",
          "rows": [
            [
              "Early Refl",
              "0–100% · default 35%",
              "Level of the stereo early-reflection taps."
            ],
            [
              "Low Cut",
              "20 Hz – 2 kHz · default 20 Hz",
              "High-pass trimming the wet input/tail lows."
            ],
            [
              "High Cut",
              "1 kHz – 20 kHz · default 16 kHz",
              "Low-pass darkening the tail."
            ],
            [
              "Width",
              "0–200% · default 100%",
              "Stereo width of the wet return."
            ]
          ]
        },
        {
          "title": "DeepVerb — low mono & sidechain",
          "rows": [
            [
              "Low Mono",
              "20–200 Hz · default 120 Hz",
              "Frequencies below this in the tail are summed to mono — keeps the plate from muddying the stereo low end."
            ],
            [
              "Sidechain",
              "0–100% · default 40%",
              "Amount of sidechain ducking applied to the wet path (self-keyed from the input)."
            ],
            [
              "Attack",
              "0.5–100 ms · default 8 ms",
              "Sidechain detector attack."
            ],
            [
              "Release",
              "20–1000 ms · default 140 ms",
              "Sidechain detector release — how fast the tail blooms back."
            ],
            [
              "Ducking",
              "0–100% · default 60%",
              "Depth of the wet-path gain reduction when the detector fires."
            ]
          ]
        },
        {
          "title": "Output",
          "rows": [
            [
              "Dry",
              "0–100% · default 100%",
              "Dry signal level."
            ],
            [
              "Wet",
              "0–100% · default 45%",
              "Reverb return level."
            ],
            [
              "Vol",
              "−24 to +12 dB · default 0 dB",
              "Output trim (before the ±2.0 safety clamp)."
            ]
          ]
        }
      ],
      "sourceUrl": "https://github.com/Aquaslopper/VST_workplace/tree/main/archive/DeepVerb",
      "sourceLabel": "Source: archive/DeepVerb"
    },
    {
      "id": "4delayer",
      "name": "4delayer",
      "tagline": "Four independent tempo-synced delay taps",
      "kind": "Effect",
      "kindBadge": "Fx · Delay",
      "release": "v1",
      "published": "2026-12-10",
      "releaseName": "4Delay & DeepVerb",
      "download": {
        "file": "4delayer.vst3.7z",
        "url": "https://github.com/Aquaslopper/VST_workplace/releases/download/v1/4delayer.vst3.7z",
        "sizeMB": "2.2 MB",
        "downloads": 2
      },
      "manual": null,
      "image": "assets/img/shots/4delayer.png",
      "imageLabel": "Editor screenshot",
      "imageFallback": "assets/img/art/4delayer.svg",
      "blurb": "Four fully independent delay taps in one plugin — each tap has its own volume, tempo division, low-pass, high-pass and feedback, all smoothed and click-free, with a 10-second buffer ceiling. Build multi-tap polyrhythmic echoes without printing four delay plugins on the track.",
      "highlights": [
        "4 independent taps: Volume, Tact (tempo division), Lowpass, Highpass and Feedback per tap",
        "12 tact divisions per tap from 1/16 to 1/1 (incl. dotted & triplet), host-BPM synced with a 120 BPM fallback (24–999 BPM clamp)",
        "25 ms-smoothed delay-time and level/feedback changes — no zipper noise or clicks when riding controls or tempo",
        "10 s maximum delay per tap; per-tap LP/HP tone shaping inside the feedback path",
        "Mono/stereo operation, full float + double precision, mandatory ±2.0 safety guard"
      ],
      "chips": [
        "4 taps",
        "12 tempo divisions",
        "Per-tap LP/HP/FB",
        "10 s max delay"
      ],
      "sections": [
        {
          "title": "Delay taps 1–4 (identical controls per tap)",
          "note": "Every tap is fully independent. From the factory the tap volumes sit at 0% — raise a tap's Volume to hear it.",
          "rows": [
            [
              "Delay N Vol",
              "0–100% · default 0%",
              "Tap output level (25 ms smoothed). One volume per tap, taps 1–4."
            ],
            [
              "Delay N Tact",
              "1/16 · 1/16D · 1/8T · 1/8 · 1/8D · 1/4T · 1/4 · 1/4D · 1/2T · 1/2 · 1/2D · 1/1 · default 1/4 (index 6)",
              "Rhythmic division of the tap, locked to host tempo (120 BPM fallback when no tempo is available)."
            ],
            [
              "Delay N Lowpass",
              "20 Hz – 20 kHz · default 20 kHz (open)",
              "Per-tap low-pass in the feedback path — darkening echoes per tap."
            ],
            [
              "Delay N Highpass",
              "20 Hz – 20 kHz · default 20 Hz (open)",
              "Per-tap high-pass — thins echoes without touching the dry signal."
            ],
            [
              "Delay N Feedback",
              "0–95% · default 0%",
              "Per-tap feedback amount."
            ],
            [
              "Delay ceiling",
              "10 s per tap",
              "Internal buffer sized for the longest division at slow tempi."
            ]
          ]
        }
      ],
      "sourceUrl": "https://github.com/Aquaslopper/VST_workplace/tree/main/archive/4delayer",
      "sourceLabel": "Source: archive/4delayer"
    }
  ]
};
