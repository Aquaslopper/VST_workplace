#pragma once

#include "BasePluginEditor.h"
#include <array>
#include <memory>
#include <utility>
#include <vector>

class PluginProcessor;

// Custom panel layout for YoinReverb (mockup 1:1, reference size 1568 x 1045).
// Built on BasePluginEditor's CustomPanel path: the base preset bar is never laid out,
// and the base popup/timer hooks (showContextMenuForParameter, refreshMeters) are used.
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
    class Control;
    class Toggle;
    class CardTile;
    struct Attachments; // parameter attachments, defined in the .cpp (keeps GUI-only headers out of here)

    static constexpr float kReferenceWidth = 1568.0f;
    static constexpr float kReferenceHeight = 1045.0f;

    Control* addControl(juce::AudioParameterFloat& parameter, bool isDial, juce::Rectangle<float> area);
    void addCardTile(int index);
    void selectCard(int index, bool asCardB);
    void drawPaperPanel(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour paper) const;
    void drawHeader(juce::Graphics& g);
    void drawRegistration(juce::Graphics& g);
    void drawBokashi(juce::Graphics& g);
    void drawPaper(juce::Graphics& g);
    void drawCards(juce::Graphics& g);
    void drawText(juce::Graphics& g, const juce::String& text, juce::Rectangle<float> area, juce::Font font,
                  juce::Colour colour, juce::Justification justification) const;
    juce::Rectangle<int> scaled(juce::Rectangle<float> referenceArea) const;

    PluginProcessor& processorRef;
    juce::ComponentBoundsConstrainer constrainer;
    juce::Image background;
    float scale = 1.0f;

    // Declared before the attachments so the attachments are destroyed first.
    std::vector<std::unique_ptr<juce::Component>> ownedControls;
    std::vector<std::pair<juce::Component*, juce::Rectangle<float>>> placements;
    std::unique_ptr<Attachments> attachments;
    std::array<CardTile*, 12> cardTiles {};

    float displayLevelL = 0.0f;
    float displayLevelR = 0.0f;
    juce::String lastSnapshot;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(YoinReverbEditor)
};
