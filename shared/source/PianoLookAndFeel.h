#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

class PianoLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    struct Palette
    {
        static constexpr uint32_t background     = 0xFF0C0C0E; // Matte obsidian black
        static constexpr uint32_t panelSurface   = 0xFF101013; // Subtle recessed surface
        static constexpr uint32_t lacquerTop     = 0xFF17171B; // Soft satin black lacquer top
        static constexpr uint32_t lacquerBottom  = 0xFF0B0B0D; // Satin black lacquer bottom
        static constexpr uint32_t trackGroove    = 0xFF060607; // Recessed track groove
        static constexpr uint32_t goldBright     = 0xFFE5CDA8; // Champagne gold highlight
        static constexpr uint32_t goldPrimary    = 0xFFD4B68C; // Main fine gold rim / pointer
        static constexpr uint32_t goldEngraved   = 0xFF9C8463; // Engraved scale ticks
        static constexpr uint32_t goldMuted      = 0xFF5C4D39; // Subtle hairlines / inactive
        static constexpr uint32_t goldGlow       = 0x33D4B68C; // Very restrained active tint
        static constexpr uint32_t textPrimary    = 0xFFDCC39E; // Widely tracked gold label
        static constexpr uint32_t textMuted      = 0xFF8C7B63; // Secondary label text
    };

    enum class Knob
    {
        Standard,
        Large,
        Small,
        CenterDetent
    };

    enum class LatchStyle
    {
        Square,
        Circle,
        WideSwitch,
        PillToggle
    };

    PianoLookAndFeel();
    ~PianoLookAndFeel() override = default;

    // Typography helpers
    juce::Font makeRegularFont(float height) const;
    juce::Font makeMediumFont(float height) const;
    juce::Font makeBoldFont(float height) const;

    // Attach a knob variant to a juce::Slider via component properties
    static void setKnobStyle(juce::Slider& slider, Knob style);
    static Knob getKnobStyle(const juce::Slider& slider);

    // Panel & chrome helpers
    void drawPianoPanel(juce::Graphics& g, juce::Rectangle<int> bounds) const;
    void drawHeaderBar(juce::Graphics& g, juce::Rectangle<int> bounds, const juce::String& title) const;
    void drawGroove(juce::Graphics& g, int y, int leftX, int rightX) const;
    void drawSectionDivider(juce::Graphics& g, int x, int topY, int bottomY) const;
    void drawSectionTitle(juce::Graphics& g, const juce::String& title,
                          int x, int y, int w, int height = 18) const;
    void drawModuleBox(juce::Graphics& g, const juce::String& title,
                       juce::Rectangle<float> bounds) const;

    // Rotary knob: satin black lacquer, razor-thin gold rim, straight gold pointer,
    // surrounded by fine engraved radial tick marks.
    void drawRotarySlider(juce::Graphics& g,
                          int x, int y, int width, int height,
                          float sliderPosProportional,
                          float rotaryStartAngle,
                          float rotaryEndAngle,
                          juce::Slider& slider) override;

    // Linear fader / slider (vertical or horizontal): recessed groove,
    // parallel engraved gold tick scales, flat black lacquer cap with gold rim.
    void drawLinearSlider(juce::Graphics& g,
                          int x, int y, int width, int height,
                          float sliderPos, float minPos, float maxPos,
                          juce::Slider::SliderStyle style,
                          juce::Slider& slider) override;

    // Latch & toggle buttons matching the atlas art style
    void drawLatchButton(juce::Graphics& g,
                         juce::Rectangle<float> bounds,
                         LatchStyle style,
                         bool on,
                         bool down,
                         bool highlighted) const;

    // Subtle champagne-gold status dot
    void drawIndicatorDot(juce::Graphics& g,
                          juce::Point<float> centre,
                          float radius,
                          bool lit) const;

    // Popup menu overrides
    juce::Font getPopupMenuFont() override;
    void drawPopupMenuBackground(juce::Graphics& g, int width, int height) override;
    void drawPopupMenuItem(juce::Graphics& g,
                           const juce::Rectangle<int>& area,
                           bool isSeparator, bool isActive, bool isHighlighted,
                           bool isTicked, bool hasSubMenu,
                           const juce::String& text,
                           const juce::String& shortcutKeyText,
                           const juce::Drawable* icon,
                           const juce::Colour* textColour) override;

private:
    static constexpr auto kKnobStyleProp = "dispersionKnobStyle";

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PianoLookAndFeel)
};
