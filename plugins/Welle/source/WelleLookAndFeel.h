#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <array>

// WelleLookAndFeel — Welle's own, standalone look-and-feel.
//
// This is deliberately NOT a wrapper around either shared look-and-feel:
// the Welle editor surfaces are drawn here -- the tidal
// panel and header, module boxes, rotary "tide dials", linear tracks,
// toggle/button/combo chrome, the 12-pad program bank, the mini keyboard,
// the oscilloscope glass, the ADSR trace, indicator lamps and level cells.
// One visible surface is NOT drawn here: the preset bar in the header is
// built and placed by BasePluginEditor with the shared
// HardwareLookAndFeel (see the note in WelleEditor.h).
//
// Visual language ("tidal laboratory"): deep lagoon ink panels, bone-pale
// legends, a cyan wave-line accent and signal coral reserved for active
// markers and peaks. The rotary control is a tide dial: a broken tick ring
// lit up to the current value, a knurled body that turns with the value,
// and a coral buoy marker riding the rim. The panel edges carry drawn
// tidal rails instead of wooden cheeks.
class WelleLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    struct Palette
    {
        static constexpr uint32_t inkDeep      = 0xFF08161B; // panel bottom / recesses
        static constexpr uint32_t inkPanelTop  = 0xFF14313B; // panel top light
        static constexpr uint32_t inkPanelLow  = 0xFF0B1F27;
        static constexpr uint32_t moduleTop    = 0xFF1A3946;
        static constexpr uint32_t moduleBottom = 0xFF10262F;
        static constexpr uint32_t glassTop     = 0xFF0A1E26; // scope / ADSR glass
        static constexpr uint32_t glassBottom  = 0xFF061318;
        static constexpr uint32_t knobTop      = 0xFF2C4A58;
        static constexpr uint32_t knobBottom   = 0xFF0A171D;
        static constexpr uint32_t knobDish     = 0xFF3E6273;
        static constexpr uint32_t tide         = 0xFF35CDB8; // cyan wave accent
        static constexpr uint32_t tideDim      = 0xFF2E7F78;
        static constexpr uint32_t tideMuted    = 0xFF527A7A;
        static constexpr uint32_t coral        = 0xFFFF6B4A; // active marker / peak
        static constexpr uint32_t coralSoft    = 0xFFFF9A7A;
        static constexpr uint32_t bone         = 0xFFE9E4D3; // primary legend
        static constexpr uint32_t boneMuted    = 0xFFA9B8B2; // secondary legend
        static constexpr uint32_t slateTick    = 0xFF5E7D84; // inactive ticks
        static constexpr uint32_t keyPearlTop  = 0xFFF2EFE3;
        static constexpr uint32_t keyPearlLow  = 0xFFD8D2BE;
        static constexpr uint32_t keyInkTop    = 0xFF1D333E;
        static constexpr uint32_t keyInkLow    = 0xFF08131A;
    };

    enum class WaveGlyph { Sine, Triangle, Saw, Pulse, Square, Noise };

    // Normalized envelope values for the ADSR glass display.
    struct AdsrCurve
    {
        float attack = 0.0f;
        float decay = 0.0f;
        float sustain = 1.0f;
        float release = 0.0f;
    };

    WelleLookAndFeel();
    ~WelleLookAndFeel() override = default;

    // Typography (system faces; no shared typeface needed).
    juce::Font makeRegularFont(float height) const;
    juce::Font makeMediumFont(float height) const;
    juce::Font makeBoldFont(float height) const;

    // Panel furniture drawn by the editor's paint() (the shared base editor's
    // own paint is not used for the Welle faceplate).
    void drawMainPanel(juce::Graphics& g, juce::Rectangle<int> bounds) const;
    void drawHeader(juce::Graphics& g, juce::Rectangle<int> bounds, const juce::String& title) const;
    void drawTidalRail(juce::Graphics& g, juce::Rectangle<int> bounds, bool leftSide) const;
    void drawRivet(juce::Graphics& g, float centreX, float centreY, float radius) const;
    void drawModuleBox(juce::Graphics& g, const juce::String& title, juce::Rectangle<float> bounds) const;
    void drawWaveGlyph(juce::Graphics& g, juce::Rectangle<float> bounds, WaveGlyph glyph, bool lit = false) const;

    // Program bank: 12 pads in 2 rows x 6. programPadBounds() is the single
    // source of truth shared by the drawing and the editor's hit-test.
    static constexpr int programCols = 6;
    static juce::Rectangle<int> programPadBounds(juce::Rectangle<int> bounds, int index) noexcept;
    void drawProgramBank(juce::Graphics& g, juce::Rectangle<int> bounds, int activeProgram,
                         const juce::String& programName, int hoveredIndex) const;

    // Mini keyboard: 3 octaves (C3-C6). The geometry (3 px inset, 22 white
    // keys, black keys at 0.60 x white width and 0.62 x height) is shared
    // with the editor's hit-test by construction — keep both in step.
    void drawMiniKeyboard(juce::Graphics& g, juce::Rectangle<int> bounds,
                          const juce::MidiKeyboardState& keyState) const;

    // Instruments.
    void drawOscilloscope(juce::Graphics& g, juce::Rectangle<float> bounds,
                          const float* samples, int numSamples) const;
    void drawAdsrDisplay(juce::Graphics& g, juce::Rectangle<float> bounds, const AdsrCurve& env) const;
    void drawIndicatorLamp(juce::Graphics& g, juce::Rectangle<float> bounds, bool lit,
                           juce::Colour colour = juce::Colour(Palette::coral)) const;
    void drawLevelCell(juce::Graphics& g, juce::Rectangle<float> bounds, float level,
                       const juce::String& label) const;

    // juce::LookAndFeel_V4 overrides.
    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPosProportional, float rotaryStartAngle,
                          float rotaryEndAngle, juce::Slider& slider) override;
    void drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPos, float minPos, float maxPos,
                          juce::Slider::SliderStyle style, juce::Slider& slider) override;
    void drawToggleButton(juce::Graphics& g, juce::ToggleButton& button,
                          bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
    void drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& backgroundColour,
                              bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
    void drawButtonText(juce::Graphics& g, juce::TextButton& button,
                        bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
    juce::Font getTextButtonFont(juce::TextButton& button, int buttonHeight) override;
    void drawComboBox(juce::Graphics& g, int width, int height, bool isButtonDown,
                      int buttonX, int buttonY, int buttonW, int buttonH, juce::ComboBox& box) override;
    juce::Font getComboBoxFont(juce::ComboBox& box) override;
    void positionComboBoxText(juce::ComboBox& box, juce::Label& label) override;
    juce::Label* createSliderTextBox(juce::Slider& slider) override;
    void fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor& editor) override;
    void drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor) override;
    juce::Font getLabelFont(juce::Label& label) override;
    juce::Font getPopupMenuFont() override;
    void drawPopupMenuBackground(juce::Graphics& g, int width, int height) override;
    void drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area,
                           bool isSeparator, bool isActive, bool isHighlighted,
                           bool isTicked, bool hasSubMenu,
                           const juce::String& text, const juce::String& shortcutKeyText,
                           const juce::Drawable* icon, const juce::Colour* textColour) override;

private:
    static juce::Point<float> polarPoint(juce::Point<float> centre, float radius, float angleRadians) noexcept;
    static void strokeSine(juce::Graphics& g, juce::Rectangle<float> bounds, float amplitudeScale = 1.0f,
                           int cycles = 1);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WelleLookAndFeel)
};
