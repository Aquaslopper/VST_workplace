#pragma once

#include "BasePluginEditor.h"
#include <memory>

class PluginProcessor;

// Custom panel built on BasePluginEditor(CustomPanel{}): the shared
// hardware panel, header, preset bar and knob controls stay intact;
// the vowel pad, formant-response curve and meters are Mundwerk's own.
class MundwerkEditor final : public BasePluginEditor
{
public:
    explicit MundwerkEditor(juce::AudioProcessor& processor);
    ~MundwerkEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

protected:
    void refreshMeters() override;

private:
    class VowelPad final : public juce::Component
    {
    public:
        VowelPad(PluginProcessor& processor, HardwareLookAndFeel& look,
                 juce::AudioParameterFloat* front, juce::AudioParameterFloat* open);

        void paint(juce::Graphics& g) override;
        void mouseDown(const juce::MouseEvent& event) override;
        void mouseDrag(const juce::MouseEvent& event) override;
        void mouseUp(const juce::MouseEvent& event) override;

    private:
        juce::Rectangle<float> plotBounds() const noexcept;
        void setFromPosition(juce::Point<float> position);

        PluginProcessor& processor;
        HardwareLookAndFeel& lookAndFeel;
        juce::AudioParameterFloat* frontParam = nullptr;
        juce::AudioParameterFloat* openParam = nullptr;
        bool dragging = false;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VowelPad)
    };

    juce::AudioParameterFloat* findFloatParam(const juce::String& id);
    void drawFormantResponse(juce::Graphics& g);
    bool curveParamsChanged() noexcept;

    PluginProcessor& mundwerkProcessor;
    std::unique_ptr<VowelPad> vowelPad;

    juce::AudioParameterFloat* frontParam = nullptr;
    juce::AudioParameterFloat* openParam = nullptr;
    juce::AudioParameterFloat* shiftParam = nullptr;
    juce::AudioParameterFloat* resonanceParam = nullptr;

    float inDisplay = 0.0f;
    float outDisplay = 0.0f;

    double curveFront = -1.0;
    double curveOpen = -1.0;
    double curveShift = 0.0;
    double curveQ = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MundwerkEditor)
};
