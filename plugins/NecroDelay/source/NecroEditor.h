#pragma once

#include "BasePluginEditor.h"
#include "PluginProcessor.h"

// Bone-and-chrome knobs with a sickly green value arc, drawn over the shared panel controls.
class NecroLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPosProportional, float rotaryStartAngle, float rotaryEndAngle,
                          juce::Slider& slider) override;
};

class NecroEditor final : public BasePluginEditor
{
public:
    explicit NecroEditor(PluginProcessor& processor);
    ~NecroEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    static void paintArtwork(juce::Graphics& g, int width, int height);

    NecroLookAndFeel necroLook;
    juce::Image artwork;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NecroEditor)
};
