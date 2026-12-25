#include "YoinReverbEditor.h"
#include "PluginProcessor.h"
#include <cmath>

namespace
{
const juce::Colour kWashiCream { 0xFFF4E9D4 };
const juce::Colour kWashiShadow { 0xFFD9C9A3 };
const juce::Colour kIndigoLine { 0xFF22355C };
const juce::Colour kVermillion { 0xFFC73E2C };
const juce::Colour kGoldLine { 0xFFA98A3D };
const juce::Colour kEngrave { 0xFF8A8378 };
const juce::Colour kPhosphor { 0xFFE3C878 };

const juce::Colour kMonthColours[12] = {
    juce::Colour { 0xFF2E5339 }, // Jan - Matsu
    juce::Colour { 0xFFC97B8A }, // Feb - Ume
    juce::Colour { 0xFFE8A7BF }, // Mar - Sakura
    juce::Colour { 0xFF8B7BB8 }, // Apr - Fuji
    juce::Colour { 0xFF4A6FA5 }, // May - Shobu
    juce::Colour { 0xFFD46A8A }, // Jun - Botan
    juce::Colour { 0xFF7A9B4E }, // Jul - Hagi
    juce::Colour { 0xFFC9A227 }, // Aug - Susuki
    juce::Colour { 0xFFD98E32 }, // Sep - Kiku
    juce::Colour { 0xFFC73E2C }, // Oct - Momiji
    juce::Colour { 0xFF5B8C7A }, // Nov - Yanagi
    juce::Colour { 0xFF7D5A9E }  // Dec - Kiri
};

const char* kMonthLabels[12] = {
    "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
    "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"
};

void drawCardMotif(juce::Graphics& g, int month, juce::Rectangle<float> card)
{
    const juce::Colour colour = kMonthColours[month];
    const float cx = card.getCentreX();
    const float cy = card.getCentreY() - 4.0f;
    g.setColour(colour);

    switch (month)
    {
        case 0: // Matsu: pine branch with needle clusters
        {
            g.setColour(juce::Colour { 0xFF5B4632 });
            g.drawLine({ card.getX() + 6.0f, cy + 8.0f, card.getRight() - 6.0f, cy - 6.0f }, 2.0f);
            g.setColour(colour);
            for (int i = 0; i < 5; ++i)
            {
                const float x = card.getX() + 10.0f + static_cast<float>(i) * 10.0f;
                const float y = cy + 4.0f - static_cast<float>(i) * 2.5f;
                for (int n = -2; n <= 2; ++n)
                    g.drawLine({ x, y, x + static_cast<float>(n) * 3.0f, y - 9.0f - std::abs(static_cast<float>(n)) * -1.5f }, 1.1f);
            }
            break;
        }
        case 1: // Ume: plum branch with blossom dots
        {
            g.setColour(juce::Colour { 0xFF5B4632 });
            g.drawLine({ card.getX() + 6.0f, cy + 12.0f, card.getRight() - 8.0f, cy - 10.0f }, 2.0f);
            g.setColour(colour);
            g.fillEllipse(cx - 6.0f, cy - 8.0f, 9.0f, 9.0f);
            g.fillEllipse(cx + 8.0f, cy + 2.0f, 8.0f, 8.0f);
            g.fillEllipse(cx - 14.0f, cy + 4.0f, 7.0f, 7.0f);
            break;
        }
        case 2: // Sakura: drifting blossom circles
        {
            g.fillEllipse(cx - 12.0f, cy - 12.0f, 11.0f, 11.0f);
            g.fillEllipse(cx + 4.0f, cy - 4.0f, 9.0f, 9.0f);
            g.fillEllipse(cx - 4.0f, cy + 8.0f, 8.0f, 8.0f);
            g.setColour(colour.withAlpha(0.6f));
            g.fillEllipse(cx + 12.0f, cy + 10.0f, 6.0f, 6.0f);
            break;
        }
        case 3: // Fuji: hanging wisteria clusters
        {
            g.setColour(juce::Colour { 0xFF3E6B34 });
            g.drawLine({ card.getX() + 6.0f, card.getY() + 8.0f, card.getRight() - 6.0f, card.getY() + 8.0f }, 1.6f);
            g.setColour(colour);
            for (int i = 0; i < 4; ++i)
            {
                const float x = cx - 15.0f + static_cast<float>(i) * 10.0f;
                g.fillEllipse(x, card.getY() + 12.0f, 6.0f, 18.0f);
                g.fillEllipse(x - 1.0f, card.getY() + 24.0f, 8.0f, 7.0f);
            }
            break;
        }
        case 4: // Shobu: iris petals
        {
            for (int i = 0; i < 3; ++i)
            {
                const float x = cx - 12.0f + static_cast<float>(i) * 12.0f;
                g.fillEllipse(x, cy - 14.0f, 7.0f, 18.0f);
            }
            g.setColour(juce::Colour { 0xFF3E6B34 });
            g.drawLine({ cx - 14.0f, cy + 14.0f, cx - 16.0f, cy + 4.0f }, 2.0f);
            g.drawLine({ cx + 14.0f, cy + 14.0f, cx + 16.0f, cy + 4.0f }, 2.0f);
            break;
        }
        case 5: // Botan: peony blooms
        {
            g.fillEllipse(cx - 14.0f, cy - 10.0f, 13.0f, 13.0f);
            g.fillEllipse(cx + 6.0f, cy - 2.0f, 11.0f, 11.0f);
            g.setColour(colour.withAlpha(0.65f));
            g.fillEllipse(cx - 6.0f, cy + 8.0f, 10.0f, 10.0f);
            break;
        }
        case 6: // Hagi: bush-clover arcs and dots
        {
            juce::Path arc;
            arc.startNewSubPath(cx - 16.0f, cy + 12.0f);
            arc.quadraticTo({ cx - 6.0f, cy - 18.0f }, { cx + 8.0f, cy + 10.0f });
            arc.quadraticTo({ cx + 16.0f, cy - 8.0f }, { cx + 18.0f, cy + 12.0f });
            g.strokePath(arc, juce::PathStrokeType(1.6f));
            g.setColour(juce::Colour { 0xFFD46A8A });
            g.fillEllipse(cx - 8.0f, cy - 10.0f, 6.0f, 6.0f);
            g.fillEllipse(cx + 6.0f, cy - 4.0f, 6.0f, 6.0f);
            g.fillEllipse(cx + 2.0f, cy + 6.0f, 5.0f, 5.0f);
            break;
        }
        case 7: // Susuki: full moon over pampas grass
        {
            g.setColour(juce::Colour { 0xFFE8D9A0 });
            g.fillEllipse(cx - 10.0f, card.getY() + 8.0f, 20.0f, 20.0f);
            g.setColour(colour);
            for (int i = 0; i < 5; ++i)
            {
                const float x = cx - 16.0f + static_cast<float>(i) * 8.0f;
                juce::Path blade;
                blade.startNewSubPath(x, cy + 18.0f);
                blade.quadraticTo({ x + 4.0f, cy + 2.0f }, { x + 9.0f, cy - 6.0f });
                g.strokePath(blade, juce::PathStrokeType(1.4f));
            }
            break;
        }
        case 8: // Kiku: radiating petals
        {
            g.fillEllipse(cx - 4.0f, cy - 4.0f, 8.0f, 8.0f);
            for (int i = 0; i < 8; ++i)
            {
                const float a = 6.283185307179586f * static_cast<float>(i) / 8.0f;
                g.drawLine({ cx + 4.0f * std::cos(a), cy + 4.0f * std::sin(a),
                             cx + 14.0f * std::cos(a), cy + 14.0f * std::sin(a) }, 2.2f);
            }
            break;
        }
        case 9: // Momiji: maple leaf star
        {
            juce::Path star;
            for (int i = 0; i < 10; ++i)
            {
                const float a = -1.5707963267948966f + 3.141592653589793f * static_cast<float>(i) / 5.0f;
                const float r = (i % 2 == 0) ? 15.0f : 6.5f;
                const juce::Point<float> p { cx + r * std::cos(a), cy + r * std::sin(a) };
                if (i == 0)
                    star.startNewSubPath(p);
                else
                    star.lineTo(p);
            }
            star.closeSubPath();
            g.fillPath(star);
            g.drawLine({ cx, cy + 10.0f, cx - 3.0f, cy + 18.0f }, 1.8f);
            break;
        }
        case 10: // Yanagi: drooping willow strands in rain
        {
            g.setColour(colour);
            for (int i = 0; i < 4; ++i)
            {
                const float x = cx - 15.0f + static_cast<float>(i) * 10.0f;
                juce::Path strand;
                strand.startNewSubPath(x, card.getY() + 8.0f);
                strand.quadraticTo({ x + 6.0f, cy + 2.0f }, { x + 2.0f, cy + 20.0f });
                g.strokePath(strand, juce::PathStrokeType(1.6f));
            }
            g.setColour(juce::Colour { 0xFF6E86A8 }.withAlpha(0.8f));
            for (int i = 0; i < 3; ++i)
            {
                const float x = cx - 10.0f + static_cast<float>(i) * 10.0f;
                g.drawLine({ x, card.getY() + 16.0f, x - 3.0f, cy + 16.0f }, 1.0f);
            }
            break;
        }
        default: // Dec - Kiri: paulownia clusters
        {
            g.fillEllipse(cx - 14.0f, cy - 12.0f, 10.0f, 10.0f);
            g.fillEllipse(cx + 4.0f, cy - 8.0f, 9.0f, 9.0f);
            g.fillEllipse(cx - 4.0f, cy + 2.0f, 8.0f, 8.0f);
            g.setColour(juce::Colour { 0xFF3E6B34 });
            g.fillEllipse(cx - 16.0f, cy + 8.0f, 12.0f, 6.0f);
            g.fillEllipse(cx + 8.0f, cy + 10.0f, 12.0f, 6.0f);
            break;
        }
    }
}
} // namespace

YoinReverbEditor::YoinReverbEditor(PluginProcessor& pluginProcessor)
    : BasePluginEditor(pluginProcessor, CustomPanel {}), processorRef(pluginProcessor)
{

    // Row 1: registration notch and space.
    placeControl(*processorRef.predelayParam, "PRE-DELAY", { 16, 172, 186, 112 }, Knob::FlutedSilver);
    placeControl(*processorRef.earlyParam, "EARLY", { 210, 172, 186, 112 }, Knob::PointerIvory);
    placeControl(*processorRef.sizeParam, "SIZE", { 404, 172, 186, 112 }, Knob::PointerBrown);
    placeControl(*processorRef.decayParam, "DECAY", { 598, 172, 186, 112 }, Knob::FlutedSilver);

    // Row 2: paper absorbency, then the drawn card.
    placeControl(*processorRef.washParam, "WASH", { 16, 290, 186, 112 }, Knob::PointerIvory);
    placeControl(*processorRef.dampingParam, "DAMPING", { 210, 290, 186, 112 }, Knob::PointerBrown);
    placeControl(*processorRef.lowParam, "LOW", { 404, 290, 186, 112 }, Knob::PointerBlack);
    placeControl(*processorRef.cardParam, "CARD", { 598, 290, 186, 112 }, Knob::PointerBlue);

    // Row 3: hand tremor, mineral pigment, and the output desk.
    placeControl(*processorRef.modulationParam, "MODULATION", { 16, 408, 186, 112 }, Knob::PointerBrown);
    placeControl(*processorRef.pigmentParam, "MINERAL", { 210, 408, 186, 112 }, Knob::PointerBlack);
    placeControl(*processorRef.mixParam, "MIX", { 404, 408, 186, 112 }, Knob::PointerIvory);
    placeControl(*processorRef.outputParam, "OUTPUT", { 598, 408, 186, 112 }, Knob::SilverRed);

    setSize(800, 560);
}

void YoinReverbEditor::paint(juce::Graphics& g)
{
    BasePluginEditor::paint(g);

    const auto bounds = getLocalBounds().toFloat();

    // Washi strip carrying the twelve seasonal cards.
    g.setColour(kWashiShadow);
    g.fillRoundedRectangle(cardStripBounds.translated(0.0f, 2.0f), 6.0f);
    g.setColour(kWashiCream);
    g.fillRoundedRectangle(cardStripBounds.withHeight(cardStripBounds.getHeight() - 14.0f), 6.0f);
    g.setColour(kIndigoLine.withAlpha(0.55f));
    g.drawRoundedRectangle(cardStripBounds.withHeight(cardStripBounds.getHeight() - 14.0f), 6.0f, 1.0f);

    const int currentCard = juce::jlimit(0, 11, processorRef.cardParam->getIndex());
    const float gap = 6.0f;
    const float cardW = (cardStripBounds.getWidth() - 12.0f - 11.0f * gap) / 12.0f;
    const float cardH = cardStripBounds.getHeight() - 14.0f - 12.0f;
    for (int month = 0; month < 12; ++month)
    {
        const juce::Rectangle<float> card { cardStripBounds.getX() + 6.0f
                                                + static_cast<float>(month) * (cardW + gap),
                                            cardStripBounds.getY() + 6.0f, cardW, cardH };
        g.setColour(juce::Colour { 0xFFFFF8E7 });
        g.fillRoundedRectangle(card, 3.0f);
        drawCardMotif(g, month, card);
        g.setColour(kWashiShadow);
        g.setFont(hardware().makeRegularFont(8.0f));
        g.drawText(kMonthLabels[month], card.getX(), card.getBottom() - 11.0f, cardW, 9.0f,
                   juce::Justification::centred);

        if (month == currentCard)
        {
            g.setColour(kVermillion);
            g.drawRoundedRectangle(card, 3.0f, 2.5f);
        }
        else
        {
            g.setColour(kGoldLine.withAlpha(0.7f));
            g.drawRoundedRectangle(card, 3.0f, 1.0f);
        }
    }

    // Pale moon glow centred on the August card (drawn over the cards, translucent).
    const float augustCentreX = cardStripBounds.getX() + 6.0f
                              + 7.0f * (cardW + gap) + cardW * 0.5f;
    g.setColour(juce::Colour { 0xFFE8D9A0 }.withAlpha(0.16f));
    g.fillEllipse(augustCentreX - 24.0f, cardStripBounds.getY() + 10.0f, 48.0f, 48.0f);

    // Drawn-card name under the strip (read on the message thread).
    g.setColour(kEngrave);
    g.setFont(hardware().makeMediumFont(12.0f));
    const juce::String cardText = "DRAWN: " + processorRef.cardParam->getCurrentChoiceName().toUpperCase();
    g.drawText(cardText, cardStripBounds.getX(), cardStripBounds.getBottom() - 14.0f,
               cardStripBounds.getWidth(), 13.0f, juce::Justification::centred);

    // Willow strands falling past the right edge of the card strip.
    g.setColour(kMonthColours[10].withAlpha(0.5f));
    for (int i = 0; i < 4; ++i)
    {
        const float x = bounds.getRight() - 26.0f + static_cast<float>(i) * 7.0f;
        juce::Path strand;
        strand.startNewSubPath(x, cardStripBounds.getBottom() + 2.0f);
        strand.quadraticTo({ x + 5.0f, 190.0f }, { x + 1.0f, 224.0f });
        g.strokePath(strand, juce::PathStrokeType(1.3f));
    }

    hardware().drawScrew(g, 14.0f, 21.0f, 5.0f);
    hardware().drawScrew(g, bounds.getRight() - 14.0f, 21.0f, 5.0f);
    hardware().drawScrew(g, 14.0f, bounds.getBottom() - 14.0f, 5.0f);
    hardware().drawScrew(g, bounds.getRight() - 14.0f, bounds.getBottom() - 14.0f, 5.0f);

    g.setColour(kEngrave);
    g.setFont(hardware().makeRegularFont(10.5f));
    g.drawText("WASHI  -  KOZO  -  SUMI", 424, 526, 360, 16, juce::Justification::centredRight);

    hardware().drawLevelCell(g, meterBounds, displayLevel, "LEVEL", kPhosphor);
}

void YoinReverbEditor::resized()
{
    BasePluginEditor::resized();
}

void YoinReverbEditor::refreshMeters()
{
    // Runs on the message thread (the base editor's 30 Hz timer); the
    // processor side is a single relaxed atomic store per block.
    const float peak = processorRef.getDisplayPeak();
    const float level01 = juce::jlimit(0.0f, 1.0f, peak * 0.5f); // full bar at +6 dBFS
    displayLevel = juce::jmax(level01, displayLevel * 0.82f);

    const int cardIndex = processorRef.cardParam->getIndex();
    if (std::abs(displayLevel - lastPaintedLevel) > 0.002f || cardIndex != lastCardIndex)
    {
        lastPaintedLevel = displayLevel;
        lastCardIndex = cardIndex;
        repaint(meterBounds.expanded(2.0f).toNearestInt().getUnion(cardStripBounds.toNearestInt()));
    }
}
