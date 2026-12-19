#pragma once
#include "BasePluginEditor.h"

class Jupiter8Editor final : public BasePluginEditor
{
public:
    explicit Jupiter8Editor(juce::AudioProcessor& processor);
    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    // Section geometry computed in resized()
    struct Section
    {
        juce::String name;
        int x = 0, w = 0;
    };

    std::array<Section, 10> upperSections;
    std::array<Section, 7>  lowerSections;

    int headerH   = 36;
    int tabH      = 20;
    int upperTop  = 0;
    int upperH    = 0;
    int grooveY   = 0;
    int lowerTop  = 0;
    int lowerH    = 0;

    juce::AudioProcessorParameter* findParam(const juce::String& id);
    void placeKnob(const juce::String& id, juce::Rectangle<int> bounds,
                   HardwareLookAndFeel::Knob style = HardwareLookAndFeel::Knob::PointerBlack);
    void placeFader(const juce::String& id, juce::Rectangle<int> bounds);
    void placeToggle(const juce::String& id, juce::Rectangle<int> bounds);
    void placeChoice(const juce::String& id, juce::Rectangle<int> bounds,
                     HardwareLookAndFeel::Knob style = HardwareLookAndFeel::Knob::PointerIvory);

    void drawOrangeTab(juce::Graphics& g, int x, int y, int w, int h,
                       const juce::String& text) const;
    void drawRedTab(juce::Graphics& g, int x, int y, int w, int h,
                    const juce::String& text) const;

    bool controlsPlaced = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Jupiter8Editor)
};
