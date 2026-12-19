#pragma once

#include "BasePluginEditor.h"
#include "PluginProcessor.h"
#include <array>

class Prophet5Editor final : public BasePluginEditor
{
public:
    explicit Prophet5Editor(PluginProcessor& processor);
    ~Prophet5Editor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void refreshMeters() override;

private:
    class ProgramBank;
    class MiniKeyboard;

    void placeAllControls();
    static float normaliseParam(juce::AudioProcessorParameter* param);

    PluginProcessor& proc;
    std::unique_ptr<ProgramBank> programBank;
    std::unique_ptr<MiniKeyboard> miniKeyboard;

    std::array<float, prophet5::kScopeSize> scopeSamples {};
    std::array<float, prophet5::kScopeSize> lastScopeSamples {};
    uint32_t displayedVoiceMask = 0;
    uint32_t lastVoiceMask = 0;
    int lastProgramIndex = -1;
    uint64_t lastHostNoteLo = 0;
    uint64_t lastHostNoteHi = 0;
    bool metersInitialized = false;

    HardwareLookAndFeel::ADSR filterAdsr {};
    HardwareLookAndFeel::ADSR ampAdsr {};
    HardwareLookAndFeel::ADSR lastFilterAdsr {};
    HardwareLookAndFeel::ADSR lastAmpAdsr {};

    static inline const juce::Rectangle<int> kFilterAdsrRect { 464, 300, 72, 66 };
    static inline const juce::Rectangle<int> kAmpAdsrRect    { 698, 300, 72, 66 };
    static inline const juce::Rectangle<int> kScopeRect      { 916, 414, 66, 52 };
    static inline const juce::Rectangle<int> kVoiceLedRect   { 914, 390, 70, 20 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Prophet5Editor)
};
