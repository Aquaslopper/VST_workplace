#include "YoinReverbEditor.h"
#include "PluginProcessor.h"
#include "YoinAssets.h"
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
    slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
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
        slider.setBounds(10, 30, bounds.getWidth() - 40, 24);
    else if (mode == Mode::Edge)
        slider.setBounds(56, 1, bounds.getWidth() - 112, bounds.getHeight() - 2);
    else
        slider.setBounds(48, 2, bounds.getWidth() - 96, 22);
}

void YoinReverbEditor::HSliderControl::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour(kInk);

    if (mode == Mode::Damping)
    {
        const float cx = 4.0f + (bounds.getWidth() - 24.0f) * 0.5f;
        g.setFont(owner.inkFont(14.0f, true));
        g.drawText(topLabel, juce::Rectangle<float>(cx - 60.0f, 0.0f, 120.0f, 15.0f),
                   juce::Justification::centred);
        g.setFont(owner.inkFont(13.5f, false));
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
        g.setFont(owner.inkFont(13.0f, true));
        g.drawText(bottomLeft, juce::Rectangle<float>(0.0f, 0.0f, 52.0f, bounds.getHeight()),
                   juce::Justification::centredLeft);
        g.drawText(bottomRight, juce::Rectangle<float>(bounds.getWidth() - 52.0f, 0.0f, 52.0f, bounds.getHeight()),
                   juce::Justification::centredRight);
    }
    else
    {
        g.setFont(owner.inkFont(13.0f, true));
        g.drawText(bottomLeft, juce::Rectangle<float>(0.0f, 2.0f, 38.0f, 22.0f),
                   juce::Justification::centredLeft);
        g.drawText(bottomRight, juce::Rectangle<float>(bounds.getWidth() - 38.0f, 2.0f, 38.0f, 22.0f),
                   juce::Justification::centredRight);
        g.setFont(owner.inkFont(13.5f, false));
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
    g.setFont(owner.inkFont(11.0f, true));
    g.drawText(kMonths[cardIndex], juce::Rectangle<float>(bounds.getX(), bounds.getBottom() - 24.0f, bounds.getWidth(), 9.0f),
               juce::Justification::centredTop);
    g.setFont(owner.inkFont(10.5f, false));
    g.drawText(kNames[cardIndex], juce::Rectangle<float>(bounds.getX(), bounds.getBottom() - 15.0f, bounds.getWidth(), 9.0f),
               juce::Justification::centredTop);
}

// ---------------------------------------------------------------- YoinReverbEditor

YoinReverbEditor::YoinReverbEditor(PluginProcessor& processor)
    : BasePluginEditor(processor, CustomPanel {}), processorRef(processor)
{
    // Subset Noto Serif JP (assets/OFL-NotoSerifJP.txt): covers ASCII,
    // the symbols the Satoshi faces lack, and the kanji used here.
    minchoTypeface = juce::Typeface::createSystemTypefaceFor(
        YoinAssets::YoinMinchoSubset_ttf,
        static_cast<size_t>(YoinAssets::YoinMinchoSubset_ttfSize));

    using Knob = HardwareLookAndFeel::Knob;

    placeControl(*processorRef.predelayParam, "", { 24, 110, 124, 120 }, Knob::PointerBlack);
    placeControl(*processorRef.earlyParam, "", { 24, 238, 124, 114 }, Knob::PointerBlack);

    placeControl(*processorRef.washParam, "", { 362, 112, 132, 128 }, Knob::PointerBlack);
    placeControl(*processorRef.decayParam, "", { 362, 262, 118, 104 }, Knob::PointerBlack);
    placeControl(*processorRef.sizeParam, "", { 362, 386, 118, 64 }, Knob::PointerBlack);

    placeControl(*processorRef.pigmentParam, "", { 700, 262, 112, 112 }, Knob::PointerBlack);
    placeControl(*processorRef.modDepthParam, "", { 850, 354, 62, 62 }, Knob::PointerBlack);
    placeControl(*processorRef.modRateParam, "", { 932, 354, 62, 62 }, Knob::PointerBlack);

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
    addHSlider(1, *processorRef.dampHighParam, { 706, 96, 288, 52 }, "HIGH", "", " @ 8k", HSliderControl::Mode::Damping);
    addHSlider(2, *processorRef.dampMidParam, { 706, 150, 288, 52 }, "MID", "", " @ 1k", HSliderControl::Mode::Damping);
    addHSlider(3, *processorRef.dampLowParam, { 706, 204, 288, 52 }, "LOW", "", " @ 120 Hz", HSliderControl::Mode::Damping);
    addHSlider(4, *processorRef.mixParam, { 706, 420, 288, 42 }, "", "DRY", "WET", HSliderControl::Mode::Mix);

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
    juce::ignoreUnused(bold); // single subset weight (SemiBold) serves both
    if (minchoTypeface != nullptr)
        return juce::Font(juce::FontOptions(minchoTypeface).withHeight(height));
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
    // Vector recreations of the traditional hanafuda motifs (colours and
    // fauna following the reference sheet in test.jpg), drawn bold enough
    // to read at 60x96. The scan itself is not embedded.
    const juce::Colour ink { 0xFF211C16 };
    const juce::Colour red { 0xFFC73E2E };
    const juce::Colour vermillion { 0xFFE0562E };
    const juce::Colour pineDark { 0xFF24301F };
    const juce::Colour gold { 0xFFD9A441 };
    const juce::Colour leafGreen { 0xFF5B8C3E };
    const juce::Colour indigo { 0xFF3D5A80 };
    const juce::Colour pink { 0xFFE8A0B4 };
    const juce::Colour blossomRed { 0xFFD44A5A };

    const float x0 = bounds.getX();
    const float y0 = bounds.getY();
    const float w = bounds.getWidth();
    const float h = bounds.getHeight();
    const juce::Point<float> c = bounds.getCentre();

    auto blossom = [&](float bx, float by, float r, juce::Colour col)
    {
        g.setColour(col);
        for (int p = 0; p < 5; ++p)
        {
            const float a = 6.2831853f * static_cast<float>(p) / 5.0f - 1.5707963f;
            g.fillEllipse(bx + r * 0.62f * std::cos(a) - r * 0.42f,
                          by + r * 0.62f * std::sin(a) - r * 0.42f, r * 0.84f, r * 0.84f);
        }
        g.setColour(gold);
        g.fillEllipse(bx - r * 0.16f, by - r * 0.16f, r * 0.32f, r * 0.32f);
    };

    auto pineCluster = [&](float px, float py, float pw, float ph, juce::Colour col)
    {
        g.setColour(col);
        for (int layer = 0; layer < 3; ++layer)
        {
            const float ly = py + ph * static_cast<float>(layer) / 3.0f;
            const float lw = pw * (1.0f - 0.18f * static_cast<float>(layer));
            juce::Path tri;
            tri.startNewSubPath(px + (pw - lw) * 0.5f, ly + ph / 3.0f);
            tri.lineTo(px + (pw - lw) * 0.5f + lw * 0.5f, ly);
            tri.lineTo(px + pw - (pw - lw) * 0.5f, ly + ph / 3.0f);
            tri.closeSubPath();
            g.fillPath(tri);
        }
    };

    auto bird = [&](float bx, float by, float s, juce::Colour body, float flip)
    {
        juce::Graphics::ScopedSaveState saved(g);
        g.addTransform(juce::AffineTransform::translation(bx, by)
                           .scaled(flip * s, s));
        g.setColour(body);
        g.fillEllipse(-11.0f, -6.0f, 22.0f, 12.0f);          // body
        g.fillEllipse(6.0f, -13.0f, 10.0f, 10.0f);           // head
        g.setColour(ink);
        juce::Path beak;
        beak.startNewSubPath(15.0f, -9.0f);
        beak.lineTo(23.0f, -7.0f);
        beak.lineTo(15.0f, -5.0f);
        beak.closeSubPath();
        g.fillPath(beak);
        g.setColour(body.darker(1.4f));
        juce::Path wing;
        wing.startNewSubPath(-8.0f, -4.0f);
        wing.quadraticTo(2.0f, -12.0f, 10.0f, -3.0f);
        wing.quadraticTo(0.0f, 1.0f, -8.0f, -4.0f);
        g.fillPath(wing);
        g.setColour(body);
        g.drawLine(-10.0f, 2.0f, -20.0f, 9.0f, 2.4f);        // tail
        g.drawLine(-9.0f, 4.0f, -18.0f, 13.0f, 1.8f);
    };

    auto butterfly = [&](float bx, float by, float s, juce::Colour col)
    {
        g.setColour(col);
        g.fillEllipse(bx - 9.0f * s, by - 8.0f * s, 9.0f * s, 7.0f * s);
        g.fillEllipse(bx, by - 8.0f * s, 9.0f * s, 7.0f * s);
        g.fillEllipse(bx - 8.0f * s, by + 1.0f * s, 8.0f * s, 6.0f * s);
        g.fillEllipse(bx, by + 1.0f * s, 8.0f * s, 6.0f * s);
        g.setColour(ink);
        g.drawLine(bx, by - 8.0f * s, bx, by + 8.0f * s, 1.6f * s);
    };

    auto mapleLeaf = [&](float lx, float ly, float r, juce::Colour col)
    {
        juce::Path leaf;
        const int points = 7;
        for (int i = 0; i <= points * 2; ++i)
        {
            const float a = -1.5707963f + 6.2831853f * static_cast<float>(i) / static_cast<float>(points * 2);
            const float rr = (i % 2 == 0) ? r : r * 0.38f;
            const float px = lx + rr * std::cos(a);
            const float py = ly + rr * std::sin(a);
            if (i == 0)
                leaf.startNewSubPath(px, py);
            else
                leaf.lineTo(px, py);
        }
        leaf.closeSubPath();
        g.setColour(col);
        g.fillPath(leaf);
    };

    switch (index)
    {
        case 0: // Matsu — pine, crane, red sun
            g.setColour(red);
            g.fillEllipse(x0 + w - 20.0f, y0 - 6.0f, 26.0f, 26.0f);
            pineCluster(x0 - 4.0f, y0 + h * 0.45f, 26.0f, h * 0.55f, pineDark);
            pineCluster(x0 + w - 20.0f, y0 + h * 0.5f, 24.0f, h * 0.5f, pineDark);
            bird(x0 + w * 0.42f, y0 + h * 0.42f, 0.95f, juce::Colour(0xFFF2EDE2), 1.0f);
            g.setColour(red);
            g.fillEllipse(x0 + w * 0.42f + 6.0f, y0 + h * 0.42f - 13.0f, 4.0f, 4.0f);
            g.setColour(ink);
            g.drawLine(x0 + w * 0.4f, y0 + h * 0.48f, x0 + w * 0.38f, y0 + h * 0.66f, 1.2f);
            g.drawLine(x0 + w * 0.44f, y0 + h * 0.48f, x0 + w * 0.45f, y0 + h * 0.66f, 1.2f);
            break;

        case 1: // Ume — plum branch, warbler
            g.setColour(ink.withAlpha(0.9f));
            g.drawLine(x0 + 2.0f, y0 + h - 4.0f, x0 + w - 8.0f, y0 + 6.0f, 2.4f);
            g.drawLine(x0 + w * 0.45f, y0 + h * 0.55f, x0 + w * 0.75f, y0 + h * 0.32f, 1.6f);
            blossom(x0 + w * 0.3f, y0 + h * 0.28f, 8.0f, blossomRed);
            blossom(x0 + w * 0.62f, y0 + h * 0.45f, 7.0f, blossomRed);
            blossom(x0 + w * 0.78f, y0 + h * 0.2f, 6.0f, blossomRed);
            blossom(x0 + w * 0.2f, y0 + h * 0.62f, 6.0f, red);
            bird(x0 + w * 0.5f, y0 + h * 0.38f, 0.8f, leafGreen, -1.0f);
            break;

        case 2: // Sakura — blossom curtain (maku)
            for (int i = 0; i < 5; ++i)
                blossom(x0 + 8.0f + static_cast<float>(i) * (w - 16.0f) / 4.0f, y0 + 10.0f, 7.0f,
                        i % 2 == 0 ? blossomRed : pink);
            for (int i = 0; i < 4; ++i)
                blossom(x0 + 12.0f + static_cast<float>(i) * (w - 24.0f) / 3.0f, y0 + 24.0f, 6.0f, pink);
            g.setColour(indigo);
            g.fillRect(x0 + 3.0f, y0 + h * 0.48f, w - 6.0f, h * 0.2f);
            g.setColour(red);
            g.fillRect(x0 + 3.0f, y0 + h * 0.68f, w - 6.0f, h * 0.16f);
            g.setColour(gold);
            for (int i = 0; i < 5; ++i)
                g.fillEllipse(x0 + 7.0f + static_cast<float>(i) * (w - 14.0f) / 4.0f - 2.0f,
                              y0 + h * 0.545f, 4.0f, 4.0f);
            break;

        case 3: // Fuji — wisteria vine, swallow
        {            g.setColour(vermillion);
            juce::Path swallow;
            swallow.startNewSubPath(x0 + 8.0f, y0 + 12.0f);
            swallow.quadraticTo(x0 + w * 0.45f, y0 + 2.0f, x0 + w - 10.0f, y0 + 12.0f);
            swallow.quadraticTo(x0 + w * 0.55f, y0 + 18.0f, x0 + w * 0.62f, y0 + 24.0f);
            swallow.lineTo(x0 + w * 0.5f, y0 + 16.0f);
            swallow.quadraticTo(x0 + w * 0.3f, y0 + 20.0f, x0 + 8.0f, y0 + 12.0f);
            g.fillPath(swallow);
            g.setColour(leafGreen);
            for (int vine = 0; vine < 3; ++vine)
            {
                const float vx = x0 + 12.0f + static_cast<float>(vine) * (w - 24.0f) / 2.0f;
                g.drawLine(vx, y0 + 26.0f, vx, y0 + h - 6.0f, 1.2f);
                g.setColour(indigo.withAlpha(0.85f));
                for (int dot = 0; dot < 5; ++dot)
                    g.fillEllipse(vx - 4.0f + (dot % 2 ? 5.0f : -1.0f),
                                  y0 + 30.0f + static_cast<float>(dot) * (h - 40.0f) / 5.0f, 5.0f, 6.0f);
                g.setColour(leafGreen);
            }
            break;
        }

        case 4: // Ayame — iris over a plank bridge
        {            g.setColour(gold.withAlpha(0.9f));
            juce::Path bridge;
            bridge.startNewSubPath(x0 + 2.0f, y0 + h - 12.0f);
            bridge.lineTo(x0 + w - 2.0f, y0 + h - 22.0f);
            bridge.lineTo(x0 + w - 2.0f, y0 + h - 16.0f);
            bridge.lineTo(x0 + 2.0f, y0 + h - 6.0f);
            bridge.closeSubPath();
            g.fillPath(bridge);
            g.setColour(red);
            g.fillRect(x0 + 8.0f, y0 + h - 18.0f, 4.0f, 10.0f);
            g.fillRect(x0 + w - 12.0f, y0 + h - 26.0f, 4.0f, 10.0f);
            g.setColour(leafGreen);
            for (float bx : { x0 + 10.0f, x0 + w * 0.5f, x0 + w - 10.0f })
            {
                juce::Path blade;
                blade.startNewSubPath(bx - 3.0f, y0 + h - 10.0f);
                blade.lineTo(bx + 3.0f, y0 + h - 10.0f);
                blade.lineTo(bx + 1.0f, y0 + 14.0f);
                blade.closeSubPath();
                g.fillPath(blade);
            }
            g.setColour(indigo);
            for (float bx : { x0 + w * 0.32f, x0 + w * 0.62f })
            {
                g.fillEllipse(bx - 6.0f, y0 + 16.0f, 12.0f, 17.0f);
                g.fillEllipse(bx - 3.0f, y0 + 8.0f, 6.0f, 10.0f);
            }
            break;
        }

        case 5: // Botan — peony, butterflies
            g.setColour(pineDark);
            for (auto lp : { juce::Point<float>(x0 + 8.0f, y0 + h - 12.0f), juce::Point<float>(x0 + w - 14.0f, y0 + h - 10.0f) })
                g.fillEllipse(lp.x, lp.y, 13.0f, 8.0f);
            for (int ring = 2; ring >= 0; --ring)
            {
                const float r = 5.0f + static_cast<float>(ring) * 5.0f;
                const int count = 5 + ring * 3;
                for (int i = 0; i < count; ++i)
                {
                    const float a = 6.2831853f * static_cast<float>(i) / static_cast<float>(count);
                    g.setColour(ring == 0 ? blossomRed : red.withAlpha(0.92f));
                    g.fillEllipse(c.x + r * std::cos(a) - 5.0f, c.y - 6.0f + r * std::sin(a) - 5.0f, 10.0f, 10.0f);
                }
            }
            g.setColour(gold);
            g.fillEllipse(c.x - 3.0f, c.y - 9.0f, 6.0f, 6.0f);
            butterfly(x0 + 12.0f, y0 + 10.0f, 0.75f, vermillion);
            butterfly(x0 + w - 12.0f, y0 + 12.0f, 0.65f, gold);
            break;

        case 6: // Hagi — bush clover, boar
            g.setColour(vermillion.withAlpha(0.85f));
            for (int stem = 0; stem < 3; ++stem)
            {
                const float sx = x0 + 9.0f + static_cast<float>(stem) * (w - 18.0f) / 2.0f;
                g.drawLine(sx, y0 + h - 4.0f, sx + (static_cast<float>(stem) - 1.0f) * 5.0f, y0 + 12.0f, 1.2f);
                for (int dot = 0; dot < 6; ++dot)
                    g.fillEllipse(sx - 3.0f + (dot % 2 ? 4.0f : -4.0f),
                                  y0 + 14.0f + static_cast<float>(dot) * (h - 22.0f) / 6.0f, 5.0f, 5.0f);
            }
            // Boar silhouette, side profile.
            {
                const float by = y0 + h * 0.62f;
                g.setColour(juce::Colour(0xFFC97E3D));
                g.fillEllipse(x0 + 12.0f, by, 30.0f, 15.0f);
                juce::Path head;
                head.startNewSubPath(x0 + 38.0f, by + 4.0f);
                head.lineTo(x0 + w - 8.0f, by + 9.0f);
                head.lineTo(x0 + w - 10.0f, by + 15.0f);
                head.lineTo(x0 + 38.0f, by + 14.0f);
                head.closeSubPath();
                g.fillPath(head);
                g.setColour(ink);
                g.fillEllipse(x0 + w - 14.0f, by + 8.0f, 3.0f, 3.0f);
                g.drawLine(x0 + 16.0f, by + 14.0f, x0 + 16.0f, by + 21.0f, 2.2f);
                g.drawLine(x0 + 36.0f, by + 14.0f, x0 + 36.0f, by + 21.0f, 2.2f);
                g.drawLine(x0 + 12.0f, by + 3.0f, x0 + 28.0f, by, 1.4f);
            }
            break;

        case 7: // Susuki — full moon over pampas hills
            g.setColour(red);
            g.fillRect(x0, y0, w, h * 0.42f);
            g.setColour(juce::Colour(0xFFF6F1E4));
            g.fillEllipse(c.x - 15.0f, y0 + 4.0f, 30.0f, 30.0f);
            g.setColour(ink);
            for (int hill = 0; hill < 3; ++hill)
            {
                const float hy = y0 + h * (0.55f + 0.14f * static_cast<float>(hill));
                juce::Path wavePath;
                wavePath.startNewSubPath(x0, hy + 10.0f);
                for (float fx = 0.0f; fx <= 1.0f; fx += 0.125f)
                    wavePath.lineTo(x0 + fx * w, hy + 10.0f * std::sin(fx * 12.0f + static_cast<float>(hill)));
                wavePath.lineTo(x0 + w, y0 + h);
                wavePath.lineTo(x0, y0 + h);
                wavePath.closeSubPath();
                g.fillPath(wavePath);
            }
            g.setColour(juce::Colour(0xFFCBB28A));
            for (int i = 0; i < 7; ++i)
            {
                const float px = x0 + 6.0f + static_cast<float>(i) * (w - 12.0f) / 6.0f;
                g.drawLine(px, y0 + h * 0.62f, px + ((i % 3) - 1) * 4.0f, y0 + h * 0.4f, 1.4f);
            }
            break;

        case 8: // Kiku — chrysanthemums, sake cup
        {            g.setColour(pineDark);
            for (auto lp : { juce::Point<float>(x0 + 4.0f, y0 + h - 16.0f), juce::Point<float>(x0 + w - 16.0f, y0 + 10.0f) })
                g.fillEllipse(lp.x, lp.y, 14.0f, 9.0f);
            for (auto fc : { juce::Point<float>(x0 + w * 0.35f, y0 + h * 0.34f),
                             juce::Point<float>(x0 + w * 0.68f, y0 + h * 0.58f) })
            {
                for (int i = 0; i < 14; ++i)
                {
                    const float a = 6.2831853f * static_cast<float>(i) / 14.0f;
                    juce::Path petal;
                    petal.startNewSubPath(fc.x, fc.y);
                    petal.quadraticTo(fc.x + 13.0f * std::cos(a), fc.y + 13.0f * std::sin(a),
                                      fc.x + 17.0f * std::cos(a + 0.2f), fc.y + 17.0f * std::sin(a + 0.2f));
                    petal.quadraticTo(fc.x + 9.0f * std::cos(a + 0.35f), fc.y + 9.0f * std::sin(a + 0.35f), fc.x, fc.y);
                    petal.closeSubPath();
                    g.setColour(i % 2 == 0 ? gold : vermillion);
                    g.fillPath(petal);
                }
                g.setColour(ink);
                g.fillEllipse(fc.x - 3.0f, fc.y - 3.0f, 6.0f, 6.0f);
            }
            g.setColour(red);
            juce::Path cup;
            cup.startNewSubPath(x0 + w - 18.0f, y0 + h - 14.0f);
            cup.lineTo(x0 + w - 4.0f, y0 + h - 14.0f);
            cup.lineTo(x0 + w - 7.0f, y0 + h - 4.0f);
            cup.lineTo(x0 + w - 15.0f, y0 + h - 4.0f);
            cup.closeSubPath();
            g.fillPath(cup);
            break;
        }

        case 9: // Momiji — maple, deer
            mapleLeaf(x0 + 10.0f, y0 + 10.0f, 9.0f, red);
            mapleLeaf(x0 + w - 10.0f, y0 + 16.0f, 8.0f, vermillion);
            mapleLeaf(x0 + w - 12.0f, y0 + h - 12.0f, 10.0f, red);
            {
                const float dy = y0 + h * 0.52f;
                g.setColour(juce::Colour(0xFFD08A4B));
                g.fillEllipse(x0 + 12.0f, dy, 28.0f, 14.0f);            // body
                juce::Path neck;
                neck.startNewSubPath(x0 + 34.0f, dy + 8.0f);
                neck.lineTo(x0 + 44.0f, dy - 10.0f);
                neck.lineTo(x0 + 50.0f, dy - 8.0f);
                neck.lineTo(x0 + 42.0f, dy + 10.0f);
                neck.closeSubPath();
                g.fillPath(neck);
                g.fillEllipse(x0 + 42.0f, dy - 14.0f, 11.0f, 7.0f);      // head
                g.setColour(ink);
                g.drawLine(x0 + 44.0f, dy - 12.0f, x0 + 40.0f, dy - 20.0f, 1.4f); // antlers
                g.drawLine(x0 + 48.0f, dy - 12.0f, x0 + 50.0f, dy - 20.0f, 1.4f);
                g.drawLine(x0 + 47.0f, dy - 18.0f, x0 + 44.0f, dy - 21.0f, 1.2f);
                g.drawLine(x0 + 18.0f, dy + 13.0f, x0 + 18.0f, dy + 21.0f, 2.0f); // legs
                g.drawLine(x0 + 34.0f, dy + 13.0f, x0 + 34.0f, dy + 21.0f, 2.0f);
                g.fillEllipse(x0 + 48.0f, dy - 11.0f, 2.6f, 2.6f);
            }
            mapleLeaf(x0 + 14.0f, y0 + h - 10.0f, 7.0f, gold);
            break;

        case 10: // Yanagi — willow in rain, red tanzaku, bird
            pineCluster(x0 - 5.0f, y0 - 4.0f, 28.0f, h * 0.4f, pineDark);
            pineCluster(x0 + w - 22.0f, y0 - 4.0f, 28.0f, h * 0.38f, pineDark);
            g.setColour(indigo.withAlpha(0.7f));
            for (int strand = 0; strand < 6; ++strand)
            {
                const float sx = x0 + 8.0f + static_cast<float>(strand) * (w - 16.0f) / 5.0f;
                juce::Path drip;
                drip.startNewSubPath(sx, y0 + 14.0f);
                drip.quadraticTo(sx + 5.0f, y0 + h * 0.5f, sx, y0 + h - 8.0f);
                g.strokePath(drip, juce::PathStrokeType(1.1f));
            }
            g.setColour(red);
            g.fillRoundedRectangle(x0 + w * 0.58f, y0 + h * 0.3f, 13.0f, h * 0.42f, 2.0f);
            bird(x0 + w * 0.36f, y0 + h * 0.52f, 0.7f, vermillion, 1.0f);
            break;

        default: // Kiri — paulownia bells over a gold band
            g.setColour(pineDark);
            for (auto lp : { juce::Point<float>(x0 + 6.0f, y0 + 22.0f), juce::Point<float>(x0 + w - 18.0f, y0 + 20.0f) })
                g.fillEllipse(lp.x, lp.y, 15.0f, 10.0f);
            g.setColour(indigo);
            for (auto bp2 : { juce::Point<float>(x0 + 14.0f, y0 + 12.0f), juce::Point<float>(c.x, y0 + 8.0f),
                              juce::Point<float>(x0 + w - 14.0f, y0 + 12.0f), juce::Point<float>(x0 + w * 0.3f, y0 + 26.0f),
                              juce::Point<float>(x0 + w * 0.7f, y0 + 26.0f) })
            {
                juce::Path bell;
                bell.startNewSubPath(bp2.x - 6.0f, bp2.y);
                bell.quadraticTo(bp2.x, bp2.y + 14.0f, bp2.x + 6.0f, bp2.y);
                bell.quadraticTo(bp2.x, bp2.y + 4.0f, bp2.x - 6.0f, bp2.y);
                g.fillPath(bell);
            }
            g.setColour(gold);
            g.fillRect(x0 + 2.0f, y0 + h - 16.0f, w - 4.0f, 12.0f);
            g.setColour(ink);
            g.fillEllipse(c.x - 5.0f, y0 + h - 13.0f, 10.0f, 7.0f);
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
    g.setFont(hardware().makeBoldFont(25.0f));
    g.drawText("YOIN", 12, 1, 104, 24, juce::Justification::centredLeft);
    g.setFont(inkFont(13.5f, true));
    g.drawText("余韻", 14, 26, 70, 14, juce::Justification::centredLeft);
    g.setFont(hardware().makeRegularFont(11.5f));
    g.setColour(juce::Colour(0xFFF2E7CF).withAlpha(0.8f));
    g.drawText("— reverb —", 52, 27, 70, 12, juce::Justification::centredLeft);

    // Blossom branch beside the wordmark.
    juce::Point<float> bp(168.0f, 24.0f);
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
    g.setFont(inkFont(14.5f, true));
    g.setColour(juce::Colour(0xFFD8BC8F));
    g.drawText("Y O I N   —   R E V E R B", juce::Rectangle<float>(196.0f, 8.0f, 176.0f, 26.0f),
               juce::Justification::centred);

    g.setFont(hardware().makeRegularFont(11.5f));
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

    // Soft ink washes behind the shared rotary knobs (their pale tick
    // marks are drawn for dark panels and would vanish on washi).
    // Concentric fades with slight centre jitter read as ink bleed,
    // not flat discs.
    {
        const juce::Point<float> centres[] = { { 86.0f, 170.0f }, { 86.0f, 295.0f }, { 428.0f, 177.0f },
                                               { 421.0f, 314.0f }, { 421.0f, 418.0f }, { 756.0f, 318.0f },
                                               { 881.0f, 385.0f }, { 963.0f, 385.0f } };
        const float radii[] = { 46.0f, 43.0f, 56.0f, 40.0f, 20.0f, 42.0f, 20.0f, 20.0f };
        for (int i = 0; i < 8; ++i)
        {
            const auto c = centres[i];
            const float r = radii[i];
            const float jx = static_cast<float>((i % 3) - 1) * 2.0f;
            const float jy = static_cast<float>(((i + 1) % 3) - 1) * 2.0f;
            for (int layer = 3; layer >= 1; --layer)
            {
                const float lr = r * (0.72f + 0.16f * static_cast<float>(layer));
                g.setColour(kInk.withAlpha(0.045f + 0.02f * static_cast<float>(4 - layer)));
                g.fillEllipse(c.x + jx - lr, c.y + jy - lr, lr * 2.0f, lr * 2.0f);
            }
        }
    }

    g.setColour(kInk);
    g.setFont(inkFont(18.0f, true));
    g.drawText("I. THE REGISTRATION NOTCH", juce::Rectangle<float>(24.0f, 60.0f, 300.0f, 20.0f),
               juce::Justification::centredLeft);
    g.setFont(inkFont(12.5f, false));
    g.drawText("• PRE-DELAY & EARLY REFLECTIONS", juce::Rectangle<float>(24.0f, 82.0f, 300.0f, 15.0f),
               juce::Justification::centredLeft);

    g.setFont(inkFont(18.0f, true));
    g.drawText("II. BOKASHI IN CODE •", juce::Rectangle<float>(350.0f, 60.0f, 332.0f, 20.0f),
               juce::Justification::centred);
    g.setFont(inkFont(12.5f, false));
    g.drawText("DIFFUSER & SIXTEEN-BLOCK FDN", juce::Rectangle<float>(350.0f, 82.0f, 332.0f, 15.0f),
               juce::Justification::centred);

    g.setFont(inkFont(18.0f, true));
    g.drawText("III. ABSORBENCY OF PAPER •", juce::Rectangle<float>(690.0f, 60.0f, 320.0f, 20.0f),
               juce::Justification::centred);
    g.setFont(inkFont(12.5f, false));
    g.drawText("DAMPING & TEXTURE", juce::Rectangle<float>(690.0f, 82.0f, 320.0f, 15.0f),
               juce::Justification::centred);

    // Manual rotary labels (shared controls carry the value text).
    g.setColour(kInk);
    g.setFont(inkFont(14.5f, true));
    g.drawText("PRE-DELAY", 166, 156, 150, 18, juce::Justification::centredLeft);
    g.drawText("EARLY LEVEL", 166, 286, 150, 18, juce::Justification::centredLeft);
    g.drawText("WASH", juce::Rectangle<float>(362.0f, 96.0f, 132.0f, 16.0f), juce::Justification::centred);
    g.drawText("DECAY", juce::Rectangle<float>(362.0f, 244.0f, 118.0f, 16.0f), juce::Justification::centred);
    g.drawText("SIZE", juce::Rectangle<float>(362.0f, 370.0f, 118.0f, 14.0f), juce::Justification::centred);

    const float sizeVal = processorRef.sizeParam->get();
    const char* roomName = sizeVal < 35.0f ? "SMALL ROOM"
                           : sizeVal < 70.0f ? "MEDIUM HALL"
                           : sizeVal < 95.0f ? "LARGE HALL"
                                              : "CATHEDRAL";
    g.setFont(inkFont(13.5f, true));
    g.drawText(roomName, roomLabelBounds, juce::Justification::centredLeft);

    g.setFont(inkFont(14.5f, true));
    g.drawText("MINERAL PIGMENT", juce::Rectangle<float>(820.0f, 300.0f, 190.0f, 16.0f),
               juce::Justification::centredLeft);
    g.setFont(inkFont(12.0f, false));
    g.setColour(kInkSoft);
    g.drawText("soft-clip / even harmonics", juce::Rectangle<float>(820.0f, 320.0f, 190.0f, 14.0f),
               juce::Justification::centredLeft);
    g.setColour(kInk);
    g.setFont(inkFont(13.0f, true));
    g.drawText("MODULATION", juce::Rectangle<float>(812.0f, 338.0f, 198.0f, 14.0f), juce::Justification::centred);
    g.setFont(inkFont(13.0f, true));
    g.drawText("DAMPING", juce::Rectangle<float>(706.0f, 98.0f, 90.0f, 14.0f), juce::Justification::centredLeft);

    // Indigo ink wash behind the Wash knob.
    {
        juce::ColourGradient wash(kIndigo.withAlpha(0.30f), 428.0f, 140.0f,
                                  kIndigo.withAlpha(0.0f), 428.0f, 240.0f, false);
        g.setGradientFill(wash);
        g.fillEllipse(368.0f, 106.0f, 120.0f, 140.0f);
    }

    // Live output waveform (processor ring buffer, copied at 30 Hz in
    // refreshMeters): L in the upper half in ink, R in the lower half in
    // indigo, so the stereo image is visible at a glance.
    {
        const juce::Rectangle<float> wave(26.0f, 358.0f, 306.0f, 42.0f);
        const float cyL = wave.getY() + wave.getHeight() * 0.25f;
        const float cyR = wave.getY() + wave.getHeight() * 0.75f;
        const float amp = wave.getHeight() * 0.24f;
        g.setColour(kInkSoft.withAlpha(0.8f));
        g.drawHorizontalLine(static_cast<int>(cyL), wave.getX() + 14.0f, wave.getRight());
        g.drawHorizontalLine(static_cast<int>(cyR), wave.getX() + 14.0f, wave.getRight());
        g.setColour(kInkSoft.withAlpha(0.45f));
        g.drawHorizontalLine(static_cast<int>(wave.getCentreY()), wave.getX() + 14.0f, wave.getRight());
        g.setFont(inkFont(13.5f, true));
        g.setColour(kInk);
        g.drawText("L", juce::Rectangle<float>(wave.getX(), cyL - 7.0f, 13.0f, 14.0f), juce::Justification::centred);
        g.setColour(kIndigo);
        g.drawText("R", juce::Rectangle<float>(wave.getX(), cyR - 7.0f, 13.0f, 14.0f), juce::Justification::centred);
        for (int px = 0; px < static_cast<int>(wave.getWidth()) - 16; px += 2)
        {
            const int idx = px * kWaveformDisplaySamples / static_cast<int>(wave.getWidth());
            const float vl = juce::jlimit(-1.5f, 1.5f, waveformL[static_cast<size_t>(idx)]);
            const float vr = juce::jlimit(-1.5f, 1.5f, waveformR[static_cast<size_t>(idx)]);
            const float x = wave.getX() + 15.0f + static_cast<float>(px);
            g.setColour(kIndigo.withAlpha(0.85f));
            g.drawVerticalLine(static_cast<int>(x), cyR - std::abs(vr) * amp, cyR + std::abs(vr) * amp);
            g.setColour(kInk.withAlpha(0.9f));
            g.drawVerticalLine(static_cast<int>(x), cyL - std::abs(vl) * amp, cyL + std::abs(vl) * amp);
        }
        g.setFont(inkFont(13.5f, false));
        g.setColour(kInkSoft);
        g.drawText("cedar • shoji • stone lantern • ITD spread", juce::Rectangle<float>(26.0f, 404.0f, 306.0f, 14.0f),
                   juce::Justification::centred);
    }

    // FDN field: exactly 16 hexagons, one per delay line, in a 4x4
    // cross-feed topology grid (line index = row*4+col). Fill and size
    // follow each line's real RMS level; the centre offset follows that
    // line's real modulation deviation. Row/column links show the
    // Hadamard cross-feed neighbourhood.
    {
        const juce::Rectangle<float> hexArea(512.0f, 126.0f, 156.0f, 226.0f);
        g.setFont(inkFont(12.0f, false));
        g.setColour(kInkSoft);
        g.drawText("cross-feed › orthogonal scattering", juce::Rectangle<float>(496.0f, 102.0f, 186.0f, 15.0f),
                   juce::Justification::centred);

        const juce::Point<float> gridCentre = hexArea.getCentre().withY(hexArea.getY() + 108.0f);
        const float spacing = 37.0f;
        auto nodeBase = [&](int line)
        {
            const int row = line / 4;
            const int col = line % 4;
            return juce::Point<float>(gridCentre.x + (static_cast<float>(col) - 1.5f) * spacing,
                                      gridCentre.y + (static_cast<float>(row) - 1.5f) * spacing);
        };
        auto nodePos = [&](int line)
        {
            auto base = nodeBase(line);
            const float devPx = juce::jlimit(-7.0f, 7.0f, lineDevSmooth[static_cast<size_t>(line)] * 0.05f);
            auto dir = base - gridCentre;
            const float len = dir.getDistanceFrom({ 0.0f, 0.0f });
            if (len > 0.001f)
                dir = dir / len;
            else
                dir = { 1.0f, 0.0f };
            return base + dir * devPx;
        };

        // Cross-feed links (same Hadamard row-group or column-group).
        g.setColour(kInkSoft.withAlpha(0.28f));
        for (int a = 0; a < 16; ++a)
            for (int b = a + 1; b < 16; ++b)
                if (a / 4 == b / 4 || a % 4 == b % 4)
                    g.drawLine(nodePos(a).x, nodePos(a).y, nodePos(b).x, nodePos(b).y, 1.0f);

        for (int line = 0; line < 16; ++line)
        {
            const auto centre = nodePos(line);
            const float level = lineLevelSmooth[static_cast<size_t>(line)];
            const float norm = juce::jlimit(0.0f, 1.0f, static_cast<float>(
                                            (std::log10(static_cast<double>(level) + 1.0e-9) + 3.52) / 2.7));
            const float r = 11.5f + 4.5f * norm;
            juce::Path hex;
            for (int k = 0; k < 6; ++k)
            {
                const float a = 1.0471976f * static_cast<float>(k) + 0.5235988f;
                const float x = centre.x + r * std::cos(a);
                const float y = centre.y + r * std::sin(a);
                if (k == 0)
                    hex.startNewSubPath(x, y);
                else
                    hex.lineTo(x, y);
            }
            hex.closeSubPath();
            g.setColour(kIndigo.withAlpha(0.10f + 0.55f * norm));
            g.fillPath(hex);
            g.setColour(kInk.withAlpha(0.9f));
            g.strokePath(hex, juce::PathStrokeType(1.1f));
            g.fillEllipse(centre.x - 1.6f, centre.y - 1.6f, 3.2f, 3.2f);
        }

        g.setFont(inkFont(13.0f, true));
        g.setColour(kInk);
        g.drawText("FDN ×16", juce::Rectangle<float>(512.0f, 296.0f, 156.0f, 16.0f), juce::Justification::centred);
        g.setFont(inkFont(12.0f, false));
        g.setColour(kInkSoft);
        g.drawText("16 prime lines • level + drift", juce::Rectangle<float>(512.0f, 314.0f, 156.0f, 14.0f),
                   juce::Justification::centred);
        g.drawText("16-CHANNEL FDN • PRIME DELAYS • HADAMARD MATRIX",
                   juce::Rectangle<float>(360.0f, 452.0f, 312.0f, 14.0f), juce::Justification::centred);
    }

    // Cards panel title block.
    g.setColour(kInk);
    g.setFont(inkFont(18.0f, true));
    g.drawText("V. THE TWELVE CARDS", juce::Rectangle<float>(26.0f, 492.0f, 196.0f, 36.0f),
               juce::Justification::centredLeft);
    g.setFont(inkFont(13.5f, true));
    g.drawText("MACRO-TOPOLOGY", juce::Rectangle<float>(26.0f, 530.0f, 196.0f, 16.0f),
               juce::Justification::centredLeft);
    g.drawText("MORPHING", juce::Rectangle<float>(26.0f, 548.0f, 196.0f, 16.0f),
               juce::Justification::centredLeft);
    g.setFont(inkFont(14.5f, true));
    g.setColour(kInkSoft);
    g.drawText("花札", juce::Rectangle<float>(26.0f, 568.0f, 196.0f, 16.0f),
               juce::Justification::centredLeft);
    g.setFont(inkFont(12.0f, false));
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
    g.setFont(inkFont(12.0f, false));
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

    processorRef.copyWaveform(waveformL.data(), waveformR.data(), kWaveformDisplaySamples);
    repaint(juce::Rectangle<int>(20, 354, 318, 52));

    for (int i = 0; i < PluginProcessor::kNumLines; ++i)
    {
        const auto idx = static_cast<size_t>(i);
        const float level = processorRef.getLineLevel(i);
        float& smoothLevel = lineLevelSmooth[idx];
        smoothLevel = level > smoothLevel ? level : smoothLevel + (level - smoothLevel) * 0.22f;
        float& smoothDev = lineDevSmooth[idx];
        smoothDev += (processorRef.getLineModDev(i) - smoothDev) * 0.45f;
    }
    repaint(juce::Rectangle<int>(492, 120, 194, 258));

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
