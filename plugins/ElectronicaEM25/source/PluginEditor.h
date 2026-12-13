#pragma once

#include "HardwareLookAndFeel.h"
#include "PluginProcessor.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <memory>
#include <vector>

class Em25LookAndFeel final : public juce::LookAndFeel_V4
{
public:
    Em25LookAndFeel() = default;

    juce::Font makeRegularFont(float h) const { return hw.makeRegularFont(h); }
    juce::Font makeMediumFont(float h)  const { return hw.makeMediumFont(h); }
    juce::Font makeBoldFont(float h)    const { return hw.makeBoldFont(h); }

    void drawHardwarePanel(juce::Graphics& g, juce::Rectangle<int> bounds) const { hw.drawHardwarePanel(g, bounds); }
    void drawHeaderBar(juce::Graphics& g, juce::Rectangle<int> bounds, const juce::String& title) const { hw.drawHeaderBar(g, bounds, title); }
    void drawSectionDivider(juce::Graphics& g, int x, int topY, int bottomY) const { hw.drawSectionDivider(g, x, topY, bottomY); }

    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPosProportional, float rotaryStartAngle, float rotaryEndAngle,
                          juce::Slider& slider) override
    {
        hw.drawRotarySlider(g, x, y, width, height, sliderPosProportional, rotaryStartAngle, rotaryEndAngle, slider);
    }

    void drawLinearSlider(juce::Graphics&, int x, int y, int width, int height,
                          float sliderPos, float minSliderPos, float maxSliderPos,
                          juce::Slider::SliderStyle, juce::Slider&) override;

    void drawToggleButton(juce::Graphics&, juce::ToggleButton&,
                          bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;

    juce::Font getPopupMenuFont() override { return hw.getPopupMenuFont(); }
    void drawPopupMenuBackground(juce::Graphics& g, int width, int height) override { hw.drawPopupMenuBackground(g, width, height); }
    void drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area,
                           bool isSeparator, bool isActive, bool isHighlighted,
                           bool isTicked, bool hasSubMenu,
                           const juce::String& text, const juce::String& shortcutKeyText,
                           const juce::Drawable* icon, const juce::Colour* textColour) override
    {
        hw.drawPopupMenuItem(g, area, isSeparator, isActive, isHighlighted, isTicked, hasSubMenu, text, shortcutKeyText, icon, textColour);
    }

private:
    HardwareLookAndFeel hw;
};

class PluginEditor final : public juce::AudioProcessorEditor,
                           private juce::Timer
{
public:
    explicit PluginEditor(PluginProcessor&);
    ~PluginEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    struct SliderControl
    {
        juce::Slider slider;
        juce::Label  nameLabel;
        juce::Label  valueLabel;
        std::unique_ptr<juce::SliderParameterAttachment> attachment;
        juce::RangedAudioParameter* param = nullptr;
        juce::String paramId;
        juce::String caption;
        bool isHorizontal = false;
    };

    struct ButtonControl
    {
        juce::ToggleButton button;
        juce::Label        nameLabel;
        std::unique_ptr<juce::ButtonParameterAttachment> attachment;
        juce::RangedAudioParameter* param = nullptr;
        juce::String paramId;
        juce::String caption;
        bool isPower = false; // decorative
    };

    void buildControls();
    SliderControl* addSlider(const juce::String& paramId, const juce::String& caption, bool horizontal = false);
    ButtonControl* addButton(const juce::String& paramId, const juce::String& caption);
    ButtonControl* addDecorativeButton(const juce::String& caption);

    SliderControl* findSlider(const juce::String& paramId);
    ButtonControl* findButton(const juce::String& paramId);

    void timerCallback() override;
    void syncAllValues();

    void layoutSlider(SliderControl& c, juce::Rectangle<int> area, bool horizontal);
    void layoutButton(ButtonControl& c, juce::Rectangle<int> area);

    void drawSectionBox(juce::Graphics&, juce::Rectangle<int> bounds,
                        const juce::String& title, const juce::Colour& accent);

    PluginProcessor& processorRef;
    Em25LookAndFeel lookAndFeel;

    std::vector<std::unique_ptr<SliderControl>> sliders;
    std::vector<std::unique_ptr<ButtonControl>> buttons;

    juce::MidiKeyboardComponent keyboard;

    // Layout regions (stored for paint)
    juce::Rectangle<int> powerArea;
    juce::Rectangle<int> stringsArea;
    juce::Rectangle<int> organArea;
    juce::Rectangle<int> selectorArea;
    juce::Rectangle<int> brassArea;
    juce::Rectangle<int> transposerArea;
    juce::Rectangle<int> keyboardArea;
    juce::Rectangle<int> nameStripArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginEditor)
};
