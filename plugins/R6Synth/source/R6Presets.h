#pragma once

#include <utility>
#include <vector>

// Factory (stock) presets, selected from the editor's BROWSER menu under
// "Factory Presets" and stepped through with the preset prev/next buttons.
// They are editor presets, not host programs: getNumPrograms() stays 1.
//
// Values are sparse deltas from the factory defaults, keyed by APVTS
// parameter ID in actual (not normalised) units. Loading a stock preset
// first resets every parameter to its default (exactly like INIT), then
// applies these values, so unlisted oscillators, envelopes and mod rows
// never leak through from the previous patch. The empty first entry is
// therefore the plain init patch. Mod rows used here are always activated
// by raising "modrows" to cover them (see R6SynthEditor::loadStockPreset).
//
// Choice-valued parameters use their index in the layout lists defined in
// PluginProcessor.cpp / R6Parameters.h (waveform: Sine, Saw, Pulse, Square,
// Triangle, Noise; modulation sources/destinations: see
// r6::modulationSources()/modulationDestinations()).
namespace r6
{
struct PresetEntry
{
    const char* name;
    std::vector<std::pair<const char*, float>> values;
};

inline const std::vector<PresetEntry>& stockPresets()
{
    static const std::vector<PresetEntry> presets =
    {
        // 0: Init
        {
            "01 - Init Ridge 6",
            {}
        },

        // 1: 80s Analog E-Piano
        {
            "02 - 80s Analog E-Piano",
            {
                { "voicemode", 0 }, { "polyphony", 8 }, { "unison", 1 },
                // OSC 1: Warm Body
                { "osc1_waveform", 0 }, { "osc1_level", 95.0f }, { "osc1_pan", -18.0f },
                { "osc1_cutoff", 1400.0f }, { "osc1_resonance", 12.0f }, { "osc1_mute", 0 },
                // OSC 2: Detuned Triangle
                { "osc2_waveform", 4 }, { "osc2_level", 75.0f }, { "osc2_pan", 18.0f },
                { "osc2_fine", 6.0f }, { "osc2_cutoff", 950.0f }, { "osc2_resonance", 15.0f }, { "osc2_mute", 0 },
                // OSC 3: Sub Warmth
                { "osc3_waveform", 0 }, { "osc3_octave", -1 }, { "osc3_level", 50.0f },
                { "osc3_cutoff", 600.0f }, { "osc3_mute", 0 },
                // OSC 4: Bell Tine
                { "osc4_waveform", 0 }, { "osc4_octave", 2 }, { "osc4_semitone", 7 },
                { "osc4_level", 0.0f }, { "osc4_pan", 25.0f }, { "osc4_filterbypass", 1 }, { "osc4_mute", 0 },
                // Envelopes
                { "attack", 6.0f }, { "decay", 2800.0f }, { "sustain", 25.0f }, { "release", 450.0f },
                { "env2_attack", 1.0f }, { "env2_decay", 190.0f }, { "env2_sustain", 0.0f }, { "env2_release", 150.0f }, { "env2_mode", 1 },
                { "env3_attack", 10.0f }, { "env3_decay", 1100.0f }, { "env3_sustain", 30.0f }, { "env3_release", 400.0f },
                // LFO & Mod Matrix
                { "lfo1_shape", 0 }, { "lfo1_rate", 3.2f },
                { "mod1_source", 4 }, { "mod1_destination", 4 }, { "mod1_amount", 85.0f },   // ENV 2 -> OSC 4 Level
                { "mod2_source", 5 }, { "mod2_destination", 25 }, { "mod2_amount", 32.0f },  // ENV 3 -> All Cutoffs
                { "mod3_source", 1 }, { "mod3_destination", 25 }, { "mod3_amount", 10.0f }   // LFO 1 -> All Cutoffs
            }
        },

        // 2: Cosmic Space Lead
        {
            "03 - Cosmic Space Lead",
            {
                { "voicemode", 1 }, { "glide", 140.0f }, { "glidemode", 1 },
                // OSC 1
                { "osc1_waveform", 4 }, { "osc1_level", 100.0f }, { "osc1_cutoff", 1800.0f },
                { "osc1_resonance", 54.0f }, { "osc1_drive", 5.5f }, { "osc1_mute", 0 },
                // OSC 2
                { "osc2_waveform", 0 }, { "osc2_octave", 1 }, { "osc2_fine", -5.0f },
                { "osc2_level", 75.0f }, { "osc2_cutoff", 2400.0f }, { "osc2_resonance", 48.0f }, { "osc2_mute", 0 },
                // OSC 3
                { "osc3_waveform", 2 }, { "osc3_fine", 7.0f }, { "osc3_pan", 35.0f },
                { "osc3_level", 45.0f }, { "osc3_cutoff", 1200.0f }, { "osc3_resonance", 30.0f }, { "osc3_mute", 0 },
                // Envelopes
                { "attack", 55.0f }, { "decay", 900.0f }, { "sustain", 88.0f }, { "release", 650.0f },
                { "env2_attack", 180.0f }, { "env2_decay", 1400.0f }, { "env2_sustain", 40.0f }, { "env2_release", 700.0f },
                // LFOs & Mod Matrix
                { "lfo1_shape", 0 }, { "lfo1_rate", 5.4f }, { "lfo1_delay", 350.0f },
                { "lfo2_shape", 1 }, { "lfo2_rate", 0.45f },
                { "mod1_source", 1 }, { "mod1_destination", 27 }, { "mod1_amount", 4.5f },   // LFO 1 -> All Pitches
                { "mod2_source", 2 }, { "mod2_destination", 25 }, { "mod2_amount", 28.0f },  // LFO 2 -> All Cutoffs
                { "mod3_source", 4 }, { "mod3_destination", 25 }, { "mod3_amount", 35.0f }   // ENV 2 -> All Cutoffs
            }
        },

        // 3: Namco Arcade FM-Bell / Chime
        {
            "04 - Namco Arcade Chime",
            {
                { "voicemode", 0 }, { "polyphony", 8 },
                // OSC 1 (Sync Master)
                { "osc1_waveform", 0 }, { "osc1_level", 95.0f }, { "osc1_pan", -20.0f },
                { "osc1_filterbypass", 1 }, { "osc1_mute", 0 },
                // OSC 2 (Sync Slave)
                { "osc2_waveform", 4 }, { "osc2_octave", 1 }, { "osc2_semitone", 7 }, { "osc2_fine", 12.0f },
                { "osc2_level", 65.0f }, { "osc2_pan", 20.0f }, { "osc2_cutoff", 5500.0f }, { "osc2_resonance", 22.0f }, { "osc2_mute", 0 },
                // OSC 3 (High Sparkle)
                { "osc3_waveform", 0 }, { "osc3_octave", 2 }, { "osc3_semitone", 4 },
                { "osc3_level", 15.0f }, { "osc3_filterbypass", 1 }, { "osc3_mute", 0 },
                // Envelopes
                { "attack", 1.0f }, { "decay", 1600.0f }, { "sustain", 0.0f }, { "release", 600.0f }, { "envmode", 1 },
                { "env2_attack", 1.0f }, { "env2_decay", 95.0f }, { "env2_sustain", 0.0f }, { "env2_release", 80.0f }, { "env2_mode", 1 },
                // Mod Matrix (Hard Sync + Metallic Transient)
                { "mod1_source", 14 }, { "mod1_destination", 29 }, { "mod1_amount", 100.0f }, // OSC 1 Wrap -> OSC 2 Sync
                { "mod2_source", 4 },  { "mod2_destination", 20 }, { "mod2_amount", 18.0f },  // ENV 2 -> OSC 2 Pitch
                { "mod3_source", 4 },  { "mod3_destination", 3 },  { "mod3_amount", 60.0f }   // ENV 2 -> OSC 3 Level
            }
        },

        // 4: Namco Wangan / Ridge Lead
        {
            "05 - Namco Ridge Lead",
            {
                { "voicemode", 2 }, { "polyphony", 4 }, { "unison", 4 }, { "detune", 14.5f }, { "spread", 70.0f },
                // OSC 1-3
                { "osc1_waveform", 1 }, { "osc1_level", 100.0f }, { "osc1_cutoff", 2100.0f },
                { "osc1_resonance", 34.0f }, { "osc1_drive", 8.0f }, { "osc1_mute", 0 },
                { "osc2_waveform", 2 }, { "osc2_fine", 8.0f }, { "osc2_level", 80.0f },
                { "osc2_cutoff", 2600.0f }, { "osc2_resonance", 28.0f }, { "osc2_drive", 6.0f }, { "osc2_mute", 0 },
                { "osc3_waveform", 1 }, { "osc3_octave", 1 }, { "osc3_fine", -6.0f }, { "osc3_level", 55.0f },
                { "osc3_cutoff", 3400.0f }, { "osc3_resonance", 20.0f }, { "osc3_mute", 0 },
                // Envelopes
                { "attack", 8.0f }, { "decay", 450.0f }, { "sustain", 85.0f }, { "release", 190.0f },
                { "env2_attack", 1.0f }, { "env2_hold", 12.0f }, { "env2_decay", 180.0f }, { "env2_sustain", 20.0f }, { "env2_release", 150.0f }, { "env2_mode", 2 },
                // Mod Matrix
                { "mod1_source", 4 }, { "mod1_destination", 25 }, { "mod1_amount", 42.0f },  // ENV 2 -> All Cutoffs
                { "mod2_source", 9 }, { "mod2_destination", 26 }, { "mod2_amount", 25.0f }   // Velocity -> All Drives
            }
        },

        // 5: Namco Retro Arcade Bass
        {
            "06 - Namco Arcade Bass",
            {
                { "voicemode", 1 }, { "glide", 0.0f },
                { "osc1_waveform", 3 }, { "osc1_octave", -1 }, { "osc1_filtermode", 0 },
                { "osc1_cutoff", 850.0f }, { "osc1_resonance", 25.0f }, { "osc1_drive", 7.0f }, { "osc1_level", 100.0f }, { "osc1_mute", 0 },
                { "osc2_waveform", 2 }, { "osc2_octave", -1 }, { "osc2_fine", 4.0f }, { "osc2_filtermode", 0 },
                { "osc2_cutoff", 1100.0f }, { "osc2_resonance", 18.0f }, { "osc2_level", 70.0f }, { "osc2_mute", 0 },
                { "attack", 1.0f }, { "decay", 260.0f }, { "sustain", 40.0f }, { "release", 75.0f },
                { "env2_attack", 1.0f }, { "env2_decay", 45.0f }, { "env2_sustain", 0.0f }, { "env2_release", 30.0f }, { "env2_mode", 1 },
                { "mod1_source", 4 }, { "mod1_destination", 27 }, { "mod1_amount", 14.0f },  // ENV 2 -> All Pitches
                { "mod2_source", 4 }, { "mod2_destination", 25 }, { "mod2_amount", 38.0f }   // ENV 2 -> All Cutoffs
            }
        },

        // 6: Classic 6-Voice Analog Brass
        {
            "07 - 6-Voice Analog Brass",
            {
                { "voicemode", 0 }, { "polyphony", 8 },
                { "osc1_waveform", 1 }, { "osc1_fine", -7.0f },  { "osc1_pan", -30.0f }, { "osc1_cutoff", 650.0f }, { "osc1_resonance", 28.0f }, { "osc1_drive", 4.5f }, { "osc1_level", 90.0f }, { "osc1_mute", 0 },
                { "osc2_waveform", 1 }, { "osc2_fine", 7.0f },   { "osc2_pan", 30.0f },  { "osc2_cutoff", 650.0f }, { "osc2_resonance", 28.0f }, { "osc2_drive", 4.5f }, { "osc2_level", 90.0f }, { "osc2_mute", 0 },
                { "osc3_waveform", 1 }, { "osc3_fine", -14.0f }, { "osc3_pan", -65.0f }, { "osc3_cutoff", 750.0f }, { "osc3_resonance", 25.0f }, { "osc3_drive", 3.0f }, { "osc3_level", 80.0f }, { "osc3_mute", 0 },
                { "osc4_waveform", 1 }, { "osc4_fine", 14.0f },  { "osc4_pan", 65.0f },  { "osc4_cutoff", 750.0f }, { "osc4_resonance", 25.0f }, { "osc4_drive", 3.0f }, { "osc4_level", 80.0f }, { "osc4_mute", 0 },
                { "osc5_waveform", 2 }, { "osc5_octave", -1 },   { "osc5_fine", -4.0f }, { "osc5_cutoff", 450.0f }, { "osc5_resonance", 15.0f }, { "osc5_level", 65.0f }, { "osc5_mute", 0 },
                { "osc6_waveform", 2 }, { "osc6_octave", -1 },   { "osc6_fine", 4.0f },  { "osc6_cutoff", 450.0f }, { "osc6_resonance", 15.0f }, { "osc6_level", 65.0f }, { "osc6_mute", 0 },
                { "attack", 45.0f }, { "decay", 1200.0f }, { "sustain", 82.0f }, { "release", 380.0f },
                { "env2_attack", 65.0f }, { "env2_decay", 950.0f }, { "env2_sustain", 45.0f }, { "env2_release", 420.0f },
                { "lfo1_rate", 4.8f }, { "lfo1_delay", 400.0f },
                { "mod1_source", 4 }, { "mod1_destination", 25 }, { "mod1_amount", 48.0f },
                { "mod2_source", 1 }, { "mod2_destination", 27 }, { "mod2_amount", 3.5f },
                { "mod3_source", 7 }, { "mod3_destination", 25 }, { "mod3_amount", 35.0f }
            }
        },

        // 7: Sub-Earth Ladder Bass
        {
            "08 - Sub-Earth Ladder Bass",
            {
                { "voicemode", 1 }, { "glide", 45.0f }, { "glidemode", 0 },
                { "osc1_waveform", 1 }, { "osc1_octave", -1 }, { "osc1_fine", -5.0f }, { "osc1_cutoff", 240.0f }, { "osc1_resonance", 42.0f }, { "osc1_drive", 11.0f }, { "osc1_level", 100.0f }, { "osc1_mute", 0 },
                { "osc2_waveform", 3 }, { "osc2_octave", -1 }, { "osc2_fine", 6.0f },  { "osc2_cutoff", 280.0f }, { "osc2_resonance", 38.0f }, { "osc2_drive", 9.0f },  { "osc2_level", 85.0f },  { "osc2_mute", 0 },
                { "osc3_waveform", 0 }, { "osc3_octave", -2 }, { "osc3_filterbypass", 1 }, { "osc3_level", 75.0f }, { "osc3_mute", 0 },
                { "attack", 4.0f }, { "decay", 600.0f }, { "sustain", 75.0f }, { "release", 110.0f },
                { "env2_attack", 2.0f }, { "env2_decay", 320.0f }, { "env2_sustain", 12.0f }, { "env2_release", 140.0f },
                { "mod1_source", 4 }, { "mod1_destination", 25 }, { "mod1_amount", 62.0f },
                { "mod2_source", 9 }, { "mod2_destination", 26 }, { "mod2_amount", 30.0f }
            }
        },

        // 8: Lush Unison Dream Pad
        {
            "09 - Lush Unison Dream Pad",
            {
                { "voicemode", 2 }, { "polyphony", 4 }, { "unison", 4 }, { "detune", 18.0f }, { "spread", 85.0f },
                { "osc1_waveform", 4 }, { "osc1_pan", -45.0f }, { "osc1_cutoff", 1100.0f }, { "osc1_resonance", 18.0f }, { "osc1_level", 85.0f }, { "osc1_mute", 0 },
                { "osc2_waveform", 1 }, { "osc2_fine", 8.0f },  { "osc2_pan", 45.0f },   { "osc2_cutoff", 900.0f },  { "osc2_resonance", 22.0f }, { "osc2_level", 75.0f }, { "osc2_mute", 0 },
                { "osc3_waveform", 0 }, { "osc3_octave", 1 },   { "osc3_cutoff", 2200.0f }, { "osc3_level", 60.0f }, { "osc3_mute", 0 },
                { "osc4_waveform", 5 }, { "osc4_filtermode", 0 }, { "osc4_cutoff", 4500.0f }, { "osc4_resonance", 10.0f }, { "osc4_level", 18.0f }, { "osc4_mute", 0 },
                { "attack", 1400.0f }, { "decay", 2500.0f }, { "sustain", 80.0f }, { "release", 2200.0f },
                { "lfo1_shape", 0 }, { "lfo1_rate", 0.18f },
                { "lfo2_shape", 1 }, { "lfo2_rate", 0.31f },
                { "mod1_source", 1 },  { "mod1_destination", 25 }, { "mod1_amount", 24.0f },
                { "mod2_source", 2 },  { "mod2_destination", 2 },  { "mod2_amount", 30.0f },
                { "mod3_source", 10 }, { "mod3_destination", 25 }, { "mod3_amount", 50.0f }
            }
        },

        // 9: Percussive Acid Pluck
        {
            "10 - Percussive Acid Pluck",
            {
                { "voicemode", 0 }, { "polyphony", 6 },
                { "osc1_waveform", 1 }, { "osc1_cutoff", 180.0f }, { "osc1_resonance", 68.0f }, { "osc1_drive", 8.5f }, { "osc1_level", 100.0f }, { "osc1_mute", 0 },
                { "osc2_waveform", 2 }, { "osc2_octave", 1 }, { "osc2_fine", 11.0f }, { "osc2_cutoff", 220.0f }, { "osc2_resonance", 55.0f }, { "osc2_drive", 5.0f }, { "osc2_level", 55.0f }, { "osc2_mute", 0 },
                { "attack", 2.0f }, { "decay", 380.0f }, { "sustain", 0.0f }, { "release", 180.0f }, { "envmode", 1 },
                { "env2_attack", 1.0f }, { "env2_hold", 18.0f }, { "env2_decay", 240.0f }, { "env2_sustain", 0.0f }, { "env2_release", 150.0f }, { "env2_mode", 2 },
                { "mod1_source", 4 },  { "mod1_destination", 25 }, { "mod1_amount", 72.0f },
                { "mod2_source", 10 }, { "mod2_destination", 25 }, { "mod2_amount", 45.0f }
            }
        }
    };
    return presets;
}
}
