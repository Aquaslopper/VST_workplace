#include "YoinReverbEditor.h"
#include "PluginProcessor.h"
#include "YoinReverbAssets.h"
#include <cmath>

namespace
{
const juce::Colour kInkDark { 0xFF2E2620 };        // sumi ink on washi
const juce::Colour kInkInset { 0xFF161310 };       // dark inset behind controls
const juce::Colour kParchmentLight { 0xFFD9D4C8 }; // labels on the inset
const juce::Colour kVermilion { 0xFFC8552A };       // hanko accent

// Washi panel rects measured from the supplied background.png (1000x667) —
// see DESIGN.md. Controls sit on dark ink insets inside the panels,
// following layout.png.
const juce::Rectangle<int> kPanel1Inset { 100, 152, 248, 336 };
const juce::Rectangle<int> kPanel2Inset { 377, 152, 247, 336 };
const juce::Rectangle<int> kPanel3Inset { 654, 152, 245, 336 };

void drawCentredText(juce::Graphics& g, const juce::Font& font, const juce::Colour& colour,
                     const juce::String& text, int x, int y, int width, int height)
{
    g.setColour(colour);
    g.setFont(font);
    g.drawText(text, x, y, width, height, juce::Justification::centred);
}

void drawHexCell(juce::Graphics& g, float centreX, float centreY, float radius)
{
    // Pointy-top hexagon from hardcoded unit offsets (no trig in paint).
    static constexpr float kOffsets[6][2] = {
        { 0.0f, -1.0f }, { 0.866f, -0.5f }, { 0.866f, 0.5f },
        { 0.0f, 1.0f }, { -0.866f, 0.5f }, { -0.866f, -0.5f }
    };
    juce::Path path;
    for (int i = 0; i < 6; ++i)
    {
        const float px = centreX + kOffsets[i][0] * radius;
        const float py = centreY + kOffsets[i][1] * radius;
        if (i == 0)
            path.startNewSubPath(px, py);
        else
            path.lineTo(px, py);
    }
    path.closeSubPath();
    g.strokePath(path, juce::PathStrokeType(1.2f));
    g.fillEllipse(centreX - 1.6f, centreY - 1.6f, 3.2f, 3.2f);
}
} // namespace

YoinReverbEditor::YoinReverbEditor(PluginProcessor& processor)
    : BasePluginEditor(processor, CustomPanel {}),
      processorRef(processor),
      edgeFader(*processorRef.edgeParam),
      dampHighFader(*processorRef.dampHighParam),
      dampMidFader(*processorRef.dampMidParam),
      dampLowFader(*processorRef.dampLowParam),
      cardStrip(cardImages, 0)
{
    using Knob = HardwareLookAndFeel::Knob;

    // Supplied artwork, embedded byte-identical (assets/). The background is
    // drawn at its native 1000x667 size so panel coordinates are image
    // coordinates; the card strip is sliced into its 12 equal supplied cells.
    backgroundImage = juce::ImageCache::getFromMemory(YoinReverbAssets::background_png,
                                                      YoinReverbAssets::background_pngSize);
    const auto cardsImage = juce::ImageCache::getFromMemory(YoinReverbAssets::cards_png,
                                                            YoinReverbAssets::cards_pngSize);
    if (cardsImage.isValid())
    {
        const int cellWidth = cardsImage.getWidth() / 12;
        for (int i = 0; i < 12; ++i)
            cardImages[static_cast<size_t>(i)] = cardsImage.getClippedImage(
                juce::Rectangle<int>(i * cellWidth, 0, cellWidth, cardsImage.getHeight()));
    }

    // I. The Registration Notch.
    placeControl(*processorRef.preDelayParam, "PRE-DELAY", { 124, 166, 200, 132 }, Knob::PointerBlack);
    placeControl(*processorRef.earlyLevelParam, "EARLY LEVEL", { 124, 306, 200, 132 }, Knob::PointerBlack);

    // II. Bokashi in Code (FDN x16 diagram is painted in paint()).
    placeControl(*processorRef.washParam, "WASH", { 388, 160, 116, 104 }, Knob::PointerIvory);
    placeControl(*processorRef.decayParam, "DECAY", { 388, 270, 116, 104 }, Knob::PointerIvory);
    placeControl(*processorRef.sizeParam, "SIZE", { 388, 380, 116, 104 }, Knob::PointerIvory);

    // III. Absorbency of Paper.
    placeControl(*processorRef.harmonicsParam, "HARMONICS", { 668, 296, 104, 104 }, Knob::PointerBlack);
    placeControl(*processorRef.modDepthParam, "DEPTH", { 776, 312, 68, 88 }, Knob::PointerBrown);
    placeControl(*processorRef.modRateParam, "RATE", { 848, 312, 44, 88 }, Knob::PointerBrown);
    placeControl(*processorRef.dryParam, "DRY", { 664, 408, 96, 76 }, Knob::PointerIvory);
    placeControl(*processorRef.wetParam, "WET", { 792, 408, 96, 76 }, Knob::PointerIvory);

    // Horizontal faders (Edge + Damping x3): same gesture discipline as the
    // shared knobs, right-click opens the host context menu for the parameter.
    edgeFader.setRightClickCallback(
        [this] { showContextMenuForParameter(*processorRef.edgeParam, edgeFader); });
    dampHighFader.setRightClickCallback(
        [this] { showContextMenuForParameter(*processorRef.dampHighParam, dampHighFader); });
    dampMidFader.setRightClickCallback(
        [this] { showContextMenuForParameter(*processorRef.dampMidParam, dampMidFader); });
    dampLowFader.setRightClickCallback(
        [this] { showContextMenuForParameter(*processorRef.dampLowParam, dampLowFader); });

    edgeFader.setBounds(150, 452, 168, 24);
    dampHighFader.setBounds(700, 186, 176, 26);
    dampMidFader.setBounds(700, 220, 176, 26);
    dampLowFader.setBounds(700, 254, 176, 26);
    addAndMakeVisible(edgeFader);
    addAndMakeVisible(dampHighFader);
    addAndMakeVisible(dampMidFader);
    addAndMakeVisible(dampLowFader);

    // V. The Twelve Cards: click a card to draw it (macro-topology morph).
    cardStrip.setSelectCallback(
        [this](int index)
        {
            auto& card = *processorRef.cardParam;
            card.beginChangeGesture();
            card.setValueNotifyingHost(card.convertTo0to1(static_cast<float>(index)));
            card.endChangeGesture();
        });
    cardStrip.setRightClickCallback(
        [this] { showContextMenuForParameter(*processorRef.cardParam, cardStrip); });
    cardStrip.setSelectedIndex(processorRef.cardParam->getIndex());
    cardStrip.setBounds(204, 514, 592, 92);
    addAndMakeVisible(cardStrip);

    setSize(1000, 667);
}

YoinReverbEditor::~YoinReverbEditor() = default;

void YoinReverbEditor::paint(juce::Graphics& g)
{
    BasePluginEditor::paint(g);

    // Supplied background artwork, full-bleed at native size. It covers the
    // shared hardware panel/header beneath; child controls paint above it.
    if (! backgroundImage.isNull())
        g.drawImage(backgroundImage, 0, 0, getWidth(), getHeight(),
                    0, 0, backgroundImage.getWidth(), backgroundImage.getHeight());

    // Dark ink insets inside the washi panels (as in layout.png), so the
    // shared controls' light labels stay legible on parchment.
    for (const auto& inset : { kPanel1Inset, kPanel2Inset, kPanel3Inset })
    {
        g.setColour(kInkInset.withAlpha(0.94f));
        g.fillRoundedRectangle(inset.toFloat(), 6.0f);
        g.setColour(kParchmentLight.withAlpha(0.22f));
        g.drawRoundedRectangle(inset.toFloat().reduced(0.5f), 6.0f, 1.0f);
    }

    // Section titles in dark ink on the washi above each inset.
    const auto titleFont = hardware().makeBoldFont(14.5f);
    const auto subTitleFont = hardware().makeMediumFont(10.0f);
    drawCentredText(g, titleFont, kInkDark, "I. THE REGISTRATION NOTCH", 90, 94, 267, 19);
    drawCentredText(g, subTitleFont, kInkDark, "PRE-DELAY & EARLY REFLECTIONS", 90, 114, 267, 15);
    drawCentredText(g, titleFont, kInkDark, "II. BOKASHI IN CODE", 367, 94, 266, 19);
    drawCentredText(g, subTitleFont, kInkDark, "DIFFUSER & SIXTEEN-BLOCK FDN", 367, 114, 266, 15);
    drawCentredText(g, titleFont, kInkDark, "III. ABSORBENCY OF PAPER", 644, 94, 265, 19);
    drawCentredText(g, subTitleFont, kInkDark, "DAMPING & TEXTURE", 644, 114, 265, 15);

    // II. FDN x16 honeycomb diagram (16 cells), as in layout.png.
    {
        const float centreX = 566.0f;
        const float radius = 17.0f;
        const float stepX = radius * 1.732f;
        g.setColour(kParchmentLight.withAlpha(0.85f));
        for (int row = 0; row < 4; ++row)
        {
            const float rowOffset = (row % 2 == 0) ? 0.0f : stepX * 0.5f;
            for (int col = 0; col < 4; ++col)
            {
                const float cx = centreX - 1.5f * stepX + static_cast<float>(col) * stepX
                                 + rowOffset - stepX * 0.25f;
                const float cy = 240.0f + static_cast<float>(row) * 34.0f;
                drawHexCell(g, cx, cy, radius);
            }
        }
        drawCentredText(g, hardware().makeMediumFont(11.0f), kParchmentLight.withAlpha(0.9f),
                        "FDN x16", 508, 368, 116, 16);
    }

    // I. Edge fader end labels.
    drawCentredText(g, hardware().makeMediumFont(11.0f), kParchmentLight, "EDGE", 102, 452, 44, 24);
    drawCentredText(g, hardware().makeMediumFont(11.0f), kParchmentLight, "SOFT", 322, 452, 28, 24);

    // III. Damping fader labels + modulation/mix captions.
    const auto labelFont = hardware().makeBoldFont(11.5f);
    drawCentredText(g, labelFont, kParchmentLight, "DAMPING", 654, 158, 245, 16);
    drawCentredText(g, labelFont, kParchmentLight, "HIGH", 658, 188, 38, 22);
    drawCentredText(g, labelFont, kParchmentLight, "MID", 658, 222, 38, 22);
    drawCentredText(g, labelFont, kParchmentLight, "LOW", 658, 256, 38, 22);
    drawCentredText(g, hardware().makeBoldFont(11.0f), kParchmentLight, "MODULATION", 776, 292, 123, 16);
    drawCentredText(g, hardware().makeBoldFont(11.0f), kParchmentLight, "MIX", 762, 436, 28, 16);

    // Bottom strip title in dark ink on washi, left of the card strip.
    drawCentredText(g, hardware().makeBoldFont(12.5f), kInkDark, "THE TWELVE CARDS", 88, 526, 108, 16);
    drawCentredText(g, hardware().makeMediumFont(10.5f), kInkDark, "MACRO-TOPOLOGY", 88, 546, 108, 14);
    drawCentredText(g, hardware().makeMediumFont(10.5f), kInkDark, "MORPHING", 88, 562, 108, 14);
    g.setColour(kVermilion);
    g.fillRect(124, 582, 36, 2);

    // Footer line on the thin washi strip.
    drawCentredText(g, hardware().makeMediumFont(10.5f), kInkDark.withAlpha(0.8f),
                    "YOIN - THE LINGERING RESONANCE AFTER THE BELL STOPS MOVING",
                    0, 634, 1000, 16);

    hardware().drawLevelCell(g, meterBounds, displayLevel, "LEVEL");
}

void YoinReverbEditor::resized()
{
    BasePluginEditor::resized();
}

void YoinReverbEditor::syncControlsFromParameters()
{
    edgeFader.syncFromParam();
    dampHighFader.syncFromParam();
    dampMidFader.syncFromParam();
    dampLowFader.syncFromParam();
    cardStrip.setSelectedIndex(processorRef.cardParam->getIndex());
}

void YoinReverbEditor::refreshMeters()
{
    // Runs on the message thread (the base editor's 30 Hz timer); the
    // processor side is a single relaxed atomic store per block.
    const float peak = processorRef.getDisplayPeak();
    const float level01 = juce::jlimit(0.0f, 1.0f, peak * 0.5f); // full bar at +6 dBFS
    displayLevel = juce::jmax(level01, displayLevel * 0.85f);

    if (std::abs(displayLevel - lastPaintedLevel) > 0.002f)
    {
        lastPaintedLevel = displayLevel;
        repaint(meterBounds.expanded(2.0f).toNearestInt());
    }

    syncControlsFromParameters();
}
