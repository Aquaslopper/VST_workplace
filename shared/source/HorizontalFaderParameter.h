#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

// Marker parameter type: BasePluginEditor renders these as a horizontal slider,
// matching the TRANSPOSER slide potentiometer of the EM-25 panel (ris. 5).
class HorizontalFaderParameter : public juce::AudioParameterFloat
{
public:
    using juce::AudioParameterFloat::AudioParameterFloat;
};
