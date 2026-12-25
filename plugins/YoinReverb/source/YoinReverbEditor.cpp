#include "YoinReverbEditor.h"
#include "PluginProcessor.h"
#include <cmath>

namespace
{
const juce::Colour kInk { 0xFF2B2620 };
const juce::Colour kInkSoft { 0xFF5A4E3E };
const juce::Colour kIndigo { 0xFF3D5A80 };
const juce::Colour kWashiTop { 0xFFF4ECDA };
const juce::Colour kWashiBottom { 0xFFE7DCC2 };
const juce::Colour kPanelEdge { 0xFF8A7A5C };

std::uint32_t nextRand(std::uint32_t& state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

float randRange(std::uint32_t& state, float lo, float hi)
{
    const float t = static_cast<float>(nextRand(state) & 0xFFFFu) / 65535.0f;
    return lo + (hi - lo) * t;
}
} // namespace

// ---------------------------------------------------------------- HSliderControl

YoinReverbEditor::HSliderControl::HSliderControl(YoinReverbEditor& ownerRef,
                                                 juce::AudioProcessorParameter& parameter,
                                                 juce::String topLabelIn,
                                                 juce::String bottomLeftIn,
                                                 juce::String bottomRightIn,
                                                 Mode modeIn)
    : owner(ownerRef), param(parameter), topLabel(std::move(topLabelIn)),
      bottomLeft(std::move(bottomLeftIn)), bottomRight(std::move(bottomRightIn)), mode(modeIn)
{
    slider.setSliderStyle(juce::Slider::LinearHorizontal);
    slider.setSliderSnapsToMousePosition(false);
    slider.setRange(0.0, 1.0, 0.0);
    slider.setMouseDragSensitivity(180);
    slider.setScrollWheelEnabled(true);
    slider.setDoubleClickReturnValue(true, static_cast<double>(param.getDefaultValue()));
    slider.onRightClick = [this](const juce::MouseEvent&) { owner.showParamContextMenu(param, slider); };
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
        repaint();
    };
    addAndMakeVisible(slider);
    param.addListener(this);
    slider.setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
}

YoinReverbEditor::HSliderControl::~HSliderControl()
{
    param.removeListener(this);
}

void YoinReverbEditor::HSliderControl::syncIfDirty()
{
    if (dirty.exchange(false, std::memory_order_acquire) && !isDragging)
    {
        slider.setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
        repaint();
    }
}

void YoinReverbEditor::HSliderControl::resized()
{
    const auto bounds = getLocalBounds();
    if (mode == Mode::Damping)
        slider.setBounds(4, 30, bounds.getWidth() - 24, 24);
    else if (mode == Mode::Edge)
        slider.setBounds(56, 1, bounds.getWidth() - 112, bounds.getHeight() - 2);
    else
        slider.setBounds(42, 2, bounds.getWidth() - 84, 22);
}

void YoinReverbEditor::HSliderControl::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour(kInk);

    if (mode == Mode::Damping)
    {
        const float cx = 4.0f + (bounds.getWidth() - 24.0f) * 0.5f;
        g.setFont(owner.inkFont(12.5f, true));
        g.drawText(topLabel, juce::Rectangle<float>(cx - 60.0f, 0.0f, 120.0f, 15.0f),
                   juce::Justification::centred);
        g.setFont(owner.inkFont(12.0f, false));
        g.drawText(param.getCurrentValueAsText() + bottomRight, juce::Rectangle<float>(cx - 60.0f, 15.0f, 120.0f, 15.0f),
                   juce::Justification::centred);
        // Ink drop at the right of the track, as in the reference.
        const float dx = bounds.getWidth() - 10.0f;
        const float dy = bounds.getCentreY() + 8.0f;
        juce::Path drop;
        drop.startNewSubPath(dx, dy - 7.0f);
        drop.quadraticTo(dx + 4.5f, dy + 1.0f, dx + 4.5f, dy + 3.0f);
        drop.quadraticTo(dx + 4.5f, dy + 6.5f, dx, dy + 6.5f);
        drop.quadraticTo(dx - 4.5f, dy + 6.5f, dx - 4.5f, dy + 3.0f);
        drop.quadraticTo(dx - 4.5f, dy + 1.0f, dx, dy - 7.0f);
        g.setColour(kIndigo.withAlpha(0.8f));
        g.fillPath(drop);
    }
    else if (mode == Mode::Edge)
    {
        g.setFont(owner.inkFont(11.5f, true));
        g.drawText(bottomLeft, juce::Rectangle<float>(0.0f, 0.0f, 52.0f, bounds.getHeight()),
                   juce::Justification::centredLeft);
        g.drawText(bottomRight, juce::Rectangle<float>(bounds.getWidth() - 52.0f, 0.0f, 52.0f, bounds.getHeight()),
                   juce::Justification::centredRight);
    }
    else
    {
        g.setFont(owner.inkFont(11.5f, true));
        g.drawText(bottomLeft, juce::Rectangle<float>(0.0f, 2.0f, 38.0f, 22.0f),
                   juce::Justification::centredLeft);
        g.drawText(bottomRight, juce::Rectangle<float>(bounds.getWidth() - 38.0f, 2.0f, 38.0f, 22.0f),
                   juce::Justification::centredRight);
        g.setFont(owner.inkFont(12.0f, false));
        g.drawText(param.getCurrentValueAsText(), juce::Rectangle<float>(0.0f, 25.0f, bounds.getWidth(), 15.0f),
                   juce::Justification::centred);
    }
}

// ---------------------------------------------------------------- CardControl

YoinReverbEditor::CardControl::CardControl(YoinReverbEditor& ownerRef,
                                           juce::AudioParameterChoice& parameter, int cardIndexIn)
    : owner(ownerRef), param(parameter), cardIndex(cardIndexIn)
{
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

void YoinReverbEditor::CardControl::applyIndex(int index)
{
    const int clamped = juce::jlimit(0, 11, index);
    if (clamped == param.getIndex())
        return;
    param.beginChangeGesture();
    param.setValueNotifyingHost(param.convertTo0to1(static_cast<float>(clamped)));
    param.endChangeGesture();
    owner.repaint(getBounds());
    repaint();
}

void YoinReverbEditor::CardControl::mouseDown(const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        owner.showParamContextMenu(param, *this);
        return;
    }
    dragStartIndex = param.getIndex();
    dragStartX = e.getPosition().x;
    shiftDrag = e.mods.isShiftDown();
    applyIndex(cardIndex);
}

void YoinReverbEditor::CardControl::mouseDrag(const juce::MouseEvent& e)
{
    if (!shiftDrag || !e.mods.isShiftDown())
        return;
    const int idx = dragStartIndex + (e.getPosition().x - dragStartX) / 16;
    applyIndex(idx);
}

void YoinReverbEditor::CardControl::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    const bool selected = param.getIndex() == cardIndex;

    g.setColour(juce::Colour(0xFFF8F1E2));
    g.fillRoundedRectangle(bounds, 2.0f);

    const auto art = bounds.reduced(3.0f, 2.0f).withHeight(bounds.getHeight() - 26.0f);
    {
        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(art.toNearestInt());
        owner.drawCardArt(g, art, cardIndex);
    }

    if (selected)
    {
        g.setColour(kIndigo.withAlpha(0.35f));
        g.drawRoundedRectangle(bounds.expanded(1.5f), 3.0f, 3.0f);
        g.setColour(kIndigo);
        g.drawRoundedRectangle(bounds, 2.0f, 2.2f);
    }
    else
    {
        g.setColour(kInkSoft.withAlpha(0.75f));
        g.drawRoundedRectangle(bounds, 2.0f, 1.2f);
    }

    static const char* const kMonths[] = { "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
                                           "JUL", "AUG", "SEP", "OCT", "NOV", "DEC" };
    static const char* const kNames[] = { "Matsu", "Ume", "Sakura", "Fuji", "Ayame", "Botan",
                                          "Hagi", "Susuki", "Kiku", "Momiji", "Yanagi", "Kiri" };
    g.setColour(kInk);
    g.setFont(owner.inkFont(9.0f, true));
    g.drawText(kMonths[cardIndex], juce::Rectangle<float>(bounds.getX(), bounds.getBottom() - 24.0f, bounds.getWidth(), 9.0f),
               juce::Justification::centredTop);
    g.setFont(owner.inkFont(8.0f, false));
    g.drawText(kNames[cardIndex], juce::Rectangle<float>(bounds.getX(), bounds.getBottom() - 15.0f, bounds.getWidth(), 9.0f),
               juce::Justification::centredTop);
}

// ---------------------------------------------------------------- YoinReverbEditor

YoinReverbEditor::YoinReverbEditor(PluginProcessor& processor)
    : BasePluginEditor(processor, CustomPanel {}), processorRef(processor)
{
    using Knob = HardwareLookAndFeel::Knob;

    placeControl(*processorRef.predelayParam, "", { 24, 110, 124, 120 }, Knob::PointerBlack);
    placeControl(*processorRef.earlyParam, "", { 24, 238, 124, 114 }, Knob::PointerBlack);

    placeControl(*processorRef.washParam, "", { 362, 116, 140, 140 }, Knob::PointerBlack);
    placeControl(*processorRef.decayParam, "", { 362, 264, 118, 112 }, Knob::PointerBlack);
    placeControl(*processorRef.sizeParam, "", { 362, 384, 118, 66 }, Knob::PointerBlack);

    placeControl(*processorRef.pigmentParam, "", { 700, 300, 116, 116 }, Knob::PointerBlack);
    placeControl(*processorRef.modDepthParam, "", { 862, 300, 72, 96 }, Knob::PointerBlack);
    placeControl(*processorRef.modRateParam, "", { 942, 300, 68, 96 }, Knob::PointerBlack);

    auto addHSlider = [this](int slot, juce::AudioProcessorParameter& param, juce::Rectangle<int> bounds,
                             const juce::String& top, const juce::String& left, const juce::String& right,
                             HSliderControl::Mode mode)
    {
        auto ctrl = std::make_unique<HSliderControl>(*this, param, top, left, right, mode);
        addAndMakeVisible(*ctrl);
        ctrl->setBounds(bounds);
        hSliders[static_cast<size_t>(slot)] = std::move(ctrl);
    };

    addHSlider(0, *processorRef.edgeParam, { 24, 436, 288, 22 }, "", "EDGE:", "SOFT", HSliderControl::Mode::Edge);
    addHSlider(1, *processorRef.dampHighParam, { 706, 100, 288, 58 }, "HIGH", "", " @ 8k", HSliderControl::Mode::Damping);
    addHSlider(2, *processorRef.dampMidParam, { 706, 162, 288, 58 }, "MID", "", " @ 1k", HSliderControl::Mode::Damping);
    addHSlider(3, *processorRef.dampLowParam, { 706, 224, 288, 58 }, "LOW", "", " @ 120 Hz", HSliderControl::Mode::Damping);
    addHSlider(4, *processorRef.mixParam, { 706, 418, 288, 44 }, "", "DRY", "WET", HSliderControl::Mode::Mix);

    for (int i = 0; i < 12; ++i)
    {
        auto card = std::make_unique<CardControl>(*this, *processorRef.cardParam, i);
        addAndMakeVisible(*card);
        card->setBounds(232 + i * 63, 490, 60, 96);
        cards[static_cast<size_t>(i)] = std::move(card);
    }

    setSize(1020, 648);
}

void YoinReverbEditor::showParamContextMenu(juce::AudioProcessorParameter& param, juce::Component& target)
{
    showContextMenuForParameter(param, target);
}

juce::Font YoinReverbEditor::inkFont(float height, bool bold)
{
    return bold ? hardware().makeBoldFont(height) : hardware().makeRegularFont(height);
}

void YoinReverbEditor::drawWashiPanel(juce::Graphics& g, juce::Rectangle<float> bounds, std::uint32_t seed) const
{
    juce::ColourGradient grad(kWashiTop, bounds.getCentreX(), bounds.getY(),
                              kWashiBottom, bounds.getCentreX(), bounds.getBottom(), false);
    g.setGradientFill(grad);
    g.fillRoundedRectangle(bounds, 6.0f);

    {
        juce::Graphics::ScopedSaveState saved(g);
        juce::Path clip;
        clip.addRoundedRectangle(bounds, 6.0f);
        g.reduceClipRegion(clip);

        auto rng = seed;
        for (int i = 0; i < 420; ++i)
        {
            const float x = randRange(rng, bounds.getX(), bounds.getRight());
            const float y = randRange(rng, bounds.getY(), bounds.getBottom());
            const float len = randRange(rng, 4.0f, 15.0f);
            const float ang = randRange(rng, 0.0f, 6.2831853f);
            g.setColour(kInkSoft.withAlpha(randRange(rng, 0.03f, 0.09f)));
            g.drawLine(x, y, x + len * std::cos(ang), y + len * std::sin(ang), 0.7f);
        }
        for (int i = 0; i < 7; ++i)
        {
            const float x = randRange(rng, bounds.getX(), bounds.getRight());
            const float y = randRange(rng, bounds.getY(), bounds.getBottom());
            const float r = randRange(rng, 18.0f, 54.0f);
            g.setColour(juce::Colour(0xFFB99B63).withAlpha(0.05f));
            g.fillEllipse(x - r, y - r * 0.6f, r * 2.0f, r * 1.2f);
        }
    }

    g.setColour(kPanelEdge.withAlpha(0.85f));
    g.drawRoundedRectangle(bounds, 6.0f, 1.3f);
    g.setColour(juce::Colours::white.withAlpha(0.35f));
    g.drawRoundedRectangle(bounds.reduced(1.5f), 5.0f, 0.8f);
}

void YoinReverbEditor::drawCardArt(juce::Graphics& g, juce::Rectangle<float> bounds, int index)
{
    const juce::Colour ink = kInk;
    juce::Colour accent = kIndigo;
    const juce::Point<float> c = bounds.getCentre();
    const float w = bounds.getWidth();
    const float h = bounds.getHeight();
    g.setColour(ink);

    switch (index)
    {
        case 0: // Matsu — pine needles
            accent = juce::Colour(0xFF3E6B48);
            g.setColour(ink.withAlpha(0.85f));
            g.drawLine(bounds.getX() + 4, bounds.getBottom() - 3, c.x - 4, c.y + 4, 2.0f);
            g.setColour(accent);
            for (float a : { -2.6f, -2.0f, -1.2f, -0.5f, 0.3f })
            {
                juce::Path p;
                p.startNewSubPath(c.x - 4, c.y + 4);
                p.lineTo(c.x - 4 + 26.0f * std::cos(a), c.y + 4 + 18.0f * std::sin(a));
                g.strokePath(p, juce::PathStrokeType(1.1f));
            }
            break;

        case 1: // Ume — plum blossom
            accent = juce::Colour(0xFFB5526B);
            g.drawLine(bounds.getX() + 3, bounds.getY() + 8, bounds.getRight() - 4, bounds.getBottom() - 4, 1.8f);
            g.setColour(accent);
            for (auto pt : { juce::Point<float>(c.x - 8, c.y - 8), juce::Point<float>(c.x + 10, c.y + 2),
                             juce::Point<float>(c.x - 2, c.y + 11) })
            {
                for (int petal = 0; petal < 5; ++petal)
                {
                    const float a = 6.2831853f * static_cast<float>(petal) / 5.0f;
                    g.fillEllipse(pt.x + 5.0f * std::cos(a) - 3.0f, pt.y + 5.0f * std::sin(a) - 3.0f, 6.0f, 6.0f);
                }
            }
            break;

        case 2: // Sakura — cherry petal drift
            accent = juce::Colour(0xFFE3A7B8);
            g.drawLine(bounds.getX() + 2, bounds.getY() + 5, bounds.getRight() - 3, c.y + 8, 1.8f);
            g.setColour(accent);
            for (int i = 0; i < 9; ++i)
            {
                const float x = bounds.getX() + 6.0f + static_cast<float>(i % 3) * (w - 14.0f) / 2.0f;
                const float y = bounds.getY() + 6.0f + static_cast<float>(i / 3) * (h - 12.0f) / 2.0f;
                g.fillEllipse(x, y, 7.0f, 5.0f);
            }
            break;

        case 3: // Fuji — wisteria falls
            accent = juce::Colour(0xFF7A6AA6);
            g.drawLine(bounds.getX() + 4, bounds.getY() + 4, bounds.getRight() - 4, bounds.getY() + 4, 2.0f);
            g.setColour(accent);
            for (int vine = 0; vine < 4; ++vine)
            {
                const float x = bounds.getX() + 9.0f + static_cast<float>(vine) * (w - 18.0f) / 3.0f;
                for (int dot = 0; dot < 6; ++dot)
                    g.fillEllipse(x - 3.0f + ((dot % 2) ? 2.0f : -2.0f), bounds.getY() + 8.0f + static_cast<float>(dot) * (h - 14.0f) / 6.0f,
                                  5.0f, 7.0f);
            }
            break;

        case 4: // Ayame — iris blades
            accent = juce::Colour(0xFF5B6FB8);
            g.setColour(juce::Colour(0xFF4E7A5A));
            for (float x : { bounds.getX() + 10.0f, c.x, bounds.getRight() - 10.0f })
            {
                juce::Path blade;
                blade.startNewSubPath(x - 3, bounds.getBottom() - 2);
                blade.lineTo(x + 3, bounds.getBottom() - 2);
                blade.lineTo(x + 1, bounds.getY() + 16);
                blade.closeSubPath();
                g.fillPath(blade);
            }
            g.setColour(accent);
            g.fillEllipse(c.x - 6, bounds.getY() + 9, 12.0f, 16.0f);
            break;

        case 5: // Botan — peony
            accent = juce::Colour(0xFFC45B7A);
            g.setColour(accent);
            for (int ring = 0; ring < 3; ++ring)
            {
                const float r = 4.0f + static_cast<float>(ring) * 5.0f;
                const int count = 5 + ring * 3;
                for (int i = 0; i < count; ++i)
                {
                    const float a = 6.2831853f * static_cast<float>(i) / static_cast<float>(count);
                    g.fillEllipse(c.x + r * std::cos(a) - 4.0f, c.y - 4 + r * std::sin(a) - 4.0f, 8.0f, 8.0f);
                }
            }
            g.setColour(juce::Colour(0xFFE8B84B));
            g.fillEllipse(c.x - 3, c.y - 7, 6.0f, 6.0f);
            break;

        case 6: // Hagi — bush clover
            accent = juce::Colour(0xFFB05B8A);
            g.setColour(accent.withAlpha(0.9f));
            for (int stem = 0; stem < 3; ++stem)
            {
                const float x = bounds.getX() + 10.0f + static_cast<float>(stem) * (w - 20.0f) / 2.0f;
                g.drawLine(x, bounds.getBottom() - 2, x + (stem - 1) * 6.0f, bounds.getY() + 8, 1.2f);
                for (int dot = 0; dot < 5; ++dot)
                    g.fillEllipse(x - 3 + (dot % 2 ? 4.0f : -4.0f), bounds.getY() + 10.0f + static_cast<float>(dot) * (h - 18.0f) / 5.0f,
                                  6.0f, 6.0f);
            }
            break;

        case 7: // Susuki — pampas plumes
            accent = juce::Colour(0xFFCBB28A);
            g.drawLine(bounds.getX() + 5, bounds.getBottom() - 2, c.x - 8, bounds.getY() + 10, 1.4f);
            g.drawLine(bounds.getRight() - 5, bounds.getBottom() - 2, c.x + 8, bounds.getY() + 12, 1.4f);
            g.setColour(accent);
            for (int i = 0; i < 14; ++i)
            {
                const float t = static_cast<float>(i) / 13.0f;
                const float x = c.x + juce::jlimit(-1.0f, 1.0f, (t - 0.5f) * 2.0f) * 16.0f;
                juce::Path plume;
                plume.startNewSubPath(x, bounds.getY() + 26.0f);
                plume.quadraticTo(x - 3.0f, bounds.getY() + 10.0f, x, bounds.getY() + 3.0f);
                plume.quadraticTo(x + 3.0f, bounds.getY() + 10.0f, x, bounds.getY() + 26.0f);
                g.fillPath(plume);
            }
            break;

        case 8: // Kiku — chrysanthemum
            accent = juce::Colour(0xFFD9A441);
            g.setColour(accent);
            for (int i = 0; i < 16; ++i)
            {
                const float a = 6.2831853f * static_cast<float>(i) / 16.0f;
                juce::Path petal;
                petal.startNewSubPath(c.x, c.y - 4);
                petal.quadraticTo(c.x + 20.0f * std::cos(a) * 0.6f, c.y - 4 + 20.0f * std::sin(a) * 0.6f,
                                  c.x + 24.0f * std::cos(a), c.y - 4 + 24.0f * std::sin(a));
                petal.quadraticTo(c.x + 20.0f * std::cos(a + 0.25f) * 0.6f, c.y - 4 + 20.0f * std::sin(a + 0.25f) * 0.6f,
                                  c.x, c.y - 4);
                g.fillPath(petal);
            }
            g.setColour(juce::Colour(0xFF8A6B2F));
            g.fillEllipse(c.x - 4, c.y - 8, 8.0f, 8.0f);
            break;

        case 9: // Momiji — maple leaf
            accent = juce::Colour(0xFFC1532B);
            {
                juce::Path leaf;
                const int points = 10;
                for (int i = 0; i <= points * 2; ++i)
                {
                    const float a = -1.5707963f + 6.2831853f * static_cast<float>(i) / static_cast<float>(points * 2);
                    const float r = (i % 2 == 0) ? 24.0f : 10.0f;
                    const float x = c.x + r * std::cos(a);
                    const float y = c.y - 4 + r * std::sin(a);
                    if (i == 0)
                        leaf.startNewSubPath(x, y);
                    else
                        leaf.lineTo(x, y);
                }
                leaf.closeSubPath();
                g.setColour(accent);
                g.fillPath(leaf);
                g.setColour(ink.withAlpha(0.8f));
                g.drawLine(c.x, c.y - 4, c.x + 3, bounds.getBottom() - 3, 1.6f);
            }
            break;

        case 10: // Yanagi — willow in rain
            accent = juce::Colour(0xFF6E8CA8);
            g.drawLine(bounds.getX() + 3, bounds.getY() + 5, bounds.getRight() - 3, bounds.getY() + 9, 2.0f);
            g.setColour(accent);
            for (int strand = 0; strand < 7; ++strand)
            {
                const float x = bounds.getX() + 7.0f + static_cast<float>(strand) * (w - 14.0f) / 6.0f;
                juce::Path drip;
                drip.startNewSubPath(x, bounds.getY() + 7);
                drip.quadraticTo(x + 5.0f, c.y, x, bounds.getBottom() - 3);
                g.strokePath(drip, juce::PathStrokeType(1.1f));
            }
            break;

        default: // Kiri — paulownia bells
            accent = juce::Colour(0xFF8A7AB8);
            g.drawLine(c.x, bounds.getBottom() - 2, c.x, c.y + 8, 2.2f);
            g.setColour(accent);
            for (auto pt : { juce::Point<float>(c.x - 13, c.y - 12), juce::Point<float>(c.x + 13, c.y - 12),
                             juce::Point<float>(c.x, c.y - 20), juce::Point<float>(c.x - 8, c.y + 2),
                             juce::Point<float>(c.x + 8, c.y + 2) })
            {
                juce::Path bell;
                bell.startNewSubPath(pt.x - 6, pt.y);
                bell.quadraticTo(pt.x, pt.y + 14, pt.x + 6, pt.y);
                bell.quadraticTo(pt.x, pt.y + 4, pt.x - 6, pt.y);
                g.fillPath(bell);
            }
            break;
    }
}

void YoinReverbEditor::paint(juce::Graphics& g)
{
    BasePluginEditor::paint(g);
    const auto bounds = getLocalBounds().toFloat();

    // Walnut header over the shared header bar; preset bar child stays on top.
    const juce::Rectangle<float> header(0.0f, 0.0f, bounds.getWidth(), 42.0f);
    juce::ColourGradient wood(juce::Colour(0xFF4E3421), 0.0f, 0.0f,
                              juce::Colour(0xFF2C1C10), 0.0f, 42.0f, false);
    g.setGradientFill(wood);
    g.fillRect(header);
    g.setColour(juce::Colour(0xFF1E1209).withAlpha(0.55f));
    for (int y = 4; y < 42; y += 5)
    {
        juce::Path grain;
        grain.startNewSubPath(0.0f, static_cast<float>(y));
        for (int x = 0; x <= 1020; x += 60)
            grain.lineTo(static_cast<float>(x), static_cast<float>(y) + 1.5f * std::sin(static_cast<float>(x) * 0.02f + static_cast<float>(y)));
        g.strokePath(grain, juce::PathStrokeType(0.8f));
    }
    g.setColour(juce::Colour(0xFF120A05));
    g.fillRect(0.0f, 40.0f, bounds.getWidth(), 2.0f);

    g.setColour(juce::Colour(0xFFF2E7CF));
    g.setFont(hardware().makeBoldFont(27.0f));
    g.drawText("YOIN", 14, 3, 96, 36, juce::Justification::centredLeft);
    g.setFont(hardware().makeRegularFont(11.0f));
    g.setColour(juce::Colour(0xFFF2E7CF).withAlpha(0.8f));
    g.drawText("— reverb —", 106, 25, 64, 12, juce::Justification::centredLeft);

    // Blossom branch beside the wordmark.
    juce::Point<float> bp(182.0f, 28.0f);
    g.setColour(juce::Colour(0xFF8A6B4A));
    juce::Path branch;
    branch.startNewSubPath(bp.x - 16, bp.y);
    branch.quadraticTo(bp.x, bp.y - 12, bp.x + 22, bp.y - 8);
    g.strokePath(branch, juce::PathStrokeType(1.6f));
    g.setColour(juce::Colour(0xFFF6E3E8));
    for (auto pt : { juce::Point<float>(bp.x + 4, bp.y - 10), juce::Point<float>(bp.x + 20, bp.y - 9),
                     juce::Point<float>(bp.x + 12, bp.y - 4) })
        g.fillEllipse(pt.x - 4, pt.y - 4, 8.0f, 8.0f);
    g.setColour(juce::Colour(0xFFD98A9E));
    for (auto pt : { juce::Point<float>(bp.x + 4, bp.y - 10), juce::Point<float>(bp.x + 20, bp.y - 9),
                     juce::Point<float>(bp.x + 12, bp.y - 4) })
        g.fillEllipse(pt.x - 1.5f, pt.y - 1.5f, 3.0f, 3.0f);

    // Centred left of the shared preset bar (which layoutPresetBar places
    // from ~x370 on this fixed size), so the two never overlap.
    g.setFont(inkFont(13.0f, true));
    g.setColour(juce::Colour(0xFFD8BC8F));
    g.drawText("Y O I N   —   R E V E R B", juce::Rectangle<float>(196.0f, 8.0f, 176.0f, 26.0f),
               juce::Justification::centred);

    g.setFont(hardware().makeRegularFont(10.0f));
    g.setColour(juce::Colour(0xFFF2E7CF).withAlpha(0.75f));
    const int srLabel = static_cast<int>(processorRef.getSampleRate());
    g.drawText("VST3 | " + juce::String(srLabel > 0 ? srLabel : 48000) + " Hz | v1.0",
               juce::Rectangle<float>(bounds.getWidth() - 180.0f, 8.0f, 168.0f, 26.0f),
               juce::Justification::centredRight);

    // Washi panels.
    const juce::Rectangle<float> panelI(10.0f, 50.0f, 332.0f, 418.0f);
    const juce::Rectangle<float> panelII(350.0f, 50.0f, 332.0f, 418.0f);
    const juce::Rectangle<float> panelIII(690.0f, 50.0f, 320.0f, 418.0f);
    const juce::Rectangle<float> panelV(10.0f, 476.0f, 1000.0f, 124.0f);
    drawWashiPanel(g, panelI, 0x51AB1234u);
    drawWashiPanel(g, panelII, 0x51AB5678u);
    drawWashiPanel(g, panelIII, 0x51AB9ABCu);
    drawWashiPanel(g, panelV, 0x51ABDEF0u);

    // Soft ink discs behind the shared rotary knobs: their pale tick
    // marks are drawn for dark panels and would vanish on washi.
    for (auto disc : { juce::Point<float>(86.0f, 170.0f), juce::Point<float>(86.0f, 295.0f),
                       juce::Point<float>(432.0f, 186.0f), juce::Point<float>(421.0f, 320.0f),
                       juce::Point<float>(421.0f, 417.0f), juce::Point<float>(758.0f, 358.0f),
                       juce::Point<float>(898.0f, 348.0f), juce::Point<float>(976.0f, 348.0f) })
    {
        const float r = disc == juce::Point<float>(432.0f, 186.0f) ? 60.0f
                        : disc == juce::Point<float>(421.0f, 417.0f) ? 22.0f
                        : disc == juce::Point<float>(898.0f, 348.0f)
                            || disc == juce::Point<float>(976.0f, 348.0f) ? 34.0f
                        : disc == juce::Point<float>(86.0f, 170.0f) ? 46.0f
                        : disc == juce::Point<float>(86.0f, 295.0f) ? 43.0f
                        : disc == juce::Point<float>(758.0f, 358.0f) ? 44.0f
                                                                     : 42.0f;
        g.setColour(kInk.withAlpha(0.16f));
        g.fillEllipse(disc.x - r, disc.y - r, r * 2.0f, r * 2.0f);
    }

    g.setColour(kInk);
    g.setFont(inkFont(16.5f, true));
    g.drawText("I. THE REGISTRATION NOTCH", juce::Rectangle<float>(24.0f, 60.0f, 300.0f, 20.0f),
               juce::Justification::centredLeft);
    g.setFont(inkFont(11.0f, false));
    g.drawText("• PRE-DELAY & EARLY REFLECTIONS", juce::Rectangle<float>(24.0f, 82.0f, 300.0f, 15.0f),
               juce::Justification::centredLeft);

    g.setFont(inkFont(16.5f, true));
    g.drawText("II. BOKASHI IN CODE •", juce::Rectangle<float>(350.0f, 60.0f, 332.0f, 20.0f),
               juce::Justification::centred);
    g.setFont(inkFont(11.0f, false));
    g.drawText("DIFFUSER & SIXTEEN-BLOCK FDN", juce::Rectangle<float>(350.0f, 82.0f, 332.0f, 15.0f),
               juce::Justification::centred);

    g.setFont(inkFont(16.5f, true));
    g.drawText("III. ABSORBENCY OF PAPER •", juce::Rectangle<float>(690.0f, 60.0f, 320.0f, 20.0f),
               juce::Justification::centred);
    g.setFont(inkFont(11.0f, false));
    g.drawText("DAMPING & TEXTURE", juce::Rectangle<float>(690.0f, 82.0f, 320.0f, 15.0f),
               juce::Justification::centred);

    // Manual rotary labels (shared controls carry the value text).
    g.setColour(kInk);
    g.setFont(inkFont(13.0f, true));
    g.drawText("PRE-DELAY", 166, 140, 150, 18, juce::Justification::centredLeft);
    g.drawText("EARLY LEVEL", 166, 276, 150, 18, juce::Justification::centredLeft);
    g.drawText("WASH", juce::Rectangle<float>(362.0f, 100.0f, 140.0f, 16.0f), juce::Justification::centred);
    g.drawText("DECAY", juce::Rectangle<float>(362.0f, 248.0f, 118.0f, 16.0f), juce::Justification::centred);
    g.drawText("SIZE", juce::Rectangle<float>(362.0f, 368.0f, 118.0f, 16.0f), juce::Justification::centred);

    const float sizeVal = processorRef.sizeParam->get();
    const char* roomName = sizeVal < 35.0f ? "SMALL ROOM"
                           : sizeVal < 70.0f ? "MEDIUM HALL"
                           : sizeVal < 95.0f ? "LARGE HALL"
                                              : "CATHEDRAL";
    g.setFont(inkFont(12.0f, true));
    g.drawText(roomName, roomLabelBounds, juce::Justification::centredLeft);

    g.setFont(inkFont(13.0f, true));
    g.drawText("MINERAL PIGMENT", juce::Rectangle<float>(824.0f, 312.0f, 180.0f, 16.0f),
               juce::Justification::centredLeft);
    g.setFont(inkFont(10.5f, false));
    g.setColour(kInkSoft);
    g.drawText("soft-clip / even harmonics", juce::Rectangle<float>(824.0f, 332.0f, 180.0f, 14.0f),
               juce::Justification::centredLeft);
    g.setColour(kInk);
    g.setFont(inkFont(11.5f, true));
    g.drawText("MODULATION", juce::Rectangle<float>(852.0f, 284.0f, 160.0f, 14.0f), juce::Justification::centred);
    g.setFont(inkFont(10.5f, false));
    g.drawText("asynchronous • willow drift", juce::Rectangle<float>(820.0f, 402.0f, 190.0f, 14.0f),
               juce::Justification::centred);
    g.setFont(inkFont(11.5f, true));
    g.drawText("DAMPING", juce::Rectangle<float>(706.0f, 102.0f, 90.0f, 14.0f), juce::Justification::centredLeft);

    // Indigo ink wash behind the Wash knob.
    {
        juce::ColourGradient wash(kIndigo.withAlpha(0.30f), 432.0f, 150.0f,
                                  kIndigo.withAlpha(0.0f), 432.0f, 260.0f, false);
        g.setGradientFill(wash);
        g.fillEllipse(372.0f, 110.0f, 120.0f, 150.0f);
    }

    // Early-reflection waveform strip.
    {
        const juce::Rectangle<float> wave(26.0f, 360.0f, 306.0f, 40.0f);
        g.setColour(kInkSoft.withAlpha(0.8f));
        g.drawHorizontalLine(static_cast<int>(wave.getCentreY()), wave.getX(), wave.getRight());
        auto rng = 0x51AB7777u;
        g.setColour(kInk.withAlpha(0.85f));
        for (float x = wave.getX() + 2.0f; x < wave.getRight() - 2.0f; x += 3.0f)
        {
            const float env = 0.35f + 0.65f * std::abs(std::sin((x - wave.getX()) * 0.045f));
            const float hgt = randRange(rng, 0.15f, 1.0f) * env * wave.getHeight() * 0.48f;
            g.drawVerticalLine(static_cast<int>(x), wave.getCentreY() - hgt, wave.getCentreY() + hgt);
        }
        g.setFont(inkFont(10.0f, false));
        g.setColour(kInkSoft);
        g.drawText("L . . . . . . . . . . . . R", juce::Rectangle<float>(26.0f, 402.0f, 306.0f, 12.0f),
                   juce::Justification::centred);
        g.drawText("cedar • shoji • stone lantern • ITD spread", juce::Rectangle<float>(26.0f, 416.0f, 306.0f, 13.0f),
                   juce::Justification::centred);
    }

    // FDN honeycomb diagram.
    {
        const juce::Rectangle<float> hexArea(512.0f, 126.0f, 156.0f, 226.0f);
        g.setFont(inkFont(10.0f, false));
        g.setColour(kInkSoft);
        g.drawText("cross-feed › orthogonal scattering", juce::Rectangle<float>(496.0f, 104.0f, 186.0f, 13.0f),
                   juce::Justification::centred);
        const float r = 17.0f;
        const float dx = r * 1.74f;
        const float dy = r * 1.52f;
        g.setColour(kInkSoft.withAlpha(0.85f));
        int dotIndex = 0;
        for (int row = 0; row < 8; ++row)
        {
            for (int col = 0; col < 5; ++col)
            {
                if ((row + col) % 7 == 3 && dotIndex > 3)
                    continue;
                ++dotIndex;
                const float cx = hexArea.getX() + 14.0f + static_cast<float>(col) * dx + ((row % 2) ? dx * 0.5f : 0.0f);
                const float cy = hexArea.getY() + 8.0f + static_cast<float>(row) * dy;
                if (cx > hexArea.getRight() - 14.0f || cy > hexArea.getBottom() - 10.0f)
                    continue;
                juce::Path hex;
                for (int k = 0; k < 6; ++k)
                {
                    const float a = 1.0471976f * static_cast<float>(k) + 0.5235988f;
                    const float x = cx + r * std::cos(a);
                    const float y = cy + r * std::sin(a);
                    if (k == 0)
                        hex.startNewSubPath(x, y);
                    else
                        hex.lineTo(x, y);
                }
                hex.closeSubPath();
                g.strokePath(hex, juce::PathStrokeType(0.9f));
                g.fillEllipse(cx - 1.6f, cy - 1.6f, 3.2f, 3.2f);
            }
        }
        g.setFont(inkFont(11.5f, true));
        g.setColour(kInk);
        g.drawText("FDN ×16", juce::Rectangle<float>(512.0f, 356.0f, 156.0f, 15.0f), juce::Justification::centred);
        g.setFont(inkFont(10.0f, false));
        g.setColour(kInkSoft);
        g.drawText("16-CHANNEL FDN • PRIME DELAYS • HADAMARD MATRIX",
                   juce::Rectangle<float>(360.0f, 450.0f, 312.0f, 13.0f), juce::Justification::centred);
    }

    // Cards panel title block.
    g.setColour(kInk);
    g.setFont(inkFont(16.5f, true));
    g.drawText("V. THE TWELVE CARDS", juce::Rectangle<float>(26.0f, 492.0f, 196.0f, 36.0f),
               juce::Justification::centredLeft);
    g.setFont(inkFont(12.0f, true));
    g.drawText("MACRO-TOPOLOGY", juce::Rectangle<float>(26.0f, 530.0f, 196.0f, 16.0f),
               juce::Justification::centredLeft);
    g.drawText("MORPHING", juce::Rectangle<float>(26.0f, 548.0f, 196.0f, 16.0f),
               juce::Justification::centredLeft);
    g.setFont(inkFont(10.0f, false));
    g.setColour(kInkSoft);
    g.drawText("deep diffusion • dark tail • rain drift", juce::Rectangle<float>(232.0f, 588.0f, 753.0f, 12.0f),
               juce::Justification::centred);

    hardware().drawScrew(g, 20.0f, 462.0f, 4.0f);
    hardware().drawScrew(g, bounds.getWidth() - 20.0f, 462.0f, 4.0f);

    // Footer strip (light, like the mock's bottom edge) and signal flow.
    juce::ColourGradient footerGrad(kWashiTop, 0.0f, 604.0f, kWashiBottom, 0.0f, 648.0f, false);
    g.setGradientFill(footerGrad);
    g.fillRect(0.0f, 604.0f, bounds.getWidth(), 44.0f);
    g.setColour(kPanelEdge.withAlpha(0.8f));
    g.drawHorizontalLine(604, 0.0f, bounds.getWidth());
    g.setColour(kInkSoft);
    g.setFont(inkFont(10.0f, false));
    g.drawText("INPUT › DIFFUSER › FDN16 › DAMPING › MOD › OUTPUT",
               juce::Rectangle<float>(12.0f, 612.0f, 380.0f, 15.0f), juce::Justification::centredLeft);
    g.drawText("— when the bell stops, the paper drinks the sound —",
               juce::Rectangle<float>(350.0f, 612.0f, 320.0f, 15.0f), juce::Justification::centred);
    g.drawText("TAP THE CARD TO MORPH • HOLD SHIFT FOR FINE",
               juce::Rectangle<float>(700.0f, 612.0f, 308.0f, 15.0f), juce::Justification::centredRight);
}

void YoinReverbEditor::resized()
{
    BasePluginEditor::resized();
}

void YoinReverbEditor::refreshMeters()
{
    for (auto& ctrl : hSliders)
        if (ctrl != nullptr)
            ctrl->syncIfDirty();

    const int cardIndex = processorRef.cardParam->getIndex();
    if (cardIndex != lastCardIndex)
    {
        lastCardIndex = cardIndex;
        for (auto& card : cards)
            if (card != nullptr)
                card->repaint();
    }

    const float sizeVal = processorRef.sizeParam->get();
    if (std::abs(sizeVal - lastSizeValue) > 0.01f)
    {
        lastSizeValue = sizeVal;
        repaint(roomLabelBounds.toNearestInt());
    }
}
