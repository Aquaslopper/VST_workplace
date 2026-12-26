#include "YoinReverbEditor.h"
#include "YoinReverbAssets.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr int kEditorWidth = 1000;
constexpr int kEditorHeight = 667;
const juce::Colour kInkColour { 0xFF1E2A44 };
const juce::Colour kInkSoftColour { 0xFF3A465E };
const juce::Colour kHighlightColour { 0xFFB03A2E };

// Right-clickable slider: popup clicks go to the shared host context menu
// instead of starting a drag (mirrors shared/source/BasePluginEditor.cpp).
class PopupSlider final : public juce::Slider
{
public:
    PopupSlider(juce::Slider::SliderStyle style, std::function<void()> onPopupClick)
        : juce::Slider(style, juce::Slider::NoTextBox), onPopup(std::move(onPopupClick))
    {
        setScrollWheelEnabled(true);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (onPopup)
                onPopup();
            return;
        }
        juce::Slider::mouseDown(e);
    }

private:
    std::function<void()> onPopup;
};

float clampPos(float v, float lo, float hi) noexcept
{
    return v < lo ? lo : (v > hi ? hi : v);
}
} // namespace

class YoinReverbEditor::ParamControl final : public juce::Component,
                                             private juce::AudioProcessorParameter::Listener
{
public:
    ParamControl(YoinReverbEditor& ownerEditor, juce::AudioParameterFloat* parameter, bool rotary,
                 juce::Font valueFont)
        : editor(ownerEditor),
          param(parameter),
          slider(rotary ? juce::Slider::RotaryVerticalDrag : juce::Slider::LinearHorizontal,
                 [this] { editor.showParameterContextMenu(*param, slider); })
    {
        slider.setRange(0.0, 1.0, 0.0);
        slider.setSliderSnapsToMousePosition(false);
        slider.setDoubleClickReturnValue(
            true, static_cast<double>(static_cast<const juce::AudioProcessorParameter*>(param)->getDefaultValue()));
        if (rotary)
            slider.setMouseDragSensitivity(150);
        slider.onDragStart = [this]
        {
            isDragging = true;
            param->beginChangeGesture();
        };
        slider.onValueChange = [this]
        {
            if (isDragging)
                param->setValueNotifyingHost(static_cast<float>(slider.getValue()));
        };
        slider.onDragEnd = [this]
        {
            param->setValueNotifyingHost(static_cast<float>(slider.getValue()));
            param->endChangeGesture();
            isDragging = false;
        };
        addAndMakeVisible(slider);

        valueLabel.setJustificationType(juce::Justification::centred);
        valueLabel.setFont(valueFont);
        valueLabel.setColour(juce::Label::textColourId, kInkSoftColour);
        valueLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(valueLabel);

        param->addListener(this);
        syncFromParam();
    }

    ~ParamControl() override
    {
        slider.removeMouseListener(this);
        param->removeListener(this);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        auto valueRect = area.removeFromBottom(16);
        valueLabel.setBounds(valueRect);
        slider.setBounds(area);
        if (! slider.isRotary())
            slider.setMouseDragSensitivity(juce::jmax(20, slider.getWidth()));
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire) && ! isDragging)
            syncFromParam();
    }

private:
    void syncFromParam()
    {
        // getValue() is private on the derived class; the public base-class
        // accessor returns the normalised value (JUCE wraps the raw one).
        slider.setValue(static_cast<double>(param->getNormalisableRange().convertFrom0to1(
            static_cast<const juce::AudioProcessorParameter*>(param)->getValue())), juce::dontSendNotification);
        valueLabel.setText(param->getCurrentValueAsText(), juce::dontSendNotification);
    }

    void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
    void parameterGestureChanged(int, bool) override { dirty.store(true, std::memory_order_release); }

    YoinReverbEditor& editor;
    juce::AudioParameterFloat* param;
    PopupSlider slider;
    juce::Label valueLabel;
    std::atomic<bool> dirty { false };
    bool isDragging = false;
};

class YoinReverbEditor::CardStrip final : public juce::Component,
                                          public juce::TooltipClient
{
public:
    CardStrip(PluginProcessor& processor, juce::AudioParameterFloat* parameter, const juce::Image& cards,
              std::function<void(juce::AudioProcessorParameter&, juce::Component&)> onPopup)
        : proc(processor), param(parameter), cardsImage(cards), onRightClick(std::move(onPopup))
    {
        setInterceptsMouseClicks(true, true);
    }

    juce::String getTooltip() override
    {
        const double pos = currentCardPos();
        const int idx = juce::jlimit(0, 11, juce::roundToInt(pos));
        return juce::String(yoin::kCardDisplayNames[static_cast<size_t>(idx)])
               + " - click a card, drag across the strip to morph";
    }

    void paint(juce::Graphics& g) override
    {
        const auto rects = cardRects();
        const double pos = currentCardPos();
        const int nearest = juce::jlimit(0, 11, juce::roundToInt(pos));

        for (int i = 0; i < 12; ++i)
        {
            const auto dest = rects[static_cast<size_t>(i)];
            const juce::Rectangle<int> source(25 + 186 * i, 9, 172, 264);
            g.drawImage(cardsImage, dest.getX(), dest.getY(), dest.getWidth(), dest.getHeight(),
                        source.getX(), source.getY(), source.getWidth(), source.getHeight(), false);
        }

        for (int i = 0; i < 12; ++i)
        {
            const auto dest = rects[static_cast<size_t>(i)];
            if (i == nearest)
            {
                g.setColour(kHighlightColour);
                g.drawRoundedRectangle(dest.expanded(2).toFloat(), 4.0f, 3.0f);
            }
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            onRightClick(*param, *this);
            return;
        }
        dragging = true;
        param->beginChangeGesture();
        setFromX(static_cast<float>(e.x));
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (dragging)
            setFromX(static_cast<float>(e.x));
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (dragging)
        {
            dragging = false;
            param->endChangeGesture();
        }
    }

    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& deltaDetails) override
    {
        const float delta = std::abs(deltaDetails.deltaY) > 0.0f ? deltaDetails.deltaY : deltaDetails.deltaX;
        if (!(std::abs(delta) > 0.0f))
            return;
        param->beginChangeGesture();
        const double moved = clampPos(static_cast<float>(currentCardPos() + static_cast<double>(delta) * 0.5f),
                                      0.0f, 11.0f);
        param->setValueNotifyingHost(param->getNormalisableRange().convertTo0to1(static_cast<float>(moved)));
        param->endChangeGesture();
        repaint();
    }

private:
    double currentCardPos() const
    {
        return static_cast<double>(*param);
    }

    std::array<juce::Rectangle<int>, 12> cardRects() const
    {
        std::array<juce::Rectangle<int>, 12> rects {};
        const int w = getWidth();
        const int h = getHeight();
        const int gapPx = 5;
        int cardH = juce::jmax(20, h - 6);
        int cardW = juce::roundToInt(static_cast<float>(cardH) * (172.0f / 264.0f));
        const int totalW = 12 * cardW + 11 * gapPx;
        if (totalW > w - 8)
        {
            cardW = juce::jmax(10, (w - 8 - 11 * gapPx) / 12);
            cardH = juce::roundToInt(static_cast<float>(cardW) * (264.0f / 172.0f));
        }
        const int x0 = (w - (12 * cardW + 11 * gapPx)) / 2;
        const int y0 = (h - cardH) / 2;
        for (int i = 0; i < 12; ++i)
            rects[static_cast<size_t>(i)] = { x0 + i * (cardW + gapPx), y0, cardW, cardH };
        return rects;
    }

    void setFromX(float x)
    {
        const auto rects = cardRects();
        const float firstCentre = rects[0].getCentreX();
        const float pitch = static_cast<float>(rects[1].getCentreX() - rects[0].getCentreX());
        const float pos = pitch > 0.0f ? clampPos((x - firstCentre) / pitch, 0.0f, 11.0f) : 0.0f;
        param->setValueNotifyingHost(param->getNormalisableRange().convertTo0to1(pos));
        repaint();
    }

    PluginProcessor& proc;
    juce::AudioParameterFloat* param;
    juce::Image cardsImage;
    std::function<void(juce::AudioProcessorParameter&, juce::Component&)> onRightClick;
    bool dragging = false;

};

// Sixteen-block lattice diagram drawn for section II (layout template):
// 4x4 hexagons with centre dots and the "FDN x16" caption.
class YoinReverbEditor::FdnDiagram final : public juce::Component
{
public:
    void paint(juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat();
        const float captionH = 20.0f;
        const float gridH = bounds.getHeight() - captionH;
        const float cellW = bounds.getWidth() / 4.0f;
        const float cellH = gridH / 4.0f;
        const float radius = juce::jmin(cellW, cellH) * 0.48f;

        g.setColour(kInkColour);
        const float stroke = 1.1f;
        for (int row = 0; row < 4; ++row)
        {
            for (int col = 0; col < 4; ++col)
            {
                const float cx = bounds.getX() + cellW * (static_cast<float>(col) + 0.5f);
                const float cy = bounds.getY() + cellH * (static_cast<float>(row) + 0.5f);
                juce::Path hexagon;
                for (int v = 0; v < 6; ++v)
                {
                    const float angle = static_cast<float>(v) * juce::MathConstants<float>::pi / 3.0f;
                    const float px = cx + radius * std::cos(angle);
                    const float py = cy + radius * std::sin(angle);
                    if (v == 0)
                        hexagon.startNewSubPath(px, py);
                    else
                        hexagon.lineTo(px, py);
                }
                hexagon.closeSubPath();
                g.strokePath(hexagon, juce::PathStrokeType(stroke));
                g.fillEllipse(cx - 1.6f, cy - 1.6f, 3.2f, 3.2f);
            }
        }

        g.setFont(juce::Font(juce::FontOptions("Satoshi", 13.0f, juce::Font::bold)));
        g.drawText("FDN x16", bounds.withY(bounds.getHeight() - captionH).withHeight(captionH),
                   juce::Justification::centred);
    }
};

YoinReverbEditor::YoinReverbEditor(PluginProcessor& processorRef)
    : BasePluginEditor(processorRef, CustomPanel {}),
      proc(processorRef)
{
    backgroundImage = juce::ImageFileFormat::loadFrom(YoinReverbAssets::background_png,
                                                      YoinReverbAssets::background_pngSize);
    cardsImage = juce::ImageFileFormat::loadFrom(YoinReverbAssets::cards_png,
                                                 YoinReverbAssets::cards_pngSize);

    setResizable(false, false);
    setOpaque(true);

    addRotary("predelay", { 105, 170, 84, 92 });
    addLabel("PRE-DELAY", { 196, 190, 150, 20 }, 13.0f, true);

    addRotary("early_level", { 105, 282, 84, 92 });
    addLabel("EARLY LEVEL", { 196, 302, 150, 20 }, 13.0f, true);

    addLabel("EDGE:", { 100, 416, 54, 22 }, 12.0f, true);
    addLinear("edge_soft", { 158, 404, 126, 48 });
    addLabel("SOFT", { 290, 416, 58, 22 }, 12.0f, true);

    addLabel("WASH", { 380, 154, 92, 18 }, 12.0f, true);
    addRotary("wash", { 380, 172, 92, 92 });

    addLabel("DECAY", { 380, 266, 92, 18 }, 12.0f, true);
    addRotary("decay", { 380, 284, 92, 92 });

    addLabel("SIZE", { 380, 378, 92, 18 }, 12.0f, true);
    addRotary("size", { 380, 396, 92, 92 });

    fdnDiagram = std::make_unique<FdnDiagram>();
    addAndMakeVisible(*fdnDiagram);

    addLabel("DAMPING", { 645, 154, 261, 20 }, 13.0f, true);
    addLabel("HIGH", { 650, 182, 46, 18 }, 11.0f, true);
    addLinear("damp_high", { 700, 176, 198, 40 });
    addLabel("MID", { 650, 222, 46, 18 }, 11.0f, true);
    addLinear("damp_mid", { 700, 216, 198, 40 });
    addLabel("LOW", { 650, 262, 46, 18 }, 11.0f, true);
    addLinear("damp_low", { 700, 256, 198, 40 });

    addLabel("HARMONICS", { 650, 300, 86, 18 }, 11.0f, true);
    addRotary("harmonics", { 651, 318, 84, 92 });

    addLabel("MODULATION", { 744, 300, 158, 18 }, 12.0f, true);
    addRotary("mod_depth", { 754, 318, 64, 68 });
    addLabel("DEPTH", { 754, 388, 64, 16 }, 11.0f, true);
    addRotary("mod_rate", { 838, 318, 64, 68 });
    addLabel("RATE", { 838, 388, 64, 16 }, 11.0f, true);

    addLabel("DRY", { 650, 442, 48, 18 }, 12.0f, true);
    addRotary("dry", { 702, 414, 68, 76 });
    addLabel("MIX", { 774, 442, 30, 18 }, 12.0f, true);
    addRotary("wet", { 806, 414, 68, 76 });
    addLabel("WET", { 876, 442, 30, 18 }, 12.0f, true);

    cardStrip = std::make_unique<CardStrip>(
        proc, findParam("card"), cardsImage,
        [this](juce::AudioProcessorParameter& p, juce::Component& target)
        { showParameterContextMenu(p, target); });
    addAndMakeVisible(*cardStrip);

    addAndMakeVisible(tooltipWindow);

    setSize(kEditorWidth, kEditorHeight);
    layoutControls();
    cardStrip->repaint();
}

YoinReverbEditor::~YoinReverbEditor()
{
    cardStrip.reset();
    fdnDiagram.reset();
    controls.clear();
    labels.clear();
}

juce::AudioParameterFloat* YoinReverbEditor::findParam(const char* id)
{
    for (auto* parameter : proc.getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
        if (withId != nullptr && withId->paramID == id)
            return dynamic_cast<juce::AudioParameterFloat*>(parameter);
    }
    return nullptr;
}

void YoinReverbEditor::showParameterContextMenu(juce::AudioProcessorParameter& param, juce::Component& target)
{
    showContextMenuForParameter(param, target);
}

void YoinReverbEditor::addRotary(const char* id, juce::Rectangle<int> bounds)
{
    auto* param = findParam(id);
    if (param == nullptr)
        return;
    auto control = std::make_unique<ParamControl>(*this, param, true, hardware().makeRegularFont(11.0f));
    addAndMakeVisible(*control);
    control->setBounds(bounds);
    controls.push_back(std::move(control));
}

void YoinReverbEditor::addLinear(const char* id, juce::Rectangle<int> bounds)
{
    auto* param = findParam(id);
    if (param == nullptr)
        return;
    auto control = std::make_unique<ParamControl>(*this, param, false, hardware().makeRegularFont(11.0f));
    addAndMakeVisible(*control);
    control->setBounds(bounds);
    controls.push_back(std::move(control));
}

void YoinReverbEditor::addLabel(const juce::String& text, juce::Rectangle<int> bounds, float fontSize, bool bold)
{
    auto label = std::make_unique<juce::Label>();
    label->setText(text, juce::dontSendNotification);
    label->setJustificationType(juce::Justification::centred);
    label->setFont(bold ? hardware().makeBoldFont(fontSize) : hardware().makeRegularFont(fontSize));
    label->setColour(juce::Label::textColourId, kInkColour);
    label->setInterceptsMouseClicks(false, false);
    addAndMakeVisible(*label);
    label->setBounds(bounds);
    labels.push_back(std::move(label));
}

void YoinReverbEditor::layoutControls()
{
    if (fdnDiagram != nullptr)
        fdnDiagram->setBounds({ 486, 284, 134, 196 });

    if (cardStrip != nullptr)
        cardStrip->setBounds({ 91, 508, 824, 104 });

    tooltipWindow.setBounds(getLocalBounds());
}

void YoinReverbEditor::paint(juce::Graphics& g)
{
    if (backgroundImage.isValid())
        g.drawImage(backgroundImage, 0, 0, getWidth(), getHeight(), 0, 0, backgroundImage.getWidth(), backgroundImage.getHeight(), false);
    else
    {
        g.fillAll(juce::Colour(0xFF1B2432));
        return;
    }

    // Section banners from the layout template, drawn on the cream paper.
    g.setColour(kInkColour);
    const auto drawTitle = [&g, this](const juce::String& title, const juce::String& subtitle, int x, int w)
    {
        g.setFont(hardware().makeBoldFont(16.0f));
        g.drawText(title, x, 98, w, 24, juce::Justification::centred);
        g.setFont(hardware().makeBoldFont(10.5f));
        g.setColour(kInkSoftColour);
        g.drawText(subtitle, x, 124, w, 18, juce::Justification::centred);
        g.setColour(kInkColour);
    };

    drawTitle("I. THE REGISTRATION NOTCH", "PRE-DELAY & EARLY REFLECTIONS", 91, 264);
    drawTitle("II. BOKASHI IN CODE", "DIFFUSER & SIXTEEN-BLOCK FDN", 367, 264);
    drawTitle("III. ABSORBENCY OF PAPER", "DAMPING & TEXTURE", 645, 261);

    // Plugin name on the small cream tab in the wood header.
    g.setFont(hardware().makeBoldFont(19.0f));
    g.drawText("YOIN", 20, 10, 104, 32, juce::Justification::centred);

    // Twelve Cards section title and current morph readout (thin strip).
    g.setFont(hardware().makeBoldFont(12.5f));
    g.drawText("THE TWELVE CARDS - MACRO-TOPOLOGY MORPHING", 91, 633, 430, 22,
               juce::Justification::centredLeft);

    if (auto* card = findParam("card"))
    {
        const double pos = static_cast<double>(*card);
        const int lo = juce::jlimit(0, 11, static_cast<int>(std::floor(pos)));
        const int hi = juce::jmin(11, lo + 1);
        juce::String readout;
        if (hi == lo || std::abs(pos - static_cast<double>(lo)) < 0.005)
            readout = yoin::kCardDisplayNames[static_cast<size_t>(lo)];
        else
            readout = juce::String(yoin::kCardDisplayNames[static_cast<size_t>(lo)]) + "  >  "
                      + yoin::kCardDisplayNames[static_cast<size_t>(hi)];
        g.setFont(hardware().makeMediumFont(12.5f));
        g.drawText(readout, 560, 633, 346, 22, juce::Justification::centredRight);
    }
}

void YoinReverbEditor::resized()
{
    BasePluginEditor::resized();
    layoutControls();
}

void YoinReverbEditor::refreshMeters()
{
    for (auto& control : controls)
        control->syncIfDirty();

    if (auto* card = findParam("card"))
    {
        const double pos = static_cast<double>(*card);
        if (std::abs(pos - displayedCardPos) > 0.001)
        {
            displayedCardPos = pos;
            if (cardStrip != nullptr)
                cardStrip->repaint();
            repaint(0, 628, getWidth(), 30);
        }
    }
}
