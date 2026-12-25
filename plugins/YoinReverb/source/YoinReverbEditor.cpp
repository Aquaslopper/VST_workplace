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
const juce::Colour kEngrave { 0xFF9A9384 };
const juce::Colour kPhosphor { 0xFFE3C878 };
const juce::Colour kPanelInk { 0xFF182238 };
const juce::Colour kFieldLow { 0xFF2A3D66 };
const juce::Colour kFieldHigh { 0xFFE3C878 };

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

juce::Path makeHexagon(juce::Point<float> centre, float radius)
{
    juce::Path hex;
    for (int i = 0; i < 6; ++i)
    {
        const float angle = 3.141592653589793f * static_cast<float>(i) / 3.0f;
        const juce::Point<float> p { centre.x + radius * std::cos(angle),
                                     centre.y + radius * std::sin(angle) };
        if (i == 0)
            hex.startNewSubPath(p);
        else
            hex.lineTo(p);
    }
    hex.closeSubPath();
    return hex;
}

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
            g.drawLine({ card.getX() + 8.0f, cy + 10.0f, card.getRight() - 8.0f, cy - 8.0f }, 2.2f);
            g.setColour(colour);
            for (int i = 0; i < 5; ++i)
            {
                const float x = card.getX() + 12.0f + static_cast<float>(i) * 12.0f;
                const float y = cy + 5.0f - static_cast<float>(i) * 3.0f;
                for (int n = -2; n <= 2; ++n)
                    g.drawLine({ x, y, x + static_cast<float>(n) * 3.5f, y - 10.0f + std::abs(static_cast<float>(n)) * 1.8f }, 1.2f);
            }
            break;
        }
        case 1: // Ume: plum branch with blossom dots
        {
            g.setColour(juce::Colour { 0xFF5B4632 });
            g.drawLine({ card.getX() + 8.0f, cy + 14.0f, card.getRight() - 10.0f, cy - 12.0f }, 2.2f);
            g.setColour(colour);
            g.fillEllipse(cx - 6.0f, cy - 9.0f, 10.0f, 10.0f);
            g.fillEllipse(cx + 9.0f, cy + 2.0f, 9.0f, 9.0f);
            g.fillEllipse(cx - 15.0f, cy + 5.0f, 8.0f, 8.0f);
            break;
        }
        case 2: // Sakura: drifting blossom circles
        {
            g.fillEllipse(cx - 13.0f, cy - 13.0f, 12.0f, 12.0f);
            g.fillEllipse(cx + 5.0f, cy - 4.0f, 10.0f, 10.0f);
            g.fillEllipse(cx - 4.0f, cy + 9.0f, 9.0f, 9.0f);
            g.setColour(colour.withAlpha(0.6f));
            g.fillEllipse(cx + 13.0f, cy + 11.0f, 7.0f, 7.0f);
            break;
        }
        case 3: // Fuji: hanging wisteria clusters
        {
            g.setColour(juce::Colour { 0xFF3E6B34 });
            g.drawLine({ card.getX() + 8.0f, card.getY() + 9.0f, card.getRight() - 8.0f, card.getY() + 9.0f }, 1.8f);
            g.setColour(colour);
            for (int i = 0; i < 4; ++i)
            {
                const float x = cx - 18.0f + static_cast<float>(i) * 12.0f;
                g.fillEllipse(x, card.getY() + 13.0f, 7.0f, 20.0f);
                g.fillEllipse(x - 1.0f, card.getY() + 27.0f, 9.0f, 8.0f);
            }
            break;
        }
        case 4: // Shobu: iris petals
        {
            for (int i = 0; i < 3; ++i)
            {
                const float x = cx - 14.0f + static_cast<float>(i) * 14.0f;
                g.fillEllipse(x, cy - 16.0f, 8.0f, 20.0f);
            }
            g.setColour(juce::Colour { 0xFF3E6B34 });
            g.drawLine({ cx - 16.0f, cy + 16.0f, cx - 18.0f, cy + 5.0f }, 2.2f);
            g.drawLine({ cx + 16.0f, cy + 16.0f, cx + 18.0f, cy + 5.0f }, 2.2f);
            break;
        }
        case 5: // Botan: peony blooms
        {
            g.fillEllipse(cx - 16.0f, cy - 11.0f, 14.0f, 14.0f);
            g.fillEllipse(cx + 7.0f, cy - 2.0f, 12.0f, 12.0f);
            g.setColour(colour.withAlpha(0.65f));
            g.fillEllipse(cx - 7.0f, cy + 9.0f, 11.0f, 11.0f);
            break;
        }
        case 6: // Hagi: bush-clover arcs and dots
        {
            juce::Path arc;
            arc.startNewSubPath(cx - 18.0f, cy + 14.0f);
            arc.quadraticTo({ cx - 7.0f, cy - 20.0f }, { cx + 9.0f, cy + 11.0f });
            arc.quadraticTo({ cx + 18.0f, cy - 9.0f }, { cx + 20.0f, cy + 14.0f });
            g.strokePath(arc, juce::PathStrokeType(1.8f));
            g.setColour(juce::Colour { 0xFFD46A8A });
            g.fillEllipse(cx - 9.0f, cy - 11.0f, 7.0f, 7.0f);
            g.fillEllipse(cx + 7.0f, cy - 4.0f, 7.0f, 7.0f);
            g.fillEllipse(cx + 2.0f, cy + 7.0f, 6.0f, 6.0f);
            break;
        }
        case 7: // Susuki: full moon over pampas grass
        {
            g.setColour(juce::Colour { 0xFFE8D9A0 });
            g.fillEllipse(cx - 11.0f, card.getY() + 9.0f, 22.0f, 22.0f);
            g.setColour(colour);
            for (int i = 0; i < 5; ++i)
            {
                const float x = cx - 18.0f + static_cast<float>(i) * 9.0f;
                juce::Path blade;
                blade.startNewSubPath(x, cy + 20.0f);
                blade.quadraticTo({ x + 4.0f, cy + 2.0f }, { x + 10.0f, cy - 7.0f });
                g.strokePath(blade, juce::PathStrokeType(1.5f));
            }
            break;
        }
        case 8: // Kiku: radiating petals
        {
            g.fillEllipse(cx - 5.0f, cy - 5.0f, 10.0f, 10.0f);
            for (int i = 0; i < 8; ++i)
            {
                const float a = 6.283185307179586f * static_cast<float>(i) / 8.0f;
                g.drawLine({ cx + 5.0f * std::cos(a), cy + 5.0f * std::sin(a),
                             cx + 16.0f * std::cos(a), cy + 16.0f * std::sin(a) }, 2.4f);
            }
            break;
        }
        case 9: // Momiji: maple leaf star
        {
            juce::Path star;
            for (int i = 0; i < 10; ++i)
            {
                const float a = -1.5707963267948966f + 3.141592653589793f * static_cast<float>(i) / 5.0f;
                const float r = (i % 2 == 0) ? 17.0f : 7.5f;
                const juce::Point<float> p { cx + r * std::cos(a), cy + r * std::sin(a) };
                if (i == 0)
                    star.startNewSubPath(p);
                else
                    star.lineTo(p);
            }
            star.closeSubPath();
            g.fillPath(star);
            g.drawLine({ cx, cy + 11.0f, cx - 3.0f, cy + 20.0f }, 2.0f);
            break;
        }
        case 10: // Yanagi: drooping willow strands in rain
        {
            g.setColour(colour);
            for (int i = 0; i < 4; ++i)
            {
                const float x = cx - 17.0f + static_cast<float>(i) * 11.0f;
                juce::Path strand;
                strand.startNewSubPath(x, card.getY() + 9.0f);
                strand.quadraticTo({ x + 7.0f, cy + 2.0f }, { x + 2.0f, cy + 22.0f });
                g.strokePath(strand, juce::PathStrokeType(1.8f));
            }
            g.setColour(juce::Colour { 0xFF6E86A8 }.withAlpha(0.8f));
            for (int i = 0; i < 3; ++i)
            {
                const float x = cx - 11.0f + static_cast<float>(i) * 11.0f;
                g.drawLine({ x, card.getY() + 17.0f, x - 3.0f, cy + 17.0f }, 1.1f);
            }
            break;
        }
        default: // Dec - Kiri: paulownia clusters
        {
            g.fillEllipse(cx - 16.0f, cy - 13.0f, 11.0f, 11.0f);
            g.fillEllipse(cx + 5.0f, cy - 9.0f, 10.0f, 10.0f);
            g.fillEllipse(cx - 4.0f, cy + 2.0f, 9.0f, 9.0f);
            g.setColour(juce::Colour { 0xFF3E6B34 });
            g.fillEllipse(cx - 18.0f, cy + 9.0f, 13.0f, 7.0f);
            g.fillEllipse(cx + 9.0f, cy + 11.0f, 13.0f, 7.0f);
            break;
        }
    }
}

juce::String peakText(float linearPeak)
{
    if (linearPeak < 0.0012f)
        return "-inf dB";
    return juce::String(static_cast<double>(juce::Decibels::gainToDecibels(linearPeak, -60.0f)), 1) + " dB";
}
} // namespace

YoinReverbEditor::YoinReverbEditor(PluginProcessor& pluginProcessor)
    : BasePluginEditor(pluginProcessor, CustomPanel {}), processorRef(pluginProcessor)
{
    // Row 1: registration notch, space, paper.
    placeControl(*processorRef.predelayParam, "PRE-DELAY", { 16, 446, 142, 118 }, Knob::FlutedSilver);
    placeControl(*processorRef.earlyParam, "EARLY", { 166, 446, 142, 118 }, Knob::PointerIvory);
    placeControl(*processorRef.sizeParam, "SIZE", { 316, 446, 142, 118 }, Knob::PointerBrown);
    placeControl(*processorRef.decayParam, "DECAY", { 466, 446, 142, 118 }, Knob::FlutedSilver);
    placeControl(*processorRef.washParam, "WASH", { 616, 446, 142, 118 }, Knob::PointerIvory);
    placeControl(*processorRef.dampingParam, "DAMPING", { 766, 446, 142, 118 }, Knob::PointerBrown);

    // Row 2: paper low end, hand tremor, pigment, card, output desk.
    placeControl(*processorRef.lowParam, "LOW", { 16, 572, 142, 118 }, Knob::PointerBlack);
    placeControl(*processorRef.modulationParam, "MODULATION", { 166, 572, 142, 118 }, Knob::PointerBrown);
    placeControl(*processorRef.pigmentParam, "MINERAL", { 316, 572, 142, 118 }, Knob::PointerBlack);
    placeControl(*processorRef.cardParam, "CARD", { 466, 572, 142, 118 }, Knob::PointerBlue);
    placeControl(*processorRef.mixParam, "MIX", { 616, 572, 142, 118 }, Knob::PointerIvory);
    placeControl(*processorRef.outputParam, "OUTPUT", { 766, 572, 142, 118 }, Knob::SilverRed);

    setSize(920, 700);
}

void YoinReverbEditor::paint(juce::Graphics& g)
{
    BasePluginEditor::paint(g);

    const auto bounds = getLocalBounds().toFloat();

    // Washi strip carrying the twelve seasonal cards.
    g.setColour(kWashiShadow);
    g.fillRoundedRectangle(cardStripBounds.translated(0.0f, 2.0f), 6.0f);
    const juce::Rectangle<float> washiArea = cardStripBounds.withHeight(cardStripBounds.getHeight() - 20.0f);
    g.setColour(kWashiCream);
    g.fillRoundedRectangle(washiArea, 6.0f);
    g.setColour(kIndigoLine.withAlpha(0.55f));
    g.drawRoundedRectangle(washiArea, 6.0f, 1.0f);

    const int currentCard = juce::jlimit(0, 11, processorRef.cardParam->getIndex());
    const float gap = 6.0f;
    const float cardW = (cardStripBounds.getWidth() - 12.0f - 11.0f * gap) / 12.0f;
    const float cardH = washiArea.getHeight() - 12.0f;
    for (int month = 0; month < 12; ++month)
    {
        const juce::Rectangle<float> card { cardStripBounds.getX() + 6.0f
                                                + static_cast<float>(month) * (cardW + gap),
                                            cardStripBounds.getY() + 6.0f, cardW, cardH };
        g.setColour(juce::Colour { 0xFFFFF8E7 });
        g.fillRoundedRectangle(card, 3.0f);
        drawCardMotif(g, month, card);
        g.setColour(kWashiShadow);
        g.setFont(hardware().makeRegularFont(10.0f));
        g.drawText(kMonthLabels[month], card.getX(), card.getBottom() - 13.0f, cardW, 11.0f,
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
    g.setFont(hardware().makeMediumFont(14.0f));
    const juce::String cardText = "DRAWN: " + processorRef.cardParam->getCurrentChoiceName().toUpperCase();
    g.drawText(cardText, cardStripBounds.getX(), cardStripBounds.getBottom() - 19.0f,
               cardStripBounds.getWidth(), 16.0f, juce::Justification::centred);

    // --- Live FDN field: sixteen hexagons in a ring around the Hadamard node.
    // Each hexagon is lit by that delay line's real level this block (processor
    // atomics, refreshed on the timer); spokes are the Hadamard cross-feeds.
    g.setColour(kPanelInk.withAlpha(0.72f));
    g.fillRoundedRectangle(fdnPanelBounds, 8.0f);
    g.setColour(kGoldLine.withAlpha(0.55f));
    g.drawRoundedRectangle(fdnPanelBounds, 8.0f, 1.2f);

    g.setColour(kWashiCream);
    g.setFont(hardware().makeMediumFont(13.5f));
    g.drawText("16-LINE FDN - LIVE DIFFUSION FIELD", fdnPanelBounds.getX() + 14.0f,
               fdnPanelBounds.getY() + 10.0f, fdnPanelBounds.getWidth() - 28.0f, 18.0f,
               juce::Justification::centredLeft);
    g.setColour(kEngrave);
    g.setFont(hardware().makeRegularFont(11.0f));
    g.drawText("prime lengths - Hadamard cross-feed - level per line",
               fdnPanelBounds.getX() + 14.0f, fdnPanelBounds.getY() + 30.0f,
               fdnPanelBounds.getWidth() - 28.0f, 15.0f, juce::Justification::centredLeft);

    const juce::Point<float> hub { fdnPanelBounds.getCentreX(), fdnPanelBounds.getY() + 158.0f };
    const float ringRadius = 86.0f;
    const float hexRadius = 25.0f;

    juce::Point<float> hexCentres[16];
    for (int line = 0; line < 16; ++line)
    {
        const float angle = -1.5707963267948966f
                          + 6.283185307179586f * static_cast<float>(line) / 16.0f;
        hexCentres[line] = { hub.x + ringRadius * std::cos(angle),
                             hub.y + ringRadius * std::sin(angle) };
    }

    for (int line = 0; line < 16; ++line)
    {
        const float level = juce::jlimit(0.0f, 1.0f, displayLineLevel[static_cast<size_t>(line)]);
        g.setColour(kPhosphor.withAlpha(0.22f + 0.5f * level));
        g.drawLine({ hub.x, hub.y, hexCentres[line].x, hexCentres[line].y }, 1.6f);
    }

    for (int line = 0; line < 16; ++line)
    {
        const float level = juce::jlimit(0.0f, 1.0f, displayLineLevel[static_cast<size_t>(line)]);
        const juce::Path hex = makeHexagon(hexCentres[line], hexRadius);
        g.setColour(kFieldLow.interpolatedWith(kFieldHigh, level).withAlpha(0.4f + 0.6f * level));
        g.fillPath(hex);
        g.setColour(kWashiCream.withAlpha(0.85f));
        g.strokePath(hex, juce::PathStrokeType(1.2f));
        g.setColour(level > 0.6f ? kIndigoLine : kWashiCream);
        g.setFont(hardware().makeBoldFont(12.5f));
        g.drawText(juce::String(line + 1), hexCentres[line].x - hexRadius,
                   hexCentres[line].y - 10.0f, hexRadius * 2.0f, 20.0f, juce::Justification::centred);
    }

    g.setColour(kVermillion.withAlpha(0.85f));
    g.fillPath(makeHexagon(hub, 31.0f));
    g.setColour(kPhosphor);
    g.strokePath(makeHexagon(hub, 31.0f), juce::PathStrokeType(2.0f));
    g.setColour(kWashiCream);
    g.setFont(hardware().makeBoldFont(21.0f));
    g.drawText("H", hub.x - 31.0f, hub.y - 15.0f, 62.0f, 30.0f, juce::Justification::centred);
    g.setColour(kEngrave);
    g.setFont(hardware().makeRegularFont(10.5f));
    g.drawText("HADAMARD /4", hub.x - 60.0f, hub.y + 36.0f, 120.0f, 14.0f, juce::Justification::centred);

    // --- Stereo output meters: real per-channel peaks from the processor.
    g.setColour(kPanelInk.withAlpha(0.72f));
    g.fillRoundedRectangle(meterPanelBounds, 8.0f);
    g.setColour(kGoldLine.withAlpha(0.55f));
    g.drawRoundedRectangle(meterPanelBounds, 8.0f, 1.2f);

    g.setColour(kWashiCream);
    g.setFont(hardware().makeMediumFont(13.5f));
    g.drawText("STEREO OUT", meterPanelBounds.getX() + 14.0f, meterPanelBounds.getY() + 10.0f,
               meterPanelBounds.getWidth() - 28.0f, 18.0f, juce::Justification::centredLeft);

    const float barTop = meterPanelBounds.getY() + 58.0f;
    const float barHeight = 168.0f;
    const float barWidth = 56.0f;
    const float barCentres[2] = { meterPanelBounds.getX() + 80.0f, meterPanelBounds.getX() + 240.0f };
    const float peaks[2] = { displayWetPeakL, displayWetPeakR };
    const char* channelNames[2] = { "L", "R" };

    for (int ch = 0; ch < 2; ++ch)
    {
        const juce::Rectangle<float> bar { barCentres[ch] - barWidth * 0.5f, barTop, barWidth, barHeight };
        const float fraction = juce::jlimit(0.0f, 1.0f, peaks[ch] * 0.5f); // full bar at +6 dBFS
        g.setColour(juce::Colour { 0xFF0D1420 });
        g.fillRoundedRectangle(bar, 4.0f);
        if (fraction > 0.001f)
        {
            const juce::Rectangle<float> filled = bar.withY(barTop + barHeight * (1.0f - fraction))
                                                     .withHeight(barHeight * fraction);
            g.setColour(kPhosphor.withAlpha(0.92f));
            g.fillRoundedRectangle(filled, 4.0f);
            g.setColour(kVermillion);
            g.fillRect(filled.withHeight(3.0f));
        }
        g.setColour(kGoldLine.withAlpha(0.6f));
        g.drawRoundedRectangle(bar, 4.0f, 1.0f);

        g.setColour(kEngrave);
        g.setFont(hardware().makeMediumFont(13.0f));
        g.drawText(peakText(peaks[ch]), barCentres[ch] - 50.0f, barTop - 26.0f, 100.0f, 18.0f,
                   juce::Justification::centred);
        g.setColour(kWashiCream);
        g.setFont(hardware().makeBoldFont(19.0f));
        g.drawText(channelNames[ch], barCentres[ch] - 30.0f, bar.getBottom() + 6.0f, 60.0f, 26.0f,
                   juce::Justification::centred);
    }

    hardware().drawScrew(g, 14.0f, 21.0f, 5.0f);
    hardware().drawScrew(g, bounds.getRight() - 14.0f, 21.0f, 5.0f);
    hardware().drawScrew(g, 14.0f, bounds.getBottom() - 14.0f, 5.0f);
    hardware().drawScrew(g, bounds.getRight() - 14.0f, bounds.getBottom() - 14.0f, 5.0f);
}

void YoinReverbEditor::resized()
{
    BasePluginEditor::resized();
}

void YoinReverbEditor::refreshMeters()
{
    // Runs on the message thread (the base editor's 30 Hz timer); the
    // processor publishes per-line levels and per-channel peaks as relaxed
    // atomics once per block. Display ballistics live here, not on the
    // audio thread.
    float lineMax = 0.0f;
    for (int line = 0; line < 16; ++line)
    {
        const float target = juce::jlimit(0.0f, 1.0f, processorRef.getLineLevel(line) * 0.5f);
        float& display = displayLineLevel[static_cast<size_t>(line)];
        display = juce::jmax(target, display * 0.88f);
        lineMax = juce::jmax(lineMax, display);
    }

    displayWetPeakL = juce::jmax(processorRef.getWetPeakL(), displayWetPeakL * 0.86f);
    displayWetPeakR = juce::jmax(processorRef.getWetPeakR(), displayWetPeakR * 0.86f);

    const int cardIndex = processorRef.cardParam->getIndex();
    if (std::abs(lineMax - lastPaintedLineMax) > 0.004f
        || std::abs(displayWetPeakL - lastPaintedWetL) > 0.004f
        || std::abs(displayWetPeakR - lastPaintedWetR) > 0.004f
        || cardIndex != lastCardIndex)
    {
        lastPaintedLineMax = lineMax;
        lastPaintedWetL = displayWetPeakL;
        lastPaintedWetR = displayWetPeakR;
        lastCardIndex = cardIndex;
        repaint(fdnPanelBounds.getUnion(meterPanelBounds).expanded(2.0f).toNearestInt()
                .getUnion(cardStripBounds.toNearestInt()));
    }
}
