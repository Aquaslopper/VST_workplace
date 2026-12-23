#pragma once

#include "BasePluginEditor.h"
#include <memory>
#include <vector>

class PluginProcessor;

// "Echo Echo" panel - mirrors the The Echo layout 1:1 (measured from the
// reference at 1044x320): header with bypass/patch/logo/input meter, six
// title bars (MODE, DELAY, FEEDBACK, COLOR, MODULATION, OUTPUT) over red
// section panels, dark sub-panels for DIFFUSION / FILTER / LFO.
//
// All knobs use the local EchoControl (label BELOW the knob, value shown
// while hovering/dragging - the original device shows no resting values),
// so placeControl() (label above) is intentionally not used.
class EchoEchoEditor final : public BasePluginEditor
{
public:
    explicit EchoEchoEditor (PluginProcessor&);
    ~EchoEchoEditor() override; // out-of-line: nested control types are incomplete here

    void paint (juce::Graphics&) override;
    void resized() override;

protected:
    void refreshMeters() override;

private:
    class EchoControl;
    class DetentSwitch;
    class TrigButton;
    class MiniLatch;
    class BypassLever;

    void placeEcho (const char* id, const juce::String& label, juce::Rectangle<int> cell,
                    HardwareLookAndFeel::Knob style, int knobDiameter);

    PluginProcessor& echoProcessor;

    // Cached param views (owned by the processor's APVTS).
    std::atomic<float>* bypassRaw = nullptr;
    std::atomic<float>* modeRaw   = nullptr;
    std::atomic<float>* rollRaw   = nullptr;
    std::atomic<float>* trigRaw   = nullptr;

    // Custom controls (owned by the component tree via unique_ptr members;
    // destroyed before the base class tears down child components).
    std::unique_ptr<BypassLever>  bypassLever;
    std::unique_ptr<DetentSwitch> modeSwitch;
    std::unique_ptr<DetentSwitch> typeSwitch;
    std::unique_ptr<TrigButton>   trigButton;
    std::unique_ptr<MiniLatch>    keepLatch;
    std::unique_ptr<MiniLatch>    syncLatch;
    std::unique_ptr<MiniLatch>    pingLatch;
    std::unique_ptr<MiniLatch>    diffusionLatch;

    juce::Slider rollSlider;
    juce::Slider panKnob;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> rollAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> panAttachment;

    std::vector<std::unique_ptr<EchoControl>> echoControls; // 30 Hz value sync

    // Meter / roll readout state.
    float displayedPeak = 0.0f;
    bool litGreen = false, litAmber = false, litRed = false;
    int  lastMode = -1;
    juce::String lastRollText;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EchoEchoEditor)
};
