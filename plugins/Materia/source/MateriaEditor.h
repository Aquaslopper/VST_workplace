#pragma once

#include "BasePluginEditor.h"
#include "PluginProcessor.h"
#include <array>
#include <atomic>
#include <memory>

// Final-Fantasy-VII-inspired custom editor (all art drawn in code; no
// game assets). Built on the shared BasePluginEditor CustomPanel base so
// the repo preset bar, hardware knobs (placeControl) and parameter
// context menus are reused inside hand-drawn FFVII-style windows.
class MateriaEditor final : public BasePluginEditor,
                            private juce::AudioProcessorParameter::Listener
{
public:
    explicit MateriaEditor(PluginProcessor& processor);
    ~MateriaEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void refreshMeters() override;

private:
    void parameterValueChanged(int, float newValue) override;
    void parameterGestureChanged(int, bool) override {}

    void updateSlotEnabled(int slot);
    juce::String hintText(int slot, int type) const;

    PluginProcessor& proc;

    std::array<std::unique_ptr<juce::ComboBox>, PluginProcessor::kNumSlots> orbBoxes;
    std::unique_ptr<juce::Component> limitButton;
    std::array<std::unique_ptr<juce::Component>, 2> linkButtons;

    std::array<std::atomic<bool>, PluginProcessor::kNumSlots> orbDirty {};
    std::array<int, PluginProcessor::kNumSlots> lastType { -1, -1, -1, -1 };
    bool lastLimitActive = false;
    bool lastLimitReady = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MateriaEditor)
};
