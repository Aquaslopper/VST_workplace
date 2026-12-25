// Only the juce_dsp implementations the Necronomicon DSP uses. The full module
// pulls in juce_audio_formats (sample loading), which the headless tests do not need.
#include <juce_dsp/juce_dsp.h>
#include <juce_dsp/processors/juce_DelayLine.cpp>
#include <juce_dsp/processors/juce_FirstOrderTPTFilter.cpp>
#include <juce_dsp/processors/juce_StateVariableTPTFilter.cpp>
