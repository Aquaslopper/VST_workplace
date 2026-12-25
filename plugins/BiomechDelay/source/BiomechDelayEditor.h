#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include <array>

class GigerLookAndFeel : public juce::LookAndFeel_V4
{
public:
    GigerLookAndFeel();
    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPosProportional, float rotaryStartAngle,
                           float rotaryEndAngle, juce::Slider& slider) override;
};

class BiomechDelayEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit BiomechDelayEditor (BiomechDelayAudioProcessor& processor);
    ~BiomechDelayEditor() override;

    void paint (juce::Graphics& g) override;
    void resized() override;

private:
    struct ControlSlot
    {
        juce::AudioParameterFloat* param = nullptr;
        juce::Slider slider;
        juce::Label nameLabel;
        juce::Label valueLabel;
    };

    void setupSlot (int index, juce::AudioParameterFloat* param, const juce::String& shortName);
    void timerCallback() override;
    void drawRibcageBackdrop (juce::Graphics& g, juce::Rectangle<float> bounds) const;
    void drawTrachealTube (juce::Graphics& g, juce::Point<float> a, juce::Point<float> b, float thickness) const;

    BiomechDelayAudioProcessor& processorRef;
    GigerLookAndFeel gigerLnf;
    std::array<ControlSlot, 10> slots;

    float meterSmooth = 0.0f;
    float lfoDisplay = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BiomechDelayEditor)
};
