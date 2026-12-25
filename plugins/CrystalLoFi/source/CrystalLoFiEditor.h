#pragma once

#include "PluginProcessor.h"

#include "HardwareLookAndFeel.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <vector>

// Editor styled as a 1:1 recreation of the NES Final Fantasy I/II menu
// screens: pure black windows with the double white border and corner
// blocks, an all-caps pixel font drawn block by block, the white glove
// cursor on the hovered row, and NES-palette pixel crystals. Everything is
// drawn with vector rectangles at runtime; no artwork or font files are
// shipped. Controls stay native APVTS attachments underneath the drawing.

class CrystalLoFiEditor final : public juce::AudioProcessorEditor,
                                private juce::Timer
{
public:
    explicit CrystalLoFiEditor(CrystalLoFiProcessor& processorToUse);
    ~CrystalLoFiEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class ParamRow final : public juce::Component
    {
    public:
        ParamRow(CrystalLoFiEditor& editorToUse, const juce::String& parameterIdToUse,
                 const juce::String& labelToUse, const juce::String& descriptionToUse);
        ~ParamRow() override;

        void paint(juce::Graphics& g) override;
        void resized() override;
        void mouseEnter(const juce::MouseEvent& event) override;
        void mouseExit(const juce::MouseEvent& event) override;
        void syncIfChanged();

        const juce::String& getLabel() const noexcept { return label; }
        const juce::String& getDescription() const noexcept { return description; }
        const juce::String& getParameterId() const noexcept { return parameterId; }
        bool isHoveredOrDragging() const noexcept { return hovered || dragging; }

    private:
        juce::Rectangle<int> barBounds() const noexcept;
        juce::String getValueText() const;

        CrystalLoFiEditor& editor;
        CrystalLoFiProcessor& processor;
        juce::String parameterId;
        juce::String label;
        juce::String description;

        juce::Slider slider;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
        float lastSyncedValue = -1.0f;
        bool hovered = false;
        bool dragging = false;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ParamRow)
    };

    class ChoiceRow final : public juce::Component
    {
    public:
        ChoiceRow(CrystalLoFiEditor& editorToUse, const juce::String& labelToUse,
                  const juce::String& descriptionToUse);
        ~ChoiceRow() override;

        void paint(juce::Graphics& g) override;
        void mouseDown(const juce::MouseEvent& event) override;
        void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;
        void mouseEnter(const juce::MouseEvent& event) override;
        void mouseExit(const juce::MouseEvent& event) override;
        void syncIfChanged();

        const juce::String& getLabel() const noexcept { return label; }
        const juce::String& getDescription() const noexcept { return description; }
        bool isHoveredOrDragging() const noexcept { return hovered; }

    private:
        void step(int delta);

        CrystalLoFiEditor& editor;
        CrystalLoFiProcessor& processor;
        juce::String label;
        juce::String description;
        int lastIndex = -1;
        bool hovered = false;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ChoiceRow)
    };

    class Keybed final : public juce::Component
    {
    public:
        explicit Keybed(CrystalLoFiEditor& editorToUse);
        ~Keybed() override;

        void paint(juce::Graphics& g) override;
        void mouseDown(const juce::MouseEvent& event) override;
        void mouseDrag(const juce::MouseEvent& event) override;
        void mouseUp(const juce::MouseEvent& event) override;

    private:
        int noteAt(juce::Point<int> position) const noexcept;
        void setMouseNote(int newNote);

        CrystalLoFiEditor& editor;
        CrystalLoFiProcessor& processor;
        int mouseNote = -1;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Keybed)
    };

    void timerCallback() override;
    void selectRow(const void* source, const juce::String& rowLabel, const juce::String& rowDescription,
                   const juce::String& valueText);
    void clearSelectionIf(const void* source);

    CrystalLoFiProcessor& processor;
    HardwareLookAndFeel lookAndFeel;

    std::vector<std::unique_ptr<ParamRow>> rows;
    std::unique_ptr<ChoiceRow> waveRow;
    std::unique_ptr<Keybed> keybed;

    // Window rectangles, kept in sync with resized() for paint() and for the
    // timer's partial repaints.
    juce::Rectangle<int> titleWindow;
    juce::Rectangle<int> oscillatorWindow;
    juce::Rectangle<int> envelopeWindow;
    juce::Rectangle<int> tapeWindow;
    juce::Rectangle<int> messageWindow;
    juce::Rectangle<int> keyboardWindow;
    juce::Rectangle<int> statusArea;

    const void* selectedRow = nullptr;
    juce::String selectedLabel;
    juce::String selectedDescription;
    juce::String selectedValueText;

    int lastShownNote = -2;
    int lastShownVoices = -1;
    int noteMessageTicks = 0;
    float displayedPeak = 0.0f;
    float lastDisplayedPeak = -1.0f;
    int timerTick = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CrystalLoFiEditor)
};
