#pragma once

#include "PluginProcessor.h"
#include "HardwareLookAndFeel.h"

#include <memory>
#include <vector>

class YoinReverbEditor final : public juce::AudioProcessorEditor
{
public:
    explicit YoinReverbEditor(PluginProcessor&);
    ~YoinReverbEditor() override;

    void paint(juce::Graphics&) override;

private:
    class CardStrip;

    struct Control
    {
        std::unique_ptr<juce::Slider> slider;
        std::unique_ptr<juce::Label> label;
        std::unique_ptr<juce::SliderParameterAttachment> attachment;
    };

    void addKnob(PluginProcessor::ParamIndex index, juce::Point<int> centre, int radius, juce::Rectangle<int> labelBounds);
    void addSlider(PluginProcessor::ParamIndex index, juce::Rectangle<int> sliderBounds, juce::Rectangle<int> labelBounds);
    void refreshLabel(Control& control, PluginProcessor::ParamIndex index);

    PluginProcessor& processor;
    HardwareLookAndFeel lookAndFeel;
    juce::Image background;
    std::vector<Control> controls;
    std::unique_ptr<CardStrip> cardStrip;
    std::unique_ptr<juce::ParameterAttachment> earlyCardAttachment;
    std::unique_ptr<juce::ParameterAttachment> tailCardAttachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(YoinReverbEditor)
};
