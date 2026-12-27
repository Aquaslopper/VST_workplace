# Orbit

Orbit is a stereo motion effect for adding a gentle sway, rhythmic autopanning,
or a shared tremolo to a track. Put it on an instrument, pad, or effect bus and
turn up **Depth** to hear the movement. **Rate** sets its speed; **Spread**
blends between linked tremolo (0%) and opposite stereo motion (100%).

Orbit is an insert effect with no latency or tail. It supports matching mono and
stereo layouts; in mono it acts as a tremolo. This is source code, not a
prebuilt VST3. On Windows, configure the repository with CMake and build the
`Orbit_VST3` target, then install the resulting VST3 bundle in your host's
VST3 folder and rescan plugins.

## Design

A sine LFO drives attenuation only: the left gain is `1 - depth * (1 + LFO)/2`.
The right modulation interpolates between the left LFO and its inverse using
Spread. At 100% Spread the two channels move in opposition; at 0% they move
together. This is a stereo balance effect, not a crossfeed panner: it does not
move signal between channels. The mono channel follows the left gain. At 0%
Depth the effect is exactly unity for normal finite input. A final safety clamp
limits output to ±2 and non-finite samples become silence. There is no
feedback, gain above unity, or dynamic memory allocation in the audio callback.
The LFO and smoothers reset on prepare; their phase is not saved with presets.

### Parameter record

All three parameters are `AudioParameterFloat`, version 1, with linear ramps
of 20 ms for Depth and Spread. Rate uses JUCE's 50 ms oscillator frequency
smoother. Ranges are design choices, selected for musical motion without
audio-rate modulation; no existing session compatibility is affected by this
new plugin.

| ID | Name / unit | Range, step | Default | Mapping and DSP meaning |
|---|---|---|---|---|
| `rate` | Rate / Hz | 0.05–5, 0.01 | 0.5 | Power skew centred at 0.5 Hz, for finer slow-rate control; LFO cycles per second. |
| `depth` | Depth / % | 0–100, 0.1 | 50 | Linear; divides by 100 for attenuation depth. Zero is exactly dry. |
| `spread` | Spread / % | 0–100, 0.1 | 100 | Linear; divides by 100 to interpolate right modulation from in-phase tremolo to opposing stereo motion. |

The rate skew maps normalized 0 / .25 / .5 / .75 / 1 to approximately
0.05 / 0.091 / 0.5 / 1.880 / 5 Hz before interval snapping.
All defaults and bounds above are design decisions. XML state root `orbit`
and parameter IDs are part of the saved-state contract.

## Validation plan

Headless tests exercise both precisions, neutral depth, stereo and mono
modulation, rate and spread extremes, sample-rate/block-size variation,
state round-trip and non-finite/output bounds. The sanitizer harness does not
exercise the GUI or the VST3 host wrapper; those need a full build and host
validation separately.
