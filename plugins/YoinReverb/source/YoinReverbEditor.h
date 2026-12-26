#pragma once

#include "BasePluginEditor.h"
#include "PluginProcessor.h"

#include <functional>
#include <memory>
#include <vector>

// Custom YoinReverb editor (unique <PluginName>Editor design): the supplied
// background artwork, the exact twelve cards, and the layout from the
// supplied template. Every control routes right-clicks through the shared
// BasePluginEditor host context menu so DAW parameter menus work everywhere.
class YoinReverbEditor final : public BasePluginEditor
{
public:
    explicit YoinReverbEditor(PluginProcessor& processor);
    ~YoinReverbEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void refreshMeters() override;

    // Used by the nested control components (defined in the .cpp) for the
    // shared right-click parameter context menu.
    void showParameterContextMenu(juce::AudioProcessorParameter& param, juce::Component& target);

private:
    class ParamControl;
    class CardStrip;
    class FdnDiagram;

    juce::AudioParameterFloat* findParam(const char* id);
    void addRotary(const char* id, juce::Rectangle<int> bounds);
    void addLinear(const char* id, juce::Rectangle<int> bounds);
    void addLabel(const juce::String& text, juce::Rectangle<int> bounds, float fontSize, bool bold);
    void layoutControls();

    PluginProcessor& proc;
    juce::Image backgroundImage;
    juce::Image cardsImage;

    std::vector<std::unique_ptr<ParamControl>> controls;
    std::vector<std::unique_ptr<juce::Label>> labels;
    std::unique_ptr<CardStrip> cardStrip;
    std::unique_ptr<FdnDiagram> fdnDiagram;
    juce::TooltipWindow tooltipWindow;
    double displayedCardPos = -1.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(YoinReverbEditor)
};
