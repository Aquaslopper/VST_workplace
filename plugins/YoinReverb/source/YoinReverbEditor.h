#pragma once

#include "BasePluginEditor.h"
#include "PluginProcessor.h"
#include <array>
#include <memory>
#include <vector>

class YoinReverbEditor final : public BasePluginEditor
{
public:
    explicit YoinReverbEditor(PluginProcessor& processorRef);
    ~YoinReverbEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class HSlider;
    class CardStrip;

    void refreshMeters() override;
    void placeKnob(const char* id, const char* label, juce::Rectangle<int> bounds,
                   HardwareLookAndFeel::Knob style);
    void placeHSlider(const char* id, juce::Rectangle<int> bounds);
    void showParamMenu(juce::AudioProcessorParameter& param, juce::Component& target);
    juce::String thinStripText() const;
    void drawFdnField(juce::Graphics& g, juce::Rectangle<float> area) const;

    PluginProcessor& proc;

    juce::Image backgroundImage;
    juce::Image cardsImage;

    std::vector<std::unique_ptr<HSlider>> hSliders;
    std::vector<juce::Rectangle<int>> hSliderBounds;
    std::unique_ptr<CardStrip> cardStrip;

    // Bounds of shared knob controls, for the dark label/value tabs drawn
    // behind their cream-on-dark text (the washi panels are light).
    // hasLabel = false where the template puts the name on a side tab.
    struct KnobTab { juce::Rectangle<int> bounds; bool hasLabel; };
    std::vector<KnobTab> knobTabs;

    std::array<float, 16> fdnDisplayLevels {};
    juce::String lastThinText;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(YoinReverbEditor)
};
