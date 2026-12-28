#pragma once

#include "BasePluginEditor.h"
#include "PluginProcessor.h"
#include <array>
#include <map>

class CrimsonDemonEditor final : public BasePluginEditor
{
public:
    explicit CrimsonDemonEditor(PluginProcessor& processor);
    ~CrimsonDemonEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void refreshMeters() override;

private:
    void placeAllControls();
    void drawEmblem(juce::Graphics& g, juce::Rectangle<float> bounds, int emblemIndex) const;

    PluginProcessor& proc;
    std::map<juce::String, juce::AudioProcessorParameter*> params;
    std::array<float, PluginProcessor::scopeCapacity> scopeSamples {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CrimsonDemonEditor)
};
