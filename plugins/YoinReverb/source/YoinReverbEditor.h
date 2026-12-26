#pragma once

#include "BasePluginEditor.h"
#include <array>
#include <memory>

class YoinReverbEditor final : public BasePluginEditor
{
public:
    explicit YoinReverbEditor(juce::AudioProcessor& processor);
    ~YoinReverbEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    // Message-thread entry point used by the local slider/card components so
    // their right-click still reaches the DAW host context menu.
    void showParamContextMenu(juce::AudioProcessorParameter& param, juce::Component& target);

protected:
    void refreshMeters() override;

private:
    class ParamSlider;
    class TwelveCards;

    juce::AudioProcessorParameter* findParam(const juce::String& id);

    juce::AudioProcessor& processorRef;
    juce::Image backgroundImage;
    juce::Image cardsImage;
    std::unique_ptr<TwelveCards> cards;
    // early_tone (EDGE-SOFT), damp_high, damp_mid, damp_low.
    std::array<std::unique_ptr<ParamSlider>, 4> sliders;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(YoinReverbEditor)
};
