#include "GigerDelayEditor.h"
#include "PluginProcessor.h"

namespace
{
constexpr int kEditorWidth = 648;
constexpr int kEditorHeight = 428;
constexpr int kColumnWidth = 144;
constexpr int kColumnGap = 12;
constexpr int kColumnX0 = 18;
constexpr int kRow1Y = 60;
constexpr int kRow2Y = 220;
constexpr int kRowHeight = 148;

const juce::Colour kBone { 0xFFC9BFA5 };
const juce::Colour kBoneDark { 0xFF4A463C };
const juce::Colour kTubeDark { 0xFF0C0C0B };

int columnX(int column)
{
    return kColumnX0 + column * (kColumnWidth + kColumnGap);
}
} // namespace

GigerDelayEditor::GigerDelayEditor(PluginProcessor& processor)
    : BasePluginEditor(processor, CustomPanel {}),
      audioProcessor(processor)
{
    const auto place = [this, &processor](const juce::String& id, const juce::String& label,
                                          juce::Rectangle<int> bounds, Knob style)
    {
        if (auto* parameter = processor.parameters.getParameter(id))
            placeControl(*parameter, label, bounds, style);
    };

    place("time", "Time", { columnX(0), kRow1Y, kColumnWidth, kRowHeight }, Knob::PointerIvory);
    place("feedback", "Feedback", { columnX(1), kRow1Y, kColumnWidth, kRowHeight }, Knob::PointerIvory);
    place("damping", "Damping", { columnX(2), kRow1Y, kColumnWidth, kRowHeight }, Knob::PointerIvory);
    place("mix", "Mix", { columnX(3), kRow1Y, kColumnWidth, kRowHeight }, Knob::PointerIvory);

    place("wobble", "Wobble", { columnX(0), kRow2Y, kColumnWidth, kRowHeight }, Knob::FlutedSilver);
    place("grind", "Grind", { columnX(1), kRow2Y, kColumnWidth, kRowHeight }, Knob::FlutedSilver);
    place("slice", "Slice", { columnX(2), kRow2Y, kColumnWidth, kRowHeight }, Knob::FlutedSilver);
    place("taps", "Taps", { columnX(3), kRow2Y, kColumnWidth, kRowHeight }, Knob::PointerIvory);

    setSize(kEditorWidth, kEditorHeight);
}

GigerDelayEditor::~GigerDelayEditor() = default;

juce::Rectangle<int> GigerDelayEditor::meterBounds(int width, int height)
{
    constexpr int meterWidth = 240;
    constexpr int meterHeight = 34;
    return { (width - meterWidth) / 2, height - 50, meterWidth, meterHeight };
}

void GigerDelayEditor::paint(juce::Graphics& g)
{
    // Shared brushed panel, header and preset bar first; controls are children
    // and paint above this artwork.
    BasePluginEditor::paint(g);
    drawArtwork(g);
    hardware().drawLevelCell(g, meterBounds(getWidth(), getHeight()).toFloat(),
                             juce::jlimit(0.0f, 1.0f, smoothedLevel), "LEVEL");
}

void GigerDelayEditor::drawArtwork(juce::Graphics& g)
{
    const float w = static_cast<float>(getWidth());
    const float h = static_cast<float>(getHeight());
    const float centreX = w * 0.5f;

    // Ribs curving out from the central spine, mirrored on each side. Drawn
    // below the header, translucent so the shared panel texture shows through.
    juce::Path ribs;
    for (int rib = 0; rib < 5; ++rib)
    {
        const float y = 76.0f + static_cast<float>(rib) * 62.0f;
        for (const float side : { -1.0f, 1.0f })
        {
            ribs.startNewSubPath(centreX, y);
            ribs.cubicTo(centreX + side * 60.0f, y - 14.0f,
                         centreX + side * 190.0f, y + 10.0f,
                         centreX + side * 296.0f, y + 52.0f);
        }
    }
    g.setColour(kBone.withAlpha(0.06f));
    g.strokePath(ribs, juce::PathStrokeType(6.0f));
    g.setColour(kBone.withAlpha(0.13f));
    g.strokePath(ribs, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Vertebrae along the spine between the control rows.
    for (int vertebra = 0; vertebra < 5; ++vertebra)
    {
        const float y = 84.0f + static_cast<float>(vertebra) * 62.0f;
        juce::ColourGradient bone(kBone.withAlpha(0.20f), centreX, y - 7.0f,
                                  kBoneDark.withAlpha(0.08f), centreX, y + 7.0f, false);
        g.setGradientFill(bone);
        g.fillRoundedRectangle(juce::Rectangle<float>(20.0f, 12.0f).withCentre({ centreX, y }), 5.0f);
    }

    // Hydraulic base pipes with a bone highlight.
    for (const float pipeY : { h - 58.0f, h - 47.0f })
    {
        juce::Path pipe;
        pipe.startNewSubPath(-8.0f, pipeY);
        pipe.cubicTo(w * 0.25f, pipeY - 7.0f, w * 0.4f, pipeY + 6.0f, w * 0.55f, pipeY - 2.0f);
        pipe.cubicTo(w * 0.75f, pipeY - 9.0f, w * 0.9f, pipeY + 5.0f, w + 8.0f, pipeY - 3.0f);

        g.setColour(kTubeDark.withAlpha(0.75f));
        g.strokePath(pipe, juce::PathStrokeType(7.0f));
        g.setColour(kBone.withAlpha(0.22f));
        g.strokePath(pipe, juce::PathStrokeType(1.5f), juce::AffineTransform::translation(0.0f, -2.0f));
    }

    // Panel screws in the corners below the header.
    hardware().drawScrew(g, 13.0f, 55.0f, 4.5f);
    hardware().drawScrew(g, w - 13.0f, 55.0f, 4.5f);
    hardware().drawScrew(g, 13.0f, h - 13.0f, 4.5f);
    hardware().drawScrew(g, w - 13.0f, h - 13.0f, 4.5f);
}

void GigerDelayEditor::resized()
{
    BasePluginEditor::resized();
}

void GigerDelayEditor::refreshMeters()
{
    // Runs on the message thread (30 Hz timer in BasePluginEditor); the peak
    // arrives through the processor's relaxed atomic.
    const float level = audioProcessor.getOutputPeakLevel();
    smoothedLevel = juce::jmax(level, smoothedLevel * 0.92f);
    repaint(meterBounds(getWidth(), getHeight()));
}
