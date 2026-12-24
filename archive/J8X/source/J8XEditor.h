#pragma once

#include "BasePluginEditor.h"
#include <array>
#include <memory>
#include <vector>

class PluginProcessor;

// Local Jupiter-8 look-and-feel wrapper kept strictly inside plugins/J8X so
// shared/ (HardwareLookAndFeel is final, BasePluginEditor) stays untouched.
class J8XLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    explicit J8XLookAndFeel(HardwareLookAndFeel& base);
    ~J8XLookAndFeel() override = default;

    juce::Font makeRegularFont(float height) const;
    juce::Font makeMediumFont(float height) const;
    juce::Font makeBoldFont(float height) const;

    void drawHardwarePanel(juce::Graphics& g, juce::Rectangle<int> bounds) const;
    void drawToggleLever(juce::Graphics& g, juce::Rectangle<float> bounds, bool up, bool highlighted) const;
    void drawIndicatorLamp(juce::Graphics& g, juce::Rectangle<float> bounds, bool lit,
                           juce::Colour colour = juce::Colour(0xFFD9953B)) const;
    void drawBrandLogo(juce::Graphics& g, juce::Rectangle<float> bounds) const;
    void drawJupiterKeyBed(juce::Graphics& g, juce::Rectangle<int> bounds) const;

    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPosProportional, float rotaryStartAngle,
                          float rotaryEndAngle, juce::Slider& slider) override;
    void drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPos, float minPos, float maxPos,
                          juce::Slider::SliderStyle style, juce::Slider& slider) override;

    juce::Font getPopupMenuFont() override;
    void drawPopupMenuBackground(juce::Graphics& g, int width, int height) override;
    void drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area,
                           bool isSeparator, bool isActive, bool isHighlighted,
                           bool isTicked, bool hasSubMenu,
                           const juce::String& text, const juce::String& shortcutKeyText,
                           const juce::Drawable* icon, const juce::Colour* textColour) override;

private:
    HardwareLookAndFeel& baseLook;
    juce::Image brandLogo;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(J8XLookAndFeel)
};

// J8X custom layout built on BasePluginEditor(CustomPanel{}). All custom
// styling, controls, preset bar, and keyboard live strictly in plugins/J8X.
class J8XEditor final : public BasePluginEditor,
                        private juce::MidiKeyboardState::Listener
{
public:
    explicit J8XEditor(juce::AudioProcessor& processor);
    ~J8XEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

protected:
    void refreshMeters() override;

private:
    class J8XControl;
    class J8XPresetBar;
    class ChoiceButtonStrip;
    class ModDestinationSwitch;

    juce::AudioProcessorParameter* findParam(const juce::String& id);

    void placeKnob  (const juce::String& id, const juce::String& label,
                     juce::Rectangle<int> bounds,
                     HardwareLookAndFeel::Knob style = HardwareLookAndFeel::Knob::FlutedSilver);
    void placeFader (const juce::String& id, const juce::String& label, juce::Rectangle<int> bounds);
    void placeToggle(const juce::String& id, const juce::String& label, juce::Rectangle<int> bounds);
    void placeChoice(const juce::String& id, const juce::String& label, juce::Rectangle<int> bounds);

    void drawTealTab(juce::Graphics& g, int x, int y, int w, int h, const juce::String& text);

    // Message-thread only listeners from native juce::MidiKeyboardComponent.
    void handleNoteOn(juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float velocity) override;
    void handleNoteOff(juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float velocity) override;

    // Declared before child components so it outlives them.
    J8XLookAndFeel j8xLookAndFeel;
    juce::MidiKeyboardState keyboardState;
    PluginProcessor& j8xProcessor;

    std::vector<std::unique_ptr<J8XControl>> controls;
    std::array<std::unique_ptr<ChoiceButtonStrip>, 3> selectorButtons;
    std::unique_ptr<ModDestinationSwitch> vcoModSelector;
    std::unique_ptr<J8XPresetBar> j8xPresetBar;
    std::unique_ptr<juce::Component> keyboardComponent;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(J8XEditor)
};
