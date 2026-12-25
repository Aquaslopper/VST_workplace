#pragma once

#include "PluginProcessor.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <memory>
#include <vector>

class HardwareLookAndFeel;

class YoinReverbEditor final : public juce::AudioProcessorEditor,
                               private juce::Timer
{
public:
    explicit YoinReverbEditor(PluginProcessor& processor);
    ~YoinReverbEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& e) override;

private:
    class YoinKnob;
    class YoinSlider;
    class HanafudaCardButton;

    void timerCallback() override;
    void showContextMenuForParameter(juce::AudioProcessorParameter& param, juce::Component& target);
    void showPresetMenu();
    void toggleAB();
    void applyCardPreset(int cardIndex);
    void drawWoodblockStamp(juce::Graphics& g, juce::Rectangle<float> r) const;
    void drawEarlyReflectionsPlot(juce::Graphics& g, juce::Rectangle<float> r) const;
    void drawHadamardDiagram(juce::Graphics& g, juce::Rectangle<float> r) const;
    void drawTailWaveDisplay(juce::Graphics& g, juce::Rectangle<float> r) const;
    void drawInkHalo(juce::Graphics& g, juce::Point<float> centre, float radius) const;
    void drawInkDrop(juce::Graphics& g, float cx, float cy, float size) const;
    void drawCherrySprig(juce::Graphics& g, juce::Rectangle<float> r) const;

    PluginProcessor& processorRef;
    std::unique_ptr<HardwareLookAndFeel> lookAndFeel;
    juce::Image bgImage;

    // Rotary knobs
    std::unique_ptr<YoinKnob> preDelayKnob;
    std::unique_ptr<YoinKnob> earlyLevelKnob;
    std::unique_ptr<YoinKnob> washKnob;
    std::unique_ptr<YoinKnob> decayKnob;
    std::unique_ptr<YoinKnob> sizeKnob;
    std::unique_ptr<YoinKnob> pigmentKnob;
    std::unique_ptr<YoinKnob> modDepthKnob;
    std::unique_ptr<YoinKnob> modRateKnob;

    // Horizontal sliders
    std::unique_ptr<YoinSlider> edgeSlider;
    std::unique_ptr<YoinSlider> dampHighSlider;
    std::unique_ptr<YoinSlider> dampMidSlider;
    std::unique_ptr<YoinSlider> dampLowSlider;
    std::unique_ptr<YoinSlider> mixSlider;

    // Twelve Hanafuda cards
    std::array<std::unique_ptr<HanafudaCardButton>, PluginProcessor::kNumCards> cardButtons;

    // Top bar interactive zones
    juce::Rectangle<int> presetBoxBounds;
    juce::Rectangle<int> abButtonBounds;
    juce::Rectangle<int> folderButtonBounds;
    juce::Rectangle<int> powerButtonBounds;

    // A/B state storage (message thread only)
    bool isSlotB = false;
    juce::MemoryBlock stateA;
    juce::MemoryBlock stateB;
    juce::String currentPresetName { "Willow in Rain" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(YoinReverbEditor)
};
