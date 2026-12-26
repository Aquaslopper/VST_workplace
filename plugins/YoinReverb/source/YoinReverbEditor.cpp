#include "YoinReverbEditor.h"
#include "YoinReverbAssets.h"

#include <cmath>
#include <functional>

namespace
{
constexpr int kEditorWidth = 1000;
constexpr int kEditorHeight = 667;

const juce::Colour kInk { 0xFF22303E };
const juce::Colour kInkSoft { 0xFF43536B };
const juce::Colour kTabInk { 0xFF22303E };
const juce::Colour kWashiTab { 0xFFF2E8D2 };
const juce::Colour kCardAColour { 0xFF1D3557 };
const juce::Colour kCardBColour { 0xFFA62B1F };

// Exact card geometry inside the supplied strip (verified from the
// artwork's frame lines): card i occupies x = 25 + 186i, y = 9,
// size 172 x 264. The strip is embedded byte-identical to the upload.
constexpr int kCardSrcX0 = 25;
constexpr int kCardSrcStep = 186;
constexpr int kCardSrcY = 9;
constexpr int kCardSrcW = 172;
constexpr int kCardSrcH = 264;
constexpr int kNumCards = 12;

juce::Image loadPng(const unsigned char* data, int size)
{
    juce::PNGImageFormat format;
    juce::MemoryInputStream stream(data, static_cast<size_t>(size), false);
    return format.decodeImage(stream);
}

juce::AudioProcessorParameter* findParamById(PluginProcessor& processor, const char* id)
{
    for (auto* p : processor.getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            if (withId->paramID == juce::String(id))
                return p;
    return nullptr;
}

int paramChoiceIndex(PluginProcessor& processor, const char* id) noexcept
{
    if (auto* p = findParamById(processor, id))
        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(p))
            return choice->getIndex();
    return 0;
}
} // namespace

// Horizontal parameter slider for the template's linear controls
// (Early Soft, Damp HIGH/MID/LOW, Morph). BasePluginEditor::placeControl
// renders rotary knobs, so these editor-local sliders reproduce the
// shared binding contract: normalised value, change gestures,
// double-click to default, listener sync, and right-click routed to
// the shared DAW context menu (host menu + Reset to Default).
class YoinReverbEditor::HSlider final : public juce::Component,
                                        private juce::AudioProcessorParameter::Listener
{
private:
    class ParamSlider final : public juce::Slider
    {
    public:
        explicit ParamSlider(std::function<void()> rightClickCallback)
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
                    onRightClick();
                return;
            }
            juce::Slider::mouseDown(e);
        }

    private:
        std::function<void()> onRightClick;
    };

public:
    HSlider(YoinReverbEditor& ownerEditor, juce::AudioProcessorParameter& parameter,
            juce::Rectangle<int> bounds)
        : editor(ownerEditor), param(parameter), targetBounds(bounds),
          slider([this] { editor.showParamMenu(param, slider); })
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
            if (! juce::approximatelyEqual(param.getValue(), newVal))
            {
                if (! isDragging)
                    param.beginChangeGesture();
                param.setValueNotifyingHost(newVal);
                if (! isDragging)
                    param.endChangeGesture();
            }
            refreshValueText();
        };
        addAndMakeVisible(slider);

        valueLabel.setJustificationType(juce::Justification::centred);
        valueLabel.setFont(editor.hardware().makeMediumFont(11.0f));
        valueLabel.setColour(juce::Label::textColourId, kInk);
        valueLabel.setInterceptsMouseClicks(false, false);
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
        auto area = getLocalBounds();
        slider.setBounds(area.removeFromTop(22));
        valueLabel.setBounds(area);
    }

    void reapplyBounds()
    {
        setBounds(targetBounds);
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire) && ! isDragging)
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
        slider.setValue(static_cast<double>(param.getValue()),
                        juce::dontSendNotification);
        refreshValueText();
    }

    void refreshValueText()
    {
        valueLabel.setText(param.getCurrentValueAsText(),
                           juce::dontSendNotification);
    }

    YoinReverbEditor& editor;
    juce::AudioProcessorParameter& param;
    juce::Rectangle<int> targetBounds;
    ParamSlider slider;
    juce::Label valueLabel;
    std::atomic<bool> dirty { false };
    bool isDragging = false;
};

// The twelve supplied Hanafuda cards. Click = Card A, Shift-click =
// Card B, right-click opens that parameter's DAW context menu.
class YoinReverbEditor::CardStrip final : public juce::Component
{
public:
    CardStrip(YoinReverbEditor& ownerEditor, PluginProcessor& ownerProc,
              const juce::Image& cards)
        : editor(ownerEditor), proc(ownerProc), cardsImage(cards)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paint(juce::Graphics& g) override
    {
        const int slotW = getWidth() / kNumCards;
        const int cardA = paramChoiceIndex(proc, "card_a");
        const int cardB = paramChoiceIndex(proc, "card_b");

        for (int i = 0; i < kNumCards; ++i)
        {
            const int fitH = getHeight() - 4;
            const int fitW = juce::jmin(slotW - 2,
                                        static_cast<int>(fitH * kCardSrcW / kCardSrcH - 0.5f));
            const int fitH2 = static_cast<int>(fitW * kCardSrcH / kCardSrcW + 0.5f);
            const auto dst = juce::Rectangle<int> {
                i * slotW + (slotW - fitW) / 2, 2 + (fitH - fitH2) / 2, fitW, fitH2
            };

            if (cardsImage.isValid())
            {
                g.drawImage(cardsImage, dst.getX(), dst.getY(), dst.getWidth(), dst.getHeight(),
                            kCardSrcX0 + kCardSrcStep * i, kCardSrcY, kCardSrcW, kCardSrcH,
                            true);
            }
            else
            {
                g.setColour(kWashiTab);
                g.fillRect(dst);
            }

            if (i == cardA)
            {
                g.setColour(kCardAColour);
                g.drawRect(dst.toFloat(), 3.0f);
            }
            if (i == cardB)
            {
                g.setColour(kCardBColour);
                g.drawRect(dst.toFloat().reduced(4.0f), 2.0f);
            }
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (getWidth() <= 0 || getHeight() <= 0)
            return;
        const int idx = juce::jlimit(0, kNumCards - 1,
                                     e.getPosition().x * kNumCards / getWidth());
        const bool shift = e.mods.isShiftDown();
        auto* target = findParamById(proc, shift ? "card_b" : "card_a");
        if (target == nullptr)
            return;

        if (e.mods.isPopupMenu())
        {
            editor.showParamMenu(*target, *this);
            return;
        }

        target->beginChangeGesture();
        target->setValueNotifyingHost(
            static_cast<float>(idx) / static_cast<float>(kNumCards - 1));
        target->endChangeGesture();
        repaint();
    }

private:
    YoinReverbEditor& editor;
    PluginProcessor& proc;
    const juce::Image& cardsImage;
};

void YoinReverbEditor::placeKnob(const char* id, const char* label,
                                 juce::Rectangle<int> bounds,
                                 HardwareLookAndFeel::Knob style)
{
    if (auto* p = findParamById(proc, id))
    {
        placeControl(*p, label, bounds, style, nullptr, false);
        knobTabs.push_back({ bounds, label[0] != '\0' });
    }
}

void YoinReverbEditor::placeHSlider(const char* id, juce::Rectangle<int> bounds)
{
    auto* p = findParamById(proc, id);
    if (p == nullptr)
        return;
    auto slider = std::make_unique<HSlider>(*this, *p, bounds);
    addAndMakeVisible(*slider);
    slider->setBounds(bounds);
    hSliders.push_back(std::move(slider));
    hSliderBounds.push_back(bounds);
}

void YoinReverbEditor::showParamMenu(juce::AudioProcessorParameter& param,
                                     juce::Component& target)
{
    showContextMenuForParameter(param, target);
}

juce::String YoinReverbEditor::thinStripText() const
{
    auto textFor = [this](const char* id) -> juce::String
    {
        if (auto* p = findParamById(proc, id))
            return p->getCurrentValueAsText();
        return {};
    };
    return "CARD A: " + textFor("card_a")
         + "  |  CLICK = CARD A  |  SHIFT-CLICK = CARD B  |  MORPH " + textFor("cardmorph")
         + " BLENDS A TO B  |  CARD B: " + textFor("card_b");
}

YoinReverbEditor::YoinReverbEditor(PluginProcessor& processorRef)
    : BasePluginEditor(processorRef, CustomPanel {}), proc(processorRef)
{
    backgroundImage = loadPng(YoinReverbAssets::background_png,
                              YoinReverbAssets::background_pngSize);
    cardsImage = loadPng(YoinReverbAssets::cards12_png,
                         YoinReverbAssets::cards12_pngSize);

    setSize(kEditorWidth, kEditorHeight);
    setResizable(false, false);
    setOpaque(true);

    using Knob = HardwareLookAndFeel::Knob;

    // I. The Registration Notch — knobs with side tabs, Early Soft slider.
    placeKnob("predelay", "", { 104, 150, 104, 100 }, Knob::PointerBlack);
    placeKnob("earlylevel", "", { 104, 262, 104, 100 }, Knob::PointerBlack);
    placeHSlider("earlysoft", { 150, 428, 160, 44 });

    // II. Bokashi in Code — Wash / Decay / Size down the left.
    placeKnob("wash", "WASH", { 382, 148, 96, 96 }, Knob::PointerBlack);
    placeKnob("decay", "DECAY", { 382, 254, 96, 96 }, Knob::PointerBlack);
    placeKnob("size", "SIZE", { 382, 360, 96, 96 }, Knob::PointerBlack);

    // III. Absorbency of Paper — damping sliders, harmonics, modulation, Dry/Wet.
    placeHSlider("damphigh", { 704, 164, 196, 44 });
    placeHSlider("dampmid", { 704, 214, 196, 44 });
    placeHSlider("damplow", { 704, 264, 196, 44 });
    placeKnob("harmonics", "HARMONICS", { 653, 330, 82, 84 }, Knob::PointerBlack);
    placeKnob("moddepth", "DEPTH", { 753, 330, 72, 84 }, Knob::PointerBlack);
    placeKnob("modrate", "RATE", { 833, 330, 72, 84 }, Knob::PointerBlack);
    placeKnob("dry", "DRY", { 703, 416, 74, 78 }, Knob::PointerBlack);
    placeKnob("wet", "WET", { 807, 416, 74, 78 }, Knob::PointerBlack);

    // IV. Twelve Cards — Morph slider under the title tab, cards right.
    placeHSlider("cardmorph", { 92, 564, 176, 44 });

    cardStrip = std::make_unique<CardStrip>(*this, proc, cardsImage);
    addAndMakeVisible(*cardStrip);
    cardStrip->setBounds({ 284, 518, 624, 84 });

    lastThinText = thinStripText();
}

YoinReverbEditor::~YoinReverbEditor() = default;

void YoinReverbEditor::drawFdnField(juce::Graphics& g,
                                    juce::Rectangle<float> area) const
{
    // One hexagon per FDN delay line, filled from that line's real
    // measured level published by the processor (message-thread read of
    // relaxed atomics; ballistics applied in refreshMeters()).
    const float cellW = area.getWidth() / 4.0f;
    const float cellH = area.getHeight() / 4.0f;
    const float baseR = juce::jmin(cellW, cellH) * 0.46f;

    const auto centreOf = [&area, cellW, cellH](int line)
    {
        const int row = line / 4;
        const int col = line % 4;
        return juce::Point<float> {
            area.getX() + cellW * (static_cast<float>(col) + 0.5f),
            area.getY() + cellH * (static_cast<float>(row) + 0.5f)
                + ((col % 2) != 0 ? cellH * 0.14f : 0.0f)
        };
    };

    // Cross-feed spokes between neighbours (Hadamard scattering hints).
    g.setColour(kInkSoft.withAlpha(0.20f));
    for (int line = 0; line < 16; ++line)
    {
        const auto c = centreOf(line);
        const int col = line % 4;
        const int row = line / 4;
        if (col < 3)
        {
            const auto n = centreOf(line + 1);
            g.drawLine(c.x, c.y, n.x, n.y, 0.8f);
        }
        if (row < 3)
        {
            const auto n = centreOf(line + 4);
            g.drawLine(c.x, c.y, n.x, n.y, 0.8f);
        }
    }

    for (int line = 0; line < 16; ++line)
    {
        const auto centre = centreOf(line);
        const float level = juce::jlimit(0.0f, 1.0f,
                                         fdnDisplayLevels[static_cast<size_t>(line)]);
        const float r = baseR * (0.82f + 0.18f * level);

        juce::Path hex;
        for (int k = 0; k < 6; ++k)
        {
            const float a = static_cast<float>(k) * 1.0471975511965976f;
            const float px = centre.x + r * std::cos(a);
            const float py = centre.y + r * std::sin(a);
            if (k == 0)
                hex.startNewSubPath(px, py);
            else
                hex.lineTo(px, py);
        }
        hex.closeSubPath();

        if (level > 0.01f)
        {
            g.setColour(kCardAColour.withAlpha(0.10f + 0.55f * level));
            g.fillPath(hex);
        }
        g.setColour(kInk);
        g.strokePath(hex, juce::PathStrokeType(1.1f));

        const float dotR = 1.4f + 2.2f * level;
        g.fillEllipse(centre.x - dotR, centre.y - dotR, dotR * 2.0f, dotR * 2.0f);
    }
}

void YoinReverbEditor::paint(juce::Graphics& g)
{
    // Not BasePluginEditor::paint: the supplied washi background replaces
    // the shared hardware panel art. Children (preset bar in the top wood
    // strip, knobs, sliders, card strip) paint themselves above it.
    if (backgroundImage.isValid())
        g.drawImage(backgroundImage, getLocalBounds().toFloat());
    else
        g.fillAll(juce::Colour(0xFFE8DCC0));

    auto& lf = hardware();

    // Dark indigo tabs behind the shared knobs' label/value strips, so
    // their light text stays readable on the light washi panels.
    for (const auto& tab : knobTabs)
    {
        const auto& b = tab.bounds;
        const int stripH = (b.getHeight() < 90) ? 17 : 21;
        g.setColour(kTabInk.withAlpha(0.92f));
        if (tab.hasLabel)
            g.fillRoundedRectangle(
                juce::Rectangle<float>(static_cast<float>(b.getX() + 4),
                                       static_cast<float>(b.getY() + 1),
                                       static_cast<float>(b.getWidth() - 8),
                                       static_cast<float>(stripH - 2)), 3.0f);
        g.fillRoundedRectangle(
            juce::Rectangle<float>(static_cast<float>(b.getX() + 4),
                                   static_cast<float>(b.getBottom() - stripH),
                                   static_cast<float>(b.getWidth() - 8),
                                   static_cast<float>(stripH - 2)), 3.0f);
    }

    // Light tabs behind the horizontal sliders (template collage style).
    for (const auto& b : hSliderBounds)
    {
        g.setColour(kWashiTab.withAlpha(0.55f));
        g.fillRoundedRectangle(b.toFloat().reduced(1.0f), 4.0f);
    }

    // Plugin name on the small top-left washi label in the wood strip.
    g.setColour(juce::Colour(0xFF2A1A10));
    g.setFont(lf.makeBoldFont(15.0f));
    g.drawText("YOIN", juce::Rectangle<int> { 19, 14, 102, 28 },
               juce::Justification::centred, false);

    const auto panelTitle = [&g, &lf](const char* line1, const char* line2,
                                      juce::Rectangle<int> rect)
    {
        g.setColour(kInk);
        g.setFont(lf.makeBoldFont(14.5f));
        g.drawText(line1, rect.withHeight(20), juce::Justification::centred, false);
        g.setColour(kInkSoft);
        g.setFont(lf.makeMediumFont(10.0f));
        g.drawText(line2, rect.withY(rect.getY() + 21).withHeight(15),
                   juce::Justification::centred, false);
    };

    panelTitle("I. THE REGISTRATION NOTCH", "PRE-DELAY & EARLY REFLECTIONS",
               { 92, 96, 264, 40 });
    panelTitle("II. BOKASHI IN CODE", "DIFFUSER & SIXTEEN-BLOCK FDN",
               { 368, 96, 264, 40 });
    panelTitle("III. ABSORBENCY OF PAPER", "DAMPING & TEXTURE",
               { 645, 96, 262, 40 });

    const auto sideTab = [&g, &lf](const char* text, juce::Rectangle<int> rect)
    {
        g.setColour(kWashiTab.withAlpha(0.9f));
        g.fillRoundedRectangle(rect.toFloat(), 3.0f);
        g.setColour(kInk);
        g.setFont(lf.makeBoldFont(12.5f));
        g.drawText(text, rect, juce::Justification::centred, false);
    };
    sideTab("PRE-DELAY", { 220, 182, 124, 26 });
    sideTab("EARLY LEVEL", { 220, 294, 124, 26 });

    // Early Soft slider endpoints, as in the template.
    g.setColour(kInk);
    g.setFont(lf.makeBoldFont(11.0f));
    g.drawRoundedRectangle(juce::Rectangle<float>(100.0f, 434.0f, 42.0f, 24.0f), 10.0f, 1.2f);
    g.drawText("EDGE", juce::Rectangle<int> { 100, 434, 42, 24 },
               juce::Justification::centred, false);
    g.drawText("SOFT", juce::Rectangle<int> { 314, 434, 38, 24 },
               juce::Justification::centredLeft, false);

    // Live FDN field (section II, right of the knobs).
    drawFdnField(g, { 494.0f, 148.0f, 128.0f, 176.0f });
    g.setColour(kInk);
    g.setFont(lf.makeBoldFont(12.0f));
    g.drawText("FDN x16", juce::Rectangle<int> { 494, 326, 128, 18 },
               juce::Justification::centred, false);

    // Section III labels.
    g.setColour(kInk);
    g.setFont(lf.makeBoldFont(13.0f));
    g.drawText("DAMPING", juce::Rectangle<int> { 645, 142, 262, 20 },
               juce::Justification::centred, false);
    g.setFont(lf.makeBoldFont(12.0f));
    g.drawText("HIGH", juce::Rectangle<int> { 652, 178, 48, 18 },
               juce::Justification::centredLeft, false);
    g.drawText("MID", juce::Rectangle<int> { 652, 228, 48, 18 },
               juce::Justification::centredLeft, false);
    g.drawText("LOW", juce::Rectangle<int> { 652, 278, 48, 18 },
               juce::Justification::centredLeft, false);
    g.setFont(lf.makeBoldFont(11.5f));
    g.drawText("MODULATION", juce::Rectangle<int> { 745, 312, 162, 18 },
               juce::Justification::centred, false);
    g.setFont(lf.makeBoldFont(14.0f));
    g.drawText("MIX", juce::Rectangle<int> { 778, 440, 28, 20 },
               juce::Justification::centred, false);

    // Twelve Cards title tab + Morph label.
    g.setColour(kInk);
    g.setFont(lf.makeBoldFont(13.5f));
    g.drawText("THE TWELVE CARDS", juce::Rectangle<int> { 92, 514, 176, 18 },
               juce::Justification::centredLeft, false);
    g.setColour(kInkSoft);
    g.setFont(lf.makeMediumFont(9.5f));
    g.drawText("MACRO-TOPOLOGY MORPHING", juce::Rectangle<int> { 92, 532, 176, 14 },
               juce::Justification::centredLeft, false);
    g.setColour(kInk);
    g.setFont(lf.makeBoldFont(11.0f));
    g.drawText("MORPH", juce::Rectangle<int> { 92, 548, 176, 16 },
               juce::Justification::centredLeft, false);

    // Thin bottom strip: current card state + interaction hint.
    g.setColour(kInk);
    g.setFont(lf.makeMediumFont(11.0f));
    g.drawText(thinStripText(), juce::Rectangle<int> { 8, 631, 984, 24 },
               juce::Justification::centred, false);
}

void YoinReverbEditor::resized()
{
    BasePluginEditor::resized();

    if (cardStrip)
        cardStrip->setBounds({ 284, 518, 624, 84 });
    for (auto& slider : hSliders)
        slider->reapplyBounds();
}

void YoinReverbEditor::refreshMeters()
{
    for (auto& slider : hSliders)
        slider->syncIfDirty();

    if (cardStrip)
        cardStrip->repaint();

    bool fdnChanged = false;
    for (int i = 0; i < 16; ++i)
    {
        const float target = juce::jlimit(0.0f, 1.0f,
                                          proc.getFdnLineLevel(i) / 1.5f);
        float& disp = fdnDisplayLevels[static_cast<size_t>(i)];
        const float next = (target > disp)
            ? target
            : juce::jmax(target, disp * 0.86f);
        if (std::abs(next - disp) > 0.004f)
            fdnChanged = true;
        disp = next;
    }
    if (fdnChanged)
        repaint({ 492, 146, 132, 182 });

    const juce::String text = thinStripText();
    if (text != lastThinText)
    {
        lastThinText = text;
        repaint({ 8, 629, 984, 28 });
    }
}
