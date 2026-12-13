#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

// Marker parameter type: BasePluginEditor renders these as vertical sliders (faders)
// instead of rotary knobs, matching the drawbar-style slide pots of the hardware panels.
class FaderParameter : public juce::AudioParameterFloat
{
public:
    using juce::AudioParameterFloat::AudioParameterFloat;
};
