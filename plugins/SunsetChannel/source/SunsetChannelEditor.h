#pragma once

#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
#include <memory>

// Cream plastic knobs drawn from the generated sprite; a straight pointer is
// drawn on top so the sprite lighting never rotates with the value.
class SunsetLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    explicit SunsetLookAndFeel(HardwareLookAndFeel& hardwareToUse);

    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPosProportional, float rotaryStartAngle,
                          float rotaryEndAngle, juce::Slider&) override;
    juce::Font getPopupMenuFont() override;
    void drawPopupMenuBackground(juce::Graphics& g, int width, int height) override;
    void drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area, bool isSeparator,
                           bool isActive, bool isHighlighted, bool isTicked, bool hasSubMenu,
                           const juce::String& text, const juce::String& shortcutKeyText,
                           const juce::Drawable* icon, const juce::Colour* textColour) override;

private:
    HardwareLookAndFeel& hardware;
    juce::Image knob;
};

class PluginProcessor::Editor final : public BasePluginEditor,
                                      private juce::MidiKeyboardStateListener
{
public:
    explicit Editor(PluginProcessor& owner);
    ~Editor() override;

    void paint(juce::Graphics& g) override;

    int stationIndex() const;
    void syncStationRepaints();

private:
    static juce::Image scaled(const juce::Image& source, int width, int height);
    void refreshMeters() override;
    void handleNoteOn(juce::MidiKeyboardState*, int, int midiNoteNumber, float velocity) override;
    void handleNoteOff(juce::MidiKeyboardState*, int, int midiNoteNumber, float) override;

    SunsetLookAndFeel sunsetLaf;
    juce::MidiKeyboardState keyState;
    juce::MidiKeyboardComponent keyboard;
    juce::AudioVisualiserComponent scope;
    PluginProcessor& fx;
    int lastStation = -1;
    int lastActive = -1;
    bool injectingHost = false;
    juce::Image tvSprite;
    std::array<juce::Image, stationCount> screenImages {};
};
