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
