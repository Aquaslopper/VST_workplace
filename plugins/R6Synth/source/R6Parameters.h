#pragma once
#include <juce_core/juce_core.h>

namespace r6
{
inline juce::StringArray modulationSources()
{
    juce::StringArray result { "None", "LFO 1", "LFO 2", "Env 1", "Env 2", "Env 3", "Env 4",
                               "Mod Wheel", "Aftertouch", "Velocity", "Macro 1", "Macro 2", "Macro 3", "Macro 4" };
    for (int i = 1; i <= 6; ++i) result.add("Osc " + juce::String(i) + " Sync");
    return result;
}
inline juce::StringArray modulationDestinations()
{
    juce::StringArray result { "None" };
    for (int i = 1; i <= 6; ++i) result.add("Osc " + juce::String(i) + " Level");
    for (int i = 1; i <= 6; ++i) result.add("Filter " + juce::String(i) + " Cutoff");
    for (int i = 1; i <= 6; ++i) result.add("Filter " + juce::String(i) + " Drive");
    for (int i = 1; i <= 6; ++i) result.add("Osc " + juce::String(i) + " Pitch");
    result.add("All Filter Cutoff");
    result.add("All Filter Drive");
    result.add("All Osc Pitch");
    for (int i = 1; i <= 6; ++i) result.add("Osc " + juce::String(i) + " Sync");
    return result;
}
}
