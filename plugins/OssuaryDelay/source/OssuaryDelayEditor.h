#pragma once

#include "BasePluginEditor.h"

class PluginProcessor;

class OssuaryDelayEditor final : public BasePluginEditor
{
public:
    explicit OssuaryDelayEditor(PluginProcessor& processor);
    ~OssuaryDelayEditor() override = default;

    void paint(juce::Graphics& g) override;
    void resized() override;

protected:
    void refreshMeters() override;

private:
    PluginProcessor& processorRef;

    const juce::Rectangle<float> meterBounds { 282.0f, 364.0f, 196.0f, 48.0f };
    const juce::Rectangle<float> pulseLampBounds { 486.0f, 379.0f, 18.0f, 18.0f };

    float displayLevel = 0.0f;
    float pulseGlow = 0.0f;
    float lastPaintedLevel = -1.0f;
    float lastPaintedGlow = -1.0f;
};
