#pragma once

// Headless test stub for shared/source/BasePluginEditor.h.
// It mirrors only the API surface that plugins use from BasePluginEditor so the
// real processor source compiles without the GUI stack (no X11/freetype available
// in this sandbox). None of this code ever runs in the tests: editors are never
// instantiated by the harness.

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <vector>

class HardwareLookAndFeel : public juce::LookAndFeel_V4
{
public:
    enum class Knob { Standard, PointerIvory, PointerBrown, PointerBlack, FlutedSilver, PointerBlue, SilverRed };
    enum class Finish { Graphite, Ivory, Ochre, Brick, Sage, Slate };
    enum class Glyph { Sine, Triangle, Saw, Square, Noise };

    struct ADSR
    {
        float attack = 0.0f;
        float decay = 0.0f;
        float sustain = 1.0f;
        float release = 0.0f;
        int activeNode = -1;
        float playhead = -1.0f;
    };

    juce::Font makeRegularFont(float) const { return {}; }
    juce::Font makeMediumFont(float) const { return {}; }
    juce::Font makeBoldFont(float) const { return {}; }
    void drawSectionDivider(juce::Graphics&, int, int, int) const {}
    void drawVUMeter(juce::Graphics&, juce::Rectangle<float>, float) const {}
    void drawIndicatorLamp(juce::Graphics&, juce::Rectangle<float>, bool,
                           juce::Colour = juce::Colour(0xFFD9953B)) const {}
    void drawLedButton(juce::Graphics&, juce::Rectangle<float>, bool, bool,
                       juce::Colour = juce::Colour(0xFFE44C35)) const {}
    void drawGlyph(juce::Graphics&, juce::Rectangle<float>, Glyph, bool = false) const {}
    void drawModuleHeader(juce::Graphics&, juce::Rectangle<float>, const juce::String&,
                          Finish = Finish::Graphite, const juce::String& = {},
                          const juce::String& = {}) const {}
    void drawConnector(juce::Graphics&, juce::Point<float>, juce::Point<float>) const {}
    void drawConnector(juce::Graphics&, juce::Point<float>, juce::Point<float>, Glyph) const {}
    void drawBoxButton(juce::Graphics&, juce::Rectangle<float>, const juce::String&, bool, bool,
                       bool = true, bool = false) const {}
    static std::array<juce::Point<float>, 4> adsrNodePoints(juce::Rectangle<float>, const ADSR&) { return {}; }
    static ADSR dragADSRNode(juce::Rectangle<float>, ADSR env, int, juce::Point<float>) { return env; }
    void drawADSRDisplay(juce::Graphics&, juce::Rectangle<float>, const ADSR&) const {}
};

class BasePluginEditor : public juce::AudioProcessorEditor
{
public:
    using Knob = HardwareLookAndFeel::Knob;
    using Finish = HardwareLookAndFeel::Finish;
    using Theme = HardwareLookAndFeel;
    enum class Type { Toggle, Latch, Lamp };
    struct SwitchSpec
    {
        juce::String id;
        Type type;
        Finish finish = Finish::Graphite;
    };
    struct KnobSpec
    {
        juce::String id;
        Knob style;
        int diameter = 104;
    };

    explicit BasePluginEditor(juce::AudioProcessor& p, const juce::StringArray& = {},
                              const std::vector<SwitchSpec>& = {},
                              const std::atomic<int>* = nullptr,
                              const std::vector<KnobSpec>& = {})
        : juce::AudioProcessorEditor(p) {}

    ~BasePluginEditor() override = default;

    void paint(juce::Graphics&) override {}
    void resized() override {}

protected:
    struct CustomPanel {};
    BasePluginEditor(juce::AudioProcessor& p, CustomPanel) : juce::AudioProcessorEditor(p) {}

    void placeControl(juce::AudioProcessorParameter&, const juce::String&, juce::Rectangle<int>,
                      Knob = Knob::Standard, const SwitchSpec* = nullptr, bool = false) {}
    void setControlEnabled(juce::AudioProcessorParameter&, bool, float = 0.32f) {}
    void setControlDragSensitivity(juce::AudioProcessorParameter&, int) {}
    virtual void refreshMeters() {}
    HardwareLookAndFeel& hardware() noexcept { return theme; }
    void showContextMenuForParameter(juce::AudioProcessorParameter&, juce::Component&) {}

private:
    HardwareLookAndFeel theme;
};
