#pragma once

#include "BasePluginEditor.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>

class PluginProcessor;

class YoinReverbEditor final : public BasePluginEditor
{
public:
    explicit YoinReverbEditor(PluginProcessor& processor);
    ~YoinReverbEditor() override = default;

    void paint(juce::Graphics& g) override;
    void resized() override;

protected:
    void refreshMeters() override;

private:
    class HSliderControl final : public juce::Component,
                                 private juce::AudioProcessorParameter::Listener
    {
    public:
        enum class Mode { Damping, Edge, Mix };

        HSliderControl(YoinReverbEditor& owner, juce::AudioProcessorParameter& parameter,
                       juce::String topLabel, juce::String bottomLeft, juce::String bottomRight, Mode mode);
        ~HSliderControl() override;

        void paint(juce::Graphics& g) override;
        void resized() override;
        void syncIfDirty();

    private:
        class PopupSlider final : public juce::Slider
        {
        public:
            std::function<void(const juce::MouseEvent&)> onRightClick;

            void mouseDown(const juce::MouseEvent& e) override
            {
                if (e.mods.isPopupMenu())
                {
                    if (onRightClick)
                        onRightClick(e);
                    return;
                }
                juce::Slider::mouseDown(e);
            }
        };

        void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
        void parameterGestureChanged(int, bool) override {}

        YoinReverbEditor& owner;
        juce::AudioProcessorParameter& param;
        PopupSlider slider;
        juce::String topLabel;
        juce::String bottomLeft;
        juce::String bottomRight;
        Mode mode;
        std::atomic<bool> dirty { false };
        bool isDragging = false;
    };

    class CardControl final : public juce::Component
    {
    public:
        CardControl(YoinReverbEditor& owner, juce::AudioParameterChoice& parameter, int cardIndex);

        void paint(juce::Graphics& g) override;
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseDrag(const juce::MouseEvent& e) override;

    private:
        void applyIndex(int index);

        YoinReverbEditor& owner;
        juce::AudioParameterChoice& param;
        int cardIndex;
        bool shiftDrag = false;
        int dragStartIndex = 0;
        int dragStartX = 0;
    };

    void showParamContextMenu(juce::AudioProcessorParameter& param, juce::Component& target);
    juce::Font inkFont(float height, bool bold);
    void drawWashiPanel(juce::Graphics& g, juce::Rectangle<float> bounds, std::uint32_t seed) const;
    void drawCardArt(juce::Graphics& g, juce::Rectangle<float> bounds, int index);

    PluginProcessor& processorRef;
    juce::Typeface::Ptr minchoTypeface;

    std::array<std::unique_ptr<HSliderControl>, 5> hSliders;
    std::array<std::unique_ptr<CardControl>, 12> cards;

    const juce::Rectangle<float> roomLabelBounds { 478.0f, 410.0f, 190.0f, 16.0f };

    int lastCardIndex = -1;
    float lastSizeValue = -1.0f;

    static constexpr int kWaveformDisplaySamples = 256;
    std::array<float, kWaveformDisplaySamples> waveformL {};
    std::array<float, kWaveformDisplaySamples> waveformR {};

    // Smoothed per-line telemetry for the 16-hex FDN field (copied from
    // the processor at 30 Hz): RMS level, modulation deviation in samples.
    std::array<float, 16> lineLevelSmooth {}; // PluginProcessor::kNumLines
    std::array<float, 16> lineDevSmooth {};  // PluginProcessor::kNumLines
};
