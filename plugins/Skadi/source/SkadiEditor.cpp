// SkadiEditor.cpp — SKADI faceplate: procedural Norse panel + custom controls.
// The image reference is the spec; every control here is bound to a processor
// parameter and drawn in the panel's bronze/wood language (no stock widgets).

#include "SkadiEditor.h"
#include "PluginProcessor.h"
#include "SkadiAssets.h"

#include <cmath>

namespace
{
namespace C
{
    const juce::Colour panelDark  (0xFF171614);
    const juce::Colour boxFill    (0xFF201E1B);
    const juce::Colour boxLine    (0xFF4A4238);
    const juce::Colour bronze     (0xFF7A5433);
    const juce::Colour bronzeDark (0xFF4A341F);
    const juce::Colour gold       (0xFFC99B4A);
    const juce::Colour goldBright (0xFFE8C178);
    const juce::Colour amber      (0xFFE39A3C);
    const juce::Colour amberLit   (0xFFFFC46B);
    const juce::Colour label      (0xFFF4EEDF);
    const juce::Colour labelDim   (0xFFB9AE97);
    const juce::Colour snow       (0xFFBFD0DA);
    const juce::Colour dark       (0xFF12100E);
    const juce::Colour red        (0xFFD8503C);
}

namespace L
{
    // Left column
    constexpr int kMedX = 52,  kMedY = 34,  kMedS = 274;
    constexpr int kPlaqueX = 56, kPlaqueY = 408, kPlaqueW = 276, kPlaqueH = 40;
    constexpr int kSkadiStripX = 16, kSkadiStripY = 468, kSkadiStripW = 30, kSkadiStripH = 302;
    // Center column
    constexpr int kCenterX = 446, kCenterW = 412;
    constexpr int kModY = 40,  kModH = 414;      // MOD A + MOD C panel
    constexpr int kOscAY = 458, kOscH = 320;
    constexpr int kOscBY = 786;
    // Pillars
    constexpr int kPillar1X = 406, kPillar2X = 866, kPillarW = 30, kPillarY = 40, kPillarH = 1126;
    // Right column
    constexpr int kRightL = 898, kRightR = 1184, kRightW = kRightR - kRightL;
    constexpr int kFeY = 50,   kFeH = 226;
    constexpr int kShY = 284,  kShH = 214;
    constexpr int kCurveY = 506, kCurveH = 166;
    constexpr int kFxY = 680,  kFxH = 140;
    constexpr int kMstY = 830, kMstH = 170;
    constexpr int kRvY = 1010, kRvH = 156;
}

void drawLampDot(juce::Graphics& g, float x, float y, float d, bool lit)
{
    const auto r = juce::Rectangle<float>(x - d * 0.5f, y - d * 0.5f, d, d);
    if (lit)
    {
        g.setGradientFill(juce::ColourGradient(C::amber.withAlpha(0.5f), x, y,
                                               C::amber.withAlpha(0.0f), x + d, y, true));
        g.fillEllipse(r.expanded(d * 0.9f));
        g.setColour(C::amberLit);
    }
    else
    {
        g.setColour(C::dark.brighter(0.12f));
    }
    g.fillEllipse(r);
    g.setColour(C::bronzeDark.brighter(0.1f));
    g.drawEllipse(r, 0.8f);
}

// Draws nothing — used for horizontal sliders whose chrome the panel paints.
struct NullLookAndFeel final : juce::LookAndFeel_V4
{
    void drawLinearSlider (juce::Graphics&, int, int, int, int, float, float, float,
                           juce::Slider::SliderStyle, juce::Slider&) override {}
    void drawRotarySlider (juce::Graphics&, int, int, int, int, float, float, float,
                           juce::Slider&) override {}
};

NullLookAndFeel nullLaf;
} // namespace

//=========================================================================
// SkadiControl — one parameter: rotary knob / vertical fader / lever.
//=========================================================================
class SkadiEditor::SkadiControl final : public juce::Component
{
public:
    enum class Kind { Knob, Fader, Lever };

    SkadiControl(SkadiEditor& ed, juce::AudioProcessorParameter& p, Kind k, const juce::String& label)
        : editor(ed), param(p), kind(k), nameLabel(label)
    {
        if (kind != Kind::Lever)
        {
            slider.setRange(0.0, 1.0, 0.0);
            slider.setSliderStyle(kind == Kind::Fader ? juce::Slider::LinearVertical
                                                      : juce::Slider::RotaryHorizontalVerticalDrag);
            slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            slider.setPopupDisplayEnabled(false, false, nullptr);
            slider.setDoubleClickReturnValue(true, param.getDefaultValue());
            slider.onValueChange = [this]
            {
                param.beginChangeGesture();
                param.setValueNotifyingHost(static_cast<float>(slider.getValue()));
                param.endChangeGesture();
            };
            addAndMakeVisible(slider);
        }

        if (nameLabel.isNotEmpty())
        {
            nameLabelComponent.setText(nameLabel, juce::dontSendNotification);
            nameLabelComponent.setJustificationType(juce::Justification::centred);
            nameLabelComponent.setFont(editor.hardware().makeMediumFont(13.0f));
            nameLabelComponent.setColour(juce::Label::textColourId, C::label);
            nameLabelComponent.setInterceptsMouseClicks(false, false);
            addAndMakeVisible(nameLabelComponent);
        }
    }

    ~SkadiControl() override
    {
        slider.setLookAndFeel(nullptr);
    }

    // Layout flags — set after construction, before setBounds().
    bool horizontal        = false;
    bool transparentSlider = false;

    void paint(juce::Graphics& g) override
    {
        if (kind != Kind::Lever)
            return;

        const bool on = param.getValue() >= 0.5f;
        editor.hardware().drawToggleLever(g, getLocalBounds().toFloat(), on, isMouseOver());
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isRightButtonDown())
        {
            editor.showContextMenuForParameter(param, *this);
            return;
        }
        if (kind == Kind::Lever)
        {
            param.beginChangeGesture();
            param.setValueNotifyingHost(param.getValue() >= 0.5f ? 0.0f : 1.0f);
            param.endChangeGesture();
            repaint();
        }
    }

    void sync()
    {
        const float v = param.getValue();
        if (std::abs(v - lastSynced) <= 1.0e-6f)
            return;
        lastSynced = v;
        if (kind != Kind::Lever)
            slider.setValue(static_cast<double>(v), juce::dontSendNotification);
        repaint();
    }

    void resized() override
    {
        auto r = getLocalBounds();

        if (nameLabelComponent.getText().isNotEmpty())
        {
            auto labelArea = r.removeFromBottom(14);
            nameLabelComponent.setBounds(labelArea);
        }

        if (kind == Kind::Lever)
            return;

        if (horizontal)
        {
            slider.setSliderStyle(juce::Slider::LinearHorizontal);
            if (transparentSlider)
                slider.setLookAndFeel(&nullLaf);
            slider.setBounds(r);
            return;
        }

        if (kind == Kind::Fader)
        {
            auto knobArea = r.withSizeKeepingCentre(juce::jmin(38, r.getWidth()), r.getHeight());
            slider.setBounds(knobArea);
        }
        else
        {
            const int side = juce::jmin(r.getWidth(), r.getHeight());
            slider.setBounds(r.withSizeKeepingCentre(side, side));
        }
    }

private:
    SkadiEditor& editor;
    juce::AudioProcessorParameter& param;
    Kind kind;
    juce::String nameLabel;
    juce::Slider slider;
    juce::Label nameLabelComponent;
    float lastSynced = -1.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SkadiControl)
};

//=========================================================================
// LitSwitch — bronze latch with an inline word (inv / env / kbd).
//=========================================================================
class SkadiEditor::LitSwitch final : public juce::Component
{
public:
    LitSwitch(SkadiEditor& ed, juce::AudioProcessorParameter& p, const juce::String& t)
        : editor(ed), param(p), text(t)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paint(juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        const bool on = param.getValue() >= 0.5f;
        const auto latch = r.withWidth(juce::jmin(r.getWidth(), r.getHeight() * 1.6f));
        editor.hardware().drawLatch(g, latch, HardwareLookAndFeel::Finish::Ochre, on,
                                    isMouseButtonDown(), isMouseOver());

        g.setColour(on ? C::label : C::labelDim);
        g.setFont(editor.hardware().makeMediumFont(13.0f));
        g.drawText(text, r.withTrimmedLeft(latch.getWidth() + 6.0f),
                   juce::Justification::centredLeft, false);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isRightButtonDown())
        {
            editor.showContextMenuForParameter(param, *this);
            return;
        }
        param.beginChangeGesture();
        param.setValueNotifyingHost(param.getValue() >= 0.5f ? 0.0f : 1.0f);
        param.endChangeGesture();
        repaint();
    }

    void sync()
    {
        if (std::abs(param.getValue() - lastSynced) > 1.0e-6f)
        {
            lastSynced = param.getValue();
            repaint();
        }
    }

private:
    SkadiEditor& editor;
    juce::AudioProcessorParameter& param;
    juce::String text;
    float lastSynced = -1.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LitSwitch)
};

//=========================================================================
// LampToggle — amber indicator lamp + word, click toggles the parameter.
//=========================================================================
class SkadiEditor::LampToggle final : public juce::Component
{
public:
    LampToggle(SkadiEditor& ed, juce::AudioProcessorParameter& p, const juce::String& t,
               bool wordOnRightIn)
        : editor(ed), param(p), text(t), wordOnRight(wordOnRightIn)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paint(juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        const float d = juce::jmin(11.0f, r.getHeight() - 2.0f);
        auto lampR = juce::Rectangle<float>(r.getX(), r.getCentreY() - d * 0.5f, d, d);
        juce::Rectangle<float> textR;
        if (wordOnRight)
        {
            textR = r.withTrimmedLeft(d + 6.0f);
        }
        else
        {
            lampR = juce::Rectangle<float>(r.getRight() - d, r.getCentreY() - d * 0.5f, d, d);
            textR = r.withTrimmedRight(d + 6.0f);
        }
        editor.hardware().drawIndicatorLamp(g, lampR, param.getValue() >= 0.5f);
        g.setColour(param.getValue() >= 0.5f ? C::label : C::labelDim);
        g.setFont(editor.hardware().makeMediumFont(13.5f));
        g.drawText(text, textR, wordOnRight ? juce::Justification::centredLeft
                                            : juce::Justification::centredRight, false);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isRightButtonDown())
        {
            editor.showContextMenuForParameter(param, *this);
            return;
        }
        param.beginChangeGesture();
        param.setValueNotifyingHost(param.getValue() >= 0.5f ? 0.0f : 1.0f);
        param.endChangeGesture();
        repaint();
    }

    void sync()
    {
        if (std::abs(param.getValue() - lastSynced) > 1.0e-6f)
        {
            lastSynced = param.getValue();
            repaint();
        }
    }

private:
    SkadiEditor& editor;
    juce::AudioProcessorParameter& param;
    juce::String text;
    bool wordOnRight;
    float lastSynced = -1.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LampToggle)
};

//=========================================================================
// LampRadio — vertical/horizontal lamp+word list bound to a choice param.
//=========================================================================
class SkadiEditor::LampRadio final : public juce::Component
{
public:
    LampRadio(SkadiEditor& ed, juce::AudioProcessorParameter& p, const juce::StringArray& w,
              bool vert)
        : editor(ed), param(p), words(w), vertical(vert)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paint(juce::Graphics& g) override
    {
        const int n = words.size();
        const int sel = juce::jlimit(0, n - 1,
            static_cast<int>(std::lround(param.getValue() * static_cast<float>(n - 1))));
        for (int i = 0; i < n; ++i)
        {
            juce::Rectangle<float> cell;
            if (vertical)
                cell = getLocalBounds().toFloat().withTrimmedTop(
                    static_cast<float>(i * getHeight() / n)).withHeight(
                    static_cast<float>(getHeight() / n));
            else
                cell = getLocalBounds().toFloat().withTrimmedLeft(
                    static_cast<float>(i * getWidth() / n)).withWidth(
                    static_cast<float>(getWidth() / n));

            const bool on = (i == sel);
            const float d = vertical ? 11.0f : 10.0f;
            auto lampR = juce::Rectangle<float>(cell.getX(), cell.getCentreY() - d * 0.5f, d, d);
            editor.hardware().drawIndicatorLamp(g, lampR, on);
            g.setColour(on ? C::label : C::labelDim);
            g.setFont(editor.hardware().makeMediumFont(vertical ? 13.5f : 13.0f));
            g.drawText(words[i], cell.withTrimmedLeft(d + 5.0f),
                       juce::Justification::centredLeft, false);
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isRightButtonDown())
        {
            editor.showContextMenuForParameter(param, *this);
            return;
        }
        const int n = words.size();
        if (n < 2)
            return;
        int idx;
        if (vertical)
            idx = juce::jlimit(0, n - 1, e.y * n / juce::jmax(1, getHeight()));
        else
            idx = juce::jlimit(0, n - 1, e.x * n / juce::jmax(1, getWidth()));
        param.beginChangeGesture();
        param.setValueNotifyingHost(static_cast<float>(idx) / static_cast<float>(n - 1));
        param.endChangeGesture();
        repaint();
    }

    void sync()
    {
        if (std::abs(param.getValue() - lastSynced) > 1.0e-6f)
        {
            lastSynced = param.getValue();
            repaint();
        }
    }

private:
    SkadiEditor& editor;
    juce::AudioProcessorParameter& param;
    juce::StringArray words;
    bool vertical;
    float lastSynced = -1.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LampRadio)
};

//=========================================================================
// LedStrip — horizontal lamp row(s) bound to one parameter per cell.
//=========================================================================
class SkadiEditor::LedStrip final : public juce::Component
{
public:
    struct Cell { juce::AudioProcessorParameter* param; juce::String word; };

    LedStrip(SkadiEditor& ed, std::vector<Cell> c) : editor(ed), cells(std::move(c))
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paint(juce::Graphics& g) override
    {
        const int n = static_cast<int>(cells.size());
        for (int i = 0; i < n; ++i)
        {
            auto cell = getLocalBounds().toFloat().withTrimmedLeft(
                static_cast<float>(i * getWidth() / n)).withWidth(
                static_cast<float>(getWidth() / n));
            const bool on = cells[(size_t) i].param != nullptr
                         && cells[(size_t) i].param->getValue() >= 0.5f;
            const float d = 10.0f;
            auto lampR = juce::Rectangle<float>(cell.getX(), cell.getCentreY() - d * 0.5f, d, d);
            editor.hardware().drawIndicatorLamp(g, lampR, on);
            g.setColour(on ? C::label : C::labelDim);
            g.setFont(editor.hardware().makeMediumFont(13.0f));
            g.drawText(cells[(size_t) i].word, cell.withTrimmedLeft(d + 5.0f),
                       juce::Justification::centredLeft, false);
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (cells.empty() || cells[0].param == nullptr)
            return;
        if (e.mods.isRightButtonDown())
        {
            editor.showContextMenuForParameter(*cells[0].param, *this);
            return;
        }
        auto& p = *cells[0].param;
        p.beginChangeGesture();
        p.setValueNotifyingHost(p.getValue() >= 0.5f ? 0.0f : 1.0f);
        p.endChangeGesture();
        repaint();
    }

    void sync()
    {
        bool any = false;
        for (size_t i = 0; i < cells.size(); ++i)
        {
            const float v = cells[i].param != nullptr ? cells[i].param->getValue() : 0.0f;
            if (std::abs(v - lastSynced[i]) > 1.0e-6f)
            {
                lastSynced[i] = v;
                any = true;
            }
        }
        if (any)
            repaint();
    }

private:
    SkadiEditor& editor;
    std::vector<Cell> cells;
    std::vector<float> lastSynced = std::vector<float>(8, -1.0f);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LedStrip)
};

//=========================================================================
// Stepper — ▲/▼ choice stepper (wave-form select on the OSC/MOD plaques).
//=========================================================================
class SkadiEditor::Stepper final : public juce::Component
{
public:
    Stepper(SkadiEditor& ed, juce::AudioProcessorParameter& p) : editor(ed), param(p)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paint(juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        auto top = r.withHeight(r.getHeight() * 0.5f);
        auto bot = r.withTrimmedTop(r.getHeight() * 0.5f);

        for (auto* half : { &top, &bot })
        {
            g.setGradientFill(juce::ColourGradient(C::bronze.brighter(0.25f), half->getCentreX(), half->getY(),
                                                   C::bronze.darker(0.35f), half->getCentreX(), half->getBottom(), false));
            g.fillRoundedRectangle(*half, 2.5f);
            g.setColour(C::gold.withAlpha(0.75f));
            g.drawRoundedRectangle(*half, 2.5f, 1.0f);
        }
        g.setColour(C::dark);
        const auto triUp = top.reduced(top.getWidth() * 0.3f, top.getHeight() * 0.3f);
        const auto triDn = bot.reduced(bot.getWidth() * 0.3f, bot.getHeight() * 0.3f);
        juce::Path p1, p2;
        p1.startNewSubPath(triUp.getCentreX(), triUp.getY());
        p1.lineTo(triUp.getRight(), triUp.getBottom());
        p1.lineTo(triUp.getX(), triUp.getBottom());
        p1.closeSubPath();
        p2.startNewSubPath(triDn.getX(), triDn.getY());
        p2.lineTo(triDn.getRight(), triDn.getY());
        p2.lineTo(triDn.getCentreX(), triDn.getBottom());
        p2.closeSubPath();
        g.fillPath(p1);
        g.fillPath(p2);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isRightButtonDown())
        {
            editor.showContextMenuForParameter(param, *this);
            return;
        }
        const int count = choiceCount();
        if (count < 2)
            return;
        int idx = static_cast<int>(std::lround(param.getValue() * static_cast<float>(count - 1)));
        idx = (e.y < getHeight() / 2) ? (idx + 1) % count
                                      : (idx + count - 1) % count;
        param.beginChangeGesture();
        param.setValueNotifyingHost(static_cast<float>(idx) / static_cast<float>(count - 1));
        param.endChangeGesture();
        repaint();
    }

    void sync()
    {
        if (std::abs(param.getValue() - lastSynced) > 1.0e-6f)
        {
            lastSynced = param.getValue();
            repaint();
        }
    }

private:
    int choiceCount() const
    {
        if (auto* c = dynamic_cast<const juce::AudioParameterChoice*>(&param))
            return c->choices.size();
        return 5;
    }

    SkadiEditor& editor;
    juce::AudioProcessorParameter& param;
    float lastSynced = -1.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Stepper)
};

//=========================================================================
// WaveDisplay — scope-style window showing the selected mod waveform.
//=========================================================================
class SkadiEditor::WaveDisplay final : public juce::Component
{
public:
    WaveDisplay(SkadiEditor& ed, PluginProcessor& proc, juce::AudioProcessorParameter& p, bool isA)
        : editor(ed), skadi(proc), param(p), modA(isA)
    {
    }

    void paint(juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour(C::dark);
        g.fillRect(r);
        g.setGradientFill(juce::ColourGradient(C::boxFill.brighter(0.05f), r.getCentreX(), r.getY(),
                                               C::dark, r.getCentreX(), r.getBottom(), false));
        g.fillRect(r.reduced(1.0f));

        const int n = 96;
        const int wave = static_cast<int>(std::lround(param.getValue() * 2.0f));
        const float phase = modA ? skadi.getModAPhase() : skadi.getModCPhase();

        juce::Path path;
        for (int i = 0; i < n; ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(n - 1);
            float v = 0.0f;
            switch (wave)
            {
                case 0:  v = 2.0f * t - 1.0f; break;                       // saw
                case 1:  v = t < 0.5f ? 0.75f : -0.75f; break;             // pulse
                default: v = 0.6f * std::sin(t * juce::MathConstants<float>::twoPi)
                           + 0.25f * std::sin(t * 2.0f * juce::MathConstants<float>::twoPi)
                           + 0.15f * std::sin(t * juce::MathConstants<float>::twoPi * 3.0f); break;
            }
            const float x = r.getX() + 4.0f + t * (r.getWidth() - 8.0f);
            const float y = r.getCentreY() - v * (r.getHeight() * 0.34f);
            if (i == 0) path.startNewSubPath(x, y); else path.lineTo(x, y);
        }
        g.setColour(C::goldBright);
        g.strokePath(path, juce::PathStrokeType(1.8f));

        // phase playhead
        const float px = r.getX() + 4.0f + phase * (r.getWidth() - 8.0f);
        g.setColour(C::amber.withAlpha(0.85f));
        g.drawLine(px, r.getY() + 3.0f, px, r.getBottom() - 3.0f, 1.2f);

        g.setColour(C::gold.withAlpha(0.8f));
        g.drawRect(r, 1.0f);
    }

private:
    SkadiEditor& editor;
    PluginProcessor& skadi;
    juce::AudioProcessorParameter& param;
    bool modA;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WaveDisplay)
};

//=========================================================================
// WheelControl — mod-wheel / pitch-wheel vertical wheel (spring-back).
//=========================================================================
class SkadiEditor::WheelControl final : public juce::Component
{
public:
    WheelControl(SkadiEditor& ed, PluginProcessor& proc, bool pitch)
        : editor(ed), skadi(proc), isPitch(pitch)
    {
        setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
    }

    void paint(juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced(2.0f);
        // slot
        g.setColour(C::dark);
        g.fillRoundedRectangle(r, 6.0f);
        g.setColour(C::bronzeDark);
        g.drawRoundedRectangle(r, 6.0f, 1.2f);

        // knurled wheel sliding in the slot
        const float travel = r.getHeight() - r.getWidth() - 8.0f;
        const float cy = r.getY() + 4.0f + r.getWidth() * 0.5f + (1.0f - value) * travel;
        auto wheel = juce::Rectangle<float>(r.getCentreX() - r.getWidth() * 0.42f,
                                            cy - r.getWidth() * 0.42f,
                                            r.getWidth() * 0.84f, r.getWidth() * 0.84f);
        g.setGradientFill(juce::ColourGradient(C::bronze.brighter(0.3f), wheel.getCentreX(), wheel.getY(),
                                               C::bronze.darker(0.4f), wheel.getCentreX(), wheel.getBottom(), false));
        g.fillRoundedRectangle(wheel, 5.0f);
        g.setColour(C::gold.withAlpha(0.8f));
        g.drawRoundedRectangle(wheel, 5.0f, 1.0f);
        // centre line
        g.setColour(C::dark.withAlpha(0.8f));
        g.drawLine(wheel.getCentreX() - wheel.getWidth() * 0.3f, wheel.getCentreY(),
                   wheel.getCentreX() + wheel.getWidth() * 0.3f, wheel.getCentreY(), 1.6f);

        // centre detent marks
        g.setColour(C::labelDim.withAlpha(0.7f));
        g.drawLine(r.getX() + 3.0f, r.getCentreY(), r.getX() + 9.0f, r.getCentreY(), 1.2f);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isRightButtonDown())
            return;
        dragging = true;
        lastY = e.y;
        startValue = value;
        push();
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (!dragging)
            return;
        const float delta = static_cast<float>(lastY - e.y) / juce::jmax(1.0f, (float) getHeight() * 0.7f);
        value = juce::jlimit(0.0f, 1.0f, startValue + delta);
        lastY = e.y;
        push();
        repaint();
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        dragging = false;
    }

    // Called from the editor's 30 Hz tick: the pitch wheel springs back.
    void tick()
    {
        if (isPitch && !dragging && std::abs(value - 0.5f) > 0.002f)
        {
            value += (0.5f - value) * 0.12f;
            push();
            repaint();
        }
    }

    void sync()
    {
        // wheels are momentary; nothing to pull from parameters
    }

private:
    void push()
    {
        const float norm = isPitch ? (value - 0.5f) * 2.0f : value;
        if (isPitch)
            skadi.setUiPitchWheel(norm);
        else
            skadi.setUiModWheel(value);
    }

    SkadiEditor& editor;
    PluginProcessor& skadi;
    bool isPitch;
    float value = 0.5f;
    float startValue = 0.5f;
    int lastY = 0;
    bool dragging = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WheelControl)
};

//=========================================================================
// MeterColumn — six LED bars showing the shaper output level.
//=========================================================================
class SkadiEditor::MeterColumn final : public juce::Component
{
public:
    MeterColumn(SkadiEditor& ed, PluginProcessor& proc, bool /*vertical*/, bool /*stereo*/)
        : editor(ed), skadi(proc)
    {
    }

    void paint(juce::Graphics& g) override
    {
        const float level = juce::jlimit(0.0f, 1.0f, skadi.getShaperLevel());
        const int bars = 6;
        const float gap = 5.0f;
        const float barH = (static_cast<float>(getHeight()) - gap * (bars - 1)) / bars;
        for (int i = 0; i < bars; ++i)
        {
            const float y = static_cast<float>(getHeight()) - (barH + gap) * static_cast<float>(i + 1);
            const float threshold = static_cast<float>(bars - 1 - i) / static_cast<float>(bars);
            const bool lit = level >= threshold + 0.04f;
            auto r = juce::Rectangle<float>(0.0f, y, static_cast<float>(getWidth()), barH);
            g.setColour(C::dark);
            g.fillRoundedRectangle(r, 2.0f);
            if (lit)
            {
                g.setGradientFill(juce::ColourGradient(C::amber.brighter(0.35f), r.getCentreX(), r.getY(),
                                                       C::amber, r.getCentreX(), r.getBottom(), false));
                g.fillRoundedRectangle(r, 2.0f);
                g.setColour(C::amberLit.withAlpha(0.9f));
            }
            else
            {
                g.setColour(C::boxLine.withAlpha(0.5f));
            }
            g.drawRoundedRectangle(r, 2.0f, 0.8f);
        }
    }

private:
    SkadiEditor& editor;
    PluginProcessor& skadi;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MeterColumn)
};

//=========================================================================
// SkadiEditor
//=========================================================================
SkadiEditor::SkadiEditor(juce::AudioProcessor& proc)
    : BasePluginEditor(proc, CustomPanel{}),
      skadi(dynamic_cast<PluginProcessor&>(proc))
{
    if (getNumChildComponents() > 0)
        basePresetBar = getChildComponent(0);

    setOpaque(true);
    layoutAll();
}

SkadiEditor::~SkadiEditor() = default;

juce::AudioProcessorParameter* SkadiEditor::findParam(const juce::String& id) const
{
    for (auto* p : skadi.getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            if (withId->paramID == id)
                return p;
    jassertfalse;
    return nullptr;
}

//-------------------------------------------------------------------------
// Placement helpers
//-------------------------------------------------------------------------
void SkadiEditor::placeKnob(const juce::String& id, const juce::String& label,
                            juce::Rectangle<int> bounds, HardwareLookAndFeel::Knob /*style*/)
{
    if (auto* par = findParam(id))
    {
        auto c = std::make_unique<SkadiControl>(*this, *par, SkadiControl::Kind::Knob, label);
        addAndMakeVisible(*c);
        c->setBounds(bounds);
        controls.push_back(std::move(c));
    }
}

void SkadiEditor::placeFader(const juce::String& id, const juce::String& label,
                             juce::Rectangle<int> bounds)
{
    if (auto* par = findParam(id))
    {
        auto c = std::make_unique<SkadiControl>(*this, *par, SkadiControl::Kind::Fader, label);
        addAndMakeVisible(*c);
        c->setBounds(bounds);
        controls.push_back(std::move(c));
    }
}

void SkadiEditor::placeLever(const juce::String& id, const juce::String& label,
                             juce::Rectangle<int> bounds)
{
    if (auto* par = findParam(id))
    {
        auto c = std::make_unique<SkadiControl>(*this, *par, SkadiControl::Kind::Lever, label);
        addAndMakeVisible(*c);
        c->setBounds(bounds);
        controls.push_back(std::move(c));
    }
}

void SkadiEditor::placeSwitch(const juce::String& id, const juce::String& text,
                              juce::Rectangle<int> bounds)
{
    if (auto* par = findParam(id))
    {
        auto s = std::make_unique<LitSwitch>(*this, *par, text);
        addAndMakeVisible(*s);
        s->setBounds(bounds);
        switches.push_back(std::move(s));
    }
}

void SkadiEditor::placeLamp(const juce::String& id, const juce::String& label,
                            juce::Rectangle<int> bounds)
{
    if (auto* par = findParam(id))
    {
        auto l = std::make_unique<LampToggle>(*this, *par, label, true);
        addAndMakeVisible(*l);
        l->setBounds(bounds);
        lamps.push_back(std::move(l));
    }
}

void SkadiEditor::placeRadio(const juce::String& id, const juce::StringArray& words,
                             juce::Rectangle<int> bounds, bool vertical)
{
    if (auto* par = findParam(id))
    {
        auto r = std::make_unique<LampRadio>(*this, *par, words, vertical);
        addAndMakeVisible(*r);
        r->setBounds(bounds);
        radios.push_back(std::move(r));
    }
}

void SkadiEditor::placeStrip(const std::vector<std::pair<juce::String, juce::String>>& cells,
                             juce::Rectangle<int> bounds, bool /*bipolarLast*/)
{
    std::vector<LedStrip::Cell> cs;
    for (const auto& c : cells)
        if (auto* par = findParam(c.first))
            cs.push_back({ par, c.second });
    if (!cs.empty())
    {
        auto s = std::make_unique<LedStrip>(*this, std::move(cs));
        addAndMakeVisible(*s);
        s->setBounds(bounds);
        strips.push_back(std::move(s));
    }
}

void SkadiEditor::placeStepper(const juce::String& id, juce::Rectangle<int> bounds)
{
    if (auto* par = findParam(id))
    {
        auto s = std::make_unique<Stepper>(*this, *par);
        addAndMakeVisible(*s);
        s->setBounds(bounds);
        steppers.push_back(std::move(s));
    }
}

//-------------------------------------------------------------------------
// layoutAll — exact geometry of the faceplate (design space = 1200x1200)
//-------------------------------------------------------------------------
void SkadiEditor::layoutAll()
{
    // waves[]/wheels[] are indexed directly below (waves[0] = ...): they must
    // be sized before any assignment, or editor creation is UB (FL crash).
    waves.resize(2);
    wheels.resize(2);

    // ---- Header ---------------------------------------------------------
    medallion = juce::ImageCache::getFromMemory(SkadiAssets::medallion_png,
                                                SkadiAssets::medallion_pngSize);

    // ---- Left column: SKADI I ------------------------------------------
    placeKnob("polyphony", "",   {  68, 486, 110,  84 });
    placeKnob("portamento", "",  {  68, 590, 110,  84 });
    placeLever("voices", "voices", { 88, 690,  72,  46 });
    placeKnob("velocity", "",    { 220, 486, 110,  84 });
    placeKnob ("atk", "",        { 220, 590, 110,  84 });
    placeKnob ("gshift", "shift",{ 214, 690,  68,  66 });
    placeKnob ("gmod", "mod",    { 286, 690,  68,  66 });

    // ---- Left lower panel: mod-wheel column -----------------------------
    placeKnob("keytrack", "keytrack", { 220, 866, 108,  84 });
    placeKnob("ktshift", "shift",     { 204, 1016, 80,  72 });
    placeKnob("spread", "spread",     { 288, 1016, 80,  72 });

    wheels[0] = std::make_unique<WheelControl>(*this, skadi, true);
    wheels[1] = std::make_unique<WheelControl>(*this, skadi, false);
    for (auto& w : wheels)
        addAndMakeVisible(*w);
    wheels[0]->setBounds( 56, 838, 46, 220);
    wheels[1]->setBounds(114, 838, 46, 220);

    // ---- MOD A ----------------------------------------------------------
    placeStepper("ma_wave", { 560,  92, 40, 44 });
    placeLever  ("ma_sync", "",     { 622,  94, 56, 22 });
    placeLever  ("ma_env",  "",     { 690,  94, 52, 22 });
    placeLever  ("ma_lfo",  "",     { 754,  94, 50, 22 });
    placeLamp   ("ma_sync", "sync", { 606, 124, 76, 16 });
    placeLamp   ("ma_env",  "env",  { 684, 124, 68, 16 });
    placeLamp   ("ma_lfo",  "lfo",  { 756, 124, 58, 16 });
    placeKnob   ("ma_rate",  "rate",  { 448, 164, 74, 78 });
    placeKnob   ("ma_pitch", "pitch", { 552, 164, 74, 78 });
    placeKnob   ("ma_index", "index", { 656, 164, 74, 78 });
    placeKnob   ("ma_shift", "shift", { 760, 164, 74, 78 });

    waves[0] = std::make_unique<WaveDisplay>(*this, skadi, *findParam("ma_wave"), true);
    addAndMakeVisible(*waves[0]);
    waves[0]->setBounds(452, 80, 96, 74);

    // ---- MOD C ----------------------------------------------------------
    placeStepper("mc_wave", { 560, 308, 40, 44 });
    placeLever  ("mc_sync", "",     { 622, 310, 56, 22 });
    placeLever  ("mc_env",  "",     { 690, 310, 52, 22 });
    placeLever  ("mc_lfo",  "",     { 754, 310, 50, 22 });
    placeLamp   ("mc_sync", "", { 600, 342, 16, 16 });
    placeLamp   ("mc_env",  "", { 634, 342, 16, 16 });
    placeLamp   ("mc_lfo",  "", { 716, 342, 16, 16 });
    placeKnob   ("mc_rate",   "rate",   { 446, 376, 70, 74 });
    placeKnob   ("mc_motion", "motion", { 536, 376, 70, 74 });
    placeKnob   ("mc_vol",    "vol",    { 626, 376, 70, 74 });
    placeKnob   ("mc_filter", "filter", { 716, 376, 70, 74 });
    placeKnob   ("mc_moda",   "mod:A",  { 800, 376, 54, 74 });

    waves[1] = std::make_unique<WaveDisplay>(*this, skadi, *findParam("mc_wave"), false);
    addAndMakeVisible(*waves[1]);
    waves[1]->setBounds(452, 296, 96, 72);

    // ---- OSC A ----------------------------------------------------------
    placeStepper("oa_wave", { 606, 466, 36, 32 });
    placeStepper("oa_wt",   { 650, 466, 36, 32 }); // wavetable bank select
    placeKnob   ("oa_motion", "motion", { 452, 506, 76, 74 });
    placeRadio  ("oa_wave", { "saw", "pulse", "wavetable" }, { 452, 588, 250, 20 }, false);
    placeKnob   ("oa_index",    "index", { 452, 616, 76, 74 });
    placeKnob   ("oa_indexmod", "index", { 548, 616, 76, 74 });
    placeKnob   ("oa_shift",   "shift",   { 452, 700, 76, 74 });
    placeKnob   ("oa_octave", "octave",   { 536, 700, 76, 74 });
    placeKnob   ("oa_fine",   "cent",     { 620, 700, 76, 74 });
    placeFader  ("oa_atk", "a",   { 706, 500, 26, 240 });
    placeFader  ("oa_dec", "d",   { 736, 500, 26, 240 });
    placeFader  ("oa_sus", "s",   { 766, 500, 26, 240 });
    placeFader  ("oa_rel", "r",   { 796, 500, 26, 240 });
    placeFader  ("oa_vol", "vol", { 826, 500, 26, 240 });

    {
        auto* c = new SkadiControl(*this, *findParam("oa_sweep"), SkadiControl::Kind::Fader, "");
        c->horizontal = true;
        c->transparentSlider = true;
        controls.push_back(std::unique_ptr<SkadiControl>(c));
        addAndMakeVisible(*c);
        c->setBounds(552, 524, 148, 30);
    }

    // ---- OSC B ----------------------------------------------------------
    placeStepper("ob_wave", { 606, 794, 36, 32 });
    placeStepper("ob_wt",   { 650, 794, 36, 32 }); // wavetable bank select
    placeKnob   ("ob_motion", "motion", { 452, 834, 76, 74 });
    placeRadio  ("ob_wave", { "saw", "pulse", "wavetable" }, { 452, 916, 250, 20 }, false);
    placeKnob   ("ob_index",    "index", { 452, 944, 76, 74 });
    placeKnob   ("ob_indexmod", "index", { 548, 944, 76, 74 });
    placeKnob   ("ob_shift",   "shift",   { 452, 1028, 76, 74 });
    placeKnob   ("ob_octave", "octave",   { 536, 1028, 76, 74 });
    placeKnob   ("ob_fine",   "cent",     { 620, 1028, 76, 74 });
    placeFader  ("ob_atk", "a",   { 706, 828, 26, 240 });
    placeFader  ("ob_dec", "d",   { 736, 828, 26, 240 });
    placeFader  ("ob_sus", "s",   { 766, 828, 26, 240 });
    placeFader  ("ob_rel", "r",   { 796, 828, 26, 240 });
    placeFader  ("ob_vol", "vol", { 826, 828, 26, 240 });

    {
        auto* c = new SkadiControl(*this, *findParam("ob_sweep"), SkadiControl::Kind::Fader, "");
        c->horizontal = true;
        c->transparentSlider = true;
        controls.push_back(std::unique_ptr<SkadiControl>(c));
        addAndMakeVisible(*c);
        c->setBounds(552, 852, 148, 30);
    }

    // ---- FILTER ENV -----------------------------------------------------
    placeFader ("fe_atk", "a", { 914,  96, 32, 144 });
    placeFader ("fe_dec", "d", { 950,  96, 32, 144 });
    placeFader ("fe_sus", "s", { 986,  96, 32, 144 });
    placeFader ("fe_rel", "r", {1022,  96, 32, 144 });
    placeSwitch("fe_inv", "inv", {1104, 104, 76, 40 });
    placeKnob  ("fe_amt", "amt", {1084, 156, 78, 76 });

    // ---- SHAPER ---------------------------------------------------------
    placeSwitch("sh_env", "", {1046, 294, 50, 24 });
    placeSwitch("sh_kbd", "", {1112, 294, 50, 24 });
    placeLamp  ("sh_env", "env", {1036, 330, 70, 16 });
    placeLamp  ("sh_kbd", "kbd", {1112, 330, 70, 16 });
    placeKnob  ("sh_amt", "amt",   {1138, 356, 46, 58 });
    placeKnob  ("sh_drive", "drive", { 976, 396, 80, 78 });
    placeKnob  ("sh_mix", "mix",     {1056, 396, 76, 78 });

    meters = std::make_unique<MeterColumn>(*this, skadi, true, false);
    addAndMakeVisible(*meters);
    meters->setBounds(938, 296, 16, 148);

    // ---- Curve block (curve / tone / semi) ------------------------------
    placeRadio("sh_curve", { "sine", "saturate", "clip", "wrap", "noise" },
               { 912, 516, 148, 132 }, true);
    placeKnob("sh_tone", "tone", {1076, 516, 74, 74 });
    placeKnob("semi",    "semi", {1076, 596, 74, 74 });

    // ---- EFFECTS --------------------------------------------------------
    placeStepper("fx_mode", { 912, 710, 40, 18 });
    placeRadio  ("fx_mode", { "chorus", "delay", "reverb" }, { 912, 734, 258, 22 }, false);
    placeStrip  ({ { "fx_mix", "mix" }, { "fx_time", "time" }, { "fx_feedback", "feedback" } },
                 { 912, 762, 258, 20 });
    placeStrip  ({ { "fx_pan", "pan" }, { "fx_width", "width" } }, { 912, 788, 258, 20 });

    // ---- MASTER ---------------------------------------------------------
    placeStepper("m_drive", { 912, 860, 40, 18 });
    placeLamp   ("m_drive", "drive", { 964, 858, 110, 20 });
    placeKnob   ("m_driveamt", "",    {1120, 856, 54, 56 });
    placeLamp   ("m_mute", "volume",  { 912, 916, 108, 20 });
    placeLamp   ("m_softclip", "soft clip", { 912, 946, 122, 20 });
    placeLamp   ("m_bypass", "bypass",      {1044, 946, 100, 20 });

    {
        auto* c = new SkadiControl(*this, *findParam("m_volume"), SkadiControl::Kind::Fader, "");
        c->horizontal = true;
        controls.push_back(std::unique_ptr<SkadiControl>(c));
        addAndMakeVisible(*c);
        c->setBounds(1024, 914, 88, 24);
    }

    // ---- REVERB ---------------------------------------------------------
    placeKnob("rv_size",  "size",  { 914, 1054, 76, 72 });
    placeKnob("rv_decay", "decay", {1010, 1054, 76, 72 });
    placeKnob("rv_damp",  "damp",  {1106, 1054, 76, 72 });
    placeLamp("rv_decay", "",      {1039, 1040, 14, 14 });

    setSize(1200, 1200);
}

//-------------------------------------------------------------------------
// paint — the faceplate itself
//-------------------------------------------------------------------------
void SkadiEditor::paint(juce::Graphics& g)
{
    hardware().drawHardwarePanel(g, getLocalBounds());

    // Deepen the field
    g.setColour(C::panelDark.withAlpha(0.45f));
    g.fillRect(getLocalBounds());

    drawOrnament(g);
    drawSnowflakes(g);

    // Pillars
    drawPillar(g, { L::kPillar1X, L::kPillarY, L::kPillarW, L::kPillarH });
    drawPillar(g, { L::kPillar2X, L::kPillarY, L::kPillarW, L::kPillarH });

    // ---- Header ---------------------------------------------------------
    if (medallion.isValid())
        g.drawImage(medallion, juce::Rectangle<float>(L::kMedX, L::kMedY, L::kMedS, L::kMedS));

    drawPlaque(g, { L::kPlaqueX, L::kPlaqueY, L::kPlaqueW, L::kPlaqueH }, "", 14.0f);
    g.setColour(C::label);
    g.setFont(hardware().makeMediumFont(14.0f));
    g.drawText("FROST PATCH", L::kPlaqueX, L::kPlaqueY + 2, L::kPlaqueW, L::kPlaqueH - 4,
               juce::Justification::centred);

    // "SKADI I" vertical strip
    {
        auto strip = juce::Rectangle<int>(L::kSkadiStripX, L::kSkadiStripY,
                                          L::kSkadiStripW, L::kSkadiStripH);
        g.setColour(C::dark);
        g.fillRoundedRectangle(strip.toFloat(), 4.0f);
        g.setColour(C::bronze);
        g.drawRoundedRectangle(strip.toFloat(), 4.0f, 1.2f);
        g.saveState();
        g.addTransform(juce::AffineTransform::rotation(
            juce::MathConstants<float>::halfPi,
            strip.getCentreX(), strip.getCentreY()));
        g.setColour(C::goldBright);
        g.setFont(hardware().makeRegularFont(15.0f));
        g.drawText("SKADI I", strip, juce::Justification::centred, false);
        g.restoreState();
    }

    // ---- Left arches ----------------------------------------------------
    drawArch(g, { 56, 456, 148, 306 });
    drawArch(g, {208, 456, 148, 306 });

    // ---- Left lower panel ------------------------------------------------
    drawModuleFrame(g, { 28, 792, 356, 386 });
    drawArch(g, { 44, 808, 140, 368 });
    drawArch(g, {196, 808, 174, 368 });
    g.setColour(C::label);
    g.setFont(hardware().makeMediumFont(16.0f));
    g.drawText("mod wheel", 200, 826, 164, 20, juce::Justification::centred);

    // ---- MOD A / MOD C panel --------------------------------------------
    drawModuleFrame(g, { L::kCenterX, L::kModY, L::kCenterW, L::kModH });
    drawGoldTitle(g, "MOD A", { L::kCenterX, 52, L::kCenterW, 26 }, 19.0f);
    drawGoldTitle(g, "MOD C", { L::kCenterX, 274, L::kCenterW, 26 }, 19.0f);

    // MOD C dot row (decorative pair + red centre dot)
    drawLampDot(g, 675.0f, 350.0f, 7.0f, true);
    drawLampDot(g, 761.0f, 350.0f, 7.0f, false);

    // ---- OSC A -----------------------------------------------------------
    drawModuleFrame(g, { L::kCenterX, L::kOscAY, L::kCenterW, L::kOscH });
    drawPlaque(g, { 452, 464, 140, 34 }, "OSC A", 17.0f);
    drawMiniTab(g, "Sweeper:", { 560, 502, 78, 18 });
    drawSweeper(g, { 552, 524, 148, 30 }, *findParam("oa_sweep"));

    // ---- OSC B -----------------------------------------------------------
    drawModuleFrame(g, { L::kCenterX, L::kOscBY, L::kCenterW, L::kOscH });
    drawPlaque(g, { 452, 792, 140, 34 }, "OSC B", 17.0f);
    drawMiniTab(g, "Sweeper:", { 560, 830, 78, 18 });
    drawSweeper(g, { 552, 852, 148, 30 }, *findParam("ob_sweep"));

    // ---- Right column ----------------------------------------------------
    drawModuleFrame(g, { L::kRightL, L::kFeY, L::kRightW, L::kFeH });
    drawGoldTitle(g, "FILTER ENV", { L::kRightL + 4, L::kFeY + 6, L::kRightW - 8, 24 }, 17.0f);

    drawModuleFrame(g, { L::kRightL, L::kShY, L::kRightW, L::kShH });
    {
        // vertical SHAPER title
        auto area = juce::Rectangle<int>(L::kRightL + 8, L::kShY + 16, 26, 140);
        g.saveState();
        g.addTransform(juce::AffineTransform::rotation(
            juce::MathConstants<float>::halfPi,
            area.getCentreX(), area.getCentreY()));
        g.setColour(C::goldBright);
        g.setFont(hardware().makeRegularFont(17.0f));
        g.drawText("SHAPER", area, juce::Justification::centred, false);
        g.restoreState();
    }

    drawModuleFrame(g, { L::kRightL, L::kCurveY, L::kRightW, L::kCurveH });

    drawModuleFrame(g, { L::kRightL, L::kFxY, L::kRightW, L::kFxH });
    g.setColour(C::amber);
    g.setFont(hardware().makeMediumFont(13.5f));
    g.drawText("effects", L::kRightL + 12, L::kFxY + 6, 120, 18,
               juce::Justification::centredLeft);
    drawMiniTab(g, "mode", { L::kRightL + 14, L::kFxY + 30, 110, 18 });

    drawModuleFrame(g, { L::kRightL, L::kMstY, L::kRightW, L::kMstH });
    g.setColour(C::amber);
    g.setFont(hardware().makeMediumFont(13.5f));
    g.drawText("master", L::kRightL + 12, L::kMstY + 6, 120, 18,
               juce::Justification::centredLeft);
    drawMiniTab(g, "mode", { L::kRightL + 14, L::kMstY + 30, 110, 18 });

    drawModuleFrame(g, { L::kRightL, L::kRvY, L::kRightW, L::kRvH });
    drawMiniTab(g, "REVERB", { L::kRightL + 14, L::kRvY + 12, 110, 20 });

    // ---- Rivets ----------------------------------------------------------
    auto rivet = [&](float x, float y) { hardware().drawScrew(g, x, y, 4.0f); };
    for (auto x : { 456.0f, 848.0f })
    {
        rivet(x, 50.0f);  rivet(x, 444.0f);
        rivet(x, 468.0f); rivet(x, 768.0f);
        rivet(x, 796.0f); rivet(x, 1096.0f);
    }
    for (auto y : { 60.0f, 266.0f, 294.0f, 488.0f, 516.0f, 662.0f,
                    690.0f, 810.0f, 840.0f, 990.0f, 1020.0f, 1156.0f })
    {
        rivet(908.0f, y);
        rivet(1174.0f, y);
    }
    rivet(60.0f, 396.0f);
    rivet(324.0f, 396.0f);
    rivet(60.0f, 448.0f);
    rivet(348.0f, 448.0f);
    rivet(36.0f, 784.0f);
    rivet(372.0f, 784.0f);

    // A few amber pilot dots on the frame edges (as in the reference)
    drawLampDot(g, 848.0f, 40.0f, 8.0f, true);
    drawLampDot(g, 1174.0f, 40.0f, 8.0f, true);
    drawLampDot(g, 60.0f, 784.0f, 8.0f, true);
}

//-------------------------------------------------------------------------
void SkadiEditor::resized()
{
    BasePluginEditor::resized();
    if (basePresetBar != nullptr)
        basePresetBar->setBounds(L::kPlaqueX, L::kPlaqueY, L::kPlaqueW, L::kPlaqueH);
}

//-------------------------------------------------------------------------
void SkadiEditor::refreshMeters()
{
    for (auto& c : controls)   c->sync();
    for (auto& s : switches)   s->sync();
    for (auto& l : lamps)      l->sync();
    for (auto& r : radios)     r->sync();
    for (auto& s : strips)     s->sync();
    for (auto& s : steppers)   s->sync();
    for (auto& w : wheels)     w->tick();

    if (waves[0] != nullptr) waves[0]->repaint();
    if (waves[1] != nullptr) waves[1]->repaint();
    if (meters != nullptr)   meters->repaint();
}

//-------------------------------------------------------------------------
// Ornament / furniture
//-------------------------------------------------------------------------
void SkadiEditor::drawOrnament(juce::Graphics& g)
{
    // Top and bottom carved bands
    for (int y : { 4, 1164 })
    {
        auto band = juce::Rectangle<float>(8.0f, static_cast<float>(y), 1184.0f, 32.0f);
        g.setGradientFill(juce::ColourGradient(C::bronze.brighter(0.15f), band.getCentreX(), band.getY(),
                                               C::bronze.darker(0.45f), band.getCentreX(), band.getBottom(), false));
        g.fillRoundedRectangle(band, 6.0f);
        g.setColour(C::gold.withAlpha(0.55f));
        g.drawRoundedRectangle(band, 6.0f, 1.2f);

        // interlace pattern
        g.setColour(C::dark.withAlpha(0.55f));
        for (float x = band.getX() + 12.0f; x < band.getRight() - 12.0f; x += 26.0f)
        {
            juce::Path p;
            p.addEllipse(x, band.getY() + 7.0f, 16.0f, 16.0f);
            p.addEllipse(x + 8.0f, band.getY() + 7.0f, 16.0f, 16.0f);
            g.strokePath(p, juce::PathStrokeType(1.4f));
        }
    }

    // Outer frame
    g.setColour(C::bronzeDark);
    g.drawRect(2, 2, getWidth() - 4, getHeight() - 4, 3);
    g.setColour(C::gold.withAlpha(0.35f));
    g.drawRect(7, 7, getWidth() - 14, getHeight() - 14, 1);
}

void SkadiEditor::drawPillar(juce::Graphics& g, juce::Rectangle<int> area)
{
    auto r = area.toFloat();
    g.setGradientFill(juce::ColourGradient(C::bronze.brighter(0.1f), r.getX(), 0.0f,
                                           C::bronze.darker(0.5f), r.getRight(), 0.0f, false));
    g.fillRect(r);
    g.setColour(C::gold.withAlpha(0.4f));
    g.drawRect(r, 1.0f);

    // fluting
    g.setColour(C::dark.withAlpha(0.4f));
    for (float fx = r.getX() + 6.0f; fx < r.getRight() - 4.0f; fx += 7.0f)
        g.drawLine(fx, r.getY() + 34.0f, fx, r.getBottom() - 34.0f, 1.0f);

    // capitals
    for (float cy : { r.getY() + 4.0f, r.getBottom() - 30.0f })
    {
        auto cap = juce::Rectangle<float>(r.getX() - 4.0f, cy, r.getWidth() + 8.0f, 26.0f);
        g.setGradientFill(juce::ColourGradient(C::bronze.brighter(0.25f), cap.getCentreX(), cap.getY(),
                                               C::bronze.darker(0.3f), cap.getCentreX(), cap.getBottom(), false));
        g.fillRoundedRectangle(cap, 4.0f);
        g.setColour(C::gold.withAlpha(0.6f));
        g.drawRoundedRectangle(cap, 4.0f, 1.0f);
    }
}

void SkadiEditor::drawArch(juce::Graphics& g, juce::Rectangle<int> area)
{
    auto r = area.toFloat();
    const float radius = r.getWidth() * 0.5f;
    juce::Path p;
    p.startNewSubPath(r.getX(), r.getBottom());
    p.lineTo(r.getX(), r.getY() + radius);
    p.quadraticTo(r.getX(), r.getY(), r.getCentreX(), r.getY());
    p.quadraticTo(r.getRight(), r.getY(), r.getRight(), r.getY() + radius);
    p.lineTo(r.getRight(), r.getBottom());

    g.setColour(C::bronze.withAlpha(0.85f));
    g.strokePath(p, juce::PathStrokeType(3.0f));
    g.setColour(C::gold.withAlpha(0.5f));
    g.strokePath(p, juce::PathStrokeType(1.0f));

    // small flourish at the apex
    drawLampDot(g, r.getCentreX(), r.getY() + 2.0f, 9.0f, true);
}

void SkadiEditor::drawPlaque(juce::Graphics& g, juce::Rectangle<int> area,
                             const juce::String& text, float fontSize)
{
    auto b = area.toFloat();
    g.setGradientFill(juce::ColourGradient(C::bronze.brighter(0.3f), b.getCentreX(), b.getY(),
                                           C::bronze.darker(0.35f), b.getCentreX(), b.getBottom(), false));
    g.fillRoundedRectangle(b, 4.0f);
    g.setColour(C::dark.withAlpha(0.55f));
    g.fillRoundedRectangle(b.reduced(3.0f), 3.0f);
    g.setColour(C::gold.withAlpha(0.8f));
    g.drawRoundedRectangle(b, 4.0f, 1.2f);
    if (text.isNotEmpty())
    {
        g.setColour(C::goldBright);
        g.setFont(hardware().makeRegularFont(fontSize));
        g.drawText(text, area.reduced(4), juce::Justification::centred, false);
    }
}

void SkadiEditor::drawModuleFrame(juce::Graphics& g, juce::Rectangle<int> area)
{
    auto b = area.toFloat();
    g.setColour(C::boxFill.withAlpha(0.72f));
    g.fillRoundedRectangle(b, 6.0f);
    g.setColour(C::boxLine);
    g.drawRoundedRectangle(b, 6.0f, 1.4f);
    g.setColour(C::gold.withAlpha(0.35f));
    g.drawRoundedRectangle(b.reduced(2.0f), 5.0f, 1.0f);
}

void SkadiEditor::drawGoldTitle(juce::Graphics& g, const juce::String& text,
                                juce::Rectangle<int> area, float fontSize)
{
    g.setGradientFill(juce::ColourGradient(C::goldBright, area.getX(), area.getY(),
                                           C::bronze, area.getX(), area.getBottom(), false));
    g.setFont(hardware().makeRegularFont(fontSize));
    g.drawText(text, area, juce::Justification::centred, false);
}

void SkadiEditor::drawMiniTab(juce::Graphics& g, const juce::String& text,
                              juce::Rectangle<int> area)
{
    auto b = area.toFloat();
    g.setGradientFill(juce::ColourGradient(C::bronze.brighter(0.3f), b.getCentreX(), b.getY(),
                                           C::bronze.darker(0.3f), b.getCentreX(), b.getBottom(), false));
    g.fillRoundedRectangle(b, 3.0f);
    g.setColour(C::gold.withAlpha(0.7f));
    g.drawRoundedRectangle(b, 3.0f, 1.0f);
    g.setColour(C::dark);
    g.setFont(hardware().makeMediumFont(11.5f));
    g.drawText(text, area, juce::Justification::centred, false);
}

void SkadiEditor::drawSnowflakes(juce::Graphics& g)
{
    struct Flake { float x, y, s; };
    static constexpr Flake flakes[] {
        {  36.0f,  440.0f, 7.0f }, { 356.0f,  452.0f, 6.0f },
        {  44.0f,  786.0f, 8.0f }, { 352.0f,  800.0f, 6.5f },
        {  40.0f, 1160.0f, 7.0f }, { 356.0f, 1166.0f, 6.0f },
        { 1176.0f, 448.0f, 6.0f }, { 1176.0f, 660.0f, 5.5f },
        { 1176.0f, 976.0f, 6.0f }, { 1176.0f, 1156.0f, 7.0f },
        { 452.0f,  44.0f, 5.0f }, { 848.0f,  44.0f, 5.0f },
    };
    g.setColour(C::snow.withAlpha(0.30f));
    for (const auto& f : flakes)
    {
        for (int i = 0; i < 3; ++i)
        {
            const float a = static_cast<float>(i) * juce::MathConstants<float>::pi / 3.0f;
            g.drawLine(f.x - std::cos(a) * f.s, f.y - std::sin(a) * f.s,
                       f.x + std::cos(a) * f.s, f.y + std::sin(a) * f.s, 1.2f);
        }
        g.fillEllipse(f.x - 1.4f, f.y - 1.4f, 2.8f, 2.8f);
    }
}

void SkadiEditor::drawSweeper(juce::Graphics& g, juce::Rectangle<int> area,
                              juce::AudioProcessorParameter& sweep)
{
    auto r = area.toFloat();

    // Brass pipe linking the motion knob to the slider (as in the reference)
    auto pipe = r.translated(-30.0f, 6.0f).withWidth(60.0f).withHeight(18.0f);
    g.setGradientFill(juce::ColourGradient(C::bronze.brighter(0.2f), pipe.getX(), pipe.getY(),
                                           C::bronze.darker(0.4f), pipe.getX(), pipe.getBottom(), false));
    g.fillRoundedRectangle(pipe, 6.0f);

    // Track capsule
    g.setGradientFill(juce::ColourGradient(C::bronze.brighter(0.25f), r.getCentreX(), r.getY(),
                                           C::bronze.darker(0.45f), r.getCentreX(), r.getBottom(), false));
    g.fillRoundedRectangle(r, r.getHeight() * 0.5f);
    g.setColour(C::gold.withAlpha(0.65f));
    g.drawRoundedRectangle(r, r.getHeight() * 0.5f, 1.2f);

    // Slot
    auto slot = r.reduced(8.0f, r.getHeight() * 0.32f);
    g.setColour(C::dark);
    g.fillRoundedRectangle(slot, slot.getHeight() * 0.5f);

    // Handle
    const float t = juce::jlimit(0.0f, 1.0f, sweep.getValue());
    const float hx = slot.getX() + t * (slot.getWidth() - 14.0f);
    auto handle = juce::Rectangle<float>(hx, r.getY() + 3.0f, 14.0f, r.getHeight() - 6.0f);
    g.setGradientFill(juce::ColourGradient(C::bronze.brighter(0.45f), handle.getCentreX(), handle.getY(),
                                           C::bronze.darker(0.2f), handle.getCentreX(), handle.getBottom(), false));
    g.fillRoundedRectangle(handle, 3.0f);
    g.setColour(C::gold.withAlpha(0.9f));
    g.drawRoundedRectangle(handle, 3.0f, 1.0f);
    g.setColour(C::dark.withAlpha(0.7f));
    g.drawLine(handle.getCentreX() - 3.0f, handle.getY() + 3.0f,
               handle.getCentreX() - 3.0f, handle.getBottom() - 3.0f, 1.2f);
    g.drawLine(handle.getCentreX() + 3.0f, handle.getY() + 3.0f,
               handle.getCentreX() + 3.0f, handle.getBottom() - 3.0f, 1.2f);
}
