#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

// Marker parameter type: BasePluginEditor renders these as a hardware panel
// pushbutton with a lit indicator (ris. 4 selector buttons, ris. 5 OCTAVE button,
// ris. 2 SPAD tails button) instead of a rotary knob.
class ButtonParameter : public juce::AudioParameterBool
{
public:
    using juce::AudioParameterBool::AudioParameterBool;
};
