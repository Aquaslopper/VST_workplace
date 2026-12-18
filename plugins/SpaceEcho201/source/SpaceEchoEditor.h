#pragma once

#include "HardwareLookAndFeel.h"
#include "PluginProcessor.h"

#include <memory>
#include <vector>

// Custom panel for SpaceEcho201: champagne/silver metal, green and white labelling,
// dark knob caps. The Mode Selector is the large centre knob. Fonts and screws come
// from the shared HardwareLookAndFeel; the knobs are drawn locally.
class SpaceEchoEditor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit SpaceEchoEditor(PluginProcessor&);

    void paint(juce::Graphics&) override;

private:
    class KnobLookAndFeel final : public juce::LookAndFeel_V4
    {
    public:
        void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                              float sliderPosProportional, float rotaryStartAngle,
                              float rotaryEndAngle, juce::Slider&) override;
    };

    struct Control
    {
        juce::RangedAudioParameter* parameter = nullptr;
        juce::Point<int> centre;
        int diameter = 0;
        juce::String label;
        bool isMode = false;
        std::unique_ptr<juce::Slider> slider;
        std::unique_ptr<juce::ParameterAttachment> attachment;
    };

    void timerCallback() override { repaint(); }
    void addControl(PluginProcessor&, const char* paramId, juce::Point<int> centre, int diameter,
                    const juce::String& label, bool isMode);

    HardwareLookAndFeel hardware;
    KnobLookAndFeel knobLook;
    std::vector<Control> controls;
};
