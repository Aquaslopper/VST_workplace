#include "J8XEditor.h"
#include "J8XAssets.h"
#include "PluginProcessor.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>

// ===========================================================================
// J8X synthesizer editor
// Isolated inside plugins/J8X/ — shared/ (BasePluginEditor, HardwareLookAndFeel)
// remains completely unmodified.
// ===========================================================================

namespace
{
// Draw in one fixed design coordinate system, scaled uniformly to the
// requested 1600 x 600 editor. This keeps controls and hit targets aligned.
constexpr int kWidth = 1292;
constexpr int kHeight = 497;
constexpr int kWindowWidth = 1600;
constexpr int kWindowHeight = 600;
constexpr float kPanelScale = static_cast<float>(kWindowHeight) / kHeight;
constexpr float kPanelOffsetX = (kWindowWidth - kWidth * kPanelScale) * 0.5f;
constexpr int kFaderHeight = 112;
constexpr int kUpperFaderY = 62;
constexpr int kKeyX = 165, kKeyY = 298, kKeyW = 1002, kKeyH = 196;
constexpr int kKeyFirstNote = 36; // C2
constexpr int kKeyLastNote = 96;  // C7
constexpr int kKeyWhiteCount = 36;
constexpr juce::int64 kMaxPresetBytes = 4 * 1024 * 1024;

struct Sec { int x, w; const char* name; };
constexpr Sec kUpper[] = {
    {0, 120, "LFO"}, {120, 159, "VCO MODULATOR"},
    {279, 155, "VCO-1"}, {434, 204, "VCO-2"},
    {638, 49, "VCO MIX"}, {687, 42, "HPF"},
    {729, 212, "VCF"}, {941, 100, "VCA"},
    {1041, 124, "ENV-1"}, {1165, 127, "ENV-2"}
};

const juce::Colour kLabelColour        { 0xFFD9D4C8 };
const juce::Colour kValueColour        { 0xFFA29D90 };
const juce::Colour kValueHoverColour   { 0xFFE3A145 };

class J8XSlider final : public juce::Slider
{
public:
    explicit J8XSlider(std::function<void()> rightClickCallback)
        : juce::Slider(juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox),
          onRightClick(std::move(rightClickCallback))
    {
        setDoubleClickReturnValue(false, 0.0);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (onRightClick) onRightClick();
            return;
        }
        juce::Slider::mouseDown(e);
    }

private:
    std::function<void()> onRightClick;
};

class J8XToggleSwitch final : public juce::ToggleButton
{
public:
    J8XToggleSwitch(J8XLookAndFeel& look, std::function<void()> rightClickCallback)
        : ui(look), onRightClick(std::move(rightClickCallback))
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        popup = e.mods.isPopupMenu();
        if (popup)
        {
            if (onRightClick) onRightClick();
            return;
        }
        juce::ToggleButton::mouseDown(e);
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (!popup) juce::ToggleButton::mouseUp(e);
        popup = false;
    }

    void paintButton(juce::Graphics& g, bool over, bool) override
    {
        ui.drawToggleLever(g, getLocalBounds().toFloat(), getToggleState(), over);
    }

private:
    J8XLookAndFeel& ui;
    std::function<void()> onRightClick;
    bool popup = false;
};

// Native juce::MidiKeyboardComponent styled to match the Jupiter-8 key bed.
class J8XMidiKeyboard final : public juce::MidiKeyboardComponent
{
public:
    explicit J8XMidiKeyboard(juce::MidiKeyboardState& state)
        : juce::MidiKeyboardComponent(state, juce::MidiKeyboardComponent::horizontalKeyboard)
    {
        setAvailableRange(kKeyFirstNote, kKeyLastNote);
        setLowestVisibleKey(kKeyFirstNote);
        setKeyWidth(static_cast<float>(kKeyW - 6) / static_cast<float>(kKeyWhiteCount));
        setBlackNoteLengthProportion(0.62f);
        setBlackNoteWidthProportion(0.68f);
        setScrollButtonsVisible(false);
        setOctaveForMiddleC(4);
        setVelocity(1.0f, true);
        setWantsKeyboardFocus(false);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

protected:
    void drawWhiteNote(int, juce::Graphics& g, juce::Rectangle<float> area,
                       bool isDown, bool isOver, juce::Colour, juce::Colour) override
    {
        const auto kr = area.reduced(0.5f, 0.0f);
        const auto topCol = isDown ? juce::Colour(0xFFE3A145)
                          : isOver ? juce::Colour(0xFFFFFCF3)
                                   : juce::Colour(0xFFF6F3EA);
        const auto botCol = isDown ? juce::Colour(0xFFB37424)
                                   : juce::Colour(0xFFCFC9B8);
        juce::ColourGradient grad(topCol, kr.getCentreX(), kr.getY(),
                                  botCol, kr.getCentreX(), kr.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(kr, 1.5f);

        // Key-lip bevel and ambient occlusion in the inter-key gap.
        g.setColour(juce::Colours::white.withAlpha(0.85f));
        g.drawHorizontalLine(static_cast<int>(kr.getY()) + 1, kr.getX() + 1.0f, kr.getRight() - 1.0f);
        g.setColour(juce::Colour(0xFF8A8578).withAlpha(0.8f));
        g.drawHorizontalLine(static_cast<int>(kr.getBottom()) - 2, kr.getX() + 1.0f, kr.getRight() - 1.0f);
        g.setColour(juce::Colours::black.withAlpha(0.45f));
        g.drawVerticalLine(static_cast<int>(kr.getRight()), kr.getY() + 2.0f, kr.getBottom() - 2.0f);
        g.setColour(juce::Colour(0xFF23211E).withAlpha(0.55f));
        g.drawRoundedRectangle(kr, 1.5f, 0.8f);
    }

    void drawBlackNote(int, juce::Graphics& g, juce::Rectangle<float> area,
                       bool isDown, bool isOver, juce::Colour) override
    {
        // Cast shadow onto the white keys below and to the right.
        g.setColour(juce::Colours::black.withAlpha(0.45f));
        g.fillRoundedRectangle(area.translated(1.5f, 3.0f), 1.5f);

        const auto topCol = isDown ? juce::Colour(0xFFD9953B)
                          : isOver ? juce::Colour(0xFF4A4743)
                                   : juce::Colour(0xFF3A3835);
        const auto botCol = isDown ? juce::Colour(0xFF8C5214)
                                   : juce::Colour(0xFF0A0A0A);
        juce::ColourGradient grad(topCol, area.getCentreX(), area.getY(),
                                  botCol, area.getCentreX(), area.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(area, 1.5f);

        g.setColour(juce::Colours::white.withAlpha(0.22f));
        g.drawHorizontalLine(static_cast<int>(area.getY()) + 1, area.getX() + 1.0f, area.getRight() - 1.0f);
        g.setColour(juce::Colour(0xFF0A0908));
        g.drawRoundedRectangle(area, 1.5f, 0.8f);
    }
};
} // namespace

// ===========================================================================
// J8XLookAndFeel
// ===========================================================================
J8XLookAndFeel::J8XLookAndFeel(HardwareLookAndFeel& base)
    : baseLook(base),
      brandLogo(juce::ImageCache::getFromMemory(J8XAssets::AquaSlopperLogo_png,
                                                J8XAssets::AquaSlopperLogo_pngSize))
{
}

juce::Font J8XLookAndFeel::makeRegularFont(float height) const
{
    return baseLook.makeRegularFont(height);
}

juce::Font J8XLookAndFeel::makeMediumFont(float height) const
{
    return baseLook.makeMediumFont(height);
}

juce::Font J8XLookAndFeel::makeBoldFont(float height) const
{
    return baseLook.makeBoldFont(height);
}

void J8XLookAndFeel::drawHardwarePanel(juce::Graphics& g, juce::Rectangle<int> bounds) const
{
    baseLook.drawHardwarePanel(g, bounds);
}

void J8XLookAndFeel::drawToggleLever(juce::Graphics& g, juce::Rectangle<float> bounds, bool up, bool highlighted) const
{
    baseLook.drawToggleLever(g, bounds, up, highlighted);
}

void J8XLookAndFeel::drawIndicatorLamp(juce::Graphics& g, juce::Rectangle<float> bounds, bool lit,
                                       juce::Colour colour) const
{
    baseLook.drawIndicatorLamp(g, bounds, lit, colour);
}

void J8XLookAndFeel::drawBrandLogo(juce::Graphics& g, juce::Rectangle<float> bounds) const
{
    if (!brandLogo.isValid() || bounds.isEmpty())
        return;

    const float scale = juce::jmin(bounds.getWidth() / static_cast<float>(brandLogo.getWidth()),
                                   bounds.getHeight() / static_cast<float>(brandLogo.getHeight()));
    const auto logoBounds = bounds.withSizeKeepingCentre(
        static_cast<float>(brandLogo.getWidth()) * scale,
        static_cast<float>(brandLogo.getHeight()) * scale);
    g.drawImage(brandLogo, logoBounds);
}

void J8XLookAndFeel::drawJupiterKeyBed(juce::Graphics& g, juce::Rectangle<int> bounds) const
{
    const auto b = bounds.toFloat();
    juce::ColourGradient bed(juce::Colour(0xFF1E1D1A), b.getCentreX(), b.getY(),
                             juce::Colour(0xFF0E0D0B), b.getCentreX(), b.getBottom(), false);
    g.setGradientFill(bed);
    g.fillRoundedRectangle(b, 4.0f);
    g.setColour(juce::Colour(0xFF494741).withAlpha(0.5f));
    g.drawRoundedRectangle(b.reduced(0.5f), 4.0f, 1.0f);

    const float innerX = b.getX() + 3.0f;
    const float innerY = b.getY() + 3.0f;
    const float innerW = b.getWidth() - 6.0f;
    const float feltH = juce::jmin(7.0f, (b.getHeight() - 6.0f) * 0.10f);
    juce::ColourGradient felt(juce::Colour(0xFF3A1210), innerX, innerY,
                              juce::Colour(0xFF0A0A0A), innerX, innerY + feltH, false);
    g.setGradientFill(felt);
    g.fillRect(innerX, innerY, innerW, feltH);
    g.setColour(juce::Colours::black.withAlpha(0.6f));
    g.drawHorizontalLine(static_cast<int>(innerY + feltH), innerX, innerX + innerW);
}

void J8XLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                      float sliderPosProportional, float rotaryStartAngle,
                                      float rotaryEndAngle, juce::Slider& slider)
{
    baseLook.drawRotarySlider(g, x, y, width, height, sliderPosProportional,
                              rotaryStartAngle, rotaryEndAngle, slider);
}

void J8XLookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                                      float sliderPos, float minPos, float maxPos,
                                      juce::Slider::SliderStyle style, juce::Slider& slider)
{
    if (style != juce::Slider::LinearVertical)
    {
        baseLook.drawLinearSlider(g, x, y, width, height, sliderPos, minPos, maxPos, style, slider);
        return;
    }

    // Slim modern teal fader style isolated to J8X.
    const float cx = static_cast<float>(x) + 0.5f * static_cast<float>(width);
    const float top = static_cast<float>(y);
    const float bottom = top + static_cast<float>(height);
    const float handleWidth = juce::jmax(4.0f, juce::jmin(16.0f, static_cast<float>(width) - 4.0f));
    g.setColour(juce::Colour(0xff111c20));
    g.fillRoundedRectangle(cx - 2.0f, top, 4.0f, static_cast<float>(height), 2.0f);
    g.setColour(juce::Colour(0xff38a9a9).withAlpha(0.75f));
    g.fillRoundedRectangle(cx - 1.0f, sliderPos, 2.0f, juce::jmax(0.0f, bottom - sliderPos), 1.0f);
    for (int i = 0; i <= 10; ++i)
    {
        const float markY = top + static_cast<float>(height) * static_cast<float>(i) / 10.0f;
        const float markWidth = i % 5 == 0 ? 3.0f : 2.0f;
        g.setColour(juce::Colour(0xffb3c7c7).withAlpha(0.55f));
        g.drawHorizontalLine(juce::roundToInt(markY), cx - 6.0f - markWidth, cx - 6.0f);
        g.drawHorizontalLine(juce::roundToInt(markY), cx + 6.0f, cx + 6.0f + markWidth);
    }
    const juce::Rectangle<float> handle(cx - handleWidth * 0.5f, sliderPos - 3.0f, handleWidth, 6.0f);
    g.setColour(juce::Colours::black.withAlpha(0.5f));
    g.fillRoundedRectangle(handle.translated(0.0f, 1.5f), 3.0f);
    g.setColour(slider.isMouseOverOrDragging() ? juce::Colour(0xff9df4ef) : juce::Colour(0xff8cbdbd));
    g.fillRoundedRectangle(handle, 3.0f);
}

juce::Font J8XLookAndFeel::getPopupMenuFont()
{
    return baseLook.getPopupMenuFont();
}

void J8XLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int width, int height)
{
    baseLook.drawPopupMenuBackground(g, width, height);
}

void J8XLookAndFeel::drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area,
                                       bool isSeparator, bool isActive, bool isHighlighted,
                                       bool isTicked, bool hasSubMenu,
                                       const juce::String& text, const juce::String& shortcutKeyText,
                                       const juce::Drawable* icon, const juce::Colour* textColour)
{
    baseLook.drawPopupMenuItem(g, area, isSeparator, isActive, isHighlighted, isTicked,
                               hasSubMenu, text, shortcutKeyText, icon, textColour);
}

// ===========================================================================
// J8XEditor nested components
// ===========================================================================
class J8XEditor::J8XControl final : public juce::Component,
                                    private juce::AudioProcessorParameter::Listener
{
public:
    enum class Kind { Knob, Fader, Toggle, Choice };

    J8XControl(J8XEditor& owner, juce::AudioProcessorParameter& parameter,
               const juce::String& displayLabel, Kind controlKind,
               HardwareLookAndFeel::Knob knobStyle)
        : editor(owner),
          param(parameter),
          kind(controlKind),
          slider([this] { editor.showContextMenuForParameter(param, slider); })
    {
        nameLabel.setText(displayLabel.toUpperCase(), juce::dontSendNotification);
        nameLabel.setJustificationType(juce::Justification::centred);
        nameLabel.setMinimumHorizontalScale(0.72f);
        nameLabel.setColour(juce::Label::textColourId, kLabelColour);
        nameLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(nameLabel);

        valueLabel.setJustificationType(juce::Justification::centred);
        valueLabel.setMinimumHorizontalScale(0.55f);
        valueLabel.setColour(juce::Label::textColourId, kValueColour);
        valueLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(valueLabel);

        if (kind == Kind::Toggle)
        {
            button = std::make_unique<J8XToggleSwitch>(
                editor.j8xLookAndFeel,
                [this] { editor.showContextMenuForParameter(param, *button); });
            button->onClick = [this] { pushValue(button->getToggleState() ? 1.0f : 0.0f); };
            addAndMakeVisible(*button);
            showSwitchLegend = true;
            valueLabel.setVisible(true);
        }
        else
        {
            if (kind == Kind::Fader)
                slider.setSliderStyle(juce::Slider::LinearVertical);
            else
                HardwareLookAndFeel::setKnobStyle(slider, knobStyle);
            configureSlider();
            slider.onDragStart = [this]
            {
                isDragging = true;
                param.beginChangeGesture();
                updateValueColour();
            };
            slider.onValueChange = [this]
            {
                const auto newVal = static_cast<float>(slider.getValue());
                if (!juce::approximatelyEqual(param.getValue(), newVal))
                    param.setValueNotifyingHost(newVal);
                refreshValueText();
            };
            slider.onDragEnd = [this]
            {
                isDragging = false;
                param.endChangeGesture();
                updateValueColour();
            };
            slider.addMouseListener(this, false);
            addAndMakeVisible(slider);
            valueLabel.setVisible(kind == Kind::Choice);
        }

        param.addListener(this);
        syncFromParam();
    }

    ~J8XControl() override
    {
        if (isDragging) param.endChangeGesture();
        param.removeListener(this);
        slider.removeMouseListener(this);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        const bool isCompact = area.getHeight() < 90;
        const bool narrow = area.getWidth() < 48;
        const int labelH = narrow ? 11 : (isCompact ? 15 : 19);

        if (narrow)
        {
            nameLabel.setFont(editor.j8xLookAndFeel.makeBoldFont(8.0f));
            nameLabel.setMinimumHorizontalScale(0.65f);
            valueLabel.setFont(editor.j8xLookAndFeel.makeBoldFont(kind == Kind::Toggle ? 7.5f : 9.0f));
        }
        else
        {
            nameLabel.setFont(editor.j8xLookAndFeel.makeMediumFont(isCompact ? 11.5f : 13.0f));
            valueLabel.setFont(editor.j8xLookAndFeel.makeBoldFont(kind == Kind::Toggle ? 8.0f : 10.0f));
        }

        nameLabel.setBounds(area.removeFromTop(labelH));
        if (valueLabel.isVisible())
            valueLabel.setBounds(area.removeFromBottom(labelH));
        else
            valueLabel.setBounds(0, 0, 0, 0);

        if (button)
        {
            const int side = juce::jmin(isCompact ? 40 : 52, area.getHeight(), area.getWidth());
            button->setBounds(area.withSizeKeepingCentre(side, side));
            return;
        }
        if (kind == Kind::Fader)
        {
            slider.setBounds(area.withSizeKeepingCentre(juce::jmin(46, area.getWidth()), area.getHeight()));
            const float travel = slider.getPositionOfValue(0.0) - slider.getPositionOfValue(1.0);
            slider.setMouseDragSensitivity(juce::jmax(1, juce::roundToInt(travel)));
            return;
        }
        const int knobSide = juce::jmax(10, juce::jmin(area.getWidth(), area.getHeight()));
        slider.setBounds(area.withSizeKeepingCentre(knobSide, knobSide));
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire))
            syncFromParam();
    }

private:
    void configureSlider()
    {
        const int numSteps = param.getNumSteps();
        if (numSteps > 1 && numSteps != juce::AudioProcessor::getDefaultNumParameterSteps())
            slider.setRange(0.0, 1.0, 1.0 / static_cast<double>(numSteps - 1));
        else
            slider.setRange(0.0, 1.0, 0.0);
        slider.setDoubleClickReturnValue(true, static_cast<double>(param.getDefaultValue()));
        slider.setSliderSnapsToMousePosition(kind == Kind::Fader);
    }

    void pushValue(float newValue)
    {
        param.beginChangeGesture();
        param.setValueNotifyingHost(newValue);
        param.endChangeGesture();
        refreshValueText();
    }

    void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
    void parameterGestureChanged(int, bool) override {}

    void mouseEnter(const juce::MouseEvent&) override { isHovered = true; updateValueColour(); }
    void mouseExit(const juce::MouseEvent&) override { isHovered = false; updateValueColour(); }

    void syncFromParam()
    {
        if (button)
            button->setToggleState(param.getValue() >= 0.5f, juce::dontSendNotification);
        else
            slider.setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
        refreshValueText();
    }

    void refreshValueText()
    {
        if (showSwitchLegend)
        {
            auto low = param.getText(0.0f, 20).toUpperCase();
            auto high = param.getText(1.0f, 20).toUpperCase();
            if (low == "NORMAL") low = "NORM";
            if (high == "INVERSE") high = "INV";
            valueLabel.setText(juce::String::fromUTF8("\xe2\x86\x91") + high + "  "
                               + juce::String::fromUTF8("\xe2\x86\x93") + low, juce::dontSendNotification);
        }
        else
        {
            valueLabel.setText(param.getCurrentValueAsText(), juce::dontSendNotification);
        }
    }

    void updateValueColour()
    {
        valueLabel.setColour(juce::Label::textColourId, (isHovered || isDragging) ? kValueHoverColour : kValueColour);
    }

    J8XEditor& editor;
    juce::AudioProcessorParameter& param;
    Kind kind;
    J8XSlider slider;
    std::unique_ptr<J8XToggleSwitch> button;
    juce::Label nameLabel;
    juce::Label valueLabel;
    std::atomic<bool> dirty { false };
    bool showSwitchLegend = false;
    bool isHovered = false;
    bool isDragging = false;
};

class J8XEditor::ChoiceButtonStrip final : public juce::Component,
                                           private juce::AudioProcessorParameter::Listener
{
public:
    ChoiceButtonStrip(juce::AudioProcessorParameter& p, J8XLookAndFeel& ui,
                      juce::String title, juce::StringArray labels,
                      juce::Colour buttonColour)
        : parameter(p), look(ui), heading(std::move(title)), choices(std::move(labels)), colour(buttonColour)
    {
        parameter.addListener(this);
        selected.store(indexFromValue(parameter.getValue()), std::memory_order_relaxed);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    ~ChoiceButtonStrip() override { parameter.removeListener(this); }

    void paint(juce::Graphics& g) override
    {
        auto area = getLocalBounds();
        g.setColour(juce::Colour(0xfff1eadf));
        g.setFont(look.makeBoldFont(8.0f));
        g.drawText(heading, area.removeFromTop(11), juce::Justification::centred, false);
        const int count = choices.size();
        if (count <= 0) return;
        const int gap = 3;
        const int width = (area.getWidth() - gap * (count - 1)) / count;
        const int active = selected.load(std::memory_order_relaxed);
        for (int i = 0; i < count; ++i)
        {
            const int x = area.getX() + i * (width + gap);
            const juce::Rectangle<float> button(static_cast<float>(x + 1),
                static_cast<float>(area.getY() + 2), static_cast<float>(width - 2), 29.0f);
            g.setColour(juce::Colours::black.withAlpha(0.8f));
            g.fillRoundedRectangle(button.expanded(1.0f).translated(0.0f, 1.0f), 1.5f);
            g.setGradientFill(juce::ColourGradient(colour.brighter(0.3f), button.getCentreX(), button.getY(),
                                                   colour.darker(0.28f), button.getCentreX(), button.getBottom(), false));
            g.fillRoundedRectangle(button, 1.0f);
            g.setColour(juce::Colours::white.withAlpha(0.55f));
            g.drawHorizontalLine(static_cast<int>(button.getY()) + 1, button.getX() + 1, button.getRight() - 1);
            look.drawIndicatorLamp(g, {button.getCentreX() - 3.0f, button.getY() + 3.0f, 6.0f, 6.0f},
                                   active == i, juce::Colour(0xff66e9ed));
            g.setColour(juce::Colour(0xfff1eadf));
            g.setFont(look.makeBoldFont(7.5f));
            g.drawFittedText(choices[i], x, area.getY() + 32, width, 12,
                             juce::Justification::centred, 1, 0.65f);
        }
    }

    void mouseDown(const juce::MouseEvent& event) override
    {
        const int count = choices.size();
        if (count <= 1) return;
        const int gap = 3;
        const int width = (getWidth() - gap * (count - 1)) / count;
        if (width <= 0) return;
        const int i = juce::jlimit(0, count - 1, event.x / (width + gap));
        parameter.beginChangeGesture();
        parameter.setValueNotifyingHost(static_cast<float>(i) / static_cast<float>(count - 1));
        parameter.endChangeGesture();
        selected.store(i, std::memory_order_relaxed);
        repaint();
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire))
            repaint();
    }

private:
    int indexFromValue(float value) const noexcept
    {
        return juce::jlimit(0, juce::jmax(0, choices.size() - 1),
                            juce::roundToInt(value * static_cast<float>(juce::jmax(0, choices.size() - 1))));
    }

    void parameterValueChanged(int, float newValue) override
    {
        selected.store(indexFromValue(newValue), std::memory_order_relaxed);
        dirty.store(true, std::memory_order_release);
    }
    void parameterGestureChanged(int, bool) override {}

    juce::AudioProcessorParameter& parameter;
    J8XLookAndFeel& look;
    juce::String heading;
    juce::StringArray choices;
    juce::Colour colour;
    std::atomic<int> selected { 0 };
    std::atomic<bool> dirty { false };
};

class J8XEditor::ModDestinationSwitch final : public juce::Component,
                                              private juce::AudioProcessorParameter::Listener
{
public:
    ModDestinationSwitch(juce::AudioProcessorParameter& p, J8XLookAndFeel& look,
                         std::function<void(juce::Component&)> popup)
        : parameter(p), ui(look), onPopup(std::move(popup))
    {
        selected.store(indexForValue(parameter.getValue()), std::memory_order_relaxed);
        parameter.addListener(this);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    ~ModDestinationSwitch() override
    {
        if (dragging) parameter.endChangeGesture();
        parameter.removeListener(this);
    }

    void paint(juce::Graphics& g) override
    {
        g.setColour(juce::Colour(0xffe9e2d6));
        g.setFont(ui.makeBoldFont(8.0f));
        g.drawText("DEST", 0, 0, getWidth(), 11, juce::Justification::centred, false);
        const int top = 23, bottom = getHeight() - 18;
        const int railX = getWidth() - 11;
        g.setColour(juce::Colour(0xff0c0b0a));
        g.fillRoundedRectangle(static_cast<float>(railX - 3), static_cast<float>(top), 6.0f,
                               static_cast<float>(bottom - top), 3.0f);
        const char* names[] = { "VCO-1", "BOTH", "VCO-2" };
        g.setFont(ui.makeBoldFont(7.0f));
        g.setColour(juce::Colour(0xffe9e2d6));
        for (int i = 0; i < 3; ++i)
        {
            const int y = top + i * (bottom - top) / 2;
            g.drawText(names[i], 0, y - 5, railX - 5, 10, juce::Justification::centredRight, false);
        }
        const int y = top + selected.load(std::memory_order_relaxed) * (bottom - top) / 2;
        ui.drawToggleLever(g, {static_cast<float>(railX - 8), static_cast<float>(y - 8), 16.0f, 16.0f},
                           true, isMouseOverOrDragging());
    }

    void mouseDown(const juce::MouseEvent& event) override
    {
        if (event.mods.isPopupMenu()) { if (onPopup) onPopup(*this); return; }
        dragging = true;
        parameter.beginChangeGesture();
        updateFromMouse(event.y);
    }

    void mouseDrag(const juce::MouseEvent& event) override { if (dragging) updateFromMouse(event.y); }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (dragging) { dragging = false; parameter.endChangeGesture(); }
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire))
            repaint();
    }

private:
    static int indexForValue(float value) noexcept { return juce::jlimit(0, 2, juce::roundToInt(value * 2.0f)); }

    void updateFromMouse(int y)
    {
        const float position = static_cast<float>(y - 23) / static_cast<float>(juce::jmax(1, getHeight() - 41));
        const int index = juce::jlimit(0, 2, juce::roundToInt(position * 2.0f));
        parameter.setValueNotifyingHost(static_cast<float>(index) * 0.5f);
        selected.store(index, std::memory_order_relaxed);
        repaint();
    }

    void parameterValueChanged(int, float value) override
    {
        selected.store(indexForValue(value), std::memory_order_relaxed);
        dirty.store(true, std::memory_order_release);
    }
    void parameterGestureChanged(int, bool) override {}

    juce::AudioProcessorParameter& parameter;
    J8XLookAndFeel& ui;
    std::function<void(juce::Component&)> onPopup;
    std::atomic<int> selected { 0 };
    std::atomic<bool> dirty { false };
    bool dragging = false;
};

class J8XEditor::J8XPresetBar final : public juce::Component
{
public:
    J8XPresetBar(juce::AudioProcessor& proc, J8XLookAndFeel& look)
        : processor(proc), ui(look)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        refreshPresetList();
    }

    ~J8XPresetBar() override { fileChooser.reset(); }

    void paint(juce::Graphics& g) override
    {
        const auto display = nameBounds().toFloat();
        g.setColour(juce::Colour(0xff77736c));
        g.fillRoundedRectangle(display, 2.0f);
        g.setColour(juce::Colour(0xff171615));
        g.fillRoundedRectangle(display.reduced(3.0f), 1.5f);
        g.setColour(juce::Colour(0xff050505));
        g.fillRoundedRectangle(display.reduced(7.0f), 1.0f);
        g.setColour(juce::Colour(0xff78e2de));
        g.setFont(ui.makeBoldFont(11.0f));
        g.drawFittedText(currentName, nameBounds().reduced(11, 9), juce::Justification::centredLeft, 1, 0.7f);

        auto drawBtn = [&](juce::Rectangle<int> bounds, const char* label, juce::Colour colour, bool enabled)
        {
            g.setColour(juce::Colour(0xffe6dfd5));
            g.setFont(ui.makeBoldFont(7.0f));
            g.drawText(label, bounds.withHeight(11), juce::Justification::centred, false);
            auto cap = bounds.toFloat().withTrimmedTop(12.0f).reduced(2.0f, 1.0f);
            g.setColour(juce::Colours::black);
            g.fillRoundedRectangle(cap.expanded(1.0f), 1.0f);
            g.setGradientFill(juce::ColourGradient(colour.brighter(enabled ? 0.2f : -0.2f),
                                                   cap.getCentreX(), cap.getY(),
                                                   colour.darker(0.4f),
                                                   cap.getCentreX(), cap.getBottom(), false));
            g.fillRoundedRectangle(cap, 1.0f);
            ui.drawIndicatorLamp(g, {cap.getCentreX() - 2.5f, cap.getY() + 3.0f, 5.0f, 5.0f}, enabled, colour);
        };
        drawBtn(prevBounds(), "DEC", juce::Colour(0xff265baf), !presetFiles.empty());
        drawBtn(nextBounds(), "INC", juce::Colour(0xff84cbe7), !presetFiles.empty());
        drawBtn(saveBounds(), "SAVE", juce::Colour(0xffe8f1f2), true);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        const auto pos = e.getPosition();
        if (prevBounds().contains(pos)) stepPreset(-1);
        else if (nextBounds().contains(pos)) stepPreset(1);
        else if (saveBounds().contains(pos)) savePresetAsync();
        else if (nameBounds().contains(pos)) showMenu();
    }

private:
    juce::Rectangle<int> prevBounds() const noexcept { return { getWidth() - 72, 3, 23, getHeight() - 6 }; }
    juce::Rectangle<int> nextBounds() const noexcept { return { getWidth() - 48, 3, 23, getHeight() - 6 }; }
    juce::Rectangle<int> saveBounds() const noexcept { return { getWidth() - 24, 3, 23, getHeight() - 6 }; }
    juce::Rectangle<int> nameBounds() const noexcept { return { 3, 6, getWidth() - 77, getHeight() - 12 }; }

    juce::File presetsDir() const
    {
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Audio Plugin Project")
            .getChildFile("Presets")
            .getChildFile(juce::File::createLegalFileName(processor.getName()));
    }

    void refreshPresetList()
    {
        presetFiles.clear();
        const auto dir = presetsDir();
        if (dir.isDirectory())
        {
            juce::Array<juce::File> found;
            dir.findChildFiles(found, juce::File::findFiles, false, "*.preset");
            for (const auto& f : found) presetFiles.push_back(f);
            std::sort(presetFiles.begin(), presetFiles.end(),
                      [](const juce::File& a, const juce::File& b)
                      {
                          return a.getFileNameWithoutExtension().compareNatural(
                                     b.getFileNameWithoutExtension()) < 0;
                      });
        }
        activeIndex = -1;
        for (size_t i = 0; i < presetFiles.size(); ++i)
            if (presetFiles[i].getFileNameWithoutExtension() == currentName)
            { activeIndex = static_cast<int>(i); break; }
    }

    void applyDefault()
    {
        for (auto* p : processor.getParameters())
        {
            if (p == nullptr) continue;
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->getDefaultValue());
            p->endChangeGesture();
        }
        currentName = "Default";
        activeIndex = -1;
        repaint();
    }

    void loadPresetFile(const juce::File& file, int listIdx = -1)
    {
        if (!file.existsAsFile()) return;
        const auto bytes = file.getSize();
        if (bytes <= 0 || bytes > kMaxPresetBytes) return;
        juce::MemoryBlock blob;
        if (!file.loadFileAsData(blob) || blob.isEmpty()) return;
        processor.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
        currentName = file.getFileNameWithoutExtension();
        activeIndex = listIdx;
        repaint();
    }

    void stepPreset(int delta)
    {
        refreshPresetList();
        if (presetFiles.empty()) return;
        const int count = static_cast<int>(presetFiles.size());
        const int nextIdx = activeIndex < 0
            ? (delta > 0 ? 0 : count - 1)
            : (activeIndex + delta + count) % count;
        loadPresetFile(presetFiles[static_cast<size_t>(nextIdx)], nextIdx);
    }

    void savePresetAsync()
    {
        auto dir = presetsDir();
        dir.createDirectory();
        const auto suggested = (currentName.isNotEmpty() && currentName != "Default")
            ? juce::File::createLegalFileName(currentName) : "New Preset";
        fileChooser = std::make_unique<juce::FileChooser>("Save Preset", dir.getChildFile(suggested + ".preset"), "*.preset");
        const int flags = juce::FileBrowserComponent::saveMode
                        | juce::FileBrowserComponent::canSelectFiles
                        | juce::FileBrowserComponent::warnAboutOverwriting;
        juce::Component::SafePointer<J8XPresetBar> safe(this);
        fileChooser->launchAsync(flags, [safe](const juce::FileChooser& chooser)
        {
            if (safe == nullptr) return;
            auto target = chooser.getResult();
            safe->fileChooser.reset();
            if (target == juce::File()) return;
            if (!target.hasFileExtension(".preset"))
                target = juce::File(target.getFullPathName() + ".preset");
            juce::MemoryBlock blob;
            safe->processor.getStateInformation(blob);
            if (blob.isEmpty()) return;
            target.getParentDirectory().createDirectory();
            if (target.replaceWithData(blob.getData(), blob.getSize()))
            {
                safe->currentName = target.getFileNameWithoutExtension();
                safe->refreshPresetList();
                safe->repaint();
            }
        });
    }

    void loadPresetFileAsync()
    {
        const auto dir = presetsDir();
        const auto start = dir.isDirectory() ? dir : juce::File::getSpecialLocation(juce::File::userHomeDirectory);
        fileChooser = std::make_unique<juce::FileChooser>("Load Preset", start, "*.preset");
        const int flags = juce::FileBrowserComponent::openMode
                        | juce::FileBrowserComponent::canSelectFiles;
        juce::Component::SafePointer<J8XPresetBar> safe(this);
        fileChooser->launchAsync(flags, [safe](const juce::FileChooser& chooser)
        {
            if (safe == nullptr) return;
            const auto chosen = chooser.getResult();
            safe->fileChooser.reset();
            if (chosen == juce::File()) return;
            safe->loadPresetFile(chosen);
            safe->refreshPresetList();
            safe->repaint();
        });
    }

    void deleteCurrentPreset()
    {
        if (activeIndex < 0 || static_cast<size_t>(activeIndex) >= presetFiles.size()) return;
        const auto file = presetFiles[static_cast<size_t>(activeIndex)];
        if (file.existsAsFile()) file.moveToTrash();
        currentName = "Default";
        refreshPresetList();
        repaint();
    }

    void showMenu()
    {
        refreshPresetList();
        juce::PopupMenu menu;
        menu.setLookAndFeel(&ui);
        menu.addItem(1, "Default (Init)", true, activeIndex == -1 && currentName == "Default");
        if (!presetFiles.empty())
        {
            menu.addSeparator();
            for (size_t i = 0; i < presetFiles.size(); ++i)
                menu.addItem(100 + static_cast<int>(i), presetFiles[i].getFileNameWithoutExtension(),
                             true, activeIndex == static_cast<int>(i));
        }
        menu.addSeparator();
        menu.addItem(2, "Save Preset...");
        menu.addItem(3, "Load Preset File...");
        menu.addItem(4, "Delete Current Preset",
                     activeIndex >= 0 && static_cast<size_t>(activeIndex) < presetFiles.size());
        menu.addItem(5, "Open Presets Folder");
        juce::Component::SafePointer<J8XPresetBar> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),
                           [safe](int result)
                           {
                               if (safe == nullptr || result == 0) return;
                               if (result == 1) safe->applyDefault();
                               else if (result == 2) safe->savePresetAsync();
                               else if (result == 3) safe->loadPresetFileAsync();
                               else if (result == 4) safe->deleteCurrentPreset();
                               else if (result == 5)
                               {
                                   auto dir = safe->presetsDir();
                                   dir.createDirectory();
                                   dir.revealToUser();
                               }
                               else if (result >= 100)
                               {
                                   const auto idx = static_cast<size_t>(result - 100);
                                   if (idx < safe->presetFiles.size())
                                       safe->loadPresetFile(safe->presetFiles[idx], static_cast<int>(idx));
                               }
                           });
    }

    juce::AudioProcessor& processor;
    J8XLookAndFeel& ui;
    std::vector<juce::File> presetFiles;
    juce::String currentName { "Default" };
    int activeIndex = -1;
    std::unique_ptr<juce::FileChooser> fileChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(J8XPresetBar)
};

// ===========================================================================
// J8XEditor
// ===========================================================================
J8XEditor::J8XEditor(juce::AudioProcessor& proc)
    : BasePluginEditor(proc, CustomPanel{}),
      j8xLookAndFeel(hardware()),
      j8xProcessor(static_cast<PluginProcessor&>(proc))
{
    using Knob = HardwareLookAndFeel::Knob;

    // Hide BasePluginEditor's default top-header PresetBar without editing shared/.
    for (auto* child : getChildren())
        child->setVisible(false);

    setLookAndFeel(&j8xLookAndFeel);

    // Upper panel: x positions follow the measured section boundaries.
    placeFader("lfo_rate", "RATE", {2, kUpperFaderY, 27, kFaderHeight});
    placeFader("env2_lfo_delay", "DELAY", {29, kUpperFaderY, 27, kFaderHeight});
    placeChoice("lfo_wave", "WAVE", {62, 62, 52, 63});

    placeFader("vco_lfo_mod", "LFO", {122, kUpperFaderY, 27, kFaderHeight});
    placeFader("vco_env_mod", "ENV", {149, kUpperFaderY, 27, kFaderHeight});
    if (auto* parameter = findParam("vco_mod_sw"))
    {
        vcoModSelector = std::make_unique<ModDestinationSwitch>(*parameter, j8xLookAndFeel,
            [this, parameter](juce::Component& target) { showContextMenuForParameter(*parameter, target); });
        addAndMakeVisible(*vcoModSelector);
        vcoModSelector->setBounds(177, 62, 48, 112);
    }
    placeFader("pwm", "PWM", {226, kUpperFaderY, 27, kFaderHeight});
    placeFader("pwm_mode", "MODE", {253, kUpperFaderY, 26, kFaderHeight});
    placeFader("cross_mod", "CROSS", {281, kUpperFaderY, 26, kFaderHeight});

    placeChoice("vco1_range", "RANGE", {311, 62, 52, 63});
    placeChoice("vco1_wave", "WAVE", {368, 62, 65, 63});
    placeToggle("vco2_low", "LOW", {434, 62, 32, 61});
    placeToggle("vco2_sync", "SYNC", {434, 130, 32, 61});
    placeChoice("vco2_range", "RANGE", {468, 62, 48, 63});
    placeKnob("vco2_fine", "FINE", {518, 62, 48, 63}, Knob::Standard);
    placeKnob("vco2_sub", "SUB", {518, 132, 48, 61}, Knob::Standard);
    placeChoice("vco2_wave", "WAVE", {568, 62, 65, 63});
    placeKnob("vco1_level", "VCO-1", {640, 62, 45, 63}, Knob::Standard);
    placeKnob("vco2_level", "VCO-2", {640, 132, 45, 61}, Knob::Standard);
    placeFader("hpf_cutoff", "CUTOFF", {690, kUpperFaderY, 35, kFaderHeight});

    placeFader("vcf_cutoff", "CUTOFF", {730, kUpperFaderY, 29, kFaderHeight});
    placeFader("vcf_reso", "RES", {759, kUpperFaderY, 27, kFaderHeight});
    placeToggle("vcf_slope", "SLOPE", {786, 62, 29, 61});
    placeFader("vcf_env_mod", "ENV", {815, kUpperFaderY, 28, kFaderHeight});
    placeToggle("vcf_env_sel", "ENV SEL", {843, 62, 42, 63});
    placeFader("vcf_lfo_mod", "LFO", {885, kUpperFaderY, 27, kFaderHeight});
    placeFader("vcf_key", "KEY", {912, kUpperFaderY, 28, kFaderHeight});
    placeFader("vca_level", "LEVEL", {944, kUpperFaderY, 30, kFaderHeight});
    placeFader("vca_lfo", "LFO", {978, kUpperFaderY, 30, kFaderHeight});
    for (int i = 0; i < 4; ++i)
    {
        const char* env1[] = { "env1_a", "env1_d", "env1_s", "env1_r" };
        const char* env2[] = { "env2_a", "env2_d", "env2_s", "env2_r" };
        const char* names[] = { "A", "D", "S", "R" };
        placeFader(env1[i], names[i], {1043 + i * 24, kUpperFaderY, 24, kFaderHeight});
        placeFader(env2[i], names[i], {1167 + i * 24, kUpperFaderY, 24, kFaderHeight});
    }
    placeToggle("env1_key", "KEY", {1139, 62, 25, 61});
    placeToggle("env1_pol", "POL", {1139, 130, 25, 61});
    placeToggle("env2_key", "KEY", {1263, 62, 28, 61});

    // Middle strip: compact upright illuminated buttons, with captions below.
    placeKnob("porta_time", "PORTA", {2, 221, 40, 58}, Knob::Standard);
    placeToggle("porta_on", "ON", {42, 221, 28, 58});
    placeKnob("bend_pitch", "BEND", {72, 221, 40, 58}, Knob::Standard);
    placeKnob("bend_filter", "VCF", {112, 221, 40, 58}, Knob::Standard);
    placeKnob("arp_rate", "RATE", {174, 221, 40, 58}, Knob::Standard);
    if (auto* parameter = findParam("assigner"))
    {
        selectorButtons[0] = std::make_unique<ChoiceButtonStrip>(*parameter, j8xLookAndFeel, "ASSIGN",
            juce::StringArray { "MONO", "UNI", "POLY1", "POLY2" }, juce::Colour(0xff265baf));
        addAndMakeVisible(*selectorButtons[0]);
        selectorButtons[0]->setBounds(255, 220, 94, 61);
    }
    placeToggle("arp_on", "ARP", {216, 221, 29, 58});
    if (auto* parameter = findParam("arp_range"))
    {
        selectorButtons[1] = std::make_unique<ChoiceButtonStrip>(*parameter, j8xLookAndFeel, "RANGE",
            juce::StringArray { "1", "2", "3", "4" }, juce::Colour(0xff84cbe7));
        addAndMakeVisible(*selectorButtons[1]);
        selectorButtons[1]->setBounds(365, 220, 83, 61);
    }
    if (auto* parameter = findParam("arp_mode"))
    {
        selectorButtons[2] = std::make_unique<ChoiceButtonStrip>(*parameter, j8xLookAndFeel, "ARPEGGIO",
            juce::StringArray { "UP", "DOWN", "U&D", "RND" }, juce::Colour(0xffe8f1f2));
        addAndMakeVisible(*selectorButtons[2]);
        selectorButtons[2]->setBounds(463, 220, 96, 61);
    }
    placeChoice("chorus", "CHORUS", {923, 221, 46, 58});
    placeKnob("tune", "TUNE", {970, 221, 40, 58}, Knob::Standard);
    placeKnob("volume", "VOLUME", {1011, 221, 44, 58}, Knob::Standard);
    placeKnob("mod_rise", "RISE", {1056, 221, 40, 58}, Knob::Standard);

    // Bender sensitivity and effects remain accessible in the reference's end bays.
    placeFader("bend_pitch", "VCO", {4, 328, 38, 126});
    placeFader("bend_filter", "VCF", {43, 328, 38, 126});
    placeFader("mod_vco", "VCO", {82, 328, 38, 126});
    placeFader("mod_vcf", "VCF", {121, 328, 38, 126});
    placeChoice("effect_type", "EFFECT", {1168, 218, 41, 64});
    placeChoice("delay_type", "DELAY", {1209, 218, 41, 64});
    placeChoice("reverb_type", "REVERB", {1250, 218, 41, 64});
    placeKnob("effect_tone", "TONE", {1168, 313, 41, 62}, Knob::Standard);
    placeKnob("delay_time", "TIME", {1209, 313, 41, 62}, Knob::Standard);
    placeKnob("reverb_time", "TIME", {1250, 313, 41, 62}, Knob::Standard);
    placeKnob("effect_depth", "DEPTH", {1168, 386, 41, 62}, Knob::Standard);
    placeKnob("delay_level", "LEVEL", {1209, 386, 41, 62}, Knob::Standard);
    placeKnob("reverb_level", "LEVEL", {1250, 386, 41, 62}, Knob::Standard);

    // Native MidiKeyboardComponent wired strictly on the message thread to the SPSC queue.
    keyboardState.addListener(this);
    keyboardComponent = std::make_unique<J8XMidiKeyboard>(keyboardState);
    addAndMakeVisible(*keyboardComponent);
    keyboardComponent->setBounds(kKeyX + 3, kKeyY + 10, kKeyW - 6, kKeyH - 13);

    j8xPresetBar = std::make_unique<J8XPresetBar>(proc, j8xLookAndFeel);
    addAndMakeVisible(*j8xPresetBar);
    j8xPresetBar->setBounds(675, 221, 240, 58);

    const auto panelTransform = juce::AffineTransform::scale(kPanelScale).translated(kPanelOffsetX, 0.0f);
    for (auto* child : getChildren())
        if (child->isVisible())
            child->setTransform(panelTransform);

    setSize(kWindowWidth, kWindowHeight);
}

J8XEditor::~J8XEditor()
{
    keyboardState.removeListener(this);
    keyboardComponent.reset();
    j8xPresetBar.reset();
    vcoModSelector.reset();
    for (auto& s : selectorButtons) s.reset();
    controls.clear();
    setLookAndFeel(nullptr);
}

void J8XEditor::handleNoteOn(juce::MidiKeyboardState*, int, int midiNoteNumber, float velocity)
{
    j8xProcessor.enqueueKeyboardNote(midiNoteNumber, velocity, true);
}

void J8XEditor::handleNoteOff(juce::MidiKeyboardState*, int, int midiNoteNumber, float)
{
    j8xProcessor.enqueueKeyboardNote(midiNoteNumber, 0.0f, false);
}

void J8XEditor::refreshMeters()
{
    for (auto& ctrl : controls)
        ctrl->syncIfDirty();
    for (auto& strip : selectorButtons)
        if (strip) strip->syncIfDirty();
    if (vcoModSelector)
        vcoModSelector->syncIfDirty();
}

void J8XEditor::resized()
{
    BasePluginEditor::resized();
    // Keep BasePluginEditor's default top-header PresetBar hidden after resize.
    for (auto* child : getChildren())
    {
        if (child == keyboardComponent.get() || child == j8xPresetBar.get() || child == vcoModSelector.get())
            continue;
        const bool isStrip = std::any_of(selectorButtons.begin(), selectorButtons.end(),
                                         [child](const auto& s) { return s.get() == child; });
        const bool isCtrl = std::any_of(controls.begin(), controls.end(),
                                        [child](const auto& c) { return c.get() == child; });
        if (!isStrip && !isCtrl)
            child->setVisible(false);
    }
}

juce::AudioProcessorParameter* J8XEditor::findParam(const juce::String& id)
{
    for (auto* p : getAudioProcessor()->getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            if (withId->paramID == id)
                return p;
    return nullptr;
}

void J8XEditor::placeKnob(const juce::String& id, const juce::String& label,
                          juce::Rectangle<int> bounds, HardwareLookAndFeel::Knob style)
{
    if (auto* p = findParam(id))
    {
        auto ctrl = std::make_unique<J8XControl>(*this, *p, label, J8XControl::Kind::Knob, style);
        addAndMakeVisible(*ctrl);
        ctrl->setBounds(bounds);
        controls.push_back(std::move(ctrl));
    }
}

void J8XEditor::placeFader(const juce::String& id, const juce::String& label,
                           juce::Rectangle<int> bounds)
{
    if (auto* p = findParam(id))
    {
        auto ctrl = std::make_unique<J8XControl>(*this, *p, label, J8XControl::Kind::Fader,
                                                 HardwareLookAndFeel::Knob::Standard);
        addAndMakeVisible(*ctrl);
        ctrl->setBounds(bounds);
        controls.push_back(std::move(ctrl));
    }
}

void J8XEditor::placeToggle(const juce::String& id, const juce::String& label,
                            juce::Rectangle<int> bounds)
{
    if (auto* p = findParam(id))
    {
        auto ctrl = std::make_unique<J8XControl>(*this, *p, label, J8XControl::Kind::Toggle,
                                                 HardwareLookAndFeel::Knob::Standard);
        addAndMakeVisible(*ctrl);
        ctrl->setBounds(bounds);
        controls.push_back(std::move(ctrl));
    }
}

void J8XEditor::placeChoice(const juce::String& id, const juce::String& label,
                            juce::Rectangle<int> bounds)
{
    if (auto* p = findParam(id))
    {
        auto ctrl = std::make_unique<J8XControl>(*this, *p, label, J8XControl::Kind::Choice,
                                                 HardwareLookAndFeel::Knob::Standard);
        addAndMakeVisible(*ctrl);
        ctrl->setBounds(bounds);
        controls.push_back(std::move(ctrl));
    }
}

void J8XEditor::drawTealTab(juce::Graphics& g, int x, int y, int w, int h,
                            const juce::String& text)
{
    g.setColour(juce::Colour(0xff167c80));
    g.fillRect(x, y, w, h);
    g.setColour(juce::Colour(0xff39b9b4));
    g.drawRect(x, y, w, h, 1);
    const int titleWidth = juce::jmin(w - 8, text.length() * 7 + 12);
    g.setColour(juce::Colour(0xff143e45));
    g.fillRoundedRectangle(static_cast<float>(x + (w - titleWidth) / 2),
                           static_cast<float>(y + 6), static_cast<float>(titleWidth), 12.0f, 1.0f);
    g.setColour(juce::Colour(0xfff0e9df));
    g.setFont(j8xLookAndFeel.makeBoldFont(9.0f));
    g.drawText(text, x + 3, y + 5, w - 6, 13, juce::Justification::centred, false);
}

void J8XEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff201d1d));
    g.addTransform(juce::AffineTransform::scale(kPanelScale).translated(kPanelOffsetX, 0.0f));
    j8xLookAndFeel.drawHardwarePanel(g, { 0, 0, kWidth, kHeight });
    // Reference uses open silkscreen partitions, not boxed control panels.
    g.setColour(juce::Colour(0xff393333));
    g.fillRect(0, 0, kWidth, 210);
    g.setColour(juce::Colour(0xff302a2a));
    g.fillRect(0, 210, kWidth, 78);
    g.setColour(juce::Colour(0xff201d1d));
    g.fillRect(0, 288, kWidth, kHeight - 288);
    for (const auto& section : kUpper)
    {
        drawTealTab(g, section.x + 1, 5, section.w - 2, 23, section.name);
        if (section.x != 0)
        {
            g.setColour(juce::Colour(0xffc3b6a6).withAlpha(0.42f));
            g.drawVerticalLine(section.x, 5.0f, 207.0f);
        }
    }
    g.setColour(juce::Colour(0xff45bbb8).withAlpha(0.7f));
    g.drawHorizontalLine(209, 0.0f, static_cast<float>(kWidth));
    g.drawHorizontalLine(287, 0.0f, static_cast<float>(kWidth));
    for (int x : { 70, 164, 250, 355, 565, 668, 920, 1100, 1167 })
        g.drawVerticalLine(x, 211.0f, 285.0f);
    j8xLookAndFeel.drawBrandLogo(g, { 1102.0f, 215.0f, 63.0f, 55.0f });
    g.setFont(j8xLookAndFeel.makeBoldFont(10.0f));
    g.drawText("BEND / MOD SENS", 3, 302, 156, 14, juce::Justification::centred, false);
    j8xLookAndFeel.drawJupiterKeyBed(g, { kKeyX, kKeyY, kKeyW, kKeyH });
}
