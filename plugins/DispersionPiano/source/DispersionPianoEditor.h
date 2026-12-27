#pragma once

#include "PluginProcessor.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <memory>
#include <vector>

class PianoLookAndFeel;

class DispersionPianoEditor final : public juce::AudioProcessorEditor,
                                    private juce::Timer
{
public:
    explicit DispersionPianoEditor(PluginProcessor& processor);
    ~DispersionPianoEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& e) override;

private:
    class ParamControl;
    class LatchControl;
    class CurveModeBar;
    class ScopeRibbon;
    class KeyboardDeck;
    class ExactValueEditor;

    void timerCallback() override;
    void buildControls();
    void updateHoverStatus(const juce::String& text);
    void refreshPresetLabel();
    void sendSustainState(bool down);
    void sendPanic();

    void showContextMenuForParameter(juce::RangedAudioParameter& param, juce::Component& target);
    void showExactValueCallout(juce::RangedAudioParameter& param, juce::Component& target);
    void showPresetMenu(juce::Component& target);
    void showEditorContextMenu(juce::Component& target);

    PluginProcessor& proc;
    std::unique_ptr<PianoLookAndFeel> pianoLnf;

    // Header chrome controls
    std::unique_ptr<LatchControl> presetButton;
    std::unique_ptr<ScopeRibbon>  scopeRibbon;

    // Module controls
    std::vector<std::unique_ptr<ParamControl>> paramControls;
    std::unique_ptr<CurveModeBar> curveModeBar;
    std::unique_ptr<LatchControl> sustainToggle;
    std::unique_ptr<LatchControl> panicButton;
    std::unique_ptr<LatchControl> octDownButton;
    std::unique_ptr<LatchControl> octUpButton;
    std::unique_ptr<KeyboardDeck> keyboardDeck;
    juce::Component::SafePointer<juce::CallOutBox> activeCallout;

    juce::String hoverText;
    bool sustainDown = false;
    bool lastSeenAudioPedal = false;
    bool sustainPendingUi = false;
    bool sustainPendingTarget = false;
    int displayedOctave = 2; // C2 bottom key for immediate bass growl + mid piano access
    int lastVoiceCount = 0;
    int lastSyncedPreset = -1;

    static constexpr int kWidth  = 1080;
    static constexpr int kHeight = 684;
    static constexpr int kHeaderH = 48;

    static inline const juce::Rectangle<int> kMod1 {  16, 62, 204, 466 }; // I. The Hammer
    static inline const juce::Rectangle<int> kMod2 { 230, 62, 224, 466 }; // II. Stiff Wire
    static inline const juce::Rectangle<int> kMod3 { 464, 62, 198, 466 }; // III. Saturation
    static inline const juce::Rectangle<int> kMod4 { 672, 62, 214, 466 }; // IV. The Wear
    static inline const juce::Rectangle<int> kMod5 { 896, 62, 168, 466 }; // V. Global
    static inline const juce::Rectangle<int> kStatusBar { 16, 534, 1048, 22 };
    static inline const juce::Rectangle<int> kKeyDeck   { 16, 560, 1048, 108 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DispersionPianoEditor)
};
