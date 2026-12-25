#include "PluginEditor.h"
#include <cmath>

namespace
{
constexpr float kTwoPi = 6.28318530717958647692f;

void drawRibbedTube(juce::Graphics& g, juce::Point<float> start, juce::Point<float> end, float thickness, float alpha)
{
    const float dx = end.x - start.x;
    const float dy = end.y - start.y;
    const float len = std::hypot(dx, dy);
    if (len < 1.0f)
        return;

    juce::Path base;
    base.startNewSubPath(start);
    base.quadraticTo((start.x + end.x) * 0.5f, (start.y + end.y) * 0.5f - 18.0f, end.x, end.y);

    g.setColour(juce::Colour::fromFloatRGBA(0.05f, 0.05f, 0.06f, alpha));
    g.strokePath(base, juce::PathStrokeType(thickness + 4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    g.setColour(juce::Colour::fromFloatRGBA(0.28f, 0.27f, 0.25f, alpha * 0.85f));
    g.strokePath(base, juce::PathStrokeType(thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    g.setColour(juce::Colour::fromFloatRGBA(0.68f, 0.67f, 0.60f, alpha * 0.35f));
    const int ribs = juce::jmax(4, static_cast<int>(len / 14.0f));
    for (int i = 1; i < ribs; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(ribs);
        const float cx = (1.0f - t) * (1.0f - t) * start.x
                       + 2.0f * (1.0f - t) * t * ((start.x + end.x) * 0.5f)
                       + t * t * end.x;
        const float cy = (1.0f - t) * (1.0f - t) * start.y
                       + 2.0f * (1.0f - t) * t * ((start.y + end.y) * 0.5f - 18.0f)
                       + t * t * end.y;
        g.drawEllipse(cx - thickness * 0.48f, cy - thickness * 0.48f, thickness * 0.96f, thickness * 0.96f, 1.2f);
    }
}
} // namespace

GigerLookAndFeel::GigerLookAndFeel()
{
    setColour(juce::Slider::textBoxTextColourId, juce::Colour::fromRGB(205, 206, 190));
    setColour(juce::Slider::textBoxOutlineColourId, juce::Colour::fromRGBA(130, 142, 118, 60));
    setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour::fromRGB(14, 15, 14));
}

void GigerLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                        float sliderPos, float rotaryStartAngle,
                                        float rotaryEndAngle, juce::Slider&)
{
    const float radius = juce::jmin(width, height) * 0.46f;
    const float cx = x + width * 0.5f;
    const float cy = y + height * 0.5f;
    const float angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);

    // Outer recessed bone socket
    g.setColour(juce::Colour::fromRGB(8, 9, 9));
    g.fillEllipse(cx - radius - 4.0f, cy - radius - 4.0f, (radius + 4.0f) * 2.0f, (radius + 4.0f) * 2.0f);

    // Background arc
    juce::Path bgArc;
    bgArc.addCentredArc(cx, cy, radius + 1.5f, radius + 1.5f, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
    g.setColour(juce::Colour::fromRGBA(70, 72, 64, 130));
    g.strokePath(bgArc, juce::PathStrokeType(3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Active acid-bone arc
    juce::Path valArc;
    valArc.addCentredArc(cx, cy, radius + 1.5f, radius + 1.5f, 0.0f, rotaryStartAngle, angle, true);
    g.setColour(juce::Colour::fromRGB(168, 212, 112));
    g.strokePath(valArc, juce::PathStrokeType(3.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Chitinous ribbed knob body
    juce::ColourGradient bodyGrad(
        juce::Colour::fromRGB(68, 69, 62), cx - radius * 0.3f, cy - radius * 0.4f,
        juce::Colour::fromRGB(16, 17, 16), cx + radius * 0.5f, cy + radius * 0.6f, true);
    g.setGradientFill(bodyGrad);
    g.fillEllipse(cx - radius + 4.0f, cy - radius + 4.0f, (radius - 4.0f) * 2.0f, (radius - 4.0f) * 2.0f);

    // Rib notches around the perimeter
    g.setColour(juce::Colour::fromRGBA(210, 208, 190, 55));
    constexpr int numNotches = 12;
    for (int i = 0; i < numNotches; ++i)
    {
        const float a = static_cast<float>(i) * (kTwoPi / numNotches) + angle * 0.25f;
        const float inner = radius - 10.0f;
        const float outer = radius - 4.5f;
        g.drawLine(cx + std::cos(a) * inner, cy + std::sin(a) * inner,
                   cx + std::cos(a) * outer, cy + std::sin(a) * outer, 1.1f);
    }

    // Center cap
    g.setColour(juce::Colour::fromRGB(28, 29, 26));
    g.fillEllipse(cx - radius * 0.42f, cy - radius * 0.42f, radius * 0.84f, radius * 0.84f);
    g.setColour(juce::Colour::fromRGBA(190, 190, 172, 90));
    g.drawEllipse(cx - radius * 0.42f, cy - radius * 0.42f, radius * 0.84f, radius * 0.84f, 1.0f);

    // Glowing indicator needle
    juce::Path pointer;
    const float pLen = radius - 7.0f;
    pointer.addRoundedRectangle(-1.8f, -pLen, 3.6f, pLen * 0.62f, 1.5f);
    g.setColour(juce::Colour::fromRGB(205, 240, 145));
    g.fillPath(pointer, juce::AffineTransform::rotation(angle).translated(cx, cy));
}

XenomorphDelayEditor::XenomorphDelayEditor(XenomorphDelayProcessor& p)
    : AudioProcessorEditor(&p), processor(p)
{
    setLookAndFeel(&lookAndFeel);

    setupKnob(timeSlider, timeLabel, "TIME", " ms");
    setupKnob(feedbackSlider, feedbackLabel, "FEEDBACK", " %");
    setupKnob(dampingSlider, dampingLabel, "DAMPING", " Hz");
    setupKnob(bioWarpSlider, bioWarpLabel, "BIO-WARP", " %");
    setupKnob(exoSlider, exoLabel, "EXOSKELETON", " %");
    setupKnob(acidSlider, acidLabel, "ACID", " %");
    setupKnob(spreadSlider, spreadLabel, "SPREAD", " %");
    setupKnob(mixSlider, mixLabel, "MIX", " %");

    timeAttachment = std::make_unique<SliderAttachment>(processor.parameters, "time", timeSlider);
    feedbackAttachment = std::make_unique<SliderAttachment>(processor.parameters, "feedback", feedbackSlider);
    dampingAttachment = std::make_unique<SliderAttachment>(processor.parameters, "damping", dampingSlider);
    bioWarpAttachment = std::make_unique<SliderAttachment>(processor.parameters, "biowarp", bioWarpSlider);
    exoAttachment = std::make_unique<SliderAttachment>(processor.parameters, "exo", exoSlider);
    acidAttachment = std::make_unique<SliderAttachment>(processor.parameters, "acid", acidSlider);
    spreadAttachment = std::make_unique<SliderAttachment>(processor.parameters, "spread", spreadSlider);
    mixAttachment = std::make_unique<SliderAttachment>(processor.parameters, "mix", mixSlider);

    setSize(760, 440);
    startTimerHz(30);
}

XenomorphDelayEditor::~XenomorphDelayEditor()
{
    stopTimer();
    setLookAndFeel(nullptr);
}

void XenomorphDelayEditor::setupKnob(juce::Slider& slider, juce::Label& label,
                                     const juce::String& name, const juce::String& suffix)
{
    slider.setSliderStyle(juce::Slider::RotaryVerticalDrag);
    slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 78, 18);
    slider.setTextValueSuffix(suffix);
    addAndMakeVisible(slider);

    label.setText(name, juce::dontSendNotification);
    label.setJustificationType(juce::Justification::centred);
    label.setColour(juce::Label::textColourId, juce::Colour::fromRGB(196, 198, 180));
    label.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
    addAndMakeVisible(label);
}

void XenomorphDelayEditor::timerCallback()
{
    const float target = processor.getOutputPeakLevel();
    smoothedMeter = smoothedMeter * 0.78f + target * 0.22f;
    pulsePhase += 0.08f;
    if (pulsePhase >= kTwoPi)
        pulsePhase -= kTwoPi;
    repaint(getWidth() / 2 - 70, 52, 140, 62);
}

void XenomorphDelayEditor::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    const float w = bounds.getWidth();
    const float h = bounds.getHeight();

    // Dark obsidian airbrushed background
    juce::ColourGradient bg(
        juce::Colour::fromRGB(30, 32, 29), w * 0.5f, 0.0f,
        juce::Colour::fromRGB(10, 11, 10), w * 0.5f, h, false);
    g.setGradientFill(bg);
    g.fillRect(bounds);

    // Subtle vertical spine ribs behind controls
    g.setColour(juce::Colour::fromRGBA(165, 165, 150, 16));
    for (int i = 0; i < 16; ++i)
    {
        const float y = 26.0f + i * 26.0f;
        const float curve = std::sin(i * 0.45f) * 18.0f;
        juce::Path rib;
        rib.startNewSubPath(16.0f, y);
        rib.quadraticTo(w * 0.5f, y + curve, w - 16.0f, y);
        g.strokePath(rib, juce::PathStrokeType(2.2f));
    }

    // Symmetrical biomechanical conduit tubes
    drawRibbedTube(g, { 70.0f, 120.0f }, { w * 0.5f, 84.0f }, 8.0f, 0.75f);
    drawRibbedTube(g, { w - 70.0f, 120.0f }, { w * 0.5f, 84.0f }, 8.0f, 0.75f);
    drawRibbedTube(g, { 110.0f, h - 38.0f }, { w * 0.5f, h - 18.0f }, 6.0f, 0.65f);
    drawRibbedTube(g, { w - 110.0f, h - 38.0f }, { w * 0.5f, h - 18.0f }, 6.0f, 0.65f);

    // Outer carapace border
    g.setColour(juce::Colour::fromRGBA(142, 148, 126, 75));
    g.drawRoundedRectangle(bounds.reduced(8.0f), 14.0f, 1.5f);

    // Header title
    g.setColour(juce::Colour::fromRGB(218, 222, 200));
    g.setFont(juce::Font(juce::FontOptions(24.0f, juce::Font::bold)));
    g.drawText("XENOMORPH DELAY", 0, 18, getWidth(), 30, juce::Justification::centred);

    g.setColour(juce::Colour::fromRGBA(158, 198, 108, 185));
    g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::plain)));
    g.drawText("BIOMECHANICAL FEEDBACK ARCHITECTURE", 0, 44, getWidth(), 16, juce::Justification::centred);

    // Pulsing central biomechanical core meter
    const float coreCx = w * 0.5f;
    const float coreCy = 84.0f;
    const float pulse = 0.5f + 0.5f * std::sin(pulsePhase);
    const float glowRadius = 16.0f + juce::jmin(smoothedMeter * 28.0f, 28.0f) + pulse * 3.0f;

    juce::ColourGradient coreGlow(
        juce::Colour::fromFloatRGBA(0.66f, 0.85f, 0.42f, 0.42f + 0.35f * juce::jmin(smoothedMeter, 1.0f)),
        coreCx, coreCy,
        juce::Colour::fromFloatRGBA(0.0f, 0.0f, 0.0f, 0.0f),
        coreCx + glowRadius, coreCy + glowRadius, true);
    g.setGradientFill(coreGlow);
    g.fillEllipse(coreCx - glowRadius, coreCy - glowRadius * 0.55f, glowRadius * 2.0f, glowRadius * 1.1f);

    g.setColour(juce::Colour::fromRGB(168, 212, 112));
    g.drawEllipse(coreCx - 24.0f, coreCy - 11.0f, 48.0f, 22.0f, 1.4f);

    // Recessed section plates
    auto drawPlate = [&](juce::Rectangle<float> r, const juce::String& title)
    {
        g.setColour(juce::Colour::fromRGBA(12, 13, 12, 175));
        g.fillRoundedRectangle(r, 10.0f);
        g.setColour(juce::Colour::fromRGBA(138, 144, 124, 80));
        g.drawRoundedRectangle(r, 10.0f, 1.1f);

        g.setColour(juce::Colour::fromRGBA(168, 182, 146, 170));
        g.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
        g.drawText(title, r.toNearestInt().withHeight(20), juce::Justification::centred);
    };

    drawPlate({ 24.0f, 122.0f, 224.0f, 286.0f }, "TIME & LOOP");
    drawPlate({ 268.0f, 122.0f, 224.0f, 286.0f }, "BIOMECH");
    drawPlate({ 512.0f, 122.0f, 224.0f, 286.0f }, "TONE & OUT");
}

void XenomorphDelayEditor::resized()
{
    auto placeKnob = [](juce::Slider& s, juce::Label& l, int cx, int topY, int size)
    {
        l.setBounds(cx - 56, topY, 112, 18);
        s.setBounds(cx - size / 2, topY + 18, size, size + 18);
    };

    // Left plate: TIME & LOOP
    placeKnob(timeSlider, timeLabel, 84, 154, 86);
    placeKnob(feedbackSlider, feedbackLabel, 188, 154, 86);
    placeKnob(dampingSlider, dampingLabel, 136, 282, 86);

    // Center plate: BIOMECH
    placeKnob(bioWarpSlider, bioWarpLabel, 328, 154, 86);
    placeKnob(exoSlider, exoLabel, 432, 154, 86);
    placeKnob(acidSlider, acidLabel, 380, 282, 86);

    // Right plate: TONE & OUT
    placeKnob(spreadSlider, spreadLabel, 624, 154, 86);
    placeKnob(mixSlider, mixLabel, 624, 282, 86);
}
