#include "OssuaryDelayEditor.h"
#include "PluginProcessor.h"
#include <cmath>

namespace
{
const juce::Colour kBoneDark { 0xFF2B2822 };
const juce::Colour kBoneMid { 0xFF6E6759 };
const juce::Colour kBoneLight { 0xFFC9BFA6 };
const juce::Colour kEngrave { 0xFF8A8378 };
const juce::Colour kPhosphor { 0xFFA8BFA5 };

void drawTrachealTube(juce::Graphics& g, float x1, float x2, float y, float thickness)
{
    g.setColour(kBoneDark);
    g.drawLine(x1, y, x2, y, thickness);
    g.setColour(kBoneMid.withAlpha(0.55f));
    g.drawLine(x1, y - thickness * 0.5f, x2, y - thickness * 0.5f, 1.2f);
    g.setColour(kBoneDark.withAlpha(0.8f));
    const float rings = (x2 - x1) / 6.0f;
    for (float i = 0.0f; i <= rings; ++i)
    {
        const float x = x1 + i * 6.0f;
        g.drawLine(x, y - thickness * 0.55f, x, y + thickness * 0.55f, 1.4f);
    }
}
} // namespace

OssuaryDelayEditor::OssuaryDelayEditor(PluginProcessor& processor)
    : BasePluginEditor(processor, CustomPanel {}), processorRef(processor)
{
    using Knob = HardwareLookAndFeel::Knob;

    placeControl(*processorRef.timeParam, "TIME", { 30, 84, 148, 148 }, Knob::FlutedSilver);
    placeControl(*processorRef.feedbackParam, "FEEDBACK", { 30, 252, 104, 104 }, Knob::PointerIvory);
    placeControl(*processorRef.mixParam, "MIX", { 148, 252, 104, 104 }, Knob::PointerIvory);

    placeControl(*processorRef.warpParam, "WARP", { 282, 84, 104, 104 }, Knob::PointerBrown);
    placeControl(*processorRef.rateParam, "RATE", { 400, 84, 104, 104 }, Knob::PointerBrown);
    placeControl(*processorRef.grindParam, "GRIND", { 282, 252, 104, 104 }, Knob::PointerBlack);
    placeControl(*processorRef.sliceParam, "SLICE", { 400, 252, 104, 104 }, Knob::PointerBlack);

    placeControl(*processorRef.lpfParam, "LPF", { 548, 84, 148, 148 }, Knob::FlutedSilver);
    placeControl(*processorRef.outputParam, "OUTPUT", { 548, 252, 148, 104 }, Knob::SilverRed);

    setSize(726, 440);
}

void OssuaryDelayEditor::paint(juce::Graphics& g)
{
    BasePluginEditor::paint(g);

    const auto bounds = getLocalBounds().toFloat();
    const float cx = bounds.getCentreX();
    const float cy = bounds.getBottom() + 36.0f;

    // Ribcage hoops behind the controls: dark sockets with a bone highlight.
    for (int i = 0; i < 6; ++i)
    {
        const float rx = 150.0f + static_cast<float>(i) * 48.0f;
        const float ry = 118.0f + static_cast<float>(i) * 36.0f;
        const juce::Rectangle<float> hoop(cx - rx, cy - ry, rx * 2.0f, ry * 2.0f);
        g.setColour(kBoneDark.withAlpha(0.5f));
        g.drawEllipse(hoop, 5.0f);
        g.setColour(kBoneLight.withAlpha(0.09f));
        g.drawEllipse(hoop.translated(0.0f, -1.6f), 1.3f);
    }

    // Segmented spine in the gap between the first two chambers.
    const float spineX = 260.0f;
    juce::ColourGradient spineGrad(kBoneDark, spineX, 60.0f, kBoneMid.withAlpha(0.4f), spineX + 16.0f, 420.0f, false);
    g.setGradientFill(spineGrad);
    g.fillRoundedRectangle(spineX, 60.0f, 16.0f, 360.0f, 6.0f);
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    for (float y = 76.0f; y < 416.0f; y += 22.0f)
        g.drawLine(spineX + 3.0f, y, spineX + 13.0f, y, 2.0f);

    // Conduits joining the chambers at control mid-height.
    drawTrachealTube(g, 254.0f, 280.0f, 196.0f, 9.0f);
    drawTrachealTube(g, 506.0f, 546.0f, 196.0f, 9.0f);
    drawTrachealTube(g, 254.0f, 280.0f, 304.0f, 9.0f);
    drawTrachealTube(g, 506.0f, 546.0f, 304.0f, 9.0f);

    hardware().drawSectionTitle(g, "DELAY", 30, 56, 222, 20);
    hardware().drawSectionTitle(g, "MUTATION", 282, 56, 222, 20);
    hardware().drawSectionTitle(g, "OUTPUT", 534, 56, 162, 20);

    hardware().drawScrew(g, 14.0f, 21.0f, 5.0f);
    hardware().drawScrew(g, bounds.getRight() - 14.0f, 21.0f, 5.0f);
    hardware().drawScrew(g, 14.0f, bounds.getBottom() - 14.0f, 5.0f);
    hardware().drawScrew(g, bounds.getRight() - 14.0f, bounds.getBottom() - 14.0f, 5.0f);

    hardware().drawVentGrille(g, { 534.0f, 368.0f, 162.0f, 36.0f });

    g.setColour(kEngrave);
    g.setFont(hardware().makeRegularFont(10.5f));
    g.drawText("ORGANIC FEEDBACK", 34, 380, 220, 16, juce::Justification::centredLeft);
    g.setFont(hardware().makeRegularFont(9.5f));
    g.drawText("OSSUARY  ·  MK I", 34, 398, 220, 15, juce::Justification::centredLeft);

    hardware().drawLevelCell(g, meterBounds, displayLevel, "LEVEL", kPhosphor);
    hardware().drawIndicatorLamp(g, pulseLampBounds, pulseGlow > 0.5f, kPhosphor);
}

void OssuaryDelayEditor::resized()
{
    BasePluginEditor::resized();
}

void OssuaryDelayEditor::refreshMeters()
{
    // Runs on the message thread (the base editor's 30 Hz timer); the
    // processor side is a single relaxed atomic store per block.
    const float peak = processorRef.getDisplayPeak();
    const float level01 = juce::jlimit(0.0f, 1.0f, peak * 0.5f); // full bar at +6 dBFS
    displayLevel = juce::jmax(level01, displayLevel * 0.82f);

    const float phase = processorRef.getDisplayPulsePhase();
    pulseGlow = 0.5f + 0.5f * std::sin(6.283185307179586f * phase);

    if (std::abs(displayLevel - lastPaintedLevel) > 0.002f
        || std::abs(pulseGlow - lastPaintedGlow) > 0.01f)
    {
        lastPaintedLevel = displayLevel;
        lastPaintedGlow = pulseGlow;
        repaint(meterBounds.getUnion(pulseLampBounds).expanded(2.0f).toNearestInt());
    }
}
