#pragma once

#include "BasePluginEditor.h"
#include "PluginProcessor.h"
#include "WelleLookAndFeel.h"
#include <array>

// Welle editor. BasePluginEditor supplies the parameter plumbing (bindings,
// context menus, preset utility) and the shared preset bar: its constructor
// builds a visible PresetBar with the shared HardwareLookAndFeel member,
// and BasePluginEditor::resized() (called from WelleEditor::resized())
// places it in the header whenever the width allows. WelleEditor's
// setLookAndFeel(&welleLookAndFeel) retargets this editor's own drawing
// only; the preset-bar child keeps the HardwareLookAndFeel reference it
// was constructed with. Every other Welle surface -- panel, header, module
// boxes, tide dials, program bank, keyboard, scope, ADSR traces, lamps and
// meters -- is drawn by the standalone WelleLookAndFeel in
// WelleLookAndFeel.{h,cpp}.
class WelleEditor final : public BasePluginEditor
{
public:
    explicit WelleEditor(PluginProcessor& processor);
    ~WelleEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void refreshMeters() override;

private:
    class ProgramBank;
    class MiniKeyboard;

    void placeAllControls();
    void applyControlSkin();
    juce::AudioProcessorParameter* findParam(const juce::String& id);
    float normaliseParam(const char* id);

    PluginProcessor& proc;
    // Declared before the child components so it outlives them.
    WelleLookAndFeel welleLookAndFeel;
    juce::MidiKeyboardState keyboardState;
    std::unique_ptr<ProgramBank> programBank;
    std::unique_ptr<MiniKeyboard> miniKeyboard;

    std::array<float, welle::kScopeSize> scopeSamples {};
    uint32_t displayedVoiceMask = 0;
    float displayedPeakL = 0.0f;
    float displayedPeakR = 0.0f;

    WelleLookAndFeel::AdsrCurve filterAdsr {};
    WelleLookAndFeel::AdsrCurve ampAdsr {};

    static inline const juce::Rectangle<int> kAmpAdsrRect { 334, 374, 184, 84 };
    static inline const juce::Rectangle<int> kFilterEnvAdsrRect { 540, 374, 184, 84 };
    static inline const juce::Rectangle<int> kScopeRect { 36, 392, 276, 48 };
    static inline const juce::Rectangle<int> kVoiceLedRect { 36, 374, 276, 16 };
    static inline const juce::Rectangle<int> kMeterRect { 36, 446, 276, 16 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WelleEditor)
};
