#include "OssuaryDelayEditor.h"
#include "PluginProcessor.h"
#include <cmath>

namespace
{
const juce::Colour kBoneDark { 0xFF2B2822 };
const juce::Colour kBoneLight { 0xFFC9BFA6 };
const juce::Colour kEngrave { 0xFF8A8378 };
const juce::Colour kPhosphor { 0xFFA8BFA5 };

} // namespace

OssuaryDelayEditor::OssuaryDelayEditor(PluginProcessor& processor)
    : BasePluginEditor(processor, CustomPanel {}), processorRef(processor)
{
    using Knob = HardwareLookAndFeel::Knob;

    placeControl(*processorRef.timeParam, "TIME", { 30, 76, 140, 140 }, Knob::FlutedSilver);

    const SwitchSpec syncSpec { "sync", Type::Latch, Finish::Brick };
    placeControl(*processorRef.syncParam, "SYNC", { 178, 76, 74, 140 }, Knob::Standard, &syncSpec);

    placeControl(*processorRef.divisionParam, "DIVISION", { 30, 228, 104, 104 }, Knob::PointerIvory);
    placeControl(*processorRef.feedbackParam, "FEEDBACK", { 148, 228, 104, 104 }, Knob::PointerIvory);
    placeControl(*processorRef.mixParam, "MIX", { 30, 344, 222, 104 }, Knob::PointerIvory);

    placeControl(*processorRef.warpParam, "WARP", { 282, 76, 104, 104 }, Knob::PointerBrown);
    placeControl(*processorRef.rateParam, "RATE", { 400, 76, 104, 104 }, Knob::PointerBrown);
    placeControl(*processorRef.grindParam, "GRIND", { 282, 244, 104, 104 }, Knob::PointerBlack);
    placeControl(*processorRef.sliceParam, "SLICE", { 400, 244, 104, 104 }, Knob::PointerBlack);

    placeControl(*processorRef.lpfParam, "LPF", { 548, 76, 148, 148 }, Knob::FlutedSilver);
    placeControl(*processorRef.outputParam, "OUTPUT", { 548, 244, 148, 104 }, Knob::SilverRed);

    setSize(726, 456);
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

    hardware().drawSectionTitle(g, "DELAY", 30, 52, 222, 20);
    hardware().drawSectionTitle(g, "MUTATION", 282, 52, 222, 20);
    hardware().drawSectionTitle(g, "OUTPUT", 534, 52, 162, 20);

    hardware().drawScrew(g, 14.0f, 21.0f, 5.0f);
    hardware().drawScrew(g, bounds.getRight() - 14.0f, 21.0f, 5.0f);
    hardware().drawScrew(g, 14.0f, bounds.getBottom() - 14.0f, 5.0f);
    hardware().drawScrew(g, bounds.getRight() - 14.0f, bounds.getBottom() - 14.0f, 5.0f);

    hardware().drawVentGrille(g, { 534.0f, 368.0f, 162.0f, 36.0f });

    g.setColour(kEngrave);
    g.setFont(hardware().makeRegularFont(10.5f));
    g.drawText("ORGANIC FEEDBACK  ·  OSSUARY MK I", 282, 424, 222, 16, juce::Justification::centredLeft);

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
