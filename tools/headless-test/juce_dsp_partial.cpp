// Compile only the JUCE DSP implementations exercised by XenoKoi's
// StateVariableTPTFilter and DelayLine while keeping the headless build small.
#include <juce_dsp/juce_dsp.h>
#include <juce_dsp/processors/juce_DelayLine.cpp>
#include <juce_dsp/processors/juce_StateVariableTPTFilter.cpp>
