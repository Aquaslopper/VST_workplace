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
    // Opt in by parameter ID, e.g. new BasePluginEditor(*this, { "attack", "release" }).
    explicit BasePluginEditor(juce::AudioProcessor& processor, const juce::StringArray& verticalFaderIDs = {});
    ~BasePluginEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class ParameterControl;

    struct ControlRow
    {
        bool isCompactRow = false;
        int rowHeight = 96;
        std::vector<std::unique_ptr<ParameterControl>> controls;
    };

    struct ColumnSection
    {
        juce::String title;
        int width = 124;
        std::vector<ControlRow> rows;
    };

    void buildControls(const juce::StringArray& verticalFaderIDs);
    void timerCallback() override;
    void showContextMenuForParameter(juce::AudioProcessorParameter& param, juce::Component& target);

    HardwareLookAndFeel lookAndFeel;
    std::vector<ColumnSection> sections;
    int maxSectionHeight = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BasePluginEditor)
};
