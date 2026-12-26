#pragma once

#include "BasePluginEditor.h"
#include "PluginProcessor.h"
#include <array>
#include <memory>

class YoinReverbEditor final : public BasePluginEditor
{
public:
    explicit YoinReverbEditor(PluginProcessor& processor);
    ~YoinReverbEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& e) override;
    void refreshMeters() override;

private:
    class WashiLookAndFeel;
    class ParamKnob;
    class ParamSlider;
    class CardStrip;
    class FdnHexVisualizer;

    void showCardContextMenu(int cardIndex, juce::Component& target);
    void showHeaderMenu(juce::Component& target);
    void setHoverReadout(const juce::String& text);
    void setHoveredCard(int cardIndex);
    void syncAllControls();

    PluginProcessor& proc;
    std::unique_ptr<WashiLookAndFeel> washiLnf;

    juce::Image backgroundImage;
    std::array<juce::Image, PluginProcessor::kNumCards> cardImages {};

    // Panel I: Registration Notch
    std::unique_ptr<ParamKnob>   preDelayKnob;
    std::unique_ptr<ParamKnob>   earlyLevelKnob;
    std::unique_ptr<ParamSlider> edgeSoftSlider;

    // Panel II: Bokashi in Code
    std::unique_ptr<ParamKnob>        washKnob;
    std::unique_ptr<ParamKnob>        decayKnob;
    std::unique_ptr<ParamKnob>        sizeKnob;
    std::unique_ptr<FdnHexVisualizer> fdnVisualizer;

    // Panel III: Absorbency of Paper
    std::unique_ptr<ParamSlider> dampHighSlider;
    std::unique_ptr<ParamSlider> dampMidSlider;
    std::unique_ptr<ParamSlider> dampLowSlider;
    std::unique_ptr<ParamKnob>   harmonicsKnob;
    std::unique_ptr<ParamKnob>   modDepthKnob;
    std::unique_ptr<ParamKnob>   modRateKnob;
    std::unique_ptr<ParamKnob>   dryKnob;
    std::unique_ptr<ParamKnob>   wetKnob;

    // Bottom Strip: Twelve Hanafuda Cards + Collage Morph
    std::unique_ptr<CardStrip>   cardStrip;
    std::unique_ptr<ParamSlider> cardMorphSlider;

    std::array<float, PluginProcessor::kNumFdnLines> fdnLevels {};
    juce::String hoverStatus;
    juce::String lastReadoutDigest;
    int hoveredCardIndex = -1;

    static constexpr int kCanvasWidth  = 1000;
    static constexpr int kCanvasHeight = 667;

    // Exact parchment badge/panel bounds measured from assets/background.png
    static inline const juce::Rectangle<int> kTopBadgeRect   {  22,   9,  98,  33 };
    static inline const juce::Rectangle<int> kPanel1Rect     {  92,  89, 263, 404 };
    static inline const juce::Rectangle<int> kPanel2Rect     { 370,  89, 262, 404 };
    static inline const juce::Rectangle<int> kPanel3Rect     { 647,  89, 256, 404 };
    static inline const juce::Rectangle<int> kCardPanelRect  {  81, 508, 839, 106 };
    static inline const juce::Rectangle<int> kBottomBarRect  {  12, 629, 976,  28 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(YoinReverbEditor)
};
