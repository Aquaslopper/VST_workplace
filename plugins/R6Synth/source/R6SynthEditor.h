#pragma once

#include "PluginProcessor.h"
#include "HardwareLookAndFeel.h"
#include <array>
#include <memory>

// Parameter controls reserve popup clicks for the host's parameter menu.
template <typename Base>
class R6ParameterControl : public Base
{
public:
    using Base::Base;
    std::function<void()> onParameterPopup;
    void mouseDown(const juce::MouseEvent& e) override
    {
        popupClick = e.mods.isPopupMenu() && static_cast<bool>(onParameterPopup);
        if (popupClick) { onParameterPopup(); return; }
        Base::mouseDown(e);
    }
    void mouseUp(const juce::MouseEvent& e) override
    {
        if (!popupClick) Base::mouseUp(e);
        popupClick = false;
    }
private:
    bool popupClick = false;
};

// Racing-styled LookAndFeel for the R6 editor: amber value arcs on glossy
// black knobs, beveled gradient buttons (active = blazing red), recessed
// navy combo boxes with solid arrowheads and dark LCD slider readouts.
// HardwareLookAndFeel is final, so this derives from LookAndFeel_V4 and
// delegates the shared Satoshi fonts to a HardwareLookAndFeel instance.
// Implemented in R6SynthEditor.cpp.
class RacingLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    explicit RacingLookAndFeel(HardwareLookAndFeel& hardwareToUse);
    juce::Font getTextButtonFont(juce::TextButton&, int buttonHeight) override;
    void drawButtonText(juce::Graphics&, juce::TextButton&, bool shouldDrawButtonAsHighlighted,
                        bool shouldDrawButtonAsDown) override;
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour& backgroundColour,
                              bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
    void drawComboBox(juce::Graphics&, int width, int height, bool isButtonDown,
                      int buttonX, int buttonY, int buttonW, int buttonH, juce::ComboBox&) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override;
    void positionComboBoxText(juce::ComboBox&, juce::Label&) override;
    juce::Label* createSliderTextBox(juce::Slider&) override;
    void fillTextEditorBackground(juce::Graphics&, int width, int height, juce::TextEditor&) override;
    void drawTextEditorOutline(juce::Graphics&, int width, int height, juce::TextEditor&) override;
    void drawRotarySlider(juce::Graphics&, int x, int y, int width, int height,
                          float sliderPosProportional, float rotaryStartAngle,
                          float rotaryEndAngle, juce::Slider&) override;
    void drawLinearSlider(juce::Graphics&, int x, int y, int width, int height,
                          float sliderPos, float minSliderPos, float maxSliderPos,
                          juce::Slider::SliderStyle, juce::Slider&) override;
    juce::Font getPopupMenuFont() override;
    void drawPopupMenuBackground(juce::Graphics&, int width, int height) override;
    void drawPopupMenuItem(juce::Graphics&, const juce::Rectangle<int>& area,
                           bool isSeparator, bool isActive, bool isHighlighted,
                           bool isTicked, bool hasSubMenu,
                           const juce::String& text, const juce::String& shortcutKeyText,
                           const juce::Drawable* icon, const juce::Colour* textColour) override;

private:
    HardwareLookAndFeel& hardware;
};

// Dedicated R6 editor. Restyled to the Ridge Racer concept in design/R6.png
// (see design/Audit.md): beveled metallic-blue panels, slanted racing ribbons,
// amber-arc knobs, an always-visible Mod Matrix, Master back in the Mixer,
// a labelled Global dropdown grid and the checkered footer strip. All controls
// keep their original APVTS attachments and parameter IDs.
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
        R6ParameterControl<juce::Slider> slider;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };
    // labelAbove: name over the knob (osc/filter strips). labelAbove=false: name
    // under the knob (filter section in the concept, envelopes, macros).
    void addControl(Control&, const juce::String& parameterId, const juce::String& label, juce::Component* parent = nullptr,
                    int textBoxWidth = 52, bool labelAbove = true, bool showTextBox = true);
    static void placeControl(Control&, juce::Rectangle<int> area, bool labelAbove = true);
    template <typename T> void bindPopup(R6ParameterControl<T>& control, const juce::String& id)
    {
        control.onParameterPopup = [this, &control, id] { showParameterMenu(id, control); };
    }
    void showParameterMenu(const juce::String&, juce::Component&);
    void styleLabel(juce::Label&, const juce::String& text, juce::Component* parent = nullptr);
    void updateEnvelopeSelection();
    void layoutEnvelopeControls();
    void setSection(int index);
    void refreshRoutes();
    void removeRoute(int);
    void setParameter(const juce::String&, float);
    void showPresetBrowser();
    void browsePreset();
    void savePreset(bool saveAs);
    void loadPreset(const juce::File&);
    void loadStockPreset(int);
    void stepPreset(int);
    void initialisePreset();
    void switchSlot(int);
    void updatePresetDisplay();
    void timerCallback() override;

    // Small waveform / filter-curve glyph drawn inside a ComboBox. The combo's
    // text is indented by the LookAndFeel (see positionComboBoxText) so the
    // glyph and the item name never collide.
    struct GlyphOverlay final : public juce::Component
    {
        enum class Kind { waveform, filterSlope, lfoShape };
        GlyphOverlay(Kind kindToUse, juce::ComboBox& comboToUse) : kind(kindToUse), combo(comboToUse)
        {
            setInterceptsMouseClicks(false, false);
        }
        void paint(juce::Graphics&) override;
        Kind kind;
        juce::ComboBox& combo;
    };

    R6SynthProcessor& processor;
    HardwareLookAndFeel hardwareLookAndFeel;
    RacingLookAndFeel lookAndFeel { hardwareLookAndFeel };
    juce::Image header;
    juce::Image backgroundPlate; // supplied background artwork (banner opening + footer baked in)
    juce::TextButton browseButton { "BROWSER" }, previousButton { "<" }, nextButton { ">" }, favoriteButton;
    juce::TextButton saveButton { "SAVE" }, saveAsButton { "SAVE AS" }, initButton { "INIT" };
    juce::TextButton undoButton { "UNDO" }, redoButton { "REDO" }, compareButton { "A/B" }, slotA { "A" }, slotB { "B" };
    juce::Label presetName;
    std::unique_ptr<juce::FileChooser> presetChooser;
    std::unique_ptr<juce::PropertiesFile> favorites;
    juce::File currentPresetFile;
    int currentStockPreset = -1; // index into r6::stockPresets(), or -1 when a file preset (or A/B state) is loaded

    std::array<std::array<Control, 9>, r6::oscillatorCount> oscillatorControls;
    std::array<juce::Label, r6::oscillatorCount> waveformLabels;
    juce::Component envelopePage, lfoPage, macroPage, matrixPage;
    std::array<juce::TextButton, 3> sectionTabs;
    int selectedSection = 0;
    struct EnvelopeGraph final : public juce::Component
    {
        explicit EnvelopeGraph(R6SynthEditor& editor) : owner(editor) {}
        void paint(juce::Graphics&) override;
        R6SynthEditor& owner;
    };
    EnvelopeGraph envelopeGraph { *this };
    std::array<juce::TextButton, 4> envelopeTabs;
    int selectedEnvelope = 0;
    int lastEnvelopeMode = -1;
    juce::Label envelopeModeLabel;
    std::array<R6ParameterControl<juce::ComboBox>, 4> envelopeModes;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>, 4> envelopeModeAttachments;
    std::array<std::array<Control, 5>, 4> envelopeControls;
    std::array<std::array<Control, 2>, r6::lfoCount> lfoControls;
    std::array<juce::Label, r6::lfoCount> lfoTitleLabels;
    std::array<juce::Label, r6::lfoCount> lfoShapeLabels;
    std::array<R6ParameterControl<juce::ComboBox>, r6::lfoCount> lfoShapes;
    std::array<R6ParameterControl<juce::TextButton>, r6::lfoCount> lfoSyncs;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>, r6::lfoCount> lfoShapeAttachments;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, r6::lfoCount> lfoSyncAttachments;
    std::array<Control, r6::macroCount> macroControls;
    std::array<Control, r6::routeCount> routeAmounts;
    std::array<R6ParameterControl<juce::ComboBox>, r6::routeCount> routeSources, routeDestinations;
    std::array<juce::TextButton, r6::routeCount> routeRemove;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>, r6::routeCount> routeSourceAttachments, routeDestinationAttachments;
    R6ParameterControl<juce::TextButton> addRoute { "+" };
    juce::TextButton previousRoutePage { "<" }, nextRoutePage { ">" };
    juce::Label routePageLabel, routeSourceLabel, routeAmountLabel, routeDestinationLabel;
    int lastRouteCount = -1;
    int routePageOffset = 0;
    std::array<Control, r6::oscillatorCount> mixerControls;
    std::array<R6ParameterControl<juce::ComboBox>, r6::oscillatorCount> filterModes;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>, r6::oscillatorCount> filterModeAttachments;
    std::array<R6ParameterControl<juce::TextButton>, r6::oscillatorCount> filterBypassButtons;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, r6::oscillatorCount> filterBypassAttachments;
    std::array<R6ParameterControl<juce::TextButton>, r6::oscillatorCount> muteButtons, soloButtons;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, r6::oscillatorCount> muteAttachments, soloAttachments;
    float displayedPeakLeft = 0.0f, displayedPeakRight = 0.0f;
    std::array<R6ParameterControl<juce::ComboBox>, r6::oscillatorCount> waveforms;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>, r6::oscillatorCount> waveformAttachments;
    std::array<std::unique_ptr<GlyphOverlay>, r6::oscillatorCount> waveformGlyphs, filterGlyphs;
    std::array<std::unique_ptr<GlyphOverlay>, r6::lfoCount> lfoGlyphs;
    Control master, glideControl, detuneControl, spreadControl;
    R6ParameterControl<juce::ComboBox> voiceMode, glideMode, polyphony, transposeBox, bendBox, unisonBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> voiceModeAttachment, glideModeAttachment,
        polyphonyAttachment, transposeAttachment, bendAttachment, unisonAttachment;
    juce::Label polyphonyLabel, voiceModeLabel, bendLabel, transposeLabel, glideModeLabel, unisonLabel;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(R6SynthEditor)
};
