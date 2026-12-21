#pragma once

#include "PluginProcessor.h"
#include "HardwareLookAndFeel.h"
#include <array>
#include <memory>

// Dedicated R6 editor. It exposes the controls implemented by the current engine.
class R6SynthEditor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit R6SynthEditor(R6SynthProcessor&);
    ~R6SynthEditor() override;
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    struct Control
    {
        juce::Label label;
        juce::Slider slider;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };
    void addControl(Control&, const juce::String& parameterId, const juce::String& label, juce::Component* parent = nullptr);
    void updateEnvelopeSelection();
    void refreshRoutes();
    void removeRoute(int);
    void setParameter(const juce::String&, float);
    void showPresetBrowser();
    void browsePreset();
    void savePreset(bool saveAs);
    void loadPreset(const juce::File&);
    void stepPreset(int);
    void initialisePreset();
    void switchSlot(int);
    void updatePresetDisplay();
    static void placeControl(Control&, juce::Rectangle<int>);
    void timerCallback() override;

    R6SynthProcessor& processor;
    HardwareLookAndFeel lookAndFeel;
    juce::Image header;
    juce::TextButton browseButton { "BROWSER" }, previousButton { "<" }, nextButton { ">" }, favoriteButton { "*" };
    juce::TextButton saveButton { "SAVE" }, saveAsButton { "SAVE AS" }, initButton { "INIT" };
    juce::TextButton undoButton { "UNDO" }, redoButton { "REDO" }, compareButton { "A/B" }, slotA { "A" }, slotB { "B" };
    juce::Label presetName;
    std::unique_ptr<juce::FileChooser> presetChooser;
    std::unique_ptr<juce::PropertiesFile> favorites;
    juce::File currentPresetFile;

    std::array<std::array<Control, 9>, r6::oscillatorCount> oscillatorControls;
    juce::Component envelopePage, lfoPage, macroPage, matrixPage;
    juce::TabbedComponent modulationTabs { juce::TabbedButtonBar::TabsAtTop };
    struct EnvelopeGraph final : public juce::Component
    {
        explicit EnvelopeGraph(R6SynthEditor& editor) : owner(editor) {}
        void paint(juce::Graphics&) override;
        R6SynthEditor& owner;
    };
    EnvelopeGraph envelopeGraph { *this };
    std::array<juce::TextButton, 4> envelopeTabs;
    int selectedEnvelope = 0;
    std::array<juce::ComboBox, 4> envelopeModes;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>, 4> envelopeModeAttachments;
    std::array<std::array<Control, 5>, 4> envelopeControls;
    std::array<std::array<Control, 2>, r6::lfoCount> lfoControls;
    std::array<juce::ComboBox, r6::lfoCount> lfoShapes;
    std::array<juce::TextButton, r6::lfoCount> lfoSyncs;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>, r6::lfoCount> lfoShapeAttachments;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, r6::lfoCount> lfoSyncAttachments;
    std::array<Control, r6::macroCount> macroControls;
    std::array<Control, r6::routeCount> routeAmounts;
    std::array<juce::ComboBox, r6::routeCount> routeSources, routeDestinations;
    std::array<juce::TextButton, r6::routeCount> routeRemove;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>, r6::routeCount> routeSourceAttachments, routeDestinationAttachments;
    juce::TextButton addRoute { "+" };
    int lastRouteCount = -1;
    std::array<Control, r6::oscillatorCount> mixerControls;
    std::array<juce::ComboBox, r6::oscillatorCount> filterModes;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>, r6::oscillatorCount> filterModeAttachments;
    std::array<juce::TextButton, r6::oscillatorCount> muteButtons, soloButtons;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, r6::oscillatorCount> muteAttachments, soloAttachments;
    float displayedPeak = 0.0f;
    std::array<juce::ComboBox, r6::oscillatorCount> waveforms;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>, r6::oscillatorCount> waveformAttachments;
    Control master, transposeControl, bendControl, glideControl, unisonControl, detuneControl, spreadControl;
    juce::ComboBox voiceMode, glideMode;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> voiceModeAttachment, glideModeAttachment;
    juce::Label polyphonyLabel;
    juce::ComboBox polyphony;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> polyphonyAttachment;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(R6SynthEditor)
};
