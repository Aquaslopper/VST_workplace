#pragma once

// Headless test stub for shared/source/BasePluginEditor.h.
// It mirrors only the API surface that plugins use from BasePluginEditor so the
// real processor source compiles without the GUI stack (no X11/freetype available
// in this sandbox). None of this code ever runs in the tests: editors are never
// instantiated by the harness.

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <vector>

class BasePluginEditor : public juce::AudioProcessorEditor
{
public:
    enum class Knob { Standard, PointerIvory, PointerBrown, PointerBlack, FlutedSilver, PointerBlue };
    enum class Type { Toggle, Latch, Lamp };
    enum class Finish { Graphite, Ivory, Ochre, Brick, Sage, Slate };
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

    // Minimal stand-in for HardwareLookAndFeel: only the drawing helpers that
    // plugin editors call. Never executed in headless tests.
    struct Theme
    {
        juce::Font makeRegularFont(float) const { return {}; }
        juce::Font makeMediumFont(float) const { return {}; }
        juce::Font makeBoldFont(float) const { return {}; }
        void drawSectionDivider(juce::Graphics&, int, int, int) const {}
        void drawVUMeter(juce::Graphics&, juce::Rectangle<float>, float) const {}
        void drawIndicatorLamp(juce::Graphics&, juce::Rectangle<float>, bool,
                               juce::Colour = juce::Colour(0xFFD9953B)) const {}
    };

protected:
    struct CustomPanel {};
    BasePluginEditor(juce::AudioProcessor& p, CustomPanel) : juce::AudioProcessorEditor(p) {}

    void placeControl(juce::AudioProcessorParameter&, const juce::String&, juce::Rectangle<int>,
                      Knob = Knob::Standard, const SwitchSpec* = nullptr, bool = false) {}
    virtual void refreshMeters() {}
    Theme& hardware() noexcept { return theme; }

private:
    Theme theme;
};
