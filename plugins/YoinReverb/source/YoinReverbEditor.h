#pragma once

#include "BasePluginEditor.h"
#include <array>
#include <memory>
#include <vector>

// Custom YoinReverb editor (explicitly requested unique design) built on the
// shared BasePluginEditor CustomPanel base: it keeps the shared
// HardwareLookAndFeel, fonts, 30 Hz message-thread refresh timer, and the
// DAW right-click context menu (host menu + Reset to Default) for every
// control. All layout/art lives inside plugins/YoinReverb.
class YoinReverbEditor final : public BasePluginEditor
{
public:
    explicit YoinReverbEditor(juce::AudioProcessor& processor);
    ~YoinReverbEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

protected:
    void refreshMeters() override;

private:
    class BoundSlider;
    class CardStrip;

    juce::AudioProcessorParameter* findParam(const juce::String& id);
    void placeKnob(const juce::String& id, const juce::String& label,
                   juce::Rectangle<int> bounds, int labelMode);
    void placeLinear(const juce::String& id, const juce::String& label,
                     juce::Rectangle<int> bounds, int labelMode,
                     const juce::String& leftEnd = {}, const juce::String& rightEnd = {});
    void updateReadout(juce::AudioProcessorParameter& param);
    void updateCardReadout();

    juce::Image backgroundImage;
    juce::Image fdnDiagram;
    std::array<juce::Image, 12> cardImages;
    juce::StringArray cardNames;

    std::vector<std::unique_ptr<BoundSlider>> controls;
    std::unique_ptr<CardStrip> cardStrip;
    juce::Label valueLabel;
    juce::Label cardLabel;
    juce::AudioProcessorParameter* cardParameter = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(YoinReverbEditor)
};
