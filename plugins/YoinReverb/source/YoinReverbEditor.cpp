#include "YoinReverbEditor.h"
#include "YoinReverbAssets.h"

#include <atomic>
#include <cmath>
#include <functional>

namespace
{
constexpr int kEditorWidth = 1000;
constexpr int kEditorHeight = 667;

const juce::Colour kInk { 0xFF22303E };
const juce::Colour kInkSoft { 0xFF43536B };
const juce::Colour kCardAColour { 0xFF1D3557 };
const juce::Colour kCardBColour { 0xFFA62B1F };

juce::Image loadPng(const unsigned char* data, int size)
{
    juce::PNGImageFormat format;
    juce::MemoryInputStream stream(data, static_cast<size_t>(size), false);
    return format.decodeImage(stream);
}

int paramIndex(PluginProcessor& proc, const char* id) noexcept
{
    if (auto* p = proc.findParameter(id))
        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(p))
            return choice->getIndex();
    return 0;
}
} // namespace

// Horizontal parameter slider. BasePluginEditor::placeControl only renders
// rotary knobs or vertical faders, so the template's horizontal sliders
// (Edge, Damping HIGH/MID/LOW, Morph) use this editor-local component. It
// reproduces the shared ParameterControl contract exactly: normalised
// binding, change gestures, double-click return to default, listener sync,
// and right-click → host context menu.
class YoinReverbEditor::HSlider final : public juce::Component,
                                        private juce::AudioProcessorParameter::Listener
{
private:
    class ParamSlider final : public juce::Slider
    {
    public:
        explicit ParamSlider(std::function<void(const juce::MouseEvent&)> rightClickCallback)
            : juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox),
              onRightClick(std::move(rightClickCallback))
        {
            setScrollWheelEnabled(true);
        }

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

    private:
        std::function<void(const juce::MouseEvent&)> onRightClick;
    };

public:
    HSlider(YoinReverbEditor& ownerEditor, juce::AudioProcessorParameter& parameter,
            juce::Rectangle<int> bounds, bool showValueText)
        : editor(ownerEditor), param(parameter), targetBounds(bounds),
          slider([this](const juce::MouseEvent&) { editor.showParameterContextMenu(param, slider); })
    {
        const int numSteps = param.getNumSteps();
        if (numSteps > 1 && numSteps != juce::AudioProcessor::getDefaultNumParameterSteps())
            slider.setRange(0.0, 1.0, 1.0 / static_cast<double>(numSteps - 1));
        else
            slider.setRange(0.0, 1.0, 0.0);

        slider.setDoubleClickReturnValue(true, static_cast<double>(param.getDefaultValue()));
        slider.onDragStart = [this]
        {
            isDragging = true;
            param.beginChangeGesture();
        };
        slider.onDragEnd = [this]
        {
            isDragging = false;
            param.endChangeGesture();
        };
        slider.onValueChange = [this]
        {
            const float newVal = static_cast<float>(slider.getValue());
            if (!juce::approximatelyEqual(param.getValue(), newVal))
            {
                if (!isDragging)
                    param.beginChangeGesture();
                param.setValueNotifyingHost(newVal);
                if (!isDragging)
                    param.endChangeGesture();
            }
            refreshValueText();
        };
        addAndMakeVisible(slider);

        valueLabel.setJustificationType(juce::Justification::centredRight);
        valueLabel.setFont(editor.hardware().makeMediumFont(11.0f));
        valueLabel.setColour(juce::Label::textColourId, kInk);
        valueLabel.setInterceptsMouseClicks(false, false);
        valueLabel.setVisible(showValueText);
        addAndMakeVisible(valueLabel);

        param.addListener(this);
        syncFromParam();
        setBounds(bounds);
    }

    ~HSlider() override
    {
        param.removeListener(this);
    }

    void resized() override
    {
        slider.setBounds(getLocalBounds());
        valueLabel.setBounds(getWidth() - 66, 0, 62, 15);
    }

    void reapplyBounds()
    {
        setBounds(targetBounds);
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire) && !isDragging)
            syncFromParam();
    }

private:
    void parameterValueChanged(int, float) override
    {
        dirty.store(true, std::memory_order_release);
    }

    void parameterGestureChanged(int, bool) override {}

    void syncFromParam()
    {
        slider.setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
        refreshValueText();
    }

    void refreshValueText()
    {
        valueLabel.setText(param.getCurrentValueAsText(), juce::dontSendNotification);
    }

    YoinReverbEditor& editor;
    juce::AudioProcessorParameter& param;
    juce::Rectangle<int> targetBounds;
    ParamSlider slider;
    juce::Label valueLabel;
    std::atomic<bool> dirty { false };
    bool isDragging = false;
};

// The exact supplied twelve-card strip (twelve 189-px slots in the source
// image). Click sets Card A, Shift-click sets Card B, right-click opens the
// parameter's host context menu.
class YoinReverbEditor::CardStrip final : public juce::Component
{
public:
    CardStrip(YoinReverbEditor& ownerEditor, PluginProcessor& ownerProc, const juce::Image& cards)
        : editor(ownerEditor), proc(ownerProc), cardsImage(cards)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paint(juce::Graphics& g) override
    {
        if (!cardsImage.isValid())
            return;

        const auto bounds = getLocalBounds().toFloat();
        const float slotW = bounds.getWidth() / 12.0f;
        const int indexA = paramIndex(proc, "card_a");
        const int indexB = paramIndex(proc, "card_b");

        for (int i = 0; i < 12; ++i)
        {
            const juce::Rectangle<float> dest(bounds.getX() + slotW * static_cast<float>(i), bounds.getY(),
                                              slotW, bounds.getHeight());
            const int destX = juce::roundToInt(dest.getX());
            const int destX2 = juce::roundToInt(dest.getX() + slotW);
            g.drawImage(cardsImage,
                        destX, static_cast<int>(dest.getY()),
                        destX2 - destX, static_cast<int>(dest.getHeight()),
                        i * 189, 0, 189, cardsImage.getHeight());

            if (i == hoveredIndex)
            {
                g.setColour(juce::Colours::white.withAlpha(0.25f));
                g.fillRect(dest);
            }
            if (i == indexA)
            {
                g.setColour(kCardAColour);
                g.drawRect(dest.reduced(1.5f), 3.0f);
            }
            if (i == indexB)
            {
                g.setColour(kCardBColour);
                g.drawRect(dest.reduced(i == indexA ? 5.5f : 1.5f), 2.5f);
            }
        }
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        const int idx = indexAt(e.getPosition());
        if (idx != hoveredIndex)
        {
            hoveredIndex = idx;
            repaint();
        }
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        if (hoveredIndex != -1)
        {
            hoveredIndex = -1;
            repaint();
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        const char* id = e.mods.isShiftDown() ? "card_b" : "card_a";
        auto* param = proc.findParameter(id);
        if (param == nullptr)
            return;

        if (e.mods.isPopupMenu())
        {
            editor.showParameterContextMenu(*param, *this);
            return;
        }

        const int idx = indexAt(e.getPosition());
        if (idx < 0)
            return;

        param->beginChangeGesture();
        param->setValueNotifyingHost(static_cast<float>(idx) / 11.0f);
        param->endChangeGesture();
        repaint();
    }

private:
    int indexAt(juce::Point<int> pt) const noexcept
    {
        if (!getLocalBounds().contains(pt) || getWidth() <= 0)
            return -1;
        const int idx = pt.x * 12 / getWidth();
        return (idx >= 0 && idx < 12) ? idx : -1;
    }

    YoinReverbEditor& editor;
    PluginProcessor& proc;
    const juce::Image& cardsImage;
    int hoveredIndex = -1;
};

void YoinReverbEditor::showParameterContextMenu(juce::AudioProcessorParameter& param, juce::Component& target)
{
    showContextMenuForParameter(param, target);
}

void YoinReverbEditor::placeKnob(const char* id, const char* label, juce::Rectangle<int> bounds,
                                 HardwareLookAndFeel::Knob style)
{
    if (auto* p = proc.findParameter(id))
        placeControl(*p, label, bounds, style, nullptr, false);
}

void YoinReverbEditor::placeHSlider(const char* id, juce::Rectangle<int> bounds, bool showValue)
{
    auto* p = proc.findParameter(id);
    if (p == nullptr)
        return;
    auto slider = std::make_unique<HSlider>(*this, *p, bounds, showValue);
    addAndMakeVisible(*slider);
    slider->setBounds(bounds);
    hSliders.push_back(std::move(slider));
}

juce::String YoinReverbEditor::thinStripText() const
{
    auto textFor = [this](const char* id) -> juce::String
    {
        if (auto* p = proc.findParameter(id))
            return p->getCurrentValueAsText();
        return {};
    };
    return "CARD A: " + textFor("card_a")
           + "    ·    CLICK = CARD A   ·   SHIFT-CLICK = CARD B   ·   MORPH BLENDS A TO B    ·    CARD B: "
           + textFor("card_b");
}

YoinReverbEditor::YoinReverbEditor(PluginProcessor& processorRef)
    : BasePluginEditor(processorRef, CustomPanel {}), proc(processorRef)
{
    backgroundImage = loadPng(YoinReverbAssets::background_png, YoinReverbAssets::background_pngSize);
    cardsImage = loadPng(YoinReverbAssets::cards12_png, YoinReverbAssets::cards12_pngSize);

    setSize(kEditorWidth, kEditorHeight);
    setOpaque(true);

    using Knob = HardwareLookAndFeel::Knob;

    // I. The Registration Notch — knobs with side labels, Edge slider below.
    placeKnob("pre_delay", "", { 104, 152, 104, 98 }, Knob::PointerBlack);
    placeKnob("early_level", "", { 104, 262, 104, 98 }, Knob::PointerBlack);
    placeHSlider("edge", { 148, 418, 166, 52 }, true);

    // II. Bokashi in Code — WASH / DECAY / SIZE down the left.
    placeKnob("wash", "WASH", { 382, 148, 96, 94 }, Knob::PointerBlack);
    placeKnob("decay", "DECAY", { 384, 252, 96, 94 }, Knob::PointerBlack);
    placeKnob("size", "SIZE", { 382, 356, 96, 94 }, Knob::PointerBlack);

    // III. Absorbency of Paper — damping sliders, harmonics, modulation, Dry/Wet.
    placeHSlider("damp_high", { 704, 164, 196, 46 }, true);
    placeHSlider("damp_mid", { 704, 214, 196, 46 }, true);
    placeHSlider("damp_low", { 704, 264, 196, 46 }, true);
    placeKnob("harmonics", "HARMONICS", { 653, 330, 82, 80 }, Knob::PointerBlack);
    placeKnob("mod_depth", "DEPTH", { 753, 330, 72, 80 }, Knob::PointerBlack);
    placeKnob("mod_rate", "RATE", { 833, 330, 72, 80 }, Knob::PointerBlack);
    placeKnob("dry", "DRY", { 703, 416, 74, 76 }, Knob::PointerBlack);
    placeKnob("wet", "WET", { 807, 416, 74, 76 }, Knob::PointerBlack);

    // Card morph slider (wide panel, under the title tab).
    placeHSlider("card_morph", { 112, 566, 168, 46 }, true);

    cardStrip = std::make_unique<CardStrip>(*this, proc, cardsImage);
    addAndMakeVisible(*cardStrip);
    cardStrip->setBounds({ 278, 522, 628, 77 });

    lastThinText = thinStripText();
}

YoinReverbEditor::~YoinReverbEditor() = default;

void YoinReverbEditor::paint(juce::Graphics& g)
{
    // Deliberately not BasePluginEditor::paint: the supplied washi
    // background replaces the shared hardware panel/header art. The shared
    // preset bar (top wood strip) and all controls are children and paint
    // themselves; the base Timer still drives refreshMeters().
    if (backgroundImage.isValid())
        g.drawImage(backgroundImage, getLocalBounds().toFloat());
    else
        g.fillAll(juce::Colour(0xFFE8DCC0));

    auto& lf = hardware();

    // Plugin name on the small top-left washi label in the wood strip.
    g.setColour(juce::Colour(0xFF2A1A10));
    g.setFont(lf.makeBoldFont(15.0f));
    g.drawText("YOIN", juce::Rectangle<int> { 19, 14, 102, 28 }, juce::Justification::centred, false);

    const auto panelTitle = [&g, &lf](const char* line1, const char* line2, juce::Rectangle<int> rect)
    {
        g.setColour(kInk);
        g.setFont(lf.makeBoldFont(14.5f));
        g.drawText(line1, rect.withHeight(20), juce::Justification::centred, false);
        g.setColour(kInkSoft);
        g.setFont(lf.makeMediumFont(10.0f));
        g.drawText(line2, rect.withY(rect.getY() + 21).withHeight(15), juce::Justification::centred, false);
    };

    panelTitle("I. THE REGISTRATION NOTCH", "PRE-DELAY & EARLY REFLECTIONS", { 92, 96, 264, 40 });
    panelTitle("II. BOKASHI IN CODE", "DIFFUSER & SIXTEEN-BLOCK FDN", { 368, 96, 264, 40 });
    panelTitle("III. ABSORBENCY OF PAPER", "DAMPING & TEXTURE", { 645, 96, 262, 40 });

    // Side labels for the section-I knobs (template places them right of
    // each knob on a washi tab).
    const auto sideTab = [&g, &lf](const char* text, juce::Rectangle<int> rect)
    {
        g.setColour(juce::Colour(0xFFF2E8D2).withAlpha(0.9f));
        g.fillRoundedRectangle(rect.toFloat(), 3.0f);
        g.setColour(kInk);
        g.setFont(lf.makeBoldFont(12.5f));
        g.drawText(text, rect, juce::Justification::centred, false);
    };
    sideTab("PRE-DELAY", { 220, 182, 122, 26 });
    sideTab("EARLY LEVEL", { 220, 292, 122, 26 });

    // Edge slider endpoints.
    g.setColour(kInk);
    g.setFont(lf.makeBoldFont(11.0f));
    g.drawRoundedRectangle(juce::Rectangle<float>(100.0f, 432.0f, 42.0f, 24.0f), 10.0f, 1.2f);
    g.drawText("EDGE:", juce::Rectangle<int> { 100, 432, 42, 24 }, juce::Justification::centred, false);
    g.drawText("SOFT", juce::Rectangle<int> { 316, 432, 38, 24 }, juce::Justification::centredLeft, false);

    // FDN ×16 hexagon diagram (section II, right of the knobs).
    {
        const juce::Rectangle<float> area(496.0f, 160.0f, 122.0f, 150.0f);
        g.setColour(kInkSoft.withAlpha(0.45f));
        g.drawLine(area.getX(), area.getY(), area.getRight(), area.getBottom(), 0.7f);
        g.drawLine(area.getRight(), area.getY(), area.getX(), area.getBottom(), 0.7f);
        const float r = 16.0f;
        const float dx = 1.52f * r;
        const float dy = 1.74f * r;
        g.setColour(kInk);
        for (int col = 0; col < 4; ++col)
        {
            for (int row = 0; row < 4; ++row)
            {
                const float cx = area.getX() + r + static_cast<float>(col) * dx;
                const float cy = area.getY() + r + static_cast<float>(row) * dy
                                 + ((col % 2) != 0 ? dy * 0.5f : 0.0f);
                juce::Path hex;
                for (int k = 0; k < 6; ++k)
                {
                    const float a = static_cast<float>(k) * 1.0471975511965976f; // flat-top hexagon
                    const float px = cx + r * std::cos(a);
                    const float py = cy + r * std::sin(a);
                    if (k == 0)
                        hex.startNewSubPath(px, py);
                    else
                        hex.lineTo(px, py);
                }
                hex.closeSubPath();
                g.strokePath(hex, juce::PathStrokeType(1.2f));
                g.fillEllipse(cx - 1.6f, cy - 1.6f, 3.2f, 3.2f);
            }
        }
        g.setFont(lf.makeBoldFont(12.0f));
        g.drawText("FDN x16", area.withY(area.getBottom() + 2.0f).withHeight(18.0f),
                   juce::Justification::centred, false);
    }

    // Section III labels.
    g.setColour(kInk);
    g.setFont(lf.makeBoldFont(13.0f));
    g.drawText("DAMPING", juce::Rectangle<int> { 645, 142, 262, 20 }, juce::Justification::centred, false);
    g.setFont(lf.makeBoldFont(12.0f));
    g.drawText("HIGH", juce::Rectangle<int> { 652, 178, 48, 18 }, juce::Justification::centredLeft, false);
    g.drawText("MID", juce::Rectangle<int> { 652, 228, 48, 18 }, juce::Justification::centredLeft, false);
    g.drawText("LOW", juce::Rectangle<int> { 652, 278, 48, 18 }, juce::Justification::centredLeft, false);
    g.setFont(lf.makeBoldFont(11.5f));
    g.drawText("MODULATION", juce::Rectangle<int> { 745, 312, 162, 18 }, juce::Justification::centred, false);
    g.setFont(lf.makeBoldFont(14.0f));
    g.drawText("MIX", juce::Rectangle<int> { 779, 442, 28, 20 }, juce::Justification::centred, false);

    // Twelve Cards title tab + morph label.
    g.setColour(kInk);
    g.setFont(lf.makeBoldFont(13.5f));
    g.drawText("THE TWELVE CARDS", juce::Rectangle<int> { 92, 514, 176, 18 }, juce::Justification::centredLeft, false);
    g.setColour(kInkSoft);
    g.setFont(lf.makeMediumFont(9.5f));
    g.drawText("MACRO-TOPOLOGY MORPHING", juce::Rectangle<int> { 92, 532, 176, 14 }, juce::Justification::centredLeft, false);
    g.setColour(kInk);
    g.setFont(lf.makeBoldFont(11.0f));
    g.drawText("MORPH", juce::Rectangle<int> { 92, 548, 176, 16 }, juce::Justification::centredLeft, false);

    // Thin bottom strip: current cards + interaction hint.
    g.setColour(kInk);
    g.setFont(lf.makeMediumFont(11.0f));
    g.drawText(thinStripText(), juce::Rectangle<int> { 8, 631, 984, 24 }, juce::Justification::centred, false);
}

void YoinReverbEditor::resized()
{
    BasePluginEditor::resized();

    if (cardStrip)
        cardStrip->setBounds({ 278, 522, 628, 77 });
    for (auto& slider : hSliders)
        slider->reapplyBounds();
}

void YoinReverbEditor::refreshMeters()
{
    for (auto& slider : hSliders)
        slider->syncIfDirty();

    if (cardStrip)
        cardStrip->repaint();

    const juce::String text = thinStripText();
    if (text != lastThinText)
    {
        lastThinText = text;
        repaint({ 8, 629, 984, 28 });
    }
}
