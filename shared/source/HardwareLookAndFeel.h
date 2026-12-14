#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

class HardwareLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    HardwareLookAndFeel();
    ~HardwareLookAndFeel() override = default;

    juce::Font makeRegularFont(float height) const;
    juce::Font makeMediumFont(float height) const;
    juce::Font makeBoldFont(float height) const;

    void drawHardwarePanel(juce::Graphics& g, juce::Rectangle<int> bounds) const;
    void drawHeaderBar(juce::Graphics& g, juce::Rectangle<int> bounds, const juce::String& title) const;
    void drawSectionDivider(juce::Graphics& g, int x, int topY, int bottomY) const;

    enum class Knob { Standard, PointerIvory, PointerBrown, PointerBlack, FlutedSilver, PointerBlue };
    static void setKnobStyle(juce::Slider&, Knob);

    void drawRotarySlider(juce::Graphics& g,
                          int x, int y, int width, int height,
                          float sliderPosProportional,
                          float rotaryStartAngle,
                          float rotaryEndAngle,
                          juce::Slider& slider) override;

    void drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPos, float minPos, float maxPos,
                          juce::Slider::SliderStyle style, juce::Slider& slider) override;

    enum class Finish { Graphite, Ivory, Ochre, Brick, Sage, Slate };
    void drawToggleLever(juce::Graphics&, juce::Rectangle<float>, bool up, bool highlighted) const;
    void drawLatch(juce::Graphics&, juce::Rectangle<float>, Finish, bool on, bool down, bool highlighted) const;
    void drawIndicatorLamp(juce::Graphics&, juce::Rectangle<float>, bool lit,
                           juce::Colour colour = juce::Colour(0xFFD9953B)) const;

    // Drawing only. Needle travel: 0 = rest, 1 = +3 VU, 0 VU at 10^(-3/20).
    void drawVUMeter(juce::Graphics&, juce::Rectangle<float> bounds, float needlePosition) const;

    juce::Font getPopupMenuFont() override;
    void drawPopupMenuBackground(juce::Graphics& g, int width, int height) override;
    void drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area,
                           bool isSeparator, bool isActive, bool isHighlighted,
                           bool isTicked, bool hasSubMenu,
                           const juce::String& text, const juce::String& shortcutKeyText,
                           const juce::Drawable* icon, const juce::Colour* textColour) override;

private:
    static juce::Image createBrushedPanelTexture();

    juce::Typeface::Ptr regularTypeface;
    juce::Typeface::Ptr mediumTypeface;
    juce::Typeface::Ptr boldTypeface;
    juce::Image panelTexture;
    juce::Image logoImage;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HardwareLookAndFeel)
};
