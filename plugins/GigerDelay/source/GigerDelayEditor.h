#pragma once

#include "BasePluginEditor.h"

class PluginProcessor;

// Fixed-panel Giger skin on the shared editor base: shared preset bar,
// HardwareLookAndFeel controls and Satoshi fonts stay intact; this class adds
// biomechanical artwork over the shared panel and a level meter strip.
class GigerDelayEditor final : public BasePluginEditor
{
public:
    explicit GigerDelayEditor(PluginProcessor& processor);
    ~GigerDelayEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

protected:
    void refreshMeters() override;

private:
    static juce::Rectangle<int> meterBounds(int width, int height);
    void drawArtwork(juce::Graphics& g);

    PluginProcessor& audioProcessor;
    float smoothedLevel = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(GigerDelayEditor)
};
