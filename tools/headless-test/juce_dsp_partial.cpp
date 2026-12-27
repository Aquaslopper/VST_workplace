// Compile only the JUCE DSP implementations exercised by the headless suites
// while keeping the build small: DelayLine, LinkwitzRileyFilter and StateVariableTPTFilter.
#include <juce_dsp/juce_dsp.h>
#include <juce_dsp/processors/juce_DelayLine.cpp>
#include <juce_dsp/processors/juce_LinkwitzRileyFilter.cpp>
#include <juce_dsp/processors/juce_StateVariableTPTFilter.cpp>
