#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

class PluginProcessor;

#if __has_include("HardwareLookAndFeel.h") && __has_include(<juce_gui_basics/juce_gui_basics.h>)

#include "HardwareLookAndFeel.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <memory>
#include <vector>

class YoinReverbEditor final : public juce::AudioProcessorEditor,
                               private juce::Timer
{
public:
    explicit YoinReverbEditor(PluginProcessor&);
    ~YoinReverbEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

    void showParameterContextMenu(juce::AudioProcessorParameter& param, juce::Component& target);

private:
    class YoinSlider;
    class TwelveCardsComponent;

    void timerCallback() override;
    void drawFdnDiagram(juce::Graphics& g, juce::Rectangle<float> area);

    PluginProcessor& processor;
    HardwareLookAndFeel hardwareLookAndFeel;

    juce::Image backgroundImage;
    juce::Image cardsStripImage;
    std::array<juce::Image, 12> cardImages;

    // Panel 1: Registration Notch
    std::unique_ptr<YoinSlider> preDelaySlider;
    std::unique_ptr<YoinSlider> earlyLevelSlider;
    std::unique_ptr<YoinSlider> earlySoftSlider;
    juce::Label preDelayLabel;
    juce::Label earlyLevelLabel;
    juce::Label edgeLabel;
    juce::Label softLabel;

    // Panel 2: Bokashi in Code
    std::unique_ptr<YoinSlider> washSlider;
    std::unique_ptr<YoinSlider> decaySlider;
    std::unique_ptr<YoinSlider> sizeSlider;
    juce::Label washLabel;
    juce::Label decayLabel;
    juce::Label sizeLabel;

    // Panel 3: Absorbency of Paper
    std::unique_ptr<YoinSlider> dampHighSlider;
    std::unique_ptr<YoinSlider> dampMidSlider;
    std::unique_ptr<YoinSlider> dampLowSlider;
    juce::Label dampHighLabel;
    juce::Label dampMidLabel;
    juce::Label dampLowLabel;

    std::unique_ptr<YoinSlider> harmonicsSlider;
    juce::Label harmonicsLabel;
    juce::Label harmonicsSubLabel;

    std::unique_ptr<YoinSlider> modDepthSlider;
    std::unique_ptr<YoinSlider> modRateSlider;
    juce::Label modHeaderLabel;
    juce::Label modDepthLabel;
    juce::Label modRateLabel;

    std::unique_ptr<YoinSlider> drySlider;
    std::unique_ptr<YoinSlider> wetSlider;
    juce::Label dryLabel;
    juce::Label mixLabel;
    juce::Label wetLabel;

    // Panel 4: The Twelve Cards
    std::unique_ptr<TwelveCardsComponent> twelveCards;

    std::vector<YoinSlider*> allSliders;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(YoinReverbEditor)
};

#else

class YoinReverbEditor final : public juce::AudioProcessorEditor
{
public:
    explicit YoinReverbEditor(PluginProcessor&);
    ~YoinReverbEditor() override = default;
};

#endif
