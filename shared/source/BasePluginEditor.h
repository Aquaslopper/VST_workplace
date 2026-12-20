#pragma once

#include "HardwareLookAndFeel.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <memory>
#include <vector>

class BasePluginEditor : public juce::AudioProcessorEditor,
                               private juce::Timer
{
public:
    using Finish = HardwareLookAndFeel::Finish;
    // Toggle and Latch require two steps. Lamp is read-only and lights at >= 50%.
    enum class Type { Toggle, Latch, Lamp };
    struct SwitchSpec
    {
        juce::String id;
        Type type;
        Finish finish = Finish::Graphite; // Latch cap; the indicator stays amber.
    };

    using Knob = HardwareLookAndFeel::Knob;
    struct KnobSpec
    {
        juce::String id;
        Knob style;
        int diameter = 104; // Includes scale. 40 = mini, 60 = standard, 104 = large.
    };

    // Opt in by parameter ID, e.g. new BasePluginEditor(*this, { "attack", "release" }).
    explicit BasePluginEditor(juce::AudioProcessor& processor, const juce::StringArray& verticalFaderIDs = {},
                              const std::vector<SwitchSpec>& switches = {},
                              const std::atomic<int>* runningStep = nullptr,
                              const std::vector<KnobSpec>& knobs = {});
    ~BasePluginEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

protected:
    // Fixed panels can place the same parameter controls without rebuilding host bindings.
    struct CustomPanel {};
    BasePluginEditor(juce::AudioProcessor&, CustomPanel);
    void placeControl(juce::AudioProcessorParameter&, const juce::String& label, juce::Rectangle<int>,
                      Knob = Knob::Standard, const SwitchSpec* = nullptr, bool verticalFader = false,
                      int knobDiameter = 0);
    void setControlEnabled(juce::AudioProcessorParameter&, bool enabled, float disabledAlpha = 0.32f);
    void setControlDragSensitivity(juce::AudioProcessorParameter&, int pixels);
    void setPanelValueLabelsVisible(bool visible);
    void setDiscretePanelValueLabelsVisible();
    void setPresetBarVisible(bool visible);
    void setPresetBarBounds(juce::Rectangle<int> bounds);
    virtual void refreshMeters() {}
    HardwareLookAndFeel& hardware() noexcept { return lookAndFeel; }
    void showContextMenuForParameter(juce::AudioProcessorParameter& param, juce::Component& target);

private:
    class ParameterControl;
    class PresetBar;

    struct ControlRow
    {
        bool isCompactRow = false;
        int rowHeight = 96;
        int knobWidth = 0;
        std::vector<std::unique_ptr<ParameterControl>> controls;
    };

    struct ColumnSection
    {
        juce::String title;
        int width = 124;
        std::vector<ControlRow> rows;
    };

    void buildControls(const juce::StringArray& verticalFaderIDs, const std::vector<SwitchSpec>& switches,
                       const std::vector<KnobSpec>& knobs);
    void initPresetBar();
    void layoutPresetBar();
    void timerCallback() override;

    HardwareLookAndFeel lookAndFeel;
    std::unique_ptr<PresetBar> presetBar;
    bool presetBarSuppressed = false;
    juce::Rectangle<int> customPresetBounds;
    std::vector<ColumnSection> sections;
    std::vector<std::unique_ptr<ParameterControl>> panelControls;
    int maxSectionHeight = 0;
    // Optional transport lamps aligned with the first parameter row. -1 means stopped.
    const std::atomic<int>* runningStep;
    int displayedStep = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BasePluginEditor)
};
