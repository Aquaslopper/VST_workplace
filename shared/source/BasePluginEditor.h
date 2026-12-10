#pragma once

#include "HardwareLookAndFeel.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <memory>
#include <vector>

class BasePluginEditor final : public juce::AudioProcessorEditor,
                               private juce::Timer
{
public:
    explicit BasePluginEditor(juce::AudioProcessor& processor);
    ~BasePluginEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class RotaryControl;

    struct ColumnSection
    {
        juce::String title;
        std::vector<std::unique_ptr<RotaryControl>> controls;
    };

    void buildControls();
    void timerCallback() override;
    void showContextMenuForParameter(juce::AudioProcessorParameter& param, juce::Component& target);

    HardwareLookAndFeel lookAndFeel;
    std::vector<ColumnSection> sections;
    int maxRowsInSection = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BasePluginEditor)
};
