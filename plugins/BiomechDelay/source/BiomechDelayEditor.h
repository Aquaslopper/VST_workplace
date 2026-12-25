#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <memory>

class BiomechDelayProcessor;

class GigerLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    GigerLookAndFeel();
    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPos, float rotaryStartAngle, float rotaryEndAngle,
                          juce::Slider& slider) override;
    void drawLabel(juce::Graphics& g, juce::Label& label) override;
};

class BiomechDelayEditor final : public juce::AudioProcessorEditor
{
public:
    explicit BiomechDelayEditor(BiomechDelayProcessor& processor);
    ~BiomechDelayEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    struct KnobControl
    {
        juce::Slider slider;
        juce::Label titleLabel;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };

    void drawRibCage(juce::Graphics& g, juce::Rectangle<float> bounds) const;
    void drawSpineConduit(juce::Graphics& g, float x, float topY, float bottomY) const;
    void drawPanelFrame(juce::Graphics& g, juce::Rectangle<float> area, const juce::String& heading) const;

    BiomechDelayProcessor& processor_;
    GigerLookAndFeel lookAndFeel_;

    static constexpr std::size_t kNumKnobs = 10;
    std::array<KnobControl, kNumKnobs> knobs_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BiomechDelayEditor)
};
