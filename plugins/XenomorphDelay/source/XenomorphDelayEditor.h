#pragma once

#include "PluginProcessor.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>

class GigerLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    GigerLookAndFeel();

    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPosProportional, float rotaryStartAngle,
                          float rotaryEndAngle, juce::Slider& slider) override;
};

class XenomorphDelayEditor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit XenomorphDelayEditor(XenomorphDelayProcessor& processor);
    ~XenomorphDelayEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void timerCallback() override;
    void setupKnob(juce::Slider& slider, juce::Label& label, const juce::String& name, const juce::String& suffix);

    XenomorphDelayProcessor& processor;
    GigerLookAndFeel lookAndFeel;

    juce::Slider timeSlider, feedbackSlider, dampingSlider;
    juce::Slider bioWarpSlider, exoSlider, acidSlider;
    juce::Slider spreadSlider, mixSlider;

    juce::Label timeLabel, feedbackLabel, dampingLabel;
    juce::Label bioWarpLabel, exoLabel, acidLabel;
    juce::Label spreadLabel, mixLabel;

    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    std::unique_ptr<SliderAttachment> timeAttachment, feedbackAttachment, dampingAttachment;
    std::unique_ptr<SliderAttachment> bioWarpAttachment, exoAttachment, acidAttachment;
    std::unique_ptr<SliderAttachment> spreadAttachment, mixAttachment;

    float smoothedMeter = 0.0f;
    float pulsePhase = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(XenomorphDelayEditor)
};
