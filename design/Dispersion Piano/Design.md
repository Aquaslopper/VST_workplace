## Concept Overview
A novel VST instrument that occupies the space between an acoustic struck instrument (like a piano) and an organic, modulating low-end drone synth.
It achieves this not through sample playback or traditional subtractive synthesis, but through 
**Extended Karplus-Strong / Digital Waveguide Synthesis with Non-Linear Stiffness Dispersion and Chaos-Modulated Exciters**. 

The instrument must have:
1. **The Attack:** An acoustic, tactile strike with physical impact and transient scrape.
2. **The Lows:** Dense, grumbling, inharmonic sub-registers that breathe and slowly destabilize without sounding like standard synth oscillators.
3. **The Body:** Continuous micro-modulation embedded directly into the physical model's boundary conditions, making the sound feel weathered and reactive.

## Architecture Requirements
1. **Exciter Module (The 'Hammer'):**
   - A dual-layer impulse: A bandlimited short noise burst shaped by an exponential decay, mixed with a variable-phase single-cycle non-linear polynomial pulse.
   - Controllable 'Hardness' (cutoff of the exciter filter) and 'Mass' (duration and weight of the pulse).

2. **Resonator Line (The 'Stiff Wire'):**
   - Fractional delay line using Hermite or Lagrange interpolation for precise micro-tuning.
   - An all-pass dispersion filter cascade inside the feedback loop to simulate string stiffness (inharmonicity factor $B$). In low registers, this should stretch the partials to create deep, metallic growls instead of standard harmonic bass notes.
   - Frequency-dependent loss filter (one-pole low-pass with damping coefficient proportional to frequency).

3. **Non-Linear Feedback Saturation:**
   - A subtle tanh or cubic soft-clipper inside the loop, placed after the all-pass dispersion stage.
   - When driven hard by velocity, energy cascades into sub-harmonics and intermodulation distortion, producing a heavy, grumbling rumble that naturally cleans up as it decays.

4. **Micro-Modulation (The 'Wear'):**
   - Subtle chaotic drift (Lorenz attractor or filtered pink noise) modulating the fractional delay length and loop damping coefficient on each voice.
   - The modulation must not feel like an LFO strapped on top; it should alter the physical dimensions of the virtual vibrating structure in real time.



## Parameter for the **Dispersion Piano**:

### 1. Exciter ("The Hammer")
Controls the acoustic strike, transient scrape, and weight of the initial impact.
- **Hardness** (`0–100%`): Cutoff of the exciter filter. Low = felt/muted thud; high = woody/metallic tack.
- **Mass** (`0–100%`): Duration and low-end weight of the single-cycle polynomial pulse. Higher mass gives a heavier, slower-moving strike.
- **Noise / Scrape** (`0–100%`): Balance between the bandlimited noise burst (felt scrape / transient grit) and the tonal polynomial pulse.
- **Pulse Phase** (`0–100%`): Starting phase/asymmetry of the non-linear polynomial pulse. Shifts the initial harmonic spike and subtle click character.
- **Strike Position** (`0.0–1.0`, exp curve): Virtual point along the wire where the hammer hits (comb-filters the exciter or shifts its bandpass center). Near the bridge = nasal/glassy; near the center = hollow/fundamental-heavy.

---

### 2. Resonator ("The Stiff Wire")
Shapes pitch stability, metallic inharmonicity, and decay behavior.
- **Stiffness / Dispersion (B)** (`0.0–1.0`, exp curve): Scales the all-pass dispersion filter cascade inside the feedback loop. Low = piano-like slight stretching; high = bell-like, metallic, grumbling low-end partials.
- **Dispersion Order / Stages** (`1–8` stepped): How many all-pass stages are active in the cascade. More stages = stronger, more complex phase dispersion in the bass.
- **Decay** (`0.1–60 s`): Base loop gain / sustain time. At very high values, transitions from struck instrument into an organic drone.
- **Damping** (`0–100%`): Controls the one-pole low-pass loss filter coefficient. Low = bright, ringing wire; high = warm, muted, woody decay.
- **Keytrack Damping** (`-100%` to `+100%`): How strongly higher notes damp faster than low notes (essential for realistic piano-to-bass balance).

---

### 3. Non-Linear Feedback Saturation
Creates the velocity-driven growl that cleans up as the note decays.
- **Drive** (`0–100%`): Input gain into the `tanh`/cubic soft-clipper inside the feedback loop.
- **Asymmetry / Bias** (`-100%` to `+100%`): Shifts the clipper off-center to introduce even-order harmonics and a thicker, more organic rumble.
- **Curve / Mode** (`Soft` / `Cubic` / `Hard-ish` or continuous blend): Lets you move between smooth warm compression (`tanh`) and sharper intermodulation grit.
- **Velocity → Drive** (`0–100%`): Scales how hard playing velocity pushes the loop into sub-harmonic cascade and rumble.

---

### 4. Micro-Modulation ("The Wear")
Embeds chaotic physical drift directly into the vibrating structure.
- **Wear / Drift** (`0–100%`): Master amount for the chaotic modulation (Lorenz attractor or filtered pink noise).
- **Pitch Drift** (`0–100%`): How much the chaos source modulates the fractional delay length (subtle warble / detuned weathered wire).
- **Damp Drift** (`0–100%`): How much the chaos source modulates the loop damping coefficient (breathing, unstable tone).
- **Chaos Rate / Age** (`0.01–5 Hz` or slow-to-jittery): Speed/inertia of the Lorenz attractor or cutoff of the pink noise filter.
- **Chaos Spread** (`0–100%`): Per-voice seed/phase offset so chords drift independently instead of moving together like a single LFO.

---

### 5. Global & Performance
- **Velocity → Hardness** (`0–100%`): Classic acoustic tie between how hard you play and hammer brightness.
- **Unison / Detune** (`0–50 cents`): Optional double/triple-string piano course emulation for richer beating.
- **Transpose / Sub Register** (`-12` to `+12` semitones): Easy access to the grumbling sub-registers.
- **Gain** (`-60 dB` to `+12 dB`) centered on 0 dB
---


