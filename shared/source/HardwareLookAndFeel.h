#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <array>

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

    // Horizontal dark/light seam across the panel, and the centred bold heading
    // used above module groups.
    void drawGroove(juce::Graphics& g, int y, int leftX, int rightX) const;
    void drawSectionTitle(juce::Graphics& g, const juce::String& title, int x, int y, int w, int height = 18) const;

    enum class Knob { Standard, PointerIvory, PointerBrown, PointerBlack, FlutedSilver, PointerBlue, SilverRed };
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

    // Wasp-style round recessed LED radio selector button.
    void drawLedButton(juce::Graphics&, juce::Rectangle<float> bounds, bool active, bool highlighted,
                       juce::Colour colour = juce::Colour(0xFFE44C35)) const;

    // Vector waveform symbols: sine, triangle, sawtooth, square, noise.
    enum class Glyph { Sine, Triangle, Saw, Square, Noise };
    void drawGlyph(juce::Graphics&, juce::Rectangle<float> bounds, Glyph, bool lit = false) const;

    // Panel furniture: metal screw, ventilation grille, and a rack-module box
    // with an integrated title tab (plus a standalone tab for sub-titles).
    void drawScrew(juce::Graphics&, float centreX, float centreY, float radius) const;
    void drawVentGrille(juce::Graphics&, juce::Rectangle<float> bounds) const;
    void drawModuleBox(juce::Graphics&, const juce::String& title, int x, int bodyY, int w, int bodyH, int tabWidth = 0) const;
    void drawModuleBoxTab(juce::Graphics&, const juce::String& title, int tabX, int tabWidth, int bodyY) const;

    // Flat module title bar ("hero line"): muted accent tone per Finish, with
    // optional right-side badge and value chips.
    void drawModuleHeader(juce::Graphics&, juce::Rectangle<float> bounds, const juce::String& title,
                          Finish accent = Finish::Graphite,
                          const juce::String& badge = {}, const juce::String& value = {}) const;

    // Thin relation line between two controls; optional glyph centred on the run.
    void drawConnector(juce::Graphics&, juce::Point<float> from, juce::Point<float> to) const;
    void drawConnector(juce::Graphics&, juce::Point<float> from, juce::Point<float> to, Glyph glyph) const;

    // Vintage panel button: recessed warm-dark rectangle with engraved label.
    // active = engaged, highlighted = hover, enabled = false draws the dimmed
    // placeholder, dropdown adds a small chevron.
    void drawBoxButton(juce::Graphics&, juce::Rectangle<float> bounds, const juce::String& label,
                       bool active, bool highlighted, bool enabled = true, bool dropdown = false) const;

    // Drawing only. Needle travel: 0 = rest, 1 = +3 VU, 0 VU at 10^(-3/20).
    void drawVUMeter(juce::Graphics&, juce::Rectangle<float> bounds, float needlePosition) const;

    // Live amber oscilloscope bezel; samples are -1..1 in display order.
    void drawOscilloscope(juce::Graphics&, juce::Rectangle<float> bounds, const float* samples, int numSamples) const;

    // Recessed indicator cell: lamp + label + level bar (Buchla vactrol style).
    void drawLevelCell(juce::Graphics&, juce::Rectangle<float> bounds, float level, const juce::String& label,
                       juce::Colour colour = juce::Colour(0xFFD9953B)) const;

    // Normalized 0..1 envelope values for the recessed CRT ADSR display.
    struct ADSR
    {
        float attack = 0.0f;
        float decay = 0.0f;
        float sustain = 1.0f;
        float release = 0.0f;
        int activeNode = -1; // -1 none, 0 attack, 1 decay, 2 sustain, 3 release
        float playhead = -1.0f; // optional 0..1 horizontal position (-1 = hidden)
    };

    // Node geometry helpers so custom components can hit-test and drag the 4 corner dots.
    static std::array<juce::Point<float>, 4> adsrNodePoints(juce::Rectangle<float> bounds, const ADSR& env);
    static ADSR dragADSRNode(juce::Rectangle<float> bounds, ADSR env, int nodeIndex, juce::Point<float> pos);
    void drawADSRDisplay(juce::Graphics&, juce::Rectangle<float> bounds, const ADSR& env) const;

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
