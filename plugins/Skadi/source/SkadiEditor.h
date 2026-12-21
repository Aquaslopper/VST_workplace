#pragma once

#include "BasePluginEditor.h"
#include <memory>
#include <utility>
#include <vector>

class PluginProcessor;

// SKADI custom layout built on BasePluginEditor(CustomPanel{}).
// All controls, ornament and panels live strictly inside plugins/Skadi;
// shared/ (BasePluginEditor, HardwareLookAndFeel) stays untouched.
class SkadiEditor final : public BasePluginEditor
{
public:
    explicit SkadiEditor(juce::AudioProcessor& proc);
    ~SkadiEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

protected:
    void refreshMeters() override;

private:
    enum class Kind { Knob, Fader, Lever };

    class SkadiControl;
    class LitSwitch;
    class LampToggle;
    class LampRadio;
    class LedStrip;
    class Stepper;
    class WaveDisplay;
    class WheelControl;
    class MeterColumn;

    juce::AudioProcessorParameter* findParam(const juce::String& id) const;

    void placeKnob(const juce::String& id, const juce::String& label, juce::Rectangle<int> bounds,
                   HardwareLookAndFeel::Knob style = HardwareLookAndFeel::Knob::PointerBlack);
    void placeFader(const juce::String& id, const juce::String& label, juce::Rectangle<int> bounds);
    void placeLever(const juce::String& id, const juce::String& label, juce::Rectangle<int> bounds);
    void placeSwitch(const juce::String& id, const juce::String& text, juce::Rectangle<int> bounds);
    void placeLamp(const juce::String& id, const juce::String& label, juce::Rectangle<int> bounds);
    void placeRadio(const juce::String& id, const juce::StringArray& words,
                    juce::Rectangle<int> bounds, bool vertical);
    void placeStrip(const std::vector<std::pair<juce::String, juce::String>>& cells,
                    juce::Rectangle<int> bounds, bool bipolarLast = false);
    void placeStepper(const juce::String& id, juce::Rectangle<int> bounds);

    void layoutAll();
    void drawOrnament(juce::Graphics& g);
    void drawPillar(juce::Graphics& g, juce::Rectangle<int> area);
    void drawArch(juce::Graphics& g, juce::Rectangle<int> area);
    void drawPlaque(juce::Graphics& g, juce::Rectangle<int> area, const juce::String& text, float fontSize);
    void drawModuleFrame(juce::Graphics& g, juce::Rectangle<int> area);
    void drawGoldTitle(juce::Graphics& g, const juce::String& text, juce::Rectangle<int> area, float fontSize);
    void drawMiniTab(juce::Graphics& g, const juce::String& text, juce::Rectangle<int> area);
    void drawSweeper(juce::Graphics& g, juce::Rectangle<int> area, juce::AudioProcessorParameter& sweep);
    void drawSnowflakes(juce::Graphics& g);

    PluginProcessor& skadi;
    juce::Image medallion;
    juce::Component* basePresetBar = nullptr;

    std::vector<std::unique_ptr<SkadiControl>> controls;
    std::vector<std::unique_ptr<LitSwitch>> switches;
    std::vector<std::unique_ptr<LampToggle>> lamps;
    std::vector<std::unique_ptr<LampRadio>> radios;
    std::vector<std::unique_ptr<LedStrip>> strips;
    std::vector<std::unique_ptr<Stepper>> steppers;
    std::vector<std::unique_ptr<WaveDisplay>> waves;
    std::vector<std::unique_ptr<WheelControl>> wheels;
    std::unique_ptr<MeterColumn> meters;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SkadiEditor)
};
