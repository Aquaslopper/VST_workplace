#include "BiomechDelayEditor.h"
#include <cmath>

namespace GigerPalette
{
    const juce::Colour voidBg       (0xff08090a);
    const juce::Colour abyssPanel   (0xff111315);
    const juce::Colour ribLight     (0xff9c9385);
    const juce::Colour ribMid       (0xff4a4946);
    const juce::Colour ribDark      (0xff1a1b1c);
    const juce::Colour steelHi      (0xff72797c);
    const juce::Colour steelLo      (0xff262a2d);
    const juce::Colour boneText     (0xffd2cabd);
    const juce::Colour boneDim      (0xff847e73);
    const juce::Colour phosphorGlow (0xff4ea898);
    const juce::Colour phosphorDim  (0xff1e4740);
}

GigerLookAndFeel::GigerLookAndFeel()
{
    setColour (juce::Slider::textBoxTextColourId, GigerPalette::boneText);
    setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
}

void GigerLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                                         float sliderPos, float startAngle, float endAngle,
                                         juce::Slider&)
{
    const auto bounds = juce::Rectangle<float> (static_cast<float> (x), static_cast<float> (y),
                                                static_cast<float> (width), static_cast<float> (height)).reduced (4.0f);
    const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const auto centre = bounds.getCentre();
    const float angle = startAngle + sliderPos * (endAngle - startAngle);

    // Outer recessed biomechanical socket
    juce::ColourGradient socketGrad (juce::Colour (0xff040505), centre.x, centre.y - radius,
                                     juce::Colour (0xff232527), centre.x, centre.y + radius, false);
    g.setGradientFill (socketGrad);
    g.fillEllipse (centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f);

    // Track arc
    const float arcRadius = radius - 4.0f;
    juce::Path trackPath;
    trackPath.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, endAngle, true);
    g.setColour (GigerPalette::ribDark);
    g.strokePath (trackPath, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Active phosphor bio-arc
    if (sliderPos > 0.001f)
    {
        juce::Path valPath;
        valPath.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, angle, true);
        g.setColour (GigerPalette::phosphorGlow.withAlpha (0.35f));
        g.strokePath (valPath, juce::PathStrokeType (5.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (GigerPalette::phosphorGlow);
        g.strokePath (valPath, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Outer bone/steel notched dial body
    const float knobR = radius * 0.72f;
    juce::ColourGradient bodyGrad (GigerPalette::ribLight.withAlpha (0.65f), centre.x - knobR * 0.4f, centre.y - knobR * 0.8f,
                                   GigerPalette::steelLo, centre.x + knobR * 0.6f, centre.y + knobR * 0.8f, false);
    g.setGradientFill (bodyGrad);
    g.fillEllipse (centre.x - knobR, centre.y - knobR, knobR * 2.0f, knobR * 2.0f);

    // Subtle concentric rib grooves
    g.setColour (GigerPalette::voidBg.withAlpha (0.7f));
    g.drawEllipse (centre.x - knobR, centre.y - knobR, knobR * 2.0f, knobR * 2.0f, 1.4f);
    g.setColour (GigerPalette::ribLight.withAlpha (0.18f));
    g.drawEllipse (centre.x - knobR * 0.78f, centre.y - knobR * 0.78f, knobR * 1.56f, knobR * 1.56f, 0.9f);

    // Sunken obsidian core
    const float coreR = knobR * 0.54f;
    juce::ColourGradient coreGrad (juce::Colour (0xff191c1e), centre.x, centre.y - coreR,
                                   juce::Colour (0xff070809), centre.x, centre.y + coreR, false);
    g.setGradientFill (coreGrad);
    g.fillEllipse (centre.x - coreR, centre.y - coreR, coreR * 2.0f, coreR * 2.0f);

    // Sculpted pointer needle
    juce::Path needle;
    needle.startNewSubPath (centre.x + std::sin (angle) * (coreR * 0.35f),
                            centre.y - std::cos (angle) * (coreR * 0.35f));
    needle.lineTo (centre.x + std::sin (angle) * (knobR - 2.0f),
                   centre.y - std::cos (angle) * (knobR - 2.0f));
    g.setColour (GigerPalette::phosphorGlow);
    g.strokePath (needle, juce::PathStrokeType (2.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Tip glow dot
    const float tipX = centre.x + std::sin (angle) * (knobR - 2.0f);
    const float tipY = centre.y - std::cos (angle) * (knobR - 2.0f);
    g.setColour (GigerPalette::boneText);
    g.fillEllipse (tipX - 1.6f, tipY - 1.6f, 3.2f, 3.2f);
}

BiomechDelayEditor::BiomechDelayEditor (BiomechDelayAudioProcessor& processor)
    : AudioProcessorEditor (&processor), processorRef (processor)
{
    setLookAndFeel (&gigerLnf);

    setupSlot (0, processorRef.timeParam,     "TIME");
    setupSlot (1, processorRef.feedbackParam, "FEEDBACK");
    setupSlot (2, processorRef.spreadParam,   "SPREAD");

    setupSlot (3, processorRef.lpfParam,      "LPF");
    setupSlot (4, processorRef.mutateParam,   "MUTATE");
    setupSlot (5, processorRef.modRateParam,  "MOD RATE");
    setupSlot (6, processorRef.modDepthParam, "MOD DEPTH");

    setupSlot (7, processorRef.driveParam,    "DRIVE");
    setupSlot (8, processorRef.mixParam,      "MIX");
    setupSlot (9, processorRef.outputParam,   "OUTPUT");

    setSize (780, 440);
    startTimerHz (30);
}

BiomechDelayEditor::~BiomechDelayEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void BiomechDelayEditor::setupSlot (int index, juce::AudioParameterFloat* param, const juce::String& shortName)
{
    auto& slot = slots[static_cast<size_t> (index)];
    slot.param = param;

    slot.slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slot.slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    slot.slider.setRange (0.0, 1.0, 0.0001);
    slot.slider.setValue (param->getValue(), juce::dontSendNotification);
    slot.slider.onValueChange = [this, index]
    {
        auto& s = slots[static_cast<size_t> (index)];
        if (s.param != nullptr)
        {
            const float norm = static_cast<float> (s.slider.getValue());
            s.param->setValueNotifyingHost (norm);
            s.valueLabel.setText (s.param->getText (norm, 16), juce::dontSendNotification);
        }
    };
    addAndMakeVisible (slot.slider);

    slot.nameLabel.setText (shortName, juce::dontSendNotification);
    slot.nameLabel.setJustificationType (juce::Justification::centred);
    slot.nameLabel.setFont (juce::FontOptions (11.0f, juce::Font::bold));
    slot.nameLabel.setColour (juce::Label::textColourId, GigerPalette::boneDim);
    addAndMakeVisible (slot.nameLabel);

    slot.valueLabel.setText (param->getCurrentValueAsText(), juce::dontSendNotification);
    slot.valueLabel.setJustificationType (juce::Justification::centred);
    slot.valueLabel.setFont (juce::FontOptions (11.5f, juce::Font::plain));
    slot.valueLabel.setColour (juce::Label::textColourId, GigerPalette::boneText);
    addAndMakeVisible (slot.valueLabel);
}

void BiomechDelayEditor::timerCallback()
{
    for (auto& s : slots)
    {
        if (s.param == nullptr)
            continue;
        const float norm = s.param->getValue();
        if (std::abs (static_cast<float> (s.slider.getValue()) - norm) > 0.0005f)
            s.slider.setValue (norm, juce::dontSendNotification);
        s.valueLabel.setText (s.param->getText (norm, 16), juce::dontSendNotification);
    }

    const float targetMeter = processorRef.uiMeterLevel.load (std::memory_order_relaxed);
    meterSmooth = meterSmooth * 0.75f + targetMeter * 0.25f;
    lfoDisplay = processorRef.uiLfoPhase.load (std::memory_order_relaxed);
    repaint (0, 0, getWidth(), 78);
}

void BiomechDelayEditor::drawTrachealTube (juce::Graphics& g, juce::Point<float> a, juce::Point<float> b, float thickness) const
{
    g.setColour (juce::Colour (0xff050606));
    g.drawLine (a.x, a.y + 2.0f, b.x, b.y + 2.0f, thickness + 3.0f);

    juce::ColourGradient grad (GigerPalette::ribMid, a.x, a.y - thickness * 0.5f,
                               GigerPalette::ribDark, a.x, a.y + thickness * 0.5f, false);
    g.setGradientFill (grad);
    g.drawLine (a.x, a.y, b.x, b.y, thickness);

    // Segmented ring ridges
    const float dist = a.getDistanceFrom (b);
    const int segs = std::max (2, static_cast<int> (dist / 10.0f));
    for (int i = 1; i < segs; ++i)
    {
        const float t = static_cast<float> (i) / static_cast<float> (segs);
        const float px = a.x + (b.x - a.x) * t;
        const float py = a.y + (b.y - a.y) * t;
        g.setColour (GigerPalette::ribLight.withAlpha (0.28f));
        g.drawLine (px, py - thickness * 0.45f, px, py + thickness * 0.45f, 1.4f);
    }
}

void BiomechDelayEditor::drawRibcageBackdrop (juce::Graphics& g, juce::Rectangle<float> bounds) const
{
    const float cx = bounds.getCentreX();
    const float cy = bounds.getCentreY() + 20.0f;

    // Symmetrical curved bone ribs behind the panels
    for (int i = 0; i < 6; ++i)
    {
        const float yOff = -95.0f + static_cast<float> (i) * 42.0f;
        const float span = 290.0f + std::sin (static_cast<float> (i) * 0.55f) * 65.0f;
        const float droop = 32.0f + static_cast<float> (i) * 4.0f;

        juce::Path ribL, ribR;
        ribL.startNewSubPath (cx - 12.0f, cy + yOff);
        ribL.cubicTo (cx - span * 0.42f, cy + yOff - 14.0f,
                      cx - span * 0.85f, cy + yOff + droop * 0.4f,
                      cx - span, cy + yOff + droop);

        ribR.startNewSubPath (cx + 12.0f, cy + yOff);
        ribR.cubicTo (cx + span * 0.42f, cy + yOff - 14.0f,
                      cx + span * 0.85f, cy + yOff + droop * 0.4f,
                      cx + span, cy + yOff + droop);

        g.setColour (GigerPalette::ribDark.withAlpha (0.85f));
        g.strokePath (ribL, juce::PathStrokeType (12.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.strokePath (ribR, juce::PathStrokeType (12.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        g.setColour (GigerPalette::ribMid.withAlpha (0.45f));
        g.strokePath (ribL, juce::PathStrokeType (5.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.strokePath (ribR, juce::PathStrokeType (5.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        g.setColour (GigerPalette::ribLight.withAlpha (0.14f));
        g.strokePath (ribL, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.strokePath (ribR, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Central spine column
    juce::ColourGradient spineGrad (GigerPalette::ribDark, cx - 18.0f, cy,
                                    GigerPalette::ribLight.withAlpha (0.28f), cx, cy, true);
    g.setGradientFill (spineGrad);
    g.fillRoundedRectangle (cx - 12.0f, bounds.getY() + 72.0f, 24.0f, bounds.getHeight() - 96.0f, 8.0f);
    for (int v = 0; v < 9; ++v)
    {
        const float vy = bounds.getY() + 86.0f + static_cast<float> (v) * 34.0f;
        g.setColour (GigerPalette::voidBg.withAlpha (0.65f));
        g.fillRoundedRectangle (cx - 9.0f, vy, 18.0f, 7.0f, 3.0f);
    }
}

void BiomechDelayEditor::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();

    // Base obsidian radial gradient
    juce::ColourGradient bg (juce::Colour (0xff151719), bounds.getCentreX(), bounds.getCentreY() * 0.65f,
                             GigerPalette::voidBg, bounds.getCentreX(), bounds.getBottom(), true);
    g.setGradientFill (bg);
    g.fillRect (bounds);

    drawRibcageBackdrop (g, bounds);

    // Connecting tracheal tubes across the three sections
    drawTrachealTube (g, { 246.0f, 245.0f }, { 268.0f, 245.0f }, 12.0f);
    drawTrachealTube (g, { 512.0f, 245.0f }, { 534.0f, 245.0f }, 12.0f);

    // Three recessed biomechanical chambers
    auto drawChamber = [&] (juce::Rectangle<float> r, const juce::String& title)
    {
        juce::ColourGradient cg (GigerPalette::abyssPanel.withAlpha (0.92f), r.getX(), r.getY(),
                                 GigerPalette::voidBg.withAlpha (0.96f), r.getX(), r.getBottom(), false);
        g.setGradientFill (cg);
        g.fillRoundedRectangle (r, 14.0f);

        g.setColour (GigerPalette::ribMid.withAlpha (0.6f));
        g.drawRoundedRectangle (r, 14.0f, 1.5f);
        g.setColour (GigerPalette::ribLight.withAlpha (0.12f));
        g.drawRoundedRectangle (r.reduced (2.0f), 12.0f, 1.0f);

        // Corner rivets
        const float rv = 4.0f;
        const std::array<juce::Point<float>, 4> pts {
            juce::Point<float> (r.getX() + 10.0f, r.getY() + 10.0f),
            juce::Point<float> (r.getRight() - 10.0f, r.getY() + 10.0f),
            juce::Point<float> (r.getX() + 10.0f, r.getBottom() - 10.0f),
            juce::Point<float> (r.getRight() - 10.0f, r.getBottom() - 10.0f)
        };
        for (const auto& p : pts)
        {
            g.setColour (GigerPalette::voidBg);
            g.fillEllipse (p.x - rv * 0.5f, p.y - rv * 0.5f, rv, rv);
            g.setColour (GigerPalette::steelHi.withAlpha (0.55f));
            g.drawEllipse (p.x - rv * 0.5f, p.y - rv * 0.5f, rv, rv, 0.8f);
        }

        // Section engraving
        g.setColour (GigerPalette::boneDim);
        g.setFont (juce::FontOptions (11.5f, juce::Font::bold));
        g.drawText (title, r.withHeight (26.0f).translated (0.0f, 6.0f), juce::Justification::centred);

        g.setColour (GigerPalette::phosphorDim);
        g.fillRect (r.getX() + 34.0f, r.getY() + 30.0f, r.getWidth() - 68.0f, 1.2f);
    };

    drawChamber ({ 22.0f,  86.0f, 224.0f, 330.0f }, "DELAY CORE");
    drawChamber ({ 268.0f, 86.0f, 244.0f, 330.0f }, "BIOMECH MUTATION");
    drawChamber ({ 534.0f, 86.0f, 224.0f, 330.0f }, "OUTPUT");

    // Header plate
    g.setColour (GigerPalette::boneText);
    g.setFont (juce::FontOptions (26.0f, juce::Font::bold));
    g.drawText ("BIOMECH DELAY", 28, 16, 420, 34, juce::Justification::centredLeft);

    g.setColour (GigerPalette::phosphorGlow.withAlpha (0.75f));
    g.setFont (juce::FontOptions (10.5f, juce::Font::plain));
    g.drawText ("ORGANIC FEEDBACK  //  ALLPASS & RING MUTATOR", 30, 48, 420, 18, juce::Justification::centredLeft);

    // Subtle living bio-pulse meter strip on top right
    const auto meterRect = juce::Rectangle<float> (534.0f, 28.0f, 224.0f, 16.0f);
    g.setColour (juce::Colour (0xff050607));
    g.fillRoundedRectangle (meterRect, 6.0f);
    g.setColour (GigerPalette::ribMid.withAlpha (0.5f));
    g.drawRoundedRectangle (meterRect, 6.0f, 1.0f);

    const float levelNorm = juce::jlimit (0.0f, 1.0f, meterSmooth * 0.85f);
    if (levelNorm > 0.01f)
    {
        auto fillR = meterRect.reduced (2.0f).withWidth ((meterRect.getWidth() - 4.0f) * levelNorm);
        juce::ColourGradient mg (GigerPalette::phosphorDim, fillR.getX(), fillR.getY(),
                                 GigerPalette::phosphorGlow, fillR.getRight(), fillR.getY(), false);
        g.setGradientFill (mg);
        g.fillRoundedRectangle (fillR, 4.0f);
    }

    // Pulse indicator dot
    const float pulse = 0.5f + 0.5f * std::sin (lfoDisplay * 6.2831853f);
    g.setColour (GigerPalette::phosphorGlow.withAlpha (0.25f + 0.65f * pulse));
    g.fillEllipse (512.0f, 31.0f, 10.0f, 10.0f);
    g.setColour (GigerPalette::boneText.withAlpha (0.75f));
    g.fillEllipse (515.0f, 34.0f, 4.0f, 4.0f);

    // Outer metallic chassis bevel
    g.setColour (GigerPalette::ribMid.withAlpha (0.65f));
    g.drawRect (bounds.reduced (1.0f), 2.0f);
}

void BiomechDelayEditor::resized()
{
    auto placeSlot = [&] (int index, int cx, int topY, int size)
    {
        auto& s = slots[static_cast<size_t> (index)];
        s.nameLabel.setBounds  (cx - 52, topY, 104, 16);
        s.slider.setBounds     (cx - size / 2, topY + 16, size, size);
        s.valueLabel.setBounds (cx - 52, topY + 16 + size - 2, 104, 18);
    };

    // Delay Core chamber (22..246)
    placeSlot (0, 134, 130, 86); // TIME (larger centerpiece)
    placeSlot (1,  82, 266, 72); // FEEDBACK
    placeSlot (2, 186, 266, 72); // SPREAD

    // Biomech Mutation chamber (268..512)
    placeSlot (3, 332, 134, 72); // LPF
    placeSlot (4, 448, 134, 72); // MUTATE
    placeSlot (5, 332, 266, 72); // MOD RATE
    placeSlot (6, 448, 266, 72); // MOD DEPTH

    // Output chamber (534..758)
    placeSlot (7, 594, 134, 72); // DRIVE
    placeSlot (8, 698, 134, 72); // MIX
    placeSlot (9, 646, 266, 86); // OUTPUT
}
