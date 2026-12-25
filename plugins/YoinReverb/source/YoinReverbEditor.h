#pragma once

#include "BasePluginEditor.h"

class PluginProcessor;

class YoinReverbEditor final : public BasePluginEditor
{
public:
    explicit YoinReverbEditor(PluginProcessor& pluginProcessor);
    ~YoinReverbEditor() override = default;

    void paint(juce::Graphics& g) override;
    void resized() override;

protected:
    void refreshMeters() override;

private:
    PluginProcessor& processorRef;

    const juce::Rectangle<float> cardStripBounds { 14.0f, 52.0f, 772.0f, 116.0f };
    const juce::Rectangle<float> meterBounds { 16.0f, 522.0f, 400.0f, 30.0f };

    float displayLevel = 0.0f;
    float lastPaintedLevel = -1.0f;
    int lastCardIndex = -1;
};
