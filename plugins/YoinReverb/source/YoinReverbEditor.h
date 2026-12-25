#pragma once

#include "BasePluginEditor.h"

class PluginProcessor;

class YoinReverbEditor final : public BasePluginEditor
{
public:
    explicit YoinReverbEditor(PluginProcessor& processor);
    ~YoinReverbEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

protected:
    void refreshMeters() override;

private:
    struct Placement
    {
        juce::Component* component = nullptr;
        juce::Rectangle<int> bounds;
    };

    PluginProcessor& processorRef;
    juce::Image paperImage;
    juce::Image woodImage;
    std::vector<std::unique_ptr<juce::Component>> paramControls;
    std::unique_ptr<juce::Component> cardsComponent;
    std::vector<Placement> placements;

    const juce::Rectangle<float> meterBounds { 776.0f, 454.0f, 382.0f, 26.0f };

    float displayLevel = 0.0f;
    float lastPaintedLevel = -1.0f;
    float lastSizeShown = -1.0f;
};
