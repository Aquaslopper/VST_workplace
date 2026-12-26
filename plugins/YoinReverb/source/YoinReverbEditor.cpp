#include "YoinReverbEditor.h"
#include "YoinReverbAssets.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <utility>

// ===========================================================================
// YoinReverb editor: the user's background template and layout template,
// realised at the background's own 1000x667 pixel size (DESIGN.md §6).
// All controls bind through placeControl() (knobs) or the two local
// components below (horizontal sliders, card strip); every right-click
// routes to BasePluginEditor::showContextMenuForParameter().
// ===========================================================================

namespace
{
constexpr int kEditorWidth = 1000;
constexpr int kEditorHeight = 667;

// Measured parchment slab geometry of yoin_background.png (DESIGN.md §6).
const juce::Rectangle<int> kPanel1 { 104, 105, 242, 376 };
const juce::Rectangle<int> kPanel2 { 380, 105, 242, 376 };
const juce::Rectangle<int> kPanel3 { 655, 105, 242, 376 };
const juce::Rectangle<int> kFdnDiagramArea { 528, 272, 84, 112 };
const juce::Rectangle<int> kCardsBounds { 330, 522, 572, 64 };

const juce::Colour kPanelColour { 0xF2141E2A };
const juce::Colour kPanelBorderColour { 0x59E9E2D0 };
const juce::Colour kParchmentColour { 0xFFE8D9BC };
const juce::Colour kInkColour { 0xFF24303E };
const juce::Colour kCreamTextColour { 0xFFE9E2D0 };
const juce::Colour kAmberHighlightColour { 0xFFE3A145 };

constexpr std::array<const char*, 12> kCardIds {
    "card01", "card02", "card03", "card04", "card05", "card06",
    "card07", "card08", "card09", "card10", "card11", "card12" };

void drawPanel(juce::Graphics& g, const HardwareLookAndFeel& hardware,
               juce::Rectangle<int> panel, const char* title, const char* subtitle)
{
    g.setColour(kPanelColour);
    g.fillRoundedRectangle(panel.toFloat(), 6.0f);
    g.setColour(kPanelBorderColour);
    g.drawRoundedRectangle(panel.toFloat().reduced(0.5f), 6.0f, 1.0f);

    const auto strip = juce::Rectangle<int>(panel.getX() + 6, panel.getY() + 6,
                                           panel.getWidth() - 12, 46);
    g.setColour(kParchmentColour);
    g.fillRoundedRectangle(strip.toFloat(), 4.0f);

    g.setColour(kInkColour);
    g.setFont(hardware.makeBoldFont(14.5f));
    g.drawFittedText(title, strip.getX() + 4, strip.getY() + 3, strip.getWidth() - 8, 20,
                     juce::Justification::centred, 1, 0.9f);
    g.setFont(hardware.makeMediumFont(9.5f));
    g.drawFittedText(subtitle, strip.getX() + 4, strip.getY() + 24, strip.getWidth() - 8, 16,
                     juce::Justification::centred, 1, 0.85f);
}

void drawFdnDiagram(juce::Graphics& g, const HardwareLookAndFeel& hardware, juce::Rectangle<int> area)
{
    constexpr float kHexRadius = 10.0f;
    for (int row = 0; row < 4; ++row)
    {
        for (int col = 0; col < 4; ++col)
        {
            const float cx = static_cast<float>(area.getX()) + 12.0f
                           + static_cast<float>(col) * 21.0f + (row % 2 != 0 ? 5.0f : 0.0f);
            const float cy = static_cast<float>(area.getY()) + 12.0f
                           + static_cast<float>(row) * 19.0f;
            juce::Path hexagon;
            for (int corner = 0; corner < 6; ++corner)
            {
                const float angle = static_cast<float>(corner) * juce::MathConstants<float>::pi / 3.0f
                                  + juce::MathConstants<float>::pi / 6.0f;
                const juce::Point<float> point(cx + kHexRadius * std::cos(angle),
                                               cy + kHexRadius * std::sin(angle));
                if (corner == 0)
                    hexagon.startNewSubPath(point);
                else
                    hexagon.lineTo(point);
            }
            hexagon.closeSubPath();
            g.setColour(kCreamTextColour.withAlpha(0.10f));
            g.fillPath(hexagon);
            g.setColour(kCreamTextColour.withAlpha(0.75f));
            g.strokePath(hexagon, juce::PathStrokeType(1.0f));
        }
    }

    g.setColour(kCreamTextColour);
    g.setFont(hardware.makeBoldFont(10.5f));
    g.drawText("FDN x16", area.getX(), area.getY() + 80, area.getWidth(), 14,
               juce::Justification::centred, false);
}
} // namespace

// Horizontal parameter slider bound exactly like BasePluginEditor's
// ParameterControl (normalised 0-1, gesture-wrapped, 30 Hz dirty sync),
// plus the same right-click host-menu routing.
class YoinReverbEditor::ParamSlider final : public juce::Slider,
                                            private juce::AudioProcessorParameter::Listener
{
public:
    ParamSlider(YoinReverbEditor& editorRef, juce::AudioProcessorParameter& paramRef)
        : juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox),
          editor(editorRef), param(paramRef)
    {
        setRange(0.0, 1.0, 0.0);
        setSliderSnapsToMousePosition(false);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);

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
        onValueChange = [this]
        {
            const float newValue = static_cast<float>(getValue());
            if (! juce::approximatelyEqual(param.getValue(), newValue))
            {
                if (! dragging)
                    param.beginChangeGesture();
                param.setValueNotifyingHost(newValue);
                if (! dragging)
                    param.endChangeGesture();
            }
        };

        addMouseListener(this, false);
        param.addListener(this);
    }

    ~ParamSlider() override
    {
        param.removeListener(this);
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire) && ! dragging)
            setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            editor.showParamContextMenu(param, *this);
            return;
        }
        juce::Slider::mouseDown(e);
    }

private:
    void parameterValueChanged(int, float) override
    {
        dirty.store(true, std::memory_order_release);
    }

    void parameterGestureChanged(int, bool) override {}

    YoinReverbEditor& editor;
    juce::AudioProcessorParameter& param;
    std::atomic<bool> dirty { false };
    bool dragging = false;
};

// The twelve hanafuda cards, sliced from the user's strip image (189x279 each).
// Click solos a card, Shift-click toggles it into a blend, right-click opens
// the host menu for that card's parameter (DESIGN.md §4).
class YoinReverbEditor::TwelveCards final : public juce::Component,
                                            private juce::AudioProcessorParameter::Listener
{
public:
    TwelveCards(YoinReverbEditor& editorRef, const juce::Image& imageToUse, HardwareLookAndFeel& hardwareRef)
        : editor(editorRef), cardsImage(imageToUse), hardware(hardwareRef)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        for (int i = 0; i < static_cast<int>(kCardIds.size()); ++i)
        {
            params[static_cast<size_t>(i)] = editor.findParam(kCardIds[static_cast<size_t>(i)]);
            if (params[static_cast<size_t>(i)] != nullptr)
                params[static_cast<size_t>(i)]->addListener(this);
        }
    }

    ~TwelveCards() override
    {
        for (auto* param : params)
            if (param != nullptr)
                param->removeListener(this);
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire))
            repaint();
    }

    void paint(juce::Graphics& g) override
    {
        const auto cell = cellRects();
        for (int i = 0; i < static_cast<int>(cell.size()); ++i)
        {
            const auto dest = cell[static_cast<size_t>(i)];
            if (cardsImage.isValid())
            {
                g.drawImage(cardsImage, dest.getX(), dest.getY(), dest.getWidth(), dest.getHeight(),
                            i * 189, 0, 189, 279);
            }
            else
            {
                g.setColour(kParchmentColour);
                g.fillRect(dest);
            }

            g.setColour(juce::Colours::black.withAlpha(0.55f));
            g.drawRect(dest, 1);

            auto* param = params[static_cast<size_t>(i)];
            const float value = param != nullptr ? param->getValue() : 0.0f;
            if (value > 0.002f)
            {
                g.setColour(kAmberHighlightColour.withAlpha(0.45f + 0.55f * value));
                g.drawRoundedRectangle(dest.toFloat().reduced(1.0f), 2.0f, 1.0f + 2.0f * value);
            }

            const auto numberStrip = juce::Rectangle<int>(dest.getX(), dest.getBottom() - 13,
                                                          dest.getWidth(), 13);
            g.setColour(juce::Colours::black.withAlpha(0.72f));
            g.fillRect(numberStrip);
            g.setColour(kCreamTextColour);
            g.setFont(hardware.makeBoldFont(9.0f));
            g.drawText(juce::String(i + 1).paddedLeft('0', 2), numberStrip,
                       juce::Justification::centred, false);
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        const int index = cellAt(e.getMouseDownX(), e.getMouseDownY());
        if (index < 0)
            return;

        auto* param = params[static_cast<size_t>(index)];
        if (param == nullptr)
            return;

        if (e.mods.isPopupMenu())
        {
            editor.showParamContextMenu(*param, *this);
            return;
        }

        if (e.mods.isShiftDown())
        {
            const bool on = param->getValue() > 0.5f;
            param->beginChangeGesture();
            param->setValueNotifyingHost(on ? 0.0f : 1.0f);
            param->endChangeGesture();
        }
        else
        {
            for (int j = 0; j < static_cast<int>(params.size()); ++j)
            {
                auto* other = params[static_cast<size_t>(j)];
                if (other == nullptr)
                    continue;
                other->beginChangeGesture();
                other->setValueNotifyingHost(j == index ? 1.0f : 0.0f);
                other->endChangeGesture();
            }
        }
        repaint();
    }

private:
    void parameterValueChanged(int, float) override
    {
        dirty.store(true, std::memory_order_release);
    }

    void parameterGestureChanged(int, bool) override {}

    std::array<juce::Rectangle<int>, 12> cellRects() const
    {
        const int pad = 2;
        const int gap = 4;
        const int cellH = juce::jmax(8, getHeight() - 2 * pad);
        const int cellW = juce::jmax(6, cellH * 189 / 279);
        const int totalW = 12 * cellW + 11 * gap;
        const int startX = juce::jmax(0, (getWidth() - totalW) / 2);
        std::array<juce::Rectangle<int>, 12> cells {};
        for (int i = 0; i < 12; ++i)
            cells[static_cast<size_t>(i)] = { startX + i * (cellW + gap), pad, cellW, cellH };
        return cells;
    }

    int cellAt(int x, int y) const
    {
        const auto cells = cellRects();
        for (int i = 0; i < 12; ++i)
            if (cells[static_cast<size_t>(i)].contains(x, y))
                return i;
        return -1;
    }

    YoinReverbEditor& editor;
    juce::Image cardsImage;
    HardwareLookAndFeel& hardware;
    std::array<juce::AudioProcessorParameter*, 12> params {};
    std::atomic<bool> dirty { false };
};

YoinReverbEditor::YoinReverbEditor(juce::AudioProcessor& processor)
    : BasePluginEditor(processor, CustomPanel {}),
      processorRef(processor),
      backgroundImage(juce::ImageFileFormat::loadFrom(
          YoinReverbAssets::yoin_background_png,
          static_cast<size_t>(YoinReverbAssets::yoin_background_pngSize))),
      cardsImage(juce::ImageFileFormat::loadFrom(
          YoinReverbAssets::yoin_twelve_cards_png,
          static_cast<size_t>(YoinReverbAssets::yoin_twelve_cards_pngSize)))
{
    setOpaque(true);

    using Knob = HardwareLookAndFeel::Knob;
    const auto knob = [this](const char* id, const char* label, juce::Rectangle<int> bounds,
                             Knob style = Knob::PointerBlack)
    {
        if (auto* param = findParam(id))
            placeControl(*param, label, bounds, style, nullptr, false);
    };

    // I. The Registration Notch.
    knob("predelay", "PRE-DELAY", { 150, 172, 150, 122 });
    knob("early_level", "EARLY LEVEL", { 150, 302, 150, 122 });

    // II. Bokashi in Code.
    knob("wash", "WASH", { 404, 170, 108, 94 });
    knob("decay", "DECAY", { 404, 272, 108, 94 });
    knob("size", "SIZE", { 404, 374, 108, 94 });

    // III. Absorbency of Paper.
    knob("harmonics", "HARMONICS", { 667, 288, 104, 100 });
    knob("mod_depth", "DEPTH", { 781, 288, 50, 100 }, Knob::Standard);
    knob("mod_rate", "RATE", { 837, 288, 50, 100 }, Knob::Standard);
    knob("dry_level", "DRY", { 687, 408, 100, 72 });
    knob("wet_level", "WET", { 797, 408, 100, 72 });

    const auto makeSlider = [this](size_t index, const char* id)
    {
        auto* param = findParam(id);
        if (param == nullptr)
            return;
        sliders[index] = std::make_unique<ParamSlider>(*this, *param);
        addAndMakeVisible(*sliders[index]);
    };
    makeSlider(0, "early_tone");
    makeSlider(1, "damp_high");
    makeSlider(2, "damp_mid");
    makeSlider(3, "damp_low");

    cards = std::make_unique<TwelveCards>(*this, cardsImage, hardware());
    addAndMakeVisible(*cards);

    setSize(kEditorWidth, kEditorHeight);
    setResizable(false, false);
}

YoinReverbEditor::~YoinReverbEditor() = default;

juce::AudioProcessorParameter* YoinReverbEditor::findParam(const juce::String& id)
{
    for (auto* param : processorRef.getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            if (withId->paramID == id)
                return param;
    }
    return nullptr;
}

void YoinReverbEditor::showParamContextMenu(juce::AudioProcessorParameter& param, juce::Component& target)
{
    showContextMenuForParameter(param, target);
}

void YoinReverbEditor::refreshMeters()
{
    if (cards)
        cards->syncIfDirty();
    for (auto& slider : sliders)
        if (slider)
            slider->syncIfDirty();
}

void YoinReverbEditor::paint(juce::Graphics& g)
{
    if (backgroundImage.isValid())
        g.drawImage(backgroundImage, getLocalBounds().toFloat());
    else
        g.fillAll(juce::Colour(0xFF16202E));

    // Wood title bar: YOIN on the parchment tab, letterspaced name beside it.
    g.setColour(kInkColour);
    g.setFont(hardware().makeBoldFont(19.0f));
    g.drawText("YOIN", juce::Rectangle<int> { 15, 8, 110, 32 }, juce::Justification::centred, false);
    g.setColour(kCreamTextColour.withAlpha(0.92f));
    g.setFont(hardware().makeMediumFont(15.0f));
    g.drawText("R E V E R B", juce::Rectangle<int> { 150, 10, 320, 28 }, juce::Justification::centredLeft, false);

    drawPanel(g, hardware(), kPanel1, "I. THE REGISTRATION NOTCH", "PRE-DELAY & EARLY REFLECTIONS");
    drawPanel(g, hardware(), kPanel2, "II. BOKASHI IN CODE", "DIFFUSER & SIXTEEN-BLOCK FDN");
    drawPanel(g, hardware(), kPanel3, "III. ABSORBENCY OF PAPER", "DAMPING & TEXTURE");

    g.setColour(kCreamTextColour);
    g.setFont(hardware().makeMediumFont(11.0f));
    g.drawText("EDGE", juce::Rectangle<int> { 112, 438, 34, 24 }, juce::Justification::centred, false);
    g.drawText("SOFT", juce::Rectangle<int> { 298, 438, 42, 24 }, juce::Justification::centred, false);

    g.setFont(hardware().makeBoldFont(12.0f));
    g.drawText("DAMPING", juce::Rectangle<int> { kPanel3.getX(), 164, kPanel3.getWidth(), 16 },
               juce::Justification::centred, false);

    g.setFont(hardware().makeMediumFont(11.0f));
    g.drawText("HIGH", juce::Rectangle<int> { 661, 186, 42, 26 }, juce::Justification::centred, false);
    g.drawText("MID", juce::Rectangle<int> { 661, 218, 42, 26 }, juce::Justification::centred, false);
    g.drawText("LOW", juce::Rectangle<int> { 661, 250, 42, 26 }, juce::Justification::centred, false);

    g.setFont(hardware().makeBoldFont(10.0f));
    g.drawText("MODULATION", juce::Rectangle<int> { 775, 282, 116, 14 }, juce::Justification::centred, false);

    g.setFont(hardware().makeBoldFont(12.0f));
    g.drawText("MIX", juce::Rectangle<int> { kPanel3.getX(), 394, kPanel3.getWidth(), 16 },
               juce::Justification::centred, false);

    drawFdnDiagram(g, hardware(), kFdnDiagramArea);

    // Wide bottom slab: dark ink on the parchment, cards sit to the right.
    g.setColour(kInkColour);
    g.setFont(hardware().makeBoldFont(17.0f));
    g.drawText("THE TWELVE CARDS", juce::Rectangle<int> { 96, 528, 226, 22 }, juce::Justification::centredLeft, false);
    g.setFont(hardware().makeMediumFont(11.0f));
    g.drawText("MACRO-TOPOLOGY MORPHING", juce::Rectangle<int> { 96, 552, 226, 16 }, juce::Justification::centredLeft, false);
    g.setColour(kInkColour.withAlpha(0.75f));
    g.setFont(hardware().makeRegularFont(10.5f));
    g.drawText("Click: solo - Shift-click: blend", juce::Rectangle<int> { 96, 570, 226, 14 },
               juce::Justification::centredLeft, false);

    // Thin bottom strip of the background template.
    g.setColour(kInkColour);
    g.setFont(hardware().makeMediumFont(12.0f));
    g.drawText("Click a card to solo it - Shift-click to blend cards - "
               "Right-click any control for the host menu",
               juce::Rectangle<int> { 5, 632, 990, 20 }, juce::Justification::centred, false);
}

void YoinReverbEditor::resized()
{
    // BasePluginEditor::resized() is deliberately not called: it would lay out
    // the generic preset bar over the artwork (DESIGN.md §6). Placed controls
    // keep the absolute bounds from construction; only the local components move.
    if (sliders[0])
        sliders[0]->setBounds(150, 440, 142, 20); // EDGE-SOFT
    if (sliders[1])
        sliders[1]->setBounds(707, 186, 182, 26); // DAMPING HIGH
    if (sliders[2])
        sliders[2]->setBounds(707, 218, 182, 26); // DAMPING MID
    if (sliders[3])
        sliders[3]->setBounds(707, 250, 182, 26); // DAMPING LOW

    if (cards)
        cards->setBounds(kCardsBounds);
}
