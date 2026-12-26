#pragma once

#include "BasePluginEditor.h"
#include "PluginProcessor.h"
#include <memory>
#include <vector>

// Unique YoinReverb layout (1000×667 washi background, three tall panels,
// the twelve-card strip in the wide panel). Built on the shared
// BasePluginEditor CustomPanel path so right-click host context menus,
// double-click reset and parameter sync come from the shared controls.
class YoinReverbEditor final : public BasePluginEditor
{
public:
    explicit YoinReverbEditor(PluginProcessor& processor);
    ~YoinReverbEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void refreshMeters() override;

    // For the editor-local horizontal sliders and the card strip, which sit
    // outside placeControl but must offer the identical DAW right-click
    // host context menu for their parameter.
    void showParameterContextMenu(juce::AudioProcessorParameter& param, juce::Component& target);

private:
    class HSlider;
    class CardStrip;

    void placeKnob(const char* id, const char* label, juce::Rectangle<int> bounds,
                   HardwareLookAndFeel::Knob style);
    void placeHSlider(const char* id, juce::Rectangle<int> bounds, bool showValue);
    juce::String thinStripText() const;

    PluginProcessor& proc;
    juce::Image backgroundImage;
    juce::Image cardsImage;
    std::unique_ptr<CardStrip> cardStrip;
    std::vector<std::unique_ptr<HSlider>> hSliders;
    juce::String lastThinText;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(YoinReverbEditor)
};
