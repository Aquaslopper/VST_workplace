#pragma once

#include "BasePluginEditor.h"
#include <array>
#include <cmath>
#include <functional>

class PluginProcessor;

// YoinReverb editor: the unique Hanafuda design requested by the task
// (background artwork, horizontal faders and a clickable twelve-card
// strip), built on the shared hardware base. Knobs go through the shared
// ParameterControl (right-click host context menu + double-click return
// inherited); the faders and card strip below follow the same discipline
// and call showContextMenuForParameter on right-click (DAW compatibility).
class YoinReverbEditor final : public BasePluginEditor
{
public:
    explicit YoinReverbEditor(PluginProcessor& processor);
    ~YoinReverbEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

protected:
    void refreshMeters() override;

private:
    // Horizontal hardware fader bound directly to a float parameter:
    // drag gestures bracket begin/endChangeGesture, the mouse wheel wraps
    // a single change in a gesture, double-click returns to default, and
    // right-click opens the host context menu for the parameter.
    class HorizontalFader final : public juce::Slider
    {
    public:
        explicit HorizontalFader(juce::AudioParameterFloat& parameter)
            : juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox),
              param(parameter)
        {
            const auto range = parameter.getNormalisableRange();
            setRange(static_cast<double>(range.start),
                     static_cast<double>(range.end),
                     static_cast<double>(range.interval));
            setValue(static_cast<double>(parameter.get()), juce::dontSendNotification);
            setMouseDragSensitivity(180);
            setScrollWheelEnabled(true);

            onValueChange = [this]
            {
                const float normalised = param.convertTo0to1(static_cast<float>(getValue()));
                if (dragging)
                {
                    param.setValueNotifyingHost(normalised);
                }
                else
                {
                    param.beginChangeGesture();
                    param.setValueNotifyingHost(normalised);
                    param.endChangeGesture();
                }
            };
            onDragStart = [this]
            {
                dragging = true;
                param.beginChangeGesture();
            };
            onDragEnd = [this]
            {
                dragging = false;
                param.endChangeGesture();
            };
        }

        void setRightClickCallback(std::function<void()> callback)
        {
            rightClickCallback = std::move(callback);
        }

        void mouseDown(const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu())
            {
                if (rightClickCallback)
                    rightClickCallback();
                return;
            }
            juce::Slider::mouseDown(e);
        }

        void mouseDoubleClick(const juce::MouseEvent&) override
        {
            // getDefaultValue() is private on AudioParameterFloat; go through the base.
            const juce::AudioProcessorParameter& baseParam = param;
            param.beginChangeGesture();
            param.setValueNotifyingHost(baseParam.getDefaultValue());
            param.endChangeGesture();
            setValue(static_cast<double>(param.get()), juce::dontSendNotification);
        }

        // Called from the editor's 30 Hz timer; never fights an active drag.
        void syncFromParam()
        {
            if (dragging)
                return;
            const double value = static_cast<double>(param.get());
            if (std::abs(value - getValue()) > 1e-9)
                setValue(value, juce::dontSendNotification);
        }

    private:
        juce::AudioParameterFloat& param;
        std::function<void()> rightClickCallback;
        bool dragging = false;
    };

    // The twelve supplied Hanafuda cards, drawn undistorted from the exact
    // supplied strip (189x279 cells). Click selects a card (the `card`
    // parameter), double-click returns to the default card, right-click
    // opens the host context menu for the parameter.
    class CardStrip final : public juce::Component
    {
    public:
        CardStrip(const std::array<juce::Image, 12>& images, int defaultIndex)
            : cardImages(images), defaultCardIndex(defaultIndex)
        {
        }

        void setSelectCallback(std::function<void(int)> callback)
        {
            selectCallback = std::move(callback);
        }

        void setRightClickCallback(std::function<void()> callback)
        {
            rightClickCallback = std::move(callback);
        }

        void setSelectedIndex(int index)
        {
            index = juce::jlimit(0, 11, index);
            if (index != selectedIndex)
            {
                selectedIndex = index;
                repaint();
            }
        }

        int getSelectedIndex() const noexcept { return selectedIndex; }

        void paint(juce::Graphics& g) override
        {
            const auto bounds = getLocalBounds().toFloat();
            const float slotWidth = bounds.getWidth() / 12.0f;
            for (int i = 0; i < 12; ++i)
            {
                const auto& image = cardImages[static_cast<size_t>(i)];
                if (image.isNull())
                    continue;

                // Fit the supplied 189x279 cell without distortion.
                float height = bounds.getHeight() - 8.0f;
                float width = height * (189.0f / 279.0f);
                const float maxWidth = slotWidth - 4.0f;
                if (width > maxWidth)
                {
                    width = maxWidth;
                    height = width * (279.0f / 189.0f);
                }

                const juce::Rectangle<float> cell(
                    static_cast<float>(i) * slotWidth + (slotWidth - width) * 0.5f,
                    (bounds.getHeight() - height) * 0.5f,
                    width, height);
                const auto dest = cell.toNearestInt();
                g.drawImage(image, dest.getX(), dest.getY(), dest.getWidth(), dest.getHeight(),
                            0, 0, image.getWidth(), image.getHeight());

                const bool isSelected = (i == selectedIndex);
                g.setColour(isSelected ? juce::Colour(0xFFC8552A) : juce::Colour(0xFF3A3428));
                g.drawRect(cell, isSelected ? 2.5f : 1.0f);
            }
        }

        void mouseDown(const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu())
            {
                if (rightClickCallback)
                    rightClickCallback();
                return;
            }
            selectCardAt(e.x);
        }

        void mouseDoubleClick(const juce::MouseEvent&) override
        {
            if (defaultCardIndex != selectedIndex)
            {
                selectedIndex = defaultCardIndex;
                if (selectCallback)
                    selectCallback(selectedIndex);
                repaint();
            }
        }

    private:
        void selectCardAt(int x)
        {
            const float slotWidth = static_cast<float>(getWidth()) / 12.0f;
            if (slotWidth <= 0.0f)
                return;
            const int index = juce::jlimit(0, 11, static_cast<int>(static_cast<float>(x) / slotWidth));
            if (index != selectedIndex)
            {
                selectedIndex = index;
                if (selectCallback)
                    selectCallback(index);
                repaint();
            }
        }

        const std::array<juce::Image, 12>& cardImages;
        int defaultCardIndex = 0;
        int selectedIndex = 0;
        std::function<void(int)> selectCallback;
        std::function<void()> rightClickCallback;
    };

    PluginProcessor& processorRef;

    juce::Image backgroundImage;
    std::array<juce::Image, 12> cardImages;

    HorizontalFader edgeFader;
    HorizontalFader dampHighFader;
    HorizontalFader dampMidFader;
    HorizontalFader dampLowFader;
    CardStrip cardStrip;

    const juce::Rectangle<float> meterBounds { 808.0f, 532.0f, 104.0f, 56.0f };

    float displayLevel = 0.0f;
    float lastPaintedLevel = -1.0f;

    void syncControlsFromParameters();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(YoinReverbEditor)
};
