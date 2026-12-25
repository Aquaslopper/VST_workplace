#pragma once

#include "BasePluginEditor.h"
#include <array>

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

    const juce::Rectangle<float> cardStripBounds { 16.0f, 50.0f, 888.0f, 98.0f };
    const juce::Rectangle<float> fdnPanelBounds { 16.0f, 158.0f, 552.0f, 280.0f };
    const juce::Rectangle<float> meterPanelBounds { 584.0f, 158.0f, 320.0f, 280.0f };

    std::array<float, 16> displayLineLevel {};
    float displayWetPeakL = 0.0f;
    float displayWetPeakR = 0.0f;
    float lastPaintedLineMax = -1.0f;
    float lastPaintedWetL = -1.0f;
    float lastPaintedWetR = -1.0f;
    int lastCardIndex = -1;
};
