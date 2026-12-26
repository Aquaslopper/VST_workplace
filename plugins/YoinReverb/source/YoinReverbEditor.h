#pragma once

#include "BasePluginEditor.h"
#include "PluginProcessor.h"
#include <array>
#include <memory>
#include <vector>

// Unique YoinReverb layout (plugins/YoinReverb only, shared/ untouched):
// the supplied washi background art, the exact twelve-card strip, and
// controls placed per the supplied layout mock. Built on
// BasePluginEditor(CustomPanel) so the shared preset bar and the
// host right-click context menu (showContextMenuForParameter) apply to
// every knob, slider and card.
class YoinReverbEditor final : public BasePluginEditor
{
public:
    explicit YoinReverbEditor(PluginProcessor& processor);
    ~YoinReverbEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

protected:
    void refreshMeters() override;

private:
    class YoinKnob;
    class YoinHSlider;
    class CardButton;

    struct Placed
    {
        juce::Component* component = nullptr;
        juce::Rectangle<float> design; // coordinates in the 1000x667 design space
    };

    void place(juce::Component* component, juce::Rectangle<float> design);
    juce::Rectangle<int> scaled(float x, float y, float w, float h) const;
    juce::Rectangle<float> scaledF(float x, float y, float w, float h) const;
    void drawPanelTitle(juce::Graphics& g, juce::Rectangle<float> panel,
                        const juce::String& title, const juce::String& subtitle);
    void drawHexDiagram(juce::Graphics& g, juce::Rectangle<float> area);

    PluginProcessor& proc_;
    juce::Image background_;
    juce::Image cardsStrip_;

    std::vector<std::unique_ptr<YoinKnob>> knobs_;
    std::vector<std::unique_ptr<YoinHSlider>> hsliders_;
    std::array<std::unique_ptr<CardButton>, 12> cardButtons_;
    std::vector<Placed> placed_;
    int lastCard_ = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(YoinReverbEditor)
};
