#pragma once

#include "BasePluginEditor.h"
#include "PluginProcessor.h"

class SpaceEchoEditor final : public BasePluginEditor
{
public:
    explicit SpaceEchoEditor(PluginProcessor& owner);
    ~SpaceEchoEditor() override = default;

    void paint(juce::Graphics& g) override;
    void resized() override;

protected:
    void refreshMeters() override;

private:
    PluginProcessor& spaceEchoProcessor;
    float displayedVu = 0.0f;
    bool displayedPeak = false;
    int displayedMode = 7;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SpaceEchoEditor)
};
