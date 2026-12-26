#include "YoinReverbEditor.h"
#include "PluginProcessor.h"
#include "YoinReverbAssets.h"

#include <cstdint>
#include <functional>

struct YoinReverbEditor::Attachments
{
    std::vector<std::unique_ptr<juce::SliderParameterAttachment>> sliders;
    std::unique_ptr<juce::ButtonParameterAttachment> power;
};

namespace
{
const juce::Colour kInk(0xFF1E2230);
const juce::Colour kInkSoft(0xFF4A5068);
const juce::Colour kPaper(0xFFF2EADB);
const juce::Colour kPaperDeep(0xFFE7DDC4);
const juce::Colour kBorder(0xFF2A2C36);
const juce::Colour kIndigo(0xFF3E5A9A);
const juce::Colour kCream(0xFFF3EAD8);

constexpr float kStartAngle = juce::MathConstants<float>::pi * 0.75f;
constexpr float kEndAngle = juce::MathConstants<float>::pi * 2.25f;

const char* kMonths[12] { "JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC" };

// Deterministic decoration (waveform bars): fixed pattern, never a live reading.
float pseudoRandom(std::uint32_t& seed)
{
    seed = seed * 1664525u + 1013904223u;
    return static_cast<float>(seed >> 8) / 16777216.0f;
}
} // namespace

// ---------------------------------------------------------------------------
// Dial (rotary) or bar (horizontal) bound to a float parameter.
// Right-click (popup trigger) opens the host context menu for the parameter.
// ---------------------------------------------------------------------------
class YoinReverbEditor::Control final : public juce::Slider
{
public:
    Control(bool dial) : isDial(dial)
    {
        if (isDial)
        {
            setSliderStyle(juce::Slider::RotaryVerticalDrag);
            setRotaryParameters(kStartAngle, kEndAngle, true);
        }
        else
        {
            setSliderStyle(juce::Slider::LinearHorizontal);
        }
        setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    }

    std::function<void()> onPopup;

    void mouseDown(const juce::MouseEvent& event) override
    {
        if (event.mods.isPopupMenu())
        {
            if (onPopup)
                onPopup();
            return;
        }
        Slider::mouseDown(event);
    }

    void paint(juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat();
        if (isDial)
        {
            const float diameter = juce::jmin(bounds.getWidth(), bounds.getHeight());
            const auto ring = bounds.withSizeKeepingCentre(diameter, diameter);
            const auto centre = ring.getCentre();
            const float radius = diameter * 0.5f;
            const float proportion = static_cast<float>(valueToProportionOfLength(getValue()));
            const float angle = kStartAngle + proportion * (kEndAngle - kStartAngle);

            juce::Path track;
            track.addCentredArc(centre.x, centre.y, radius - 4.0f, radius - 4.0f, 0.0f, kStartAngle, kEndAngle, true);
            g.setColour(kInk.withAlpha(0.25f));
            g.strokePath(track, juce::PathStrokeType(3.0f));

            juce::Path valueArc;
            valueArc.addCentredArc(centre.x, centre.y, radius - 4.0f, radius - 4.0f, 0.0f, kStartAngle, angle, true);
            g.setColour(kIndigo);
            g.strokePath(valueArc, juce::PathStrokeType(3.0f));

            const float body = radius * 0.62f;
            g.setColour(juce::Colour(0xFF1C1C22));
            g.fillEllipse(centre.x - body, centre.y - body, body * 2.0f, body * 2.0f);
            g.setColour(juce::Colour(0xFF4A4A56));
            g.drawEllipse(centre.x - body, centre.y - body, body * 2.0f, body * 2.0f, 1.5f);

            // Angles are measured clockwise from 12 o'clock, as in addCentredArc.
            const juce::Line<float> pointer(centre.x + body * 0.2f * std::sin(angle), centre.y - body * 0.2f * std::cos(angle),
                                            centre.x + body * 0.85f * std::sin(angle), centre.y - body * 0.85f * std::cos(angle));
            g.setColour(juce::Colours::white.withAlpha(0.9f));
            g.drawLine(pointer, 3.0f);
        }
        else
        {
            const auto track = bounds.withSizeKeepingCentre(bounds.getWidth(), 6.0f);
            g.setColour(kInk.withAlpha(0.3f));
            g.fillRoundedRectangle(track, 3.0f);

            const float x = getPositionOfValue(getValue());
            g.setColour(kIndigo);
            g.fillRoundedRectangle(track.withRight(x), 3.0f);

            const juce::Rectangle<float> thumb(18.0f, 26.0f);
            const auto thumbArea = thumb.withCentre({ x, bounds.getCentreY() });
            g.setColour(kCream);
            g.fillRoundedRectangle(thumbArea, 4.0f);
            g.setColour(kInk);
            g.drawRoundedRectangle(thumbArea, 4.0f, 1.2f);
        }
    }

private:
    bool isDial;
};

// ---------------------------------------------------------------------------
// Momentary-looking toggle (used for the ON switch). Right-click opens the host menu.
// ---------------------------------------------------------------------------
class YoinReverbEditor::Toggle final : public juce::Button
{
public:
    Toggle(const juce::String& caption, juce::Font labelFont) : juce::Button(caption), font(labelFont)
    {
        setClickingTogglesState(true);
    }

    std::function<void()> onPopup;

    void mouseDown(const juce::MouseEvent& event) override
    {
        if (event.mods.isPopupMenu())
        {
            if (onPopup)
                onPopup();
            return;
        }
        Button::mouseDown(event);
    }

    void paintButton(juce::Graphics& g, bool, bool) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced(1.0f);
        const bool on = getToggleState();
        g.setColour(on ? kIndigo : kPaper);
        g.fillRoundedRectangle(bounds, 6.0f);
        g.setColour(kBorder);
        g.drawRoundedRectangle(bounds, 6.0f, 1.2f);

        g.setColour(on ? kCream : kInk);
        g.setFont(font);
        g.drawText(getButtonText(), bounds, juce::Justification::centred, false);
    }

private:
    juce::Font font;
};

// ---------------------------------------------------------------------------
// One of the twelve Hanafuda-style cards. Tap = Card A, Shift-tap = Card B.
// The art is a simple seasonal motif, not the mockup's illustration.
// ---------------------------------------------------------------------------
class YoinReverbEditor::CardTile final : public juce::Component
{
public:
    explicit CardTile(int cardIndex) : index(cardIndex) {}

    std::function<void(int, bool)> onTap;
    std::function<void()> onPopup;
    bool isCardA = false;
    bool isCardB = false;

    void mouseDown(const juce::MouseEvent& event) override
    {
        if (event.mods.isPopupMenu())
        {
            if (onPopup)
                onPopup();
            return;
        }
        if (onTap)
            onTap(index, event.mods.isShiftDown());
    }

    void paint(juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced(3.0f);
        if (isCardA || isCardB)
        {
            g.setColour(kIndigo.withAlpha(0.35f));
            g.fillRoundedRectangle(bounds.expanded(3.0f), 6.0f);
            g.setColour(kIndigo);
            g.drawRoundedRectangle(bounds.expanded(2.0f), 6.0f, isCardA ? 2.5f : 1.5f);
        }

        g.setColour(kPaper);
        g.fillRoundedRectangle(bounds, 4.0f);
        g.setColour(kInk);
        g.drawRoundedRectangle(bounds, 4.0f, 1.2f);

        // Seasonal motif: a branch with blossoms, seeded per card.
        const auto art = bounds.reduced(7.0f, 8.0f).withTrimmedBottom(24.0f);
        g.setColour(juce::Colour(0xFF9C8F70));
        g.fillRect(art.withTrimmedTop(art.getHeight() * 0.65f));

        juce::Path branch;
        branch.startNewSubPath(art.getX() + 4.0f, art.getBottom() - 6.0f);
        branch.quadraticTo(art.getCentreX(), art.getY() + 4.0f, art.getRight() - 4.0f, art.getY() + 10.0f);
        g.setColour(kInk);
        g.strokePath(branch, juce::PathStrokeType(1.6f));

        std::uint32_t seed = 1234u + static_cast<std::uint32_t>(index) * 97u;
        g.setColour(juce::Colour(0xFFB8546C).withAlpha(0.9f));
        for (int blossom = 0; blossom < 6; ++blossom)
        {
            const float x = art.getX() + pseudoRandom(seed) * art.getWidth();
            const float y = art.getY() + pseudoRandom(seed) * art.getHeight() * 0.6f;
            g.fillEllipse(x, y, 5.0f, 5.0f);
        }
    }

private:
    int index;
};

// ---------------------------------------------------------------------------
// Editor
// ---------------------------------------------------------------------------
YoinReverbEditor::YoinReverbEditor(PluginProcessor& processor)
    : BasePluginEditor(processor, CustomPanel {}), processorRef(processor)
{
    attachments = std::make_unique<Attachments>();
    background = juce::ImageCache::getFromMemory(YoinReverbAssets::yoin_background_jpg,
                                                 YoinReverbAssets::yoin_background_jpgSize);

    constrainer.setFixedAspectRatio(kReferenceWidth / kReferenceHeight);
    setConstrainer(&constrainer);
    setResizeLimits(784, 523, 3136, 2090);
    setResizable(true, true);
    setSize(static_cast<int>(kReferenceWidth), static_cast<int>(kReferenceHeight));

    // Registration: pre-delay and early level dials; EDGE bar along the bottom.
    addControl(*processorRef.predelayParam, true, { 96.0f, 253.0f, 104.0f, 104.0f });
    addControl(*processorRef.earlyParam, true, { 96.0f, 368.0f, 104.0f, 104.0f });
    addControl(*processorRef.edgeParam, false, { 137.0f, 700.0f, 288.0f, 22.0f });

    // Bokashi: wash, decay, size.
    addControl(*processorRef.washParam, true, { 606.0f, 268.0f, 104.0f, 104.0f });
    addControl(*processorRef.decayParam, true, { 614.0f, 424.0f, 88.0f, 88.0f });
    addControl(*processorRef.sizeParam, true, { 614.0f, 560.0f, 88.0f, 88.0f });

    // Paper: three damping bands, mineral, modulation depth/rate, mix.
    addControl(*processorRef.dampHighParam, false, { 1155.0f, 266.0f, 315.0f, 20.0f });
    addControl(*processorRef.dampMidParam, false, { 1155.0f, 322.0f, 315.0f, 20.0f });
    addControl(*processorRef.dampLowParam, false, { 1155.0f, 377.0f, 315.0f, 20.0f });
    addControl(*processorRef.mineralParam, true, { 1055.0f, 415.0f, 80.0f, 80.0f });
    addControl(*processorRef.modDepthParam, true, { 1179.0f, 517.0f, 40.0f, 40.0f });
    addControl(*processorRef.modRateParam, true, { 1339.0f, 517.0f, 40.0f, 40.0f });
    addControl(*processorRef.mixParam, false, { 1063.0f, 646.0f, 440.0f, 24.0f });

    // Cards: morph amount (not in the mockup; exposed so Card B is audible).
    addControl(*processorRef.morphParam, false, { 62.0f, 932.0f, 268.0f, 22.0f });

    for (int card = 0; card < 12; ++card)
        addCardTile(card);

    // Power: ON button bound to the Power bool.
    auto power = std::make_unique<Toggle>("ON", hardware().makeBoldFont(16.0f));
    auto* powerPtr = power.get();
    powerPtr->onPopup = [this, powerPtr] { showContextMenuForParameter(*processorRef.powerParam, *powerPtr); };
    attachments->power = std::make_unique<juce::ButtonParameterAttachment>(*processorRef.powerParam, *powerPtr);
    attachments->power->sendInitialUpdate();
    addAndMakeVisible(*powerPtr);
    placements.emplace_back(powerPtr, juce::Rectangle<float>(1461.0f, 22.0f, 80.0f, 42.0f));
    ownedControls.push_back(std::move(power));

    resized();
    refreshMeters();
}

YoinReverbEditor::~YoinReverbEditor()
{
    setConstrainer(nullptr);
    attachments.reset();
}

YoinReverbEditor::Control* YoinReverbEditor::addControl(juce::AudioParameterFloat& parameter, bool isDial,
                                                        juce::Rectangle<float> area)
{
    auto control = std::make_unique<Control>(isDial);
    auto* raw = control.get();
    raw->onPopup = [this, raw, &parameter] { showContextMenuForParameter(parameter, *raw); };

    // SliderParameterAttachment copies the parameter's range, so no setRange call is needed.
    attachments->sliders.push_back(std::make_unique<juce::SliderParameterAttachment>(parameter, *raw));
    attachments->sliders.back()->sendInitialUpdate();

    addAndMakeVisible(*raw);
    placements.emplace_back(raw, area);
    ownedControls.push_back(std::move(control));
    return raw;
}

void YoinReverbEditor::addCardTile(int index)
{
    auto tile = std::make_unique<CardTile>(index);
    auto* raw = tile.get();
    raw->onTap = [this](int cardIndex, bool asCardB) { selectCard(cardIndex, asCardB); };
    raw->onPopup = [this, raw] { showContextMenuForParameter(*processorRef.cardAParam, *raw); };
    addAndMakeVisible(*raw);
    placements.emplace_back(raw, juce::Rectangle<float>(400.0f + static_cast<float>(index) * 93.0f, 800.0f, 72.0f, 104.0f));
    cardTiles[static_cast<size_t>(index)] = raw;
    ownedControls.push_back(std::move(tile));
}

void YoinReverbEditor::selectCard(int index, bool asCardB)
{
    auto* parameter = asCardB ? processorRef.cardBParam : processorRef.cardAParam;
    parameter->beginChangeGesture();
    parameter->setValueNotifyingHost(parameter->convertTo0to1(static_cast<float>(index)));
    parameter->endChangeGesture();
}

juce::Rectangle<int> YoinReverbEditor::scaled(juce::Rectangle<float> referenceArea) const
{
    return { juce::roundToInt(referenceArea.getX() * scale), juce::roundToInt(referenceArea.getY() * scale),
             juce::roundToInt(referenceArea.getWidth() * scale), juce::roundToInt(referenceArea.getHeight() * scale) };
}

void YoinReverbEditor::resized()
{
    // The base preset bar is intentionally not laid out: the header is drawn by this editor.
    scale = static_cast<float>(getWidth()) / kReferenceWidth;
    for (auto& [component, area] : placements)
        component->setBounds(scaled(area));
}

void YoinReverbEditor::drawText(juce::Graphics& g, const juce::String& text, juce::Rectangle<float> area,
                                juce::Font font, juce::Colour colour, juce::Justification justification) const
{
    g.setColour(colour);
    g.setFont(font);
    g.drawText(text, area, justification, false);
}

void YoinReverbEditor::drawPaperPanel(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour paper) const
{
    g.setColour(paper);
    g.fillRoundedRectangle(area, 3.0f);
    g.setColour(kBorder.withAlpha(0.6f));
    g.drawRoundedRectangle(area, 3.0f, 1.0f);
}

void YoinReverbEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xFF1A2236));
    g.addTransform(juce::AffineTransform::scale(scale));
    g.drawImage(background, juce::Rectangle<float>(0.0f, 0.0f, kReferenceWidth, kReferenceHeight));

    drawHeader(g);
    drawRegistration(g);
    drawBokashi(g);
    drawPaper(g);
    drawCards(g);
}

void YoinReverbEditor::drawHeader(juce::Graphics& g)
{
    // Logo tile: "YOIN" over a rule and "REVERB".
    drawPaperPanel(g, { 22.0f, 0.0f, 210.0f, 130.0f }, kPaper);
    drawText(g, "YOIN", { 22.0f, 14.0f, 210.0f, 62.0f }, hardware().makeBoldFont(60.0f), kInk,
             juce::Justification::centred);
    g.setColour(kInk.withAlpha(0.6f));
    g.drawLine(60.0f, 90.0f, 194.0f, 90.0f, 1.5f);
    drawText(g, "REVERB", { 22.0f, 96.0f, 210.0f, 22.0f }, hardware().makeMediumFont(16.0f), kInkSoft,
             juce::Justification::centred);

    drawText(g, "YOIN  —  REVERB", { 520.0f, 22.0f, 530.0f, 46.0f }, hardware().makeBoldFont(34.0f),
             kCream.withAlpha(0.85f), juce::Justification::centred);

    // Preset box: shows the Card A name (the mockup's "Willow in Rain" is card Nov).
    const juce::Rectangle<float> preset { 1068.0f, 22.0f, 265.0f, 42.0f };
    g.setColour(kPaper);
    g.fillRoundedRectangle(preset, 5.0f);
    g.setColour(kBorder);
    g.drawRoundedRectangle(preset, 5.0f, 1.2f);
    const auto cardName = processorRef.cardAParam->getCurrentChoiceName();
    drawText(g, "Preset: " + cardName, preset.reduced(14.0f, 0.0f), hardware().makeMediumFont(17.0f), kInk,
             juce::Justification::centredLeft);
    juce::Path caret;
    caret.addTriangle(1310.0f, 37.0f, 1322.0f, 37.0f, 1316.0f, 45.0f);
    g.setColour(kInk);
    g.fillPath(caret);

    // A/B and folder buttons: drawn only. The spec defines no compare or preset-file behaviour.
    const juce::Rectangle<float> ab { 1343.0f, 22.0f, 48.0f, 42.0f };
    g.setColour(kPaper.withAlpha(0.85f));
    g.fillRoundedRectangle(ab, 6.0f);
    drawText(g, "A/B", ab, hardware().makeBoldFont(15.0f), kInk, juce::Justification::centred);

    const juce::Rectangle<float> folder { 1400.0f, 22.0f, 50.0f, 42.0f };
    g.setColour(kPaper.withAlpha(0.85f));
    g.fillRoundedRectangle(folder, 6.0f);
    g.setColour(kInk);
    g.fillRect(juce::Rectangle<float>(1414.0f, 36.0f, 22.0f, 16.0f));
    g.fillRect(juce::Rectangle<float>(1414.0f, 32.0f, 9.0f, 5.0f));

    drawText(g, "VST3  |  48kHz  |  v1.0", { 1240.0f, 104.0f, 295.0f, 20.0f }, hardware().makeRegularFont(14.0f),
             kCream.withAlpha(0.8f), juce::Justification::centredRight);
}

void YoinReverbEditor::drawRegistration(juce::Graphics& g)
{
    drawPaperPanel(g, { 22.0f, 133.0f, 506.0f, 619.0f }, kPaper);

    const auto titleFont = hardware().makeBoldFont(30.0f);
    const auto subFont = hardware().makeMediumFont(18.0f);
    const auto labelFont = hardware().makeBoldFont(20.0f);
    const auto valueFont = hardware().makeRegularFont(20.0f);

    drawText(g, "I.  The Registration Notch", { 52.0f, 150.0f, 470.0f, 40.0f }, titleFont, kInk,
             juce::Justification::centredLeft);
    drawText(g, "•  PRE-DELAY & EARLY REFLECTIONS", { 130.0f, 192.0f, 380.0f, 26.0f }, subFont, kInkSoft,
             juce::Justification::centredLeft);

    drawText(g, "PRE-DELAY", { 225.0f, 278.0f, 200.0f, 26.0f }, labelFont, kInk, juce::Justification::centredLeft);
    drawText(g, processorRef.predelayParam->getCurrentValueAsText(), { 225.0f, 310.0f, 200.0f, 24.0f }, valueFont,
             kInk, juce::Justification::centredLeft);
    drawText(g, "EARLY LEVEL", { 225.0f, 398.0f, 200.0f, 26.0f }, labelFont, kInk, juce::Justification::centredLeft);
    drawText(g, processorRef.earlyParam->getCurrentValueAsText(), { 225.0f, 430.0f, 200.0f, 24.0f }, valueFont, kInk,
             juce::Justification::centredLeft);

    g.setColour(kInk.withAlpha(0.6f));
    g.drawLine(70.0f, 475.0f, 485.0f, 475.0f, 1.0f);

    drawText(g, "24-TAP EARLY REFLECTIONS", { 22.0f, 494.0f, 506.0f, 26.0f }, labelFont, kInk,
             juce::Justification::centred);

    // Decorative tap waveform (fixed pattern, not a live reading).
    g.setColour(kInk.withAlpha(0.75f));
    std::uint32_t seed = 4242u;
    for (float x = 78.0f; x <= 475.0f; x += 3.0f)
    {
        const float amplitude = 4.0f + 28.0f * pseudoRandom(seed);
        g.drawVerticalLine(juce::roundToInt(x), 572.0f - amplitude, 572.0f + amplitude);
    }

    drawText(g, "L", { 72.0f, 612.0f, 20.0f, 22.0f }, subFont, kInk, juce::Justification::centred);
    drawText(g, "R", { 464.0f, 612.0f, 20.0f, 22.0f }, subFont, kInk, juce::Justification::centred);
    g.setColour(kInk.withAlpha(0.6f));
    for (int dot = 0; dot < 9; ++dot)
        g.fillEllipse(100.0f + static_cast<float>(dot) * 42.0f, 621.0f, 4.0f, 4.0f);
    drawText(g, "cedar  •  shoji  •  stone lanter  •  ITD spread", { 40.0f, 644.0f, 468.0f, 22.0f },
             hardware().makeMediumFont(16.0f), kInkSoft, juce::Justification::centred);

    g.setColour(kInk.withAlpha(0.6f));
    g.drawLine(70.0f, 682.0f, 485.0f, 682.0f, 1.0f);

    g.setColour(kInk);
    g.drawRoundedRectangle({ 70.0f, 700.0f, 52.0f, 22.0f }, 11.0f, 1.2f);
    drawText(g, "EDGE:", { 70.0f, 700.0f, 52.0f, 22.0f }, hardware().makeBoldFont(13.0f), kInk,
             juce::Justification::centred);
    drawText(g, processorRef.edgeParam->getCurrentValueAsText() + "  soft", { 432.0f, 700.0f, 90.0f, 22.0f },
             hardware().makeBoldFont(14.0f), kInk, juce::Justification::centredLeft);
}

void YoinReverbEditor::drawBokashi(juce::Graphics& g)
{
    drawPaperPanel(g, { 540.0f, 133.0f, 473.0f, 619.0f }, kPaper);

    const auto titleFont = hardware().makeBoldFont(30.0f);
    const auto labelFont = hardware().makeBoldFont(20.0f);
    const auto valueFont = hardware().makeRegularFont(19.0f);
    const auto subFont = hardware().makeMediumFont(18.0f);

    drawText(g, "II.  Bokashi in Code  •", { 570.0f, 150.0f, 440.0f, 40.0f }, titleFont, kInk,
             juce::Justification::centredLeft);
    drawText(g, "DIFFUSER & SIXTEEN-BLOCK FDN", { 540.0f, 192.0f, 473.0f, 26.0f }, subFont, kInkSoft,
             juce::Justification::centred);

    drawText(g, "WASH", { 608.0f, 240.0f, 100.0f, 22.0f }, labelFont, kInk, juce::Justification::centred);
    drawText(g, processorRef.washParam->getCurrentValueAsText(), { 608.0f, 374.0f, 100.0f, 20.0f }, valueFont, kInk,
             juce::Justification::centred);

    drawText(g, "DECAY", { 608.0f, 412.0f, 100.0f, 22.0f }, labelFont, kInk, juce::Justification::centred);
    drawText(g, processorRef.decayParam->getCurrentValueAsText(), { 608.0f, 512.0f, 100.0f, 20.0f }, valueFont, kInk,
             juce::Justification::centred);

    drawText(g, "SIZE", { 608.0f, 548.0f, 100.0f, 22.0f }, labelFont, kInk, juce::Justification::centred);
    drawText(g, processorRef.sizeParam->getCurrentValueAsText(), { 608.0f, 645.0f, 100.0f, 20.0f }, valueFont, kInk,
             juce::Justification::centred);

    const float size = processorRef.sizeParam->get();
    const juce::String roomName = size < 33.0f ? "SMALL CHAMBER" : size < 66.0f ? "MEDIUM HALL" : "GRAND HALL";
    drawText(g, roomName, { 580.0f, 668.0f, 156.0f, 20.0f }, hardware().makeMediumFont(14.0f), kInkSoft,
             juce::Justification::centred);

    // Sixteen-block cross-feed diagram: hex cells on a staggered 4 x 4 grid.
    drawText(g, "cross-feed  →  orthogonal scattering", { 750.0f, 414.0f, 250.0f, 22.0f },
             hardware().makeMediumFont(15.0f), kInkSoft, juce::Justification::centred);

    std::array<juce::Point<float>, 16> centres {};
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
            centres[static_cast<size_t>(row * 4 + col)] = { 800.0f + static_cast<float>(col) * 44.0f
                                                                + (row % 2 == 1 ? 22.0f : 0.0f),
                                                            472.0f + static_cast<float>(row) * 40.0f };

    g.setColour(kInk.withAlpha(0.35f));
    for (size_t a = 0; a < centres.size(); ++a)
        for (size_t b = a + 1; b < centres.size(); ++b)
            if (centres[a].getDistanceFrom(centres[b]) < 50.0f)
                g.drawLine(juce::Line<float>(centres[a], centres[b]), 0.8f);

    for (const auto& centre : centres)
    {
        juce::Path hex;
        for (int corner = 0; corner < 6; ++corner)
        {
            const float angle = juce::MathConstants<float>::pi / 3.0f * static_cast<float>(corner);
            const juce::Point<float> point(centre.x + 15.0f * std::cos(angle), centre.y + 15.0f * std::sin(angle));
            if (corner == 0)
                hex.startNewSubPath(point);
            else
                hex.lineTo(point);
        }
        hex.closeSubPath();
        g.setColour(kInk.withAlpha(0.8f));
        g.strokePath(hex, juce::PathStrokeType(1.2f));
    }

    drawText(g, "FDN ×16", { 760.0f, 640.0f, 230.0f, 22.0f }, hardware().makeBoldFont(17.0f), kInk,
             juce::Justification::centred);
    drawText(g, "16-CHANNEL FDN  •  PRIME DELAYS  •  HADAMARD MATRIX", { 540.0f, 704.0f, 473.0f, 22.0f },
             hardware().makeMediumFont(15.0f), kInkSoft, juce::Justification::centred);
}

void YoinReverbEditor::drawPaper(juce::Graphics& g)
{
    drawPaperPanel(g, { 1025.0f, 133.0f, 518.0f, 619.0f }, kPaper);

    const auto titleFont = hardware().makeBoldFont(30.0f);
    const auto labelFont = hardware().makeBoldFont(18.0f);
    const auto smallFont = hardware().makeBoldFont(14.0f);
    const auto valueFont = hardware().makeRegularFont(16.0f);
    const auto subFont = hardware().makeMediumFont(18.0f);

    drawText(g, "III.  Absorbency of Paper  •", { 1040.0f, 150.0f, 470.0f, 40.0f }, titleFont, kInk,
             juce::Justification::centredLeft);
    drawText(g, "DAMPING & TEXTURE", { 1025.0f, 192.0f, 518.0f, 26.0f }, subFont, kInkSoft,
             juce::Justification::centred);

    // Three damping bands (cut-only, see DESIGN.md).
    drawText(g, "HIGH", { 1155.0f, 246.0f, 315.0f, 20.0f }, smallFont, kInk, juce::Justification::centred);
    drawText(g, "DAMPING", { 1052.0f, 262.0f, 100.0f, 24.0f }, labelFont, kInk, juce::Justification::centredLeft);
    drawText(g, "MID", { 1072.0f, 318.0f, 80.0f, 24.0f }, labelFont, kInk, juce::Justification::centredLeft);
    drawText(g, "LOW", { 1072.0f, 374.0f, 80.0f, 24.0f }, labelFont, kInk, juce::Justification::centredLeft);

    drawText(g, processorRef.dampHighParam->getCurrentValueAsText() + "  @ 8k", { 1155.0f, 289.0f, 315.0f, 18.0f },
             valueFont, kInk, juce::Justification::centred);
    drawText(g, processorRef.dampMidParam->getCurrentValueAsText() + "  @ 1k", { 1155.0f, 345.0f, 315.0f, 18.0f },
             valueFont, kInk, juce::Justification::centred);
    drawText(g, processorRef.dampLowParam->getCurrentValueAsText() + "  @ 120 Hz", { 1155.0f, 400.0f, 315.0f, 18.0f },
             valueFont, kInk, juce::Justification::centred);

    // Droplets mark the high and mid bands.
    g.setColour(kIndigo.withAlpha(0.8f));
    for (const float y : { 276.0f, 331.0f })
    {
        juce::Path drop;
        drop.startNewSubPath(1484.0f, y - 10.0f);
        drop.quadraticTo(1476.0f, y + 2.0f, 1484.0f, y + 6.0f);
        drop.quadraticTo(1492.0f, y + 2.0f, 1484.0f, y - 10.0f);
        g.fillPath(drop);
    }

    g.setColour(kInk.withAlpha(0.6f));
    g.drawLine(1052.0f, 432.0f, 1500.0f, 432.0f, 1.0f);

    drawText(g, "MINERAL PIGMENT", { 1155.0f, 425.0f, 300.0f, 24.0f }, labelFont, kInk,
             juce::Justification::centredLeft);
    drawText(g, processorRef.mineralParam->getCurrentValueAsText(), { 1155.0f, 450.0f, 200.0f, 22.0f },
             hardware().makeRegularFont(20.0f), kInk, juce::Justification::centredLeft);
    drawText(g, "soft-clip / odd harmonics", { 1155.0f, 474.0f, 260.0f, 18.0f }, hardware().makeMediumFont(15.0f),
             kInkSoft, juce::Justification::centredLeft);

    drawText(g, "MODULATION", { 1152.0f, 503.0f, 250.0f, 22.0f }, labelFont, kInk, juce::Justification::centred);
    drawText(g, "DEPTH", { 1149.0f, 558.0f, 100.0f, 16.0f }, smallFont, kInk, juce::Justification::centred);
    drawText(g, processorRef.modDepthParam->getCurrentValueAsText(), { 1149.0f, 574.0f, 100.0f, 18.0f }, valueFont,
             kInk, juce::Justification::centred);
    drawText(g, "RATE", { 1309.0f, 558.0f, 100.0f, 16.0f }, smallFont, kInk, juce::Justification::centred);
    drawText(g, processorRef.modRateParam->getCurrentValueAsText(), { 1309.0f, 574.0f, 100.0f, 18.0f }, valueFont,
             kInk, juce::Justification::centred);
    drawText(g, "asynchronous  •  willow drift  •  cubic interpolation", { 1055.0f, 596.0f, 446.0f, 18.0f },
             hardware().makeMediumFont(14.0f), kInkSoft, juce::Justification::centred);

    g.setColour(kInk.withAlpha(0.6f));
    g.drawLine(1052.0f, 614.0f, 1500.0f, 614.0f, 1.0f);

    drawText(g, "MIX", { 1063.0f, 620.0f, 440.0f, 22.0f }, labelFont, kInk, juce::Justification::centred);
    drawText(g, "DRY", { 1063.0f, 672.0f, 80.0f, 20.0f }, smallFont, kInk, juce::Justification::centredLeft);
    drawText(g, processorRef.mixParam->getCurrentValueAsText(), { 1233.0f, 672.0f, 100.0f, 20.0f }, valueFont, kInk,
             juce::Justification::centred);
    drawText(g, "WET", { 1423.0f, 672.0f, 80.0f, 20.0f }, smallFont, kInk, juce::Justification::centredRight);

    // Stereo peak strip (full bar = 0 dBFS).
    g.setColour(kInk.withAlpha(0.18f));
    g.fillRoundedRectangle(1078.0f, 700.0f, 412.0f, 10.0f, 3.0f);
    g.fillRoundedRectangle(1078.0f, 716.0f, 412.0f, 10.0f, 3.0f);
    g.setColour(kIndigo);
    g.fillRoundedRectangle(1078.0f, 700.0f, 412.0f * juce::jlimit(0.0f, 1.0f, displayLevelL), 10.0f, 3.0f);
    g.fillRoundedRectangle(1078.0f, 716.0f, 412.0f * juce::jlimit(0.0f, 1.0f, displayLevelR), 10.0f, 3.0f);
    drawText(g, "L", { 1056.0f, 695.0f, 18.0f, 20.0f }, smallFont, kInk, juce::Justification::centred);
    drawText(g, "R", { 1056.0f, 711.0f, 18.0f, 20.0f }, smallFont, kInk, juce::Justification::centred);
}

void YoinReverbEditor::drawCards(juce::Graphics& g)
{
    drawPaperPanel(g, { 22.0f, 770.0f, 1523.0f, 220.0f }, kPaperDeep);

    drawText(g, "V.  The Twelve Cards", { 52.0f, 800.0f, 340.0f, 40.0f }, hardware().makeBoldFont(30.0f), kInk,
             juce::Justification::centredLeft);
    drawText(g, "MACRO-TOPOLOGY", { 100.0f, 842.0f, 280.0f, 28.0f }, hardware().makeBoldFont(22.0f), kInk,
             juce::Justification::centredLeft);
    drawText(g, "MORPHING", { 100.0f, 870.0f, 280.0f, 28.0f }, hardware().makeBoldFont(22.0f), kInk,
             juce::Justification::centredLeft);

    drawText(g, "MORPH  (A  to  B)", { 62.0f, 904.0f, 268.0f, 18.0f }, hardware().makeBoldFont(13.0f), kInkSoft,
             juce::Justification::centred);
    drawText(g, processorRef.morphParam->getCurrentValueAsText(), { 62.0f, 956.0f, 268.0f, 18.0f },
             hardware().makeRegularFont(14.0f), kInkSoft, juce::Justification::centred);

    const auto names = PluginProcessor::cardNames();
    for (int card = 0; card < 12; ++card)
    {
        const float x = 400.0f + static_cast<float>(card) * 93.0f;
        const juce::String fullName = names[card];
        const juce::String shortName = fullName.fromFirstOccurrenceOf(" ", false, false).toUpperCase();

        drawText(g, juce::String("— ") + kMonths[card] + " —", { x - 6.0f, 912.0f, 84.0f, 16.0f },
                 hardware().makeBoldFont(12.0f), kInk, juce::Justification::centred);
        drawText(g, shortName, { x - 6.0f, 928.0f, 84.0f, 16.0f }, hardware().makeBoldFont(9.5f), kInk,
                 juce::Justification::centred);
    }

    drawText(g, "deep diffusion  •  dark tail  •  rain drift", { 360.0f, 970.0f, 425.0f, 20.0f },
             hardware().makeMediumFont(16.0f), kInkSoft, juce::Justification::centred);

    drawText(g, "INPUT → DIFFUSER → FDN16 → DAMPING → MOD → OUTPUT", { 30.0f, 1008.0f, 700.0f, 20.0f },
             hardware().makeRegularFont(13.0f), kCream.withAlpha(0.85f), juce::Justification::centredLeft);
    drawText(g, "—  when the bell stops, the paper drinks the sound  —", { 480.0f, 1006.0f, 610.0f, 24.0f },
             hardware().makeMediumFont(17.0f), kCream, juce::Justification::centred);
    drawText(g, "TAP THE CARD TO MORPH  •  HOLD SHIFT FOR FINE", { 950.0f, 1008.0f, 588.0f, 20.0f },
             hardware().makeRegularFont(13.0f), kCream.withAlpha(0.85f), juce::Justification::centredRight);
}

void YoinReverbEditor::refreshMeters()
{
    // Message thread only: the audio side publishes one relaxed atomic peak per block.
    const float peakL = juce::jlimit(0.0f, 1.0f, processorRef.getDisplayPeakL());
    const float peakR = juce::jlimit(0.0f, 1.0f, processorRef.getDisplayPeakR());
    displayLevelL = juce::jmax(peakL, displayLevelL * 0.85f);
    displayLevelR = juce::jmax(peakR, displayLevelR * 0.85f);

    // Card highlight follows the A/B choice parameters.
    const int indexA = processorRef.cardAParam->getIndex();
    const int indexB = processorRef.cardBParam->getIndex();
    for (int card = 0; card < 12; ++card)
    {
        auto* tile = cardTiles[static_cast<size_t>(card)];
        const bool a = card == indexA;
        const bool b = card == indexB;
        if (tile->isCardA != a || tile->isCardB != b)
        {
            tile->isCardA = a;
            tile->isCardB = b;
            tile->repaint();
        }
    }

    // Repaint only when a parameter or a meter moved.
    juce::String snapshot;
    for (auto* parameter : processorRef.getParameters())
        snapshot << juce::String(static_cast<double>(parameter->getValue()), 4) << '|';

    if (snapshot != lastSnapshot || displayLevelL > 0.001f || displayLevelR > 0.001f)
    {
        lastSnapshot = snapshot;
        repaint();
    }
}
