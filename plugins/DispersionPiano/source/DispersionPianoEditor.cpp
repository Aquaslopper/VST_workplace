#include "DispersionPianoEditor.h"
#include "PianoLookAndFeel.h"

#include <juce_audio_utils/juce_audio_utils.h>
#include <algorithm>
#include <cmath>
#include <functional>

namespace
{
using P = PianoLookAndFeel::Palette;

enum class ControlShape
{
    KnobLarge,
    KnobStandard,
    KnobSmall,
    KnobCenterDetent,
    FaderVertical,
    FaderHorizontal
};

struct QuickChoice
{
    const char* label;
    float rawValue;
};

std::vector<QuickChoice> getQuickChoicesForParam(const juce::RangedAudioParameter& param)
{
    const auto id = param.paramID;
    if (id == DispersionParamIDs::dispersionOrder)
    {
        return { { "1 stage", 1.0f }, { "2 stages", 2.0f }, { "3 stages", 3.0f }, { "4 stages", 4.0f },
                 { "5 stages", 5.0f }, { "6 stages", 6.0f }, { "7 stages", 7.0f }, { "8 stages", 8.0f } };
    }
    if (id == DispersionParamIDs::transpose)
    {
        return { { "-12 st (Sub Octave)", -12.0f }, { "-7 st (Fifth Down)", -7.0f }, { "-5 st", -5.0f },
                 { "0 st (Concert)", 0.0f }, { "+5 st", 5.0f }, { "+7 st", 7.0f }, { "+12 st (Octave Up)", 12.0f } };
    }
    if (id == DispersionParamIDs::curve)
    {
        return { { "Soft (tanh) · 0%", 0.0f }, { "Cubic · 50%", 50.0f }, { "Hard-ish · 100%", 100.0f } };
    }
    if (id == DispersionParamIDs::gain)
    {
        return { { "-inf dB (Mute)", -60.0f }, { "-24.0 dB", -24.0f }, { "-12.0 dB", -12.0f },
                 { "-6.0 dB", -6.0f }, { "0.0 dB (Unity)", 0.0f }, { "+3.0 dB", 3.0f },
                 { "+6.0 dB", 6.0f }, { "+12.0 dB", 12.0f } };
    }
    if (id == DispersionParamIDs::decay)
    {
        return { { "0.25 s (Pluck)", 0.25f }, { "1.50 s (Short)", 1.50f }, { "4.50 s (Piano)", 4.50f },
                 { "12.0 s (Long)", 12.0f }, { "30.0 s (Ambient)", 30.0f }, { "60.0 s (Drone)", 60.0f } };
    }
    if (id == DispersionParamIDs::chaosRate)
    {
        return { { "0.05 Hz (Ancient)", 0.05f }, { "0.25 Hz (Slow)", 0.25f }, { "0.45 Hz (Aged)", 0.45f },
                 { "1.20 Hz (Alive)", 1.20f }, { "3.50 Hz (Jitter)", 3.50f }, { "5.00 Hz (Max)", 5.00f } };
    }
    if (id == DispersionParamIDs::unisonDetune)
    {
        return { { "0.0 ct (Single Wire)", 0.0f }, { "6.0 ct (Subtle)", 6.0f }, { "12.0 ct (Piano Course)", 12.0f },
                 { "25.0 ct (Wide)", 25.0f }, { "50.0 ct (Chorus)", 50.0f } };
    }

    const auto& r = param.getNormalisableRange();
    if (r.start < 0.0f)
    {
        return { { "-100%", r.start }, { "-50%", r.start * 0.5f }, { "0%", 0.0f },
                 { "+50%", r.end * 0.5f }, { "+100%", r.end } };
    }
    return { { "0%", r.start }, { "25%", r.convertFrom0to1(0.25f) }, { "50%", r.convertFrom0to1(0.50f) },
             { "75%", r.convertFrom0to1(0.75f) }, { "100%", r.end } };
}
} // namespace

//==============================================================================
// Lightweight inline CallOutBox editor for "Set Exact Value..." in context menu
class DispersionPianoEditor::ExactValueEditor final : public juce::Component,
                                                      private juce::TextEditor::Listener
{
public:
    ExactValueEditor(PianoLookAndFeel& lnf,
                     juce::RangedAudioParameter& parameter,
                     std::function<void()> onDone)
        : param(parameter), doneCallback(std::move(onDone))
    {
        setLookAndFeel(&lnf);

        titleLabel.setText(param.getName(32).toUpperCase(), juce::dontSendNotification);
        titleLabel.setFont(lnf.makeMediumFont(10.5f).withExtraKerningFactor(0.18f));
        titleLabel.setColour(juce::Label::textColourId, juce::Colour(P::goldPrimary));
        titleLabel.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(titleLabel);

        editor.setFont(lnf.makeRegularFont(13.5f));
        editor.setColour(juce::TextEditor::backgroundColourId, juce::Colour(P::trackGroove));
        editor.setColour(juce::TextEditor::textColourId, juce::Colour(P::goldBright));
        editor.setColour(juce::TextEditor::outlineColourId, juce::Colour(P::goldMuted));
        editor.setColour(juce::TextEditor::focusedOutlineColourId, juce::Colour(P::goldPrimary));
        editor.setText(param.getCurrentValueAsText(), false);
        editor.selectAll();
        editor.addListener(this);
        addAndMakeVisible(editor);

        applyBtn.setButtonText("SET");
        applyBtn.setColour(juce::TextButton::buttonColourId, juce::Colour(P::lacquerTop));
        applyBtn.setColour(juce::TextButton::textColourOffId, juce::Colour(P::goldBright));
        applyBtn.onClick = [this] { commitValue(); };
        addAndMakeVisible(applyBtn);

        hintLabel.setText("Enter value and press Return", juce::dontSendNotification);
        hintLabel.setFont(lnf.makeRegularFont(10.0f));
        hintLabel.setColour(juce::Label::textColourId, juce::Colour(P::textMuted));
        addAndMakeVisible(hintLabel);

        setSize(224, 92);
    }

    ~ExactValueEditor() override
    {
        editor.removeListener(this);
        setLookAndFeel(nullptr);
    }

    void parentHierarchyChanged() override
    {
        if (isShowing())
            editor.grabKeyboardFocus();
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(P::panelSurface));
        g.setColour(juce::Colour(P::goldMuted).withAlpha(0.6f));
        g.drawRect(getLocalBounds().toFloat().reduced(0.5f), 0.8f);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(10, 8);
        titleLabel.setBounds(area.removeFromTop(18));
        area.removeFromTop(4);
        auto row = area.removeFromTop(26);
        applyBtn.setBounds(row.removeFromRight(46));
        row.removeFromRight(6);
        editor.setBounds(row);
        area.removeFromTop(6);
        hintLabel.setBounds(area.removeFromTop(16));
    }

private:
    void commitValue()
    {
        const float norm = std::clamp(param.getValueForText(editor.getText()), 0.0f, 1.0f);
        param.beginChangeGesture();
        param.setValueNotifyingHost(norm);
        param.endChangeGesture();
        if (doneCallback)
            doneCallback();
        if (auto* callout = findParentComponentOfClass<juce::CallOutBox>())
            callout->dismiss();
    }

    void textEditorReturnKeyPressed(juce::TextEditor&) override { commitValue(); }
    void textEditorEscapeKeyPressed(juce::TextEditor&) override
    {
        if (auto* callout = findParentComponentOfClass<juce::CallOutBox>())
            callout->dismiss();
    }

    juce::RangedAudioParameter& param;
    std::function<void()> doneCallback;
    juce::Label titleLabel;
    juce::Label hintLabel;
    juce::TextEditor editor;
    juce::TextButton applyBtn;
};

//==============================================================================
// Custom Slider subclass that intercepts right-click cleanly without dragging
class DispersionSlider final : public juce::Slider
{
public:
    DispersionSlider()
    {
        setPopupMenuEnabled(false); // We display our own full host+custom context menu
        setScrollWheelEnabled(true);
        setMouseDragSensitivity(150);
    }

    std::function<void(juce::Component&)> onContextMenu;
    std::function<void()> onDoubleClickReset;
    std::function<void(bool)> onHoverChange;

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            popupClick = true;
            if (onContextMenu)
                onContextMenu(*this);
            return;
        }
        popupClick = false;
        juce::Slider::mouseDown(e);
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (popupClick)
            return;
        juce::Slider::mouseDrag(e);
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (popupClick)
        {
            popupClick = false;
            return;
        }
        juce::Slider::mouseUp(e);
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            return;
        if (onDoubleClickReset)
        {
            onDoubleClickReset();
            return;
        }
        juce::Slider::mouseDoubleClick(e);
    }

    void mouseEnter(const juce::MouseEvent& e) override
    {
        if (onHoverChange)
            onHoverChange(true);
        juce::Slider::mouseEnter(e);
    }

    void mouseExit(const juce::MouseEvent& e) override
    {
        if (onHoverChange)
            onHoverChange(false);
        juce::Slider::mouseExit(e);
    }

private:
    bool popupClick = false;
};

//==============================================================================
// Parameter tile combining label, PianoLookAndFeel knob/fader, live readout,
// and ubiquitous right-click context menu support.
class DispersionPianoEditor::ParamControl final : public juce::Component,
                                                  private juce::AudioProcessorParameter::Listener
{
public:
    ParamControl(DispersionPianoEditor& owner,
                 PianoLookAndFeel& lnf,
                 juce::RangedAudioParameter& parameter,
                 const juce::String& shortLabel,
                 const juce::String& description,
                 ControlShape controlShape)
        : editor(owner),
          theme(lnf),
          param(parameter),
          labelText(shortLabel),
          descText(description),
          shape(controlShape)
    {
        slider.setLookAndFeel(&theme);

        switch (shape)
        {
            case ControlShape::KnobLarge:
                slider.setSliderStyle(juce::Slider::RotaryVerticalDrag);
                PianoLookAndFeel::setKnobStyle(slider, PianoLookAndFeel::Knob::Large);
                break;
            case ControlShape::KnobStandard:
                slider.setSliderStyle(juce::Slider::RotaryVerticalDrag);
                PianoLookAndFeel::setKnobStyle(slider, PianoLookAndFeel::Knob::Standard);
                break;
            case ControlShape::KnobSmall:
                slider.setSliderStyle(juce::Slider::RotaryVerticalDrag);
                PianoLookAndFeel::setKnobStyle(slider, PianoLookAndFeel::Knob::Small);
                break;
            case ControlShape::KnobCenterDetent:
                slider.setSliderStyle(juce::Slider::RotaryVerticalDrag);
                PianoLookAndFeel::setKnobStyle(slider, PianoLookAndFeel::Knob::CenterDetent);
                break;
            case ControlShape::FaderVertical:
                slider.setSliderStyle(juce::Slider::LinearVertical);
                slider.setMouseDragSensitivity(180);
                break;
            case ControlShape::FaderHorizontal:
                slider.setSliderStyle(juce::Slider::LinearHorizontal);
                slider.setMouseDragSensitivity(160);
                break;
        }

        slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        const int numSteps = param.getNumSteps();
        const double stepInterval = (param.isDiscrete() && numSteps > 1)
                                        ? (1.0 / static_cast<double>(numSteps - 1))
                                        : 0.0;
        slider.setRange(0.0, 1.0, stepInterval);
        slider.setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);

        slider.onDragStart = [this] { param.beginChangeGesture(); };
        slider.onDragEnd   = [this] { param.endChangeGesture(); };
        slider.onValueChange = [this]
        {
            if (isSyncing)
                return;
            const float norm = std::clamp(static_cast<float>(slider.getValue()), 0.0f, 1.0f);
            param.setValueNotifyingHost(norm);
            repaintValue();
            if (hovered)
                pushHover();
        };

        slider.onDoubleClickReset = [this]
        {
            param.beginChangeGesture();
            param.setValueNotifyingHost(param.getDefaultValue());
            param.endChangeGesture();
            syncFromParam();
        };

        slider.onContextMenu = [this](juce::Component& target)
        {
            editor.showContextMenuForParameter(param, target);
        };

        slider.onHoverChange = [this](bool isOver)
        {
            hovered = isOver;
            if (isOver)
                pushHover();
            else
                editor.updateHoverStatus({});
            repaintValue();
        };

        addAndMakeVisible(slider);
        param.addListener(this);
    }

    ~ParamControl() override
    {
        param.removeListener(this);
        slider.setLookAndFeel(nullptr);
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire))
            syncFromParam();
    }

    void syncFromParam()
    {
        isSyncing = true;
        slider.setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
        isSyncing = false;
        repaintValue();
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            editor.showContextMenuForParameter(param, *this);
    }

    void mouseEnter(const juce::MouseEvent&) override
    {
        hovered = true;
        pushHover();
        repaintValue();
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        hovered = false;
        editor.updateHoverStatus({});
        repaintValue();
    }

    void paint(juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds();
        const juce::String valueStr = param.getCurrentValueAsText();

        if (shape == ControlShape::FaderVertical)
        {
            auto topArea = bounds.withHeight(18);
            g.setColour(juce::Colour(P::textPrimary));
            g.setFont(theme.makeMediumFont(10.0f).withExtraKerningFactor(0.16f));
            g.drawText(labelText.toUpperCase(), topArea, juce::Justification::centred, false);

            // Subtle scale anchors for Gain fader
            const auto sb = slider.getBounds();
            g.setColour(juce::Colour(P::goldMuted).withAlpha(0.7f));
            g.setFont(theme.makeRegularFont(8.5f));
            g.drawText("+12", sb.getX() - 2, sb.getY() + 2, 22, 12, juce::Justification::centredLeft, false);
            const float unityY = static_cast<float>(sb.getY() + 8)
                               + static_cast<float>(sb.getHeight() - 16) * (1.0f - param.convertTo0to1(0.0f));
            g.setColour(juce::Colour(P::goldPrimary).withAlpha(0.85f));
            g.drawText("0", sb.getRight() - 16, static_cast<int>(unityY) - 6, 16, 12,
                       juce::Justification::centredRight, false);
            g.setColour(juce::Colour(P::goldMuted).withAlpha(0.7f));
            g.drawText("-inf", sb.getX() - 2, sb.getBottom() - 14, 24, 12, juce::Justification::centredLeft, false);

            auto botArea = bounds.withTrimmedTop(bounds.getHeight() - 18);
            g.setColour(juce::Colour(hovered ? P::goldBright : P::textMuted));
            g.setFont(theme.makeMediumFont(10.0f));
            g.drawText(valueStr, botArea, juce::Justification::centred, false);
            return;
        }

        if (shape == ControlShape::FaderHorizontal)
        {
            auto topRow = bounds.withHeight(16);
            g.setColour(juce::Colour(P::textPrimary));
            g.setFont(theme.makeMediumFont(9.5f).withExtraKerningFactor(0.14f));
            g.drawText(labelText.toUpperCase(), topRow.withTrimmedRight(62), juce::Justification::centredLeft, false);
            g.setColour(juce::Colour(hovered ? P::goldBright : P::textMuted));
            g.setFont(theme.makeMediumFont(9.5f));
            g.drawText(valueStr, topRow.removeFromRight(72), juce::Justification::centredRight, false);
            return;
        }

        // Rotary knob: label above or below? Classic sleek boutique style: label above, value below!
        const int labelH = (shape == ControlShape::KnobSmall || shape == ControlShape::KnobCenterDetent) ? 14 : 16;
        const int valH = 15;
        auto labelArea = bounds.withHeight(labelH);
        auto valArea = bounds.withTrimmedTop(bounds.getHeight() - valH);

        g.setColour(juce::Colour(hovered ? P::goldBright : P::textPrimary));
        g.setFont(theme.makeMediumFont(shape == ControlShape::KnobLarge ? 11.0f : 9.5f)
                      .withExtraKerningFactor(0.15f));
        g.drawText(labelText.toUpperCase(), labelArea, juce::Justification::centred, false);

        g.setColour(juce::Colour(hovered ? P::goldPrimary : P::textMuted));
        g.setFont(theme.makeRegularFont(shape == ControlShape::KnobLarge ? 10.5f : 9.5f));
        g.drawText(valueStr, valArea, juce::Justification::centred, false);
    }

    void resized() override
    {
        auto b = getLocalBounds();
        if (shape == ControlShape::FaderVertical)
        {
            b.removeFromTop(20);
            b.removeFromBottom(20);
            slider.setBounds(b.reduced(12, 2));
            return;
        }
        if (shape == ControlShape::FaderHorizontal)
        {
            b.removeFromTop(18);
            slider.setBounds(b.reduced(2, 0));
            return;
        }
        const int labelH = (shape == ControlShape::KnobSmall || shape == ControlShape::KnobCenterDetent) ? 14 : 16;
        const int valH = 15;
        b.removeFromTop(labelH);
        b.removeFromBottom(valH);
        const int side = juce::jmin(b.getWidth(), b.getHeight());
        slider.setBounds(b.withSizeKeepingCentre(side, side));
    }

private:
    void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
    void parameterGestureChanged(int, bool) override {}

    void repaintValue()
    {
        repaint();
    }

    void pushHover()
    {
        editor.updateHoverStatus(param.getName(32).toUpperCase() + "  ·  "
                                 + param.getCurrentValueAsText() + "  —  " + descText
                                 + "  [Right-click for menu · Double-click to reset]");
    }

    DispersionPianoEditor& editor;
    PianoLookAndFeel& theme;
    juce::RangedAudioParameter& param;
    juce::String labelText;
    juce::String descText;
    ControlShape shape;
    DispersionSlider slider;
    std::atomic<bool> dirty { false };
    bool isSyncing = false;
    bool hovered = false;
};

//==============================================================================
// Atlas-styled latch button supporting all 4 UI_atlas.png shapes
class DispersionPianoEditor::LatchControl final : public juce::Component
{
public:
    LatchControl(PianoLookAndFeel& lnf, PianoLookAndFeel::LatchStyle latchStyle, const juce::String& caption)
        : theme(lnf), style(latchStyle), text(caption)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    std::function<void()> onClick;
    std::function<void(juce::Component&)> onContextMenu;
    std::function<void(bool)> onHover;

    void setCaption(const juce::String& newText)
    {
        if (text != newText)
        {
            text = newText;
            repaint();
        }
    }

    void setToggleState(bool shouldBeOn)
    {
        if (isOn != shouldBeOn)
        {
            isOn = shouldBeOn;
            repaint();
        }
    }

    bool getToggleState() const noexcept { return isOn; }

    void mouseEnter(const juce::MouseEvent&) override
    {
        hovered = true;
        if (onHover) onHover(true);
        repaint();
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        hovered = false;
        isDown = false;
        if (onHover) onHover(false);
        repaint();
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            popupClick = true;
            if (onContextMenu)
                onContextMenu(*this);
            return;
        }
        popupClick = false;
        isDown = true;
        repaint();
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (popupClick)
        {
            popupClick = false;
            return;
        }
        const bool inside = getLocalBounds().contains(e.getPosition());
        isDown = false;
        repaint();
        if (inside && onClick)
            onClick();
    }

    void paint(juce::Graphics& g) override
    {
        theme.drawLatchButton(g, getLocalBounds().toFloat().reduced(1.0f), style, isOn, isDown, hovered);

        if (text.isNotEmpty())
        {
            g.setColour(juce::Colour((isOn || hovered) ? P::goldBright : P::textPrimary));
            g.setFont(theme.makeMediumFont(style == PianoLookAndFeel::LatchStyle::PillToggle ? 8.5f : 9.5f)
                          .withExtraKerningFactor(0.12f));
            auto tr = getLocalBounds();
            if (style == PianoLookAndFeel::LatchStyle::Square)
                tr.removeFromTop(6);
            else if (style == PianoLookAndFeel::LatchStyle::WideSwitch)
                tr.removeFromTop(5);
            g.drawText(text.toUpperCase(), tr, juce::Justification::centred, true);
        }
    }

private:
    PianoLookAndFeel& theme;
    PianoLookAndFeel::LatchStyle style;
    juce::String text;
    bool isOn = false;
    bool isDown = false;
    bool hovered = false;
    bool popupClick = false;
};

//==============================================================================
// Tri-zone WideSwitch bar snapping Saturation Curve to Soft (0%) / Cubic (50%) / Hard (100%)
class DispersionPianoEditor::CurveModeBar final : public juce::Component,
                                                  private juce::AudioProcessorParameter::Listener
{
public:
    CurveModeBar(DispersionPianoEditor& owner, PianoLookAndFeel& lnf, juce::RangedAudioParameter& parameter)
        : editor(owner), theme(lnf), param(parameter)
    {
        const std::array<const char*, 3> labels { "SOFT", "CUBIC", "HARD" };
        const std::array<float, 3> vals { 0.0f, 50.0f, 100.0f };
        for (int i = 0; i < 3; ++i)
        {
            buttons[static_cast<std::size_t>(i)] =
                std::make_unique<LatchControl>(theme, PianoLookAndFeel::LatchStyle::WideSwitch, labels[static_cast<std::size_t>(i)]);
            auto* btn = buttons[static_cast<std::size_t>(i)].get();
            const float targetRaw = vals[static_cast<std::size_t>(i)];
            btn->onClick = [this, targetRaw]
            {
                param.beginChangeGesture();
                param.setValueNotifyingHost(param.convertTo0to1(targetRaw));
                param.endChangeGesture();
                refreshStates();
            };
            btn->onContextMenu = [this](juce::Component& target)
            {
                editor.showContextMenuForParameter(param, target);
            };
            btn->onHover = [this, i](bool over)
            {
                if (!over)
                {
                    editor.updateHoverStatus({});
                    return;
                }
                const char* modeDesc[3] = {
                    "CURVE: SOFT (0%)  —  Smooth tanh compression inside the feedback loop",
                    "CURVE: CUBIC (50%)  —  Thick polynomial mid-grit saturation",
                    "CURVE: HARD (100%)  —  Sharp-knee intermodulation crunch"
                };
                editor.updateHoverStatus(juce::String(modeDesc[i]) + "  [Right-click for menu]");
            };
            addAndMakeVisible(*btn);
        }
        param.addListener(this);
        refreshStates();
    }

    ~CurveModeBar() override
    {
        param.removeListener(this);
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire))
            refreshStates();
    }

    void refreshStates()
    {
        const float pct = param.getValue() * 100.0f;
        buttons[0]->setToggleState(pct < 25.0f);
        buttons[1]->setToggleState(pct >= 25.0f && pct < 75.0f);
        buttons[2]->setToggleState(pct >= 75.0f);
    }

    void resized() override
    {
        auto b = getLocalBounds();
        const int gap = 4;
        const int w = (b.getWidth() - gap * 2) / 3;
        for (int i = 0; i < 3; ++i)
        {
            buttons[static_cast<std::size_t>(i)]->setBounds(b.removeFromLeft(w));
            b.removeFromLeft(gap);
        }
    }

private:
    void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
    void parameterGestureChanged(int, bool) override {}

    DispersionPianoEditor& editor;
    PianoLookAndFeel& theme;
    juce::RangedAudioParameter& param;
    std::array<std::unique_ptr<LatchControl>, 3> buttons {};
    std::atomic<bool> dirty { false };
};

//==============================================================================
// Miniature champagne-gold oscilloscope & voice indicator in the header bar
class DispersionPianoEditor::ScopeRibbon final : public juce::Component
{
public:
    explicit ScopeRibbon(PianoLookAndFeel& lnf) : theme(lnf)
    {
        trace.fill(0.0f);
    }

    void pushSamples(const float* data, int count, int activeVoices, float peakLevel)
    {
        if (count > 0)
        {
            const int shift = std::min(count, kTraceLen);
            for (int i = 0; i < kTraceLen - shift; ++i)
                trace[static_cast<std::size_t>(i)] = trace[static_cast<std::size_t>(i + shift)];
            for (int i = 0; i < shift; ++i)
                trace[static_cast<std::size_t>(kTraceLen - shift + i)] =
                    std::clamp(data[count - shift + i], -1.5f, 1.5f);
        }
        voices = activeVoices;
        peak = std::clamp(peakLevel, 0.0f, 1.5f);
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(juce::Colour(P::trackGroove));
        g.fillRoundedRectangle(b, 2.0f);
        g.setColour(juce::Colour(P::goldMuted).withAlpha(0.65f));
        g.drawRoundedRectangle(b, 2.0f, 0.8f);

        auto waveArea = b.reduced(6.0f, 4.0f).withTrimmedRight(54.0f);
        const float midY = waveArea.getCentreY();
        const float amp = waveArea.getHeight() * 0.44f;

        // Faint baseline
        g.setColour(juce::Colour(P::goldMuted).withAlpha(0.28f));
        g.drawHorizontalLine(static_cast<int>(midY), waveArea.getX(), waveArea.getRight());

        juce::Path p;
        for (int i = 0; i < kTraceLen; ++i)
        {
            const float x = waveArea.getX() + waveArea.getWidth() * (static_cast<float>(i) / static_cast<float>(kTraceLen - 1));
            const float y = midY - std::clamp(trace[static_cast<std::size_t>(i)], -1.0f, 1.0f) * amp;
            if (i == 0) p.startNewSubPath(x, y);
            else p.lineTo(x, y);
        }
        g.setColour(juce::Colour(voices > 0 ? P::goldBright : P::goldEngraved));
        g.strokePath(p, juce::PathStrokeType(1.1f));

        // Voice count readout & dot + razor-thin peak meter on right side
        auto infoArea = b.withLeft(b.getRight() - 52.0f).reduced(2.0f, 0.0f);
        theme.drawIndicatorDot(g, { infoArea.getX() + 6.0f, midY }, 2.6f, voices > 0);
        g.setColour(juce::Colour(voices > 0 ? P::goldPrimary : P::textMuted));
        g.setFont(theme.makeMediumFont(9.5f).withExtraKerningFactor(0.08f));
        g.drawText(juce::String(voices) + "/16", infoArea.withTrimmedLeft(12.0f), juce::Justification::centredRight, false);

        // Peak bar along bottom hairline of the waveform window
        const float peakNorm = std::clamp(peak / 1.2f, 0.0f, 1.0f);
        if (peakNorm > 0.005f)
        {
            const auto peakColour = (peak > 1.0f) ? juce::Colour(0xFFE07058) : juce::Colour(P::goldPrimary).withAlpha(0.75f);
            g.setColour(peakColour);
            g.fillRect(waveArea.getX(), b.getBottom() - 2.0f, waveArea.getWidth() * peakNorm, 1.5f);
        }
    }

private:
    static constexpr int kTraceLen = 128;
    PianoLookAndFeel& theme;
    std::array<float, kTraceLen> trace {};
    int voices = 0;
    float peak = 0.0f;
};

//==============================================================================
// Native JUCE MidiKeyboardComponent bridge (message thread ONLY -> lock-free SPSC queue)
class DispersionPianoEditor::KeyboardDeck final : public juce::Component,
                                                  private juce::MidiKeyboardState::Listener
{
public:
    explicit KeyboardDeck(PluginProcessor& processor)
        : proc(processor),
          keyboard(state, juce::MidiKeyboardComponent::horizontalKeyboard)
    {
        keyboard.setColour(juce::MidiKeyboardComponent::whiteNoteColourId, juce::Colour(0xFF16161A));
        keyboard.setColour(juce::MidiKeyboardComponent::blackNoteColourId, juce::Colour(0xFF070709));
        keyboard.setColour(juce::MidiKeyboardComponent::keySeparatorLineColourId, juce::Colour(P::goldMuted).withAlpha(0.55f));
        keyboard.setColour(juce::MidiKeyboardComponent::shadowColourId, juce::Colours::black.withAlpha(0.6f));
        keyboard.setColour(juce::MidiKeyboardComponent::textLabelColourId, juce::Colour(P::textMuted));
        keyboard.setColour(juce::MidiKeyboardComponent::keyDownOverlayColourId, juce::Colour(P::goldPrimary).withAlpha(0.68f));
        keyboard.setColour(juce::MidiKeyboardComponent::mouseOverKeyOverlayColourId, juce::Colour(P::goldGlow));
        keyboard.setColour(juce::MidiKeyboardComponent::upDownButtonBackgroundColourId, juce::Colour(P::panelSurface));
        keyboard.setColour(juce::MidiKeyboardComponent::upDownButtonArrowColourId, juce::Colour(P::goldPrimary));
        keyboard.setKeyWidth(25.5f);
        keyboard.setLowestVisibleKey(36); // C2
        keyboard.setAvailableRange(12, 108);
        keyboard.setOctaveForMiddleC(4);
        keyboard.setWantsKeyboardFocus(true);

        state.addListener(this);
        addAndMakeVisible(keyboard);
    }

    ~KeyboardDeck() override
    {
        state.removeListener(this);
    }

    void setLowestOctave(int octave)
    {
        const int clamped = std::clamp(octave, 1, 6);
        keyboard.setLowestVisibleKey(clamped * 12);
    }

    void releaseAllVisualNotes()
    {
        state.allNotesOff(0);
    }

    void resized() override
    {
        keyboard.setBounds(getLocalBounds());
    }

    void paint(juce::Graphics& g) override
    {
        g.setColour(juce::Colour(P::goldMuted).withAlpha(0.55f));
        g.drawRect(getLocalBounds().toFloat().reduced(0.5f), 0.8f);
    }

private:
    void handleNoteOn(juce::MidiKeyboardState*, int, int midiNoteNumber, float velocity) override
    {
        dispersion::MidiEvent ev;
        ev.type = dispersion::MidiEvent::NoteOn;
        ev.data1 = static_cast<std::uint8_t>(std::clamp(midiNoteNumber, 0, 127));
        ev.data2 = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::round(velocity * 127.0f)), 1, 127));
        proc.enqueueUiMidiEvent(ev);
    }

    void handleNoteOff(juce::MidiKeyboardState*, int, int midiNoteNumber, float) override
    {
        dispersion::MidiEvent ev;
        ev.type = dispersion::MidiEvent::NoteOff;
        ev.data1 = static_cast<std::uint8_t>(std::clamp(midiNoteNumber, 0, 127));
        ev.data2 = 0;
        proc.enqueueUiMidiEvent(ev);
    }

    PluginProcessor& proc;
    juce::MidiKeyboardState state;
    juce::MidiKeyboardComponent keyboard;
};

//==============================================================================
DispersionPianoEditor::DispersionPianoEditor(PluginProcessor& processor)
    : juce::AudioProcessorEditor(processor),
      proc(processor),
      pianoLnf(std::make_unique<PianoLookAndFeel>())
{
    setLookAndFeel(pianoLnf.get());
    setOpaque(true);
    setWantsKeyboardFocus(true);

    // Header preset pill & live waveform scope ribbon
    presetButton = std::make_unique<LatchControl>(
        *pianoLnf, PianoLookAndFeel::LatchStyle::WideSwitch,
        PluginProcessor::getPresetName(proc.getLastAppliedPreset()));
    presetButton->onClick = [this] { showPresetMenu(*presetButton); };
    presetButton->onContextMenu = [this](juce::Component& target) { showEditorContextMenu(target); };
    presetButton->onHover = [this](bool over)
    {
        updateHoverStatus(over ? "PRESETS  —  Click to browse patches · Right-click for instrument menu" : juce::String());
    };
    addAndMakeVisible(*presetButton);

    scopeRibbon = std::make_unique<ScopeRibbon>(*pianoLnf);
    addAndMakeVisible(*scopeRibbon);

    buildControls();

    // Sustain PillToggle & Panic Circle latch (UI_atlas.png bottom row)
    sustainToggle = std::make_unique<LatchControl>(*pianoLnf, PianoLookAndFeel::LatchStyle::PillToggle, "");
    lastSeenAudioPedal = proc.isSustainPedalDown();
    sustainDown = lastSeenAudioPedal;
    sustainToggle->setToggleState(sustainDown);
    sustainToggle->onClick = [this] { sendSustainState(!sustainDown); };
    sustainToggle->onContextMenu = [this](juce::Component& target) { showEditorContextMenu(target); };
    sustainToggle->onHover = [this](bool over)
    {
        updateHoverStatus(over ? "SUSTAIN HOLD (CC 64)  —  Holds played notes for drones and stiff-wire resonance" : juce::String());
    };
    addAndMakeVisible(*sustainToggle);

    panicButton = std::make_unique<LatchControl>(*pianoLnf, PianoLookAndFeel::LatchStyle::Circle, "");
    panicButton->onClick = [this] { sendPanic(); };
    panicButton->onContextMenu = [this](juce::Component& target) { showEditorContextMenu(target); };
    panicButton->onHover = [this](bool over)
    {
        updateHoverStatus(over ? "PANIC (ALL NOTES OFF)  —  Immediately damps all active voices" : juce::String());
    };
    addAndMakeVisible(*panicButton);

    // Octave shift Square latches beside the keyboard
    octDownButton = std::make_unique<LatchControl>(*pianoLnf, PianoLookAndFeel::LatchStyle::Square, "OCT-");
    octDownButton->onClick = [this]
    {
        displayedOctave = std::clamp(displayedOctave - 1, 1, 6);
        if (keyboardDeck != nullptr)
            keyboardDeck->setLowestOctave(displayedOctave);
        repaint(kKeyDeck);
    };
    octDownButton->onContextMenu = [this](juce::Component& target) { showEditorContextMenu(target); };
    octDownButton->onHover = [this](bool over)
    {
        updateHoverStatus(over ? "OCTAVE DOWN  —  Shift visible keyboard range down one octave" : juce::String());
    };
    addAndMakeVisible(*octDownButton);

    octUpButton = std::make_unique<LatchControl>(*pianoLnf, PianoLookAndFeel::LatchStyle::Square, "OCT+");
    octUpButton->onClick = [this]
    {
        displayedOctave = std::clamp(displayedOctave + 1, 1, 6);
        if (keyboardDeck != nullptr)
            keyboardDeck->setLowestOctave(displayedOctave);
        repaint(kKeyDeck);
    };
    octUpButton->onContextMenu = [this](juce::Component& target) { showEditorContextMenu(target); };
    octUpButton->onHover = [this](bool over)
    {
        updateHoverStatus(over ? "OCTAVE UP  —  Shift visible keyboard range up one octave" : juce::String());
    };
    addAndMakeVisible(*octUpButton);

    keyboardDeck = std::make_unique<KeyboardDeck>(proc);
    addAndMakeVisible(*keyboardDeck);

    setSize(kWidth, kHeight);
    resized();
    startTimerHz(30);
}

DispersionPianoEditor::~DispersionPianoEditor()
{
    // Always dismiss active popup menus and CallOutBox BEFORE tearing down LookAndFeel or child controls
    if (activeCallout != nullptr)
    {
        activeCallout->dismiss();
        activeCallout = nullptr;
    }
    juce::PopupMenu::dismissAllActiveMenus();
    stopTimer();
    paramControls.clear();
    curveModeBar.reset();
    presetButton.reset();
    scopeRibbon.reset();
    sustainToggle.reset();
    panicButton.reset();
    octDownButton.reset();
    octUpButton.reset();
    keyboardDeck.reset();
    setLookAndFeel(nullptr);
}

void DispersionPianoEditor::buildControls()
{
    auto add = [this](juce::RangedAudioParameter* param,
                      const juce::String& label,
                      const juce::String& desc,
                      ControlShape shape,
                      juce::Rectangle<int> bounds)
    {
        if (param == nullptr)
            return;
        auto ctrl = std::make_unique<ParamControl>(*this, *pianoLnf, *param, label, desc, shape);
        ctrl->setBounds(bounds);
        addAndMakeVisible(*ctrl);
        paramControls.push_back(std::move(ctrl));
    };

    // -------------------------------------------------------------------------
    // I. THE HAMMER (Exciter) — kMod1 { 16, 62, 204, 466 }
    // -------------------------------------------------------------------------
    add(proc.hardnessParam,   "Hardness",    "Exciter SVF cutoff: felt thud to metallic tack",      ControlShape::KnobLarge,       { kMod1.getX() + 34, kMod1.getY() + 40, 136, 152 });
    add(proc.massParam,       "Mass",        "Duration & low-end weight of hammer polynomial pulse", ControlShape::KnobStandard,    { kMod1.getX() + 14, kMod1.getY() + 206, 86, 108 });
    add(proc.scrapeParam,     "Scrape",      "Balance: tonal polynomial pulse to felt noise burst",  ControlShape::KnobStandard,    { kMod1.getX() + 104, kMod1.getY() + 206, 86, 108 });
    add(proc.pulsePhaseParam, "Pulse Phase", "Starting phase & asymmetry of the hammer strike",      ControlShape::KnobSmall,       { kMod1.getX() + 56, kMod1.getY() + 320, 92, 86 });
    add(proc.strikePosParam,  "Strike Pos",  "Bridge (glassy/nasal) to center (hollow/fundamental)", ControlShape::FaderHorizontal, { kMod1.getX() + 16, kMod1.getY() + 410, 172, 38 });

    // -------------------------------------------------------------------------
    // II. STIFF WIRE (Resonator) — kMod2 { 230, 62, 224, 466 }
    // -------------------------------------------------------------------------
    add(proc.stiffnessParam,       "Stiffness (B)", "All-pass dispersion stretching bass partials metallic", ControlShape::KnobLarge,        { kMod2.getX() + 44, kMod2.getY() + 40, 136, 152 });
    add(proc.decayParam,           "Decay",         "Base sustain time (up to 60 s organic drone)",          ControlShape::KnobStandard,     { kMod2.getX() + 18, kMod2.getY() + 206, 90, 108 });
    add(proc.dampingParam,         "Damping",       "One-pole loss filter: bright wire to muted wood",       ControlShape::KnobStandard,     { kMod2.getX() + 116, kMod2.getY() + 206, 90, 108 });
    add(proc.dispersionOrderParam, "Stages",        "Number of active all-pass dispersion stages (1–8)",     ControlShape::KnobSmall,        { kMod2.getX() + 18, kMod2.getY() + 340, 90, 104 });
    add(proc.keytrackDampParam,    "Keytrack",      "Faster damping on high notes vs low registers",         ControlShape::KnobCenterDetent, { kMod2.getX() + 116, kMod2.getY() + 340, 90, 104 });

    // -------------------------------------------------------------------------
    // III. SATURATION (Loop Drive) — kMod3 { 464, 62, 198, 466 }
    // -------------------------------------------------------------------------
    add(proc.driveParam,     "Drive",       "Lowers feedback knee for velocity-driven sub growl",     ControlShape::KnobLarge,        { kMod3.getX() + 31, kMod3.getY() + 40, 136, 152 });
    add(proc.asymmetryParam, "Asymmetry",   "Off-center bias for even harmonics & thick rumble",      ControlShape::KnobCenterDetent, { kMod3.getX() + 12, kMod3.getY() + 206, 84, 108 });
    add(proc.velDriveParam,  "Vel -> Drive","Scales hard playing into intermodulation growl",         ControlShape::KnobStandard,     { kMod3.getX() + 102, kMod3.getY() + 206, 84, 108 });
    add(proc.curveParam,     "Curve",       "Morphs Soft (tanh) -> Cubic -> Hard-ish knee",           ControlShape::FaderHorizontal,  { kMod3.getX() + 16, kMod3.getY() + 340, 166, 46 });

    if (proc.curveParam != nullptr)
    {
        curveModeBar = std::make_unique<CurveModeBar>(*this, *pianoLnf, *proc.curveParam);
        curveModeBar->setBounds(kMod3.getX() + 16, kMod3.getY() + 404, 166, 36);
        addAndMakeVisible(*curveModeBar);
    }

    // -------------------------------------------------------------------------
    // IV. THE WEAR (Chaos Drift) — kMod4 { 672, 62, 214, 466 }
    // -------------------------------------------------------------------------
    add(proc.wearParam,       "Wear / Drift", "Master amount for Lorenz chaotic physical modulation", ControlShape::KnobLarge,    { kMod4.getX() + 39, kMod4.getY() + 40, 136, 152 });
    add(proc.pitchDriftParam, "Pitch Drift",  "Chaotic modulation of fractional wire delay length",   ControlShape::KnobStandard, { kMod4.getX() + 14, kMod4.getY() + 206, 90, 108 });
    add(proc.dampDriftParam,  "Damp Drift",   "Chaotic breathing of the loop damping cutoff",         ControlShape::KnobStandard, { kMod4.getX() + 110, kMod4.getY() + 206, 90, 108 });
    add(proc.chaosRateParam,  "Chaos Rate",   "Speed & inertia of the 3D Lorenz attractor",           ControlShape::KnobSmall,    { kMod4.getX() + 14, kMod4.getY() + 340, 90, 104 });
    add(proc.chaosSpreadParam,"Spread",       "Independent per-voice Lorenz seed offset",             ControlShape::KnobSmall,    { kMod4.getX() + 110, kMod4.getY() + 340, 90, 104 });

    // -------------------------------------------------------------------------
    // V. GLOBAL (Output) — kMod5 { 896, 62, 168, 466 }
    // -------------------------------------------------------------------------
    add(proc.velHardnessParam,  "Vel -> Hard", "Acoustic velocity link to hammer brightness",         ControlShape::KnobSmall,        { kMod5.getX() + 10, kMod5.getY() + 42, 80, 96 });
    add(proc.unisonDetuneParam, "Unison",      "Triple-string piano course beating (cents)",          ControlShape::KnobSmall,        { kMod5.getX() + 10, kMod5.getY() + 150, 80, 96 });
    add(proc.transposeParam,    "Transpose",   "Sub-register / octave shift (-12 to +12 semitones)",  ControlShape::KnobCenterDetent, { kMod5.getX() + 10, kMod5.getY() + 258, 80, 96 });
    add(proc.gainParam,         "Gain",        "Master output trim (-inf to +12 dB, unity at 0 dB)",  ControlShape::FaderVertical,    { kMod5.getX() + 94, kMod5.getY() + 42, 66, 314 });
}

void DispersionPianoEditor::paint(juce::Graphics& g)
{
    pianoLnf->drawPianoPanel(g, getLocalBounds());
    pianoLnf->drawHeaderBar(g, { 0, 0, getWidth(), kHeaderH }, "DISPERSION PIANO");

    // Module boxes matching UI_atlas.png obsidian & champagne-gold language
    pianoLnf->drawModuleBox(g, "I · THE HAMMER",   kMod1.toFloat());
    pianoLnf->drawModuleBox(g, "II · STIFF WIRE",  kMod2.toFloat());
    pianoLnf->drawModuleBox(g, "III · SATURATION", kMod3.toFloat());
    pianoLnf->drawModuleBox(g, "IV · THE WEAR",    kMod4.toFloat());
    pianoLnf->drawModuleBox(g, "V · GLOBAL",       kMod5.toFloat());

    // Hairline horizontal dividers inside modules for architectural calm
    pianoLnf->drawGroove(g, kMod1.getY() + 198, kMod1.getX() + 18, kMod1.getRight() - 18);
    pianoLnf->drawGroove(g, kMod2.getY() + 198, kMod2.getX() + 18, kMod2.getRight() - 18);
    pianoLnf->drawGroove(g, kMod3.getY() + 198, kMod3.getX() + 18, kMod3.getRight() - 18);
    pianoLnf->drawGroove(g, kMod4.getY() + 198, kMod4.getX() + 18, kMod4.getRight() - 18);

    // Captions for Sustain & Panic latches in Global column
    g.setColour(juce::Colour(P::textMuted));
    g.setFont(pianoLnf->makeMediumFont(9.0f).withExtraKerningFactor(0.18f));
    g.drawText("HOLD",  kMod5.getX() + 16, kMod5.getBottom() - 34, 70, 14, juce::Justification::centred, false);
    g.drawText("PANIC", kMod5.getX() + 96, kMod5.getBottom() - 34, 60, 14, juce::Justification::centred, false);

    // Bridge / Center anchors below Strike Position fader
    g.setColour(juce::Colour(P::goldMuted));
    g.setFont(pianoLnf->makeRegularFont(8.5f).withExtraKerningFactor(0.12f));
    g.drawText("BRIDGE", kMod1.getX() + 16, kMod1.getBottom() - 18, 60, 12, juce::Justification::centredLeft, false);
    g.drawText("CENTER", kMod1.getRight() - 76, kMod1.getBottom() - 18, 60, 12, juce::Justification::centredRight, false);

    // Octave label beside keyboard shift buttons
    g.setColour(juce::Colour(P::textMuted));
    g.setFont(pianoLnf->makeMediumFont(9.0f).withExtraKerningFactor(0.14f));
    g.drawText("C" + juce::String(displayedOctave), kKeyDeck.getX(), kKeyDeck.getY() + 42, 46, 20,
               juce::Justification::centred, false);

    // Bottom status / hover bar
    g.setColour(juce::Colour(hoverText.isNotEmpty() ? P::goldPrimary : P::textMuted));
    g.setFont(pianoLnf->makeRegularFont(10.0f).withExtraKerningFactor(0.06f));
    const juce::String statusLine = hoverText.isNotEmpty()
        ? hoverText
        : juce::String("EXTENDED KARPLUS-STRONG WAVEGUIDE  ·  STIFF-WIRE DISPERSION  ·  RIGHT-CLICK ANY CONTROL FOR CONTEXT MENU");
    g.drawText(statusLine, kStatusBar, juce::Justification::centred, true);
}

void DispersionPianoEditor::resized()
{
    if (presetButton != nullptr)
        presetButton->setBounds(16, 10, 168, 28);
    if (scopeRibbon != nullptr)
        scopeRibbon->setBounds(kWidth - 216, 10, 200, 28);

    if (sustainToggle != nullptr)
        sustainToggle->setBounds(kMod5.getX() + 26, kMod5.getBottom() - 66, 52, 26);
    if (panicButton != nullptr)
        panicButton->setBounds(kMod5.getX() + 110, kMod5.getBottom() - 72, 34, 34);

    if (octDownButton != nullptr)
        octDownButton->setBounds(kKeyDeck.getX(), kKeyDeck.getY() + 68, 46, 36);
    if (octUpButton != nullptr)
        octUpButton->setBounds(kKeyDeck.getX(), kKeyDeck.getY() + 2, 46, 36);
    if (keyboardDeck != nullptr)
        keyboardDeck->setBounds(kKeyDeck.getX() + 54, kKeyDeck.getY(), kKeyDeck.getWidth() - 54, kKeyDeck.getHeight());
}

void DispersionPianoEditor::mouseDown(const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
        showEditorContextMenu(*this);
}

void DispersionPianoEditor::timerCallback()
{
    for (auto& ctrl : paramControls)
        ctrl->syncIfDirty();
    if (curveModeBar != nullptr)
        curveModeBar->syncIfDirty();

    const int currentPreset = proc.getLastAppliedPreset();
    if (currentPreset != lastSyncedPreset)
    {
        lastSyncedPreset = currentPreset;
        refreshPresetLabel();
    }

    // Race-free HOLD sync: never snap a user's UI click back off while waiting for the audio
    // thread to consume the queued Sustain event, yet still follow external MIDI CC 64 edges.
    const bool pedalDown = proc.isSustainPedalDown();
    if (sustainPendingUi)
    {
        if (pedalDown == sustainPendingTarget)
        {
            sustainPendingUi = false;
            lastSeenAudioPedal = pedalDown;
        }
        else if (pedalDown != lastSeenAudioPedal)
        {
            sustainPendingUi = false;
            lastSeenAudioPedal = pedalDown;
            sustainDown = pedalDown;
            if (sustainToggle != nullptr)
                sustainToggle->setToggleState(pedalDown);
        }
    }
    else if (pedalDown != lastSeenAudioPedal)
    {
        lastSeenAudioPedal = pedalDown;
        if (pedalDown != sustainDown)
        {
            sustainDown = pedalDown;
            if (sustainToggle != nullptr)
                sustainToggle->setToggleState(pedalDown);
        }
    }

    std::array<float, 256> scopeTemp {};
    const int n = proc.readScopeSamples(scopeTemp.data(), static_cast<int>(scopeTemp.size()));
    const int voices = proc.getActiveVoiceCount();
    const float peak = proc.getOutputPeakLevel();

    if (scopeRibbon != nullptr && (n > 0 || voices != lastVoiceCount || peak > 0.001f))
    {
        scopeRibbon->pushSamples(scopeTemp.data(), n, voices, peak);
        lastVoiceCount = voices;
    }
}

void DispersionPianoEditor::updateHoverStatus(const juce::String& text)
{
    if (hoverText != text)
    {
        hoverText = text;
        repaint(kStatusBar);
    }
}

void DispersionPianoEditor::refreshPresetLabel()
{
    const int currentPreset = proc.getLastAppliedPreset();
    lastSyncedPreset = currentPreset;
    if (presetButton != nullptr)
        presetButton->setCaption(PluginProcessor::getPresetName(currentPreset));
}

void DispersionPianoEditor::sendSustainState(bool down)
{
    lastSeenAudioPedal = proc.isSustainPedalDown();
    sustainPendingUi = true;
    sustainPendingTarget = down;
    sustainDown = down;
    if (sustainToggle != nullptr)
        sustainToggle->setToggleState(down);
    dispersion::MidiEvent ev;
    ev.type = dispersion::MidiEvent::Sustain;
    ev.data1 = down ? 1u : 0u;
    proc.enqueueUiMidiEvent(ev);
}

void DispersionPianoEditor::sendPanic()
{
    lastSeenAudioPedal = proc.isSustainPedalDown();
    sustainPendingUi = true;
    sustainPendingTarget = false;
    sustainDown = false;
    if (sustainToggle != nullptr)
        sustainToggle->setToggleState(false);
    if (keyboardDeck != nullptr)
        keyboardDeck->releaseAllVisualNotes();
    dispersion::MidiEvent ev;
    ev.type = dispersion::MidiEvent::AllNotesOff;
    proc.enqueueUiMidiEvent(ev);
}

//==============================================================================
// Context Menu (VST3 Host Context Menu + Full PianoLookAndFeel Custom Actions)
void DispersionPianoEditor::showContextMenuForParameter(juce::RangedAudioParameter& param,
                                                        juce::Component& target)
{
    juce::PopupMenu menu;
    menu.setLookAndFeel(pianoLnf.get());

    // 1. Merge host-provided VST3 context menu items (automation, MIDI learn, quick controls)
    // Hold hostMenu alive in a shared_ptr for the full lifetime of the async popup menu!
    std::shared_ptr<juce::HostProvidedContextMenu> keptHostMenu;
    if (auto* hostContext = getHostContext())
    {
        if (auto hostMenu = hostContext->getContextMenuForParameter(&param))
        {
            auto hostPopup = hostMenu->getEquivalentPopupMenu();
            if (hostPopup.getNumItems() > 0)
            {
                keptHostMenu = std::move(hostMenu);
                menu = std::move(hostPopup);
                menu.setLookAndFeel(pianoLnf.get());
                menu.addSeparator();
            }
        }
    }

    const juce::Component::SafePointer<DispersionPianoEditor> safeThis(this);
    const juce::Component::SafePointer<juce::Component> safeTarget(&target);
    juce::RangedAudioParameter* paramPtr = &param;

    // 2. Parameter header readout
    menu.addItem(param.getName(32).toUpperCase() + "  ·  " + param.getCurrentValueAsText(), false, false, {});
    menu.addSeparator();

    // 3. Reset to Default
    const juce::String defaultText = param.getText(param.getDefaultValue(), 32);
    menu.addItem("Reset to Default (" + defaultText + ")", [safeThis, paramPtr]
    {
        if (safeThis == nullptr || paramPtr == nullptr)
            return;
        paramPtr->beginChangeGesture();
        paramPtr->setValueNotifyingHost(paramPtr->getDefaultValue());
        paramPtr->endChangeGesture();
    });

    // 4. Set Exact Value... (opens sleek CallOutBox inline editor)
    menu.addItem("Set Exact Value...", [safeThis, safeTarget, paramPtr]
    {
        if (safeThis != nullptr && safeTarget != nullptr && paramPtr != nullptr)
            safeThis->showExactValueCallout(*paramPtr, *safeTarget);
    });

    // 5. Tailored Quick Values submenu
    juce::PopupMenu quickMenu;
    quickMenu.setLookAndFeel(pianoLnf.get());
    const float currentRaw = param.convertFrom0to1(param.getValue());
    const auto& range = param.getNormalisableRange();
    const float tickTol = std::max(0.001f, (range.end - range.start) * 0.002f);
    const auto choices = getQuickChoicesForParam(param);
    for (const auto& qc : choices)
    {
        const bool isTicked = std::abs(currentRaw - qc.rawValue) <= tickTol;
        const float rawVal = qc.rawValue;
        quickMenu.addItem(qc.label, true, isTicked, [safeThis, paramPtr, rawVal]
        {
            if (safeThis == nullptr || paramPtr == nullptr)
                return;
            const float norm = std::clamp(paramPtr->convertTo0to1(rawVal), 0.0f, 1.0f);
            paramPtr->beginChangeGesture();
            paramPtr->setValueNotifyingHost(norm);
            paramPtr->endChangeGesture();
        });
    }
    menu.addSubMenu("Quick Values", quickMenu);

    menu.addSeparator();

    // 6. Clipboard Copy / Paste
    menu.addItem("Copy Value", [safeThis, paramPtr]
    {
        if (safeThis != nullptr && paramPtr != nullptr)
            juce::SystemClipboard::copyTextToClipboard(paramPtr->getCurrentValueAsText());
    });

    const juce::String clip = juce::SystemClipboard::getTextFromClipboard().trim();
    const juce::String clipLower = clip.toLowerCase();
    const bool isNumeric = clip.containsAnyOf("0123456789");
    const bool isSpecialKeyword = (param.getParameterID() == DispersionParamIDs::gain && clipLower.contains("inf"))
                               || (param.getParameterID() == DispersionParamIDs::curve
                                   && (clipLower.contains("soft") || clipLower.contains("cubic") || clipLower.contains("hard")));
    const bool canPaste = clip.isNotEmpty() && clip.length() <= 32 && (isNumeric || isSpecialKeyword);
    menu.addItem("Paste Value" + (canPaste ? " (" + clip + ")" : juce::String()), canPaste, false, [safeThis, paramPtr, clip]
    {
        if (safeThis == nullptr || paramPtr == nullptr)
            return;
        const float norm = std::clamp(paramPtr->getValueForText(clip), 0.0f, 1.0f);
        paramPtr->beginChangeGesture();
        paramPtr->setValueNotifyingHost(norm);
        paramPtr->endChangeGesture();
    });

    menu.addSeparator();

    // 7. Global Reset
    menu.addItem("Reset All Parameters to Default", [safeThis]
    {
        if (safeThis == nullptr)
            return;
        safeThis->proc.resetAllParametersToDefault();
        safeThis->refreshPresetLabel();
    });

    menu.showMenuAsync(juce::PopupMenu::Options()
                           .withTargetComponent(&target)
                           .withMousePosition()
                           .withStandardItemHeight(24),
                       [keptHostMenu](int)
                       {
                           // Keeps VST3 HostProvidedContextMenu alive until popup closes
                       });
}

void DispersionPianoEditor::showExactValueCallout(juce::RangedAudioParameter& param,
                                                  juce::Component& target)
{
    if (activeCallout != nullptr)
    {
        activeCallout->dismiss();
        activeCallout = nullptr;
    }
    const juce::Component::SafePointer<DispersionPianoEditor> safeThis(this);
    auto content = std::make_unique<ExactValueEditor>(*pianoLnf, param, [safeThis]
    {
        if (safeThis != nullptr)
            safeThis->repaint();
    });
    const auto localTargetArea = getLocalArea(&target, target.getLocalBounds());
    activeCallout = &juce::CallOutBox::launchAsynchronously(std::move(content), localTargetArea, this);
}

void DispersionPianoEditor::showPresetMenu(juce::Component& target)
{
    juce::PopupMenu menu;
    menu.setLookAndFeel(pianoLnf.get());
    const juce::Component::SafePointer<DispersionPianoEditor> safeThis(this);

    menu.addItem("FACTORY PATCHES", false, false, {});
    menu.addSeparator();

    for (int i = 0; i < PluginProcessor::kNumPresets; ++i)
    {
        const bool active = (proc.getLastAppliedPreset() == i);
        menu.addItem(PluginProcessor::getPresetName(i), true, active, [safeThis, i]
        {
            if (safeThis == nullptr)
                return;
            safeThis->proc.applyPreset(i);
            safeThis->refreshPresetLabel();
        });
    }

    menu.addSeparator();
    menu.addItem("Reset All Parameters to Default", [safeThis]
    {
        if (safeThis == nullptr)
            return;
        safeThis->proc.resetAllParametersToDefault();
        safeThis->refreshPresetLabel();
    });

    menu.showMenuAsync(juce::PopupMenu::Options()
                           .withTargetComponent(&target)
                           .withStandardItemHeight(24));
}

void DispersionPianoEditor::showEditorContextMenu(juce::Component& target)
{
    juce::PopupMenu menu;
    menu.setLookAndFeel(pianoLnf.get());
    const juce::Component::SafePointer<DispersionPianoEditor> safeThis(this);

    menu.addItem("DISPERSION PIANO", false, false, {});
    menu.addSeparator();

    juce::PopupMenu presetsMenu;
    presetsMenu.setLookAndFeel(pianoLnf.get());
    for (int i = 0; i < PluginProcessor::kNumPresets; ++i)
    {
        const bool active = (proc.getLastAppliedPreset() == i);
        presetsMenu.addItem(PluginProcessor::getPresetName(i), true, active, [safeThis, i]
        {
            if (safeThis == nullptr)
                return;
            safeThis->proc.applyPreset(i);
            safeThis->refreshPresetLabel();
        });
    }
    menu.addSubMenu("Load Patch", presetsMenu);

    menu.addItem("Sustain Hold (CC 64)", true, sustainDown, [safeThis]
    {
        if (safeThis != nullptr)
            safeThis->sendSustainState(!safeThis->sustainDown);
    });
    menu.addItem("Panic (All Notes Off)", [safeThis]
    {
        if (safeThis != nullptr)
            safeThis->sendPanic();
    });
    menu.addSeparator();
    menu.addItem("Reset All Parameters to Default", [safeThis]
    {
        if (safeThis == nullptr)
            return;
        safeThis->proc.resetAllParametersToDefault();
        safeThis->refreshPresetLabel();
    });

    menu.showMenuAsync(juce::PopupMenu::Options()
                           .withTargetComponent(&target)
                           .withMousePosition()
                           .withStandardItemHeight(24));
}
