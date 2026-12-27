#pragma once

#include "BasePluginEditor.h"
#include <memory>

class PluginProcessor;

// Custom layout on BasePluginEditor(CustomPanel{}): FFVI-style blue-gradient
// windows (drawn in paint()) hold the shared hardware rotary controls.
class Magitek6Editor final : public BasePluginEditor,
                               private juce::MidiKeyboardState::Listener
{
public:
    explicit Magitek6Editor(PluginProcessor& processor);
    ~Magitek6Editor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void refreshMeters() override;

private:
    juce::AudioProcessorParameter* findParam(const juce::String& id);

    void handleNoteOn(juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float velocity) override;
    void handleNoteOff(juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float velocity) override;

    // Declared before the keyboard component so the component dies first.
    juce::MidiKeyboardState keyboardState;
    PluginProcessor& synth;
    std::unique_ptr<juce::Component> keyboardComponent;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Magitek6Editor)
};
