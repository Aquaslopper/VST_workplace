#pragma once

#include "BasePluginEditor.h"
#include <array>
#include <memory>

class PluginProcessor;

// Jupiter-8 hardware layout on top of the shared BasePluginEditor panel.
// Controls are created once in the constructor; BasePluginEditor owns the
// parameter bindings, the header and the preset bar.
class Jupiter8Editor final : public BasePluginEditor
{
public:
    explicit Jupiter8Editor(juce::AudioProcessor& processor);

    void paint(juce::Graphics& g) override;

private:
    juce::AudioProcessorParameter* findParam(const juce::String& id);

    void placeKnob  (const juce::String& id, const juce::String& label,
                     juce::Rectangle<int> bounds,
                     HardwareLookAndFeel::Knob style = HardwareLookAndFeel::Knob::FlutedSilver);
    void placeFader (const juce::String& id, const juce::String& label, juce::Rectangle<int> bounds);
    void placeToggle(const juce::String& id, const juce::String& label, juce::Rectangle<int> bounds);
    void placeChoice(const juce::String& id, const juce::String& label, juce::Rectangle<int> bounds);

    void drawOrangeTab(juce::Graphics& g, int x, int y, int w, int h, const juce::String& text);

    juce::MidiKeyboardState keyboardState;
    PluginProcessor& processor;
    std::array<std::unique_ptr<juce::Component>, 3> selectorButtons;
    std::unique_ptr<juce::Component> keyboardInput;
    std::unique_ptr<juce::Component> vcoModSelector;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Jupiter8Editor)
};
