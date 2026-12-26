#pragma once

#include "BasePluginEditor.h"
#include <array>
#include <memory>
#include <vector>

class PluginProcessor;

// YoinReverb custom editor (task-specified unique design, held in this
// plugin folder): the supplied washi/block-print artwork is the panel,
// controls sit on the measured paper rectangles (DESIGN.md §8), and
// every control forwards right-clicks to the shared host-aware
// parameter context menu in BasePluginEditor.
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
    class ParamControlUI;
    class CardButton;

    juce::AudioProcessorParameter* findParam(const juce::String& id);

    PluginProcessor& proc;
    juce::Image background;
    juce::Image cardsStrip;

    std::vector<std::unique_ptr<ParamControlUI>> controls;
    std::array<std::unique_ptr<CardButton>, 12> cardButtons;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(YoinReverbEditor)
};
