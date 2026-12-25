#include "XenomorphDelayEditor.h"
#include <cmath>

namespace
{
constexpr float kTwoPi = 6.28318530717958647692f;

void drawRibbedHose(juce::Graphics& g,
                    juce::Point<float> p0,
                    juce::Point<float> c1,
                    juce::Point<float> c2,
                    juce::Point<float> p1,
                    float thickness,
                    float alpha)
{
    juce::Path path;
    path.startNewSubPath(p0);
    path.cubicTo(c1, c2, p1);

    // Deep ambient occlusion shadow underneath hose
    g.setColour(juce::Colour::fromFloatRGBA(0.02f, 0.02f, 0.02f, alpha * 0.85f));
    g.strokePath(path, juce::PathStrokeType(thickness + 7.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Oiled obsidian base tube
    g.setColour(juce::Colour::fromFloatRGBA(0.11f, 0.12f, 0.11f, alpha));
    g.strokePath(path, juce::PathStrokeType(thickness + 2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Wet bone-metal inner core
    g.setColour(juce::Colour::fromFloatRGBA(0.32f, 0.31f, 0.28f, alpha * 0.9f));
    g.strokePath(path, juce::PathStrokeType(thickness * 0.72f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Segmented trachea rings along the cubic Bezier
    const float approxLen = p0.getDistanceFrom(c1) + c1.getDistanceFrom(c2) + c2.getDistanceFrom(p1);
    const int rings = juce::jmax(6, static_cast<int>(approxLen / 7.5f));
    for (int i = 0; i <= rings; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(rings);
        const float u = 1.0f - t;
        const float x = u * u * u * p0.x + 3.0f * u * u * t * c1.x + 3.0f * u * t * t * c2.x + t * t * t * p1.x;
        const float y = u * u * u * p0.y + 3.0f * u * u * t * c1.y + 3.0f * u * t * t * c2.y + t * t * t * p1.y;

        const float dx = 3.0f * u * u * (c1.x - p0.x) + 6.0f * u * t * (c2.x - c1.x) + 3.0f * t * t * (p1.x - c2.x);
        const float dy = 3.0f * u * u * (c1.y - p0.y) + 6.0f * u * t * (c2.y - c1.y) + 3.0f * t * t * (p1.y - c2.y);
        const float dLen = std::max(0.001f, std::hypot(dx, dy));
        const float nx = -dy / dLen;
        const float ny = dx / dLen;

        const float half = thickness * 0.52f;
        g.setColour(juce::Colour::fromFloatRGBA(0.05f, 0.05f, 0.05f, alpha * 0.8f));
        g.drawLine(x - nx * half, y - ny * half, x + nx * half, y + ny * half, 1.5f);

        g.setColour(juce::Colour::fromFloatRGBA(0.76f, 0.74f, 0.66f, alpha * 0.48f));
        g.drawLine(x - nx * (half * 0.82f) - 0.6f, y - ny * (half * 0.82f) - 0.6f,
                   x + nx * (half * 0.35f) - 0.6f, y + ny * (half * 0.35f) - 0.6f, 1.1f);
    }

    // End socket bolts
    for (const auto& pt : { p0, p1 })
    {
        g.setColour(juce::Colour::fromRGB(14, 15, 14));
        g.fillEllipse(pt.x - thickness * 0.65f, pt.y - thickness * 0.65f, thickness * 1.3f, thickness * 1.3f);
        g.setColour(juce::Colour::fromRGBA(182, 178, 160, 110));
        g.drawEllipse(pt.x - thickness * 0.65f, pt.y - thickness * 0.65f, thickness * 1.3f, thickness * 1.3f, 1.2f);
    }
}

void drawVertebra(juce::Graphics& g, float cx, float cy, float width, float height)
{
    juce::Path bone;
    const float hw = width * 0.5f;
    const float hh = height * 0.5f;
    bone.startNewSubPath(cx - hw, cy);
    bone.quadraticTo(cx - hw * 0.55f, cy - hh * 1.25f, cx, cy - hh * 0.55f);
    bone.quadraticTo(cx + hw * 0.55f, cy - hh * 1.25f, cx + hw, cy);
    bone.quadraticTo(cx + hw * 0.55f, cy + hh * 1.15f, cx, cy + hh * 0.72f);
    bone.quadraticTo(cx - hw * 0.55f, cy + hh * 1.15f, cx - hw, cy);
    bone.closeSubPath();

    juce::ColourGradient grad(
        juce::Colour::fromRGB(96, 94, 84), cx, cy - hh,
        juce::Colour::fromRGB(22, 23, 21), cx, cy + hh, false);
    g.setGradientFill(grad);
    g.fillPath(bone);

    g.setColour(juce::Colour::fromRGBA(212, 206, 186, 70));
    g.strokePath(bone, juce::PathStrokeType(1.0f));

    // Inner hollow socket
    g.setColour(juce::Colour::fromRGB(9, 10, 9));
    g.fillEllipse(cx - width * 0.14f, cy - height * 0.22f, width * 0.28f, height * 0.44f);
}

void drawCarapacePlate(juce::Graphics& g, juce::Rectangle<float> r, const juce::String& title)
{
    // Deep recessed cavity
    juce::Path frame;
    const float cut = 18.0f;
    frame.startNewSubPath(r.getX() + cut, r.getY());
    frame.lineTo(r.getRight() - cut, r.getY());
    frame.lineTo(r.getRight(), r.getY() + cut);
    frame.lineTo(r.getRight(), r.getBottom() - cut);
    frame.lineTo(r.getRight() - cut, r.getBottom());
    frame.lineTo(r.getX() + cut, r.getBottom());
    frame.lineTo(r.getX(), r.getBottom() - cut);
    frame.lineTo(r.getX(), r.getY() + cut);
    frame.closeSubPath();

    juce::ColourGradient cavityGrad(
        juce::Colour::fromRGBA(10, 11, 10, 225), r.getCentreX(), r.getY(),
        juce::Colour::fromRGBA(22, 23, 20, 215), r.getCentreX(), r.getBottom(), false);
    g.setGradientFill(cavityGrad);
    g.fillPath(frame);

    // Outer bone flange
    g.setColour(juce::Colour::fromRGBA(168, 164, 146, 95));
    g.strokePath(frame, juce::PathStrokeType(1.5f));

    // Inner shadow flange
    g.setColour(juce::Colour::fromRGBA(4, 5, 5, 190));
    juce::Path inner = frame;
    inner.applyTransform(juce::AffineTransform::scale(0.955f, 0.965f, r.getCentreX(), r.getCentreY()));
    g.strokePath(inner, juce::PathStrokeType(1.3f));

    // Skeletal side ribs inside plate
    g.setColour(juce::Colour::fromRGBA(145, 142, 126, 26));
    for (int i = 0; i < 6; ++i)
    {
        const float y = r.getY() + 48.0f + i * 38.0f;
        g.drawLine(r.getX() + 6.0f, y, r.getX() + 24.0f, y - 6.0f, 1.4f);
        g.drawLine(r.getRight() - 6.0f, y, r.getRight() - 24.0f, y - 6.0f, 1.4f);
    }

    // Corner biomech rivets
    const float inset = 13.0f;
    for (const auto& pt : {
             juce::Point<float>(r.getX() + inset, r.getY() + inset),
             juce::Point<float>(r.getRight() - inset, r.getY() + inset),
             juce::Point<float>(r.getX() + inset, r.getBottom() - inset),
             juce::Point<float>(r.getRight() - inset, r.getBottom() - inset) })
    {
        g.setColour(juce::Colour::fromRGB(16, 17, 15));
        g.fillEllipse(pt.x - 4.0f, pt.y - 4.0f, 8.0f, 8.0f);
        g.setColour(juce::Colour::fromRGBA(198, 194, 174, 120));
        g.drawEllipse(pt.x - 4.0f, pt.y - 4.0f, 8.0f, 8.0f, 1.0f);
    }

    // Etched title banner
    g.setColour(juce::Colour::fromRGBA(206, 204, 184, 210));
    g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
    g.drawText(title, r.toNearestInt().withHeight(26).translated(0, 2), juce::Justification::centred);
    g.setColour(juce::Colour::fromRGBA(162, 200, 100, 95));
    g.drawLine(r.getX() + 42.0f, r.getY() + 26.0f, r.getRight() - 42.0f, r.getY() + 26.0f, 1.0f);
}
} // namespace

GigerLookAndFeel::GigerLookAndFeel()
{
    setColour(juce::Slider::textBoxTextColourId, juce::Colour::fromRGB(214, 212, 196));
    setColour(juce::Slider::textBoxOutlineColourId, juce::Colour::fromRGBA(150, 156, 134, 80));
    setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour::fromRGB(10, 11, 10));
}

void GigerLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                        float sliderPos, float rotaryStartAngle,
                                        float rotaryEndAngle, juce::Slider&)
{
    const float radius = juce::jmin(width, height) * 0.45f;
    const float cx = x + width * 0.5f;
    const float cy = y + height * 0.5f;
    const float angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);

    // Deep skull-socket recess
    juce::ColourGradient socketGrad(
        juce::Colour::fromRGB(4, 5, 5), cx, cy - radius,
        juce::Colour::fromRGB(26, 27, 24), cx, cy + radius, false);
    g.setGradientFill(socketGrad);
    g.fillEllipse(cx - radius - 6.0f, cy - radius - 6.0f, (radius + 6.0f) * 2.0f, (radius + 6.0f) * 2.0f);

    // Subtle bone rim
    g.setColour(juce::Colour::fromRGBA(172, 168, 150, 65));
    g.drawEllipse(cx - radius - 6.0f, cy - radius - 6.0f, (radius + 6.0f) * 2.0f, (radius + 6.0f) * 2.0f, 1.1f);

    // Background track arc
    juce::Path bgArc;
    bgArc.addCentredArc(cx, cy, radius + 1.5f, radius + 1.5f, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
    g.setColour(juce::Colour::fromRGBA(68, 70, 62, 145));
    g.strokePath(bgArc, juce::PathStrokeType(2.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Active acid-bioluminescent arc
    juce::Path valArc;
    valArc.addCentredArc(cx, cy, radius + 1.5f, radius + 1.5f, 0.0f, rotaryStartAngle, angle, true);
    g.setColour(juce::Colour::fromRGB(168, 212, 108));
    g.strokePath(valArc, juce::PathStrokeType(3.1f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Sculpted chitinous outer body
    juce::ColourGradient bodyGrad(
        juce::Colour::fromRGB(84, 82, 72), cx - radius * 0.35f, cy - radius * 0.42f,
        juce::Colour::fromRGB(14, 15, 14), cx + radius * 0.45f, cy + radius * 0.55f, true);
    g.setGradientFill(bodyGrad);
    g.fillEllipse(cx - radius + 4.0f, cy - radius + 4.0f, (radius - 4.0f) * 2.0f, (radius - 4.0f) * 2.0f);

    // Rotating segmented exoskeleton teeth
    constexpr int numTeeth = 14;
    for (int i = 0; i < numTeeth; ++i)
    {
        const float a = static_cast<float>(i) * (kTwoPi / numTeeth) + angle;
        const float inner = radius - 11.0f;
        const float outer = radius - 4.0f;
        g.setColour(juce::Colour::fromRGBA(8, 9, 8, 200));
        g.drawLine(cx + std::cos(a) * inner, cy + std::sin(a) * inner,
                   cx + std::cos(a) * outer, cy + std::sin(a) * outer, 2.2f);
        g.setColour(juce::Colour::fromRGBA(205, 200, 182, 95));
        g.drawLine(cx + std::cos(a) * inner - 0.5f, cy + std::sin(a) * inner - 0.5f,
                   cx + std::cos(a) * outer - 0.5f, cy + std::sin(a) * outer - 0.5f, 1.0f);
    }

    // Inner slick dome
    juce::ColourGradient domeGrad(
        juce::Colour::fromRGB(58, 59, 52), cx - 4.0f, cy - 6.0f,
        juce::Colour::fromRGB(12, 13, 12), cx + 6.0f, cy + 8.0f, true);
    g.setGradientFill(domeGrad);
    g.fillEllipse(cx - radius * 0.48f, cy - radius * 0.48f, radius * 0.96f, radius * 0.96f);
    g.setColour(juce::Colour::fromRGBA(196, 192, 174, 85));
    g.drawEllipse(cx - radius * 0.48f, cy - radius * 0.48f, radius * 0.96f, radius * 0.96f, 1.0f);

    // Tapered bone-claw pointer
    juce::Path pointer;
    const float pLen = radius - 5.5f;
    pointer.startNewSubPath(0.0f, -pLen);
    pointer.lineTo(3.0f, -pLen * 0.42f);
    pointer.lineTo(-3.0f, -pLen * 0.42f);
    pointer.closeSubPath();
    g.setColour(juce::Colour::fromRGB(214, 244, 152));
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

    setSize(760, 448);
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
    label.setColour(juce::Label::textColourId, juce::Colour::fromRGB(204, 202, 184));
    label.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    addAndMakeVisible(label);
}

void XenomorphDelayEditor::timerCallback()
{
    const float target = processor.getOutputPeakLevel();
    smoothedMeter = smoothedMeter * 0.78f + target * 0.22f;
    pulsePhase += 0.075f;
    if (pulsePhase >= kTwoPi)
        pulsePhase -= kTwoPi;
    repaint(getWidth() / 2 - 82, 54, 164, 68);
}

void XenomorphDelayEditor::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    const float w = bounds.getWidth();
    const float h = bounds.getHeight();
    const float cx = w * 0.5f;

    // Abyssal Giger airbrush background
    juce::ColourGradient bg(
        juce::Colour::fromRGB(38, 39, 34), cx, 18.0f,
        juce::Colour::fromRGB(7, 8, 8), cx, h, false);
    g.setGradientFill(bg);
    g.fillRect(bounds);

    // Subtle side vignette
    juce::ColourGradient vig(
        juce::Colour::fromFloatRGBA(0.0f, 0.0f, 0.0f, 0.0f), cx, h * 0.5f,
        juce::Colour::fromFloatRGBA(0.0f, 0.0f, 0.0f, 0.72f), 0.0f, h * 0.5f, true);
    g.setGradientFill(vig);
    g.fillRect(bounds);

    // Layered rib-cage arcs across the entire backplane
    for (int i = 0; i < 18; ++i)
    {
        const float y = 20.0f + i * 24.0f;
        const float arch = 24.0f + std::sin(i * 0.35f) * 16.0f;
        juce::Path rib;
        rib.startNewSubPath(10.0f, y);
        rib.cubicTo(w * 0.28f, y - arch, w * 0.72f, y - arch, w - 10.0f, y);

        g.setColour(juce::Colour::fromRGBA(8, 9, 8, 130));
        g.strokePath(rib, juce::PathStrokeType(5.5f));
        g.setColour(juce::Colour::fromRGBA(170, 166, 146, 26));
        g.strokePath(rib, juce::PathStrokeType(1.6f));
    }

    // Central articulated spine column behind everything
    for (int i = 0; i < 11; ++i)
    {
        const float vy = 32.0f + i * 38.0f;
        const float vw = 68.0f - std::abs(i - 4.0f) * 4.5f;
        drawVertebra(g, cx, vy, vw, 26.0f);
    }

    // Curved xenomorph cranial crest flanking the title
    juce::Path leftCrest, rightCrest;
    leftCrest.startNewSubPath(cx - 240.0f, 56.0f);
    leftCrest.cubicTo(cx - 170.0f, 8.0f, cx - 90.0f, 14.0f, cx - 32.0f, 76.0f);
    rightCrest.startNewSubPath(cx + 240.0f, 56.0f);
    rightCrest.cubicTo(cx + 170.0f, 8.0f, cx + 90.0f, 14.0f, cx + 32.0f, 76.0f);

    g.setColour(juce::Colour::fromRGBA(182, 178, 158, 70));
    g.strokePath(leftCrest, juce::PathStrokeType(2.2f));
    g.strokePath(rightCrest, juce::PathStrokeType(2.2f));

    // Organic ribbed trachea hoses connecting carapace to core
    drawRibbedHose(g, { 42.0f, 114.0f }, { 145.0f, 44.0f }, { 255.0f, 118.0f }, { cx - 56.0f, 88.0f }, 10.0f, 0.92f);
    drawRibbedHose(g, { w - 42.0f, 114.0f }, { w - 145.0f, 44.0f }, { w - 255.0f, 118.0f }, { cx + 56.0f, 88.0f }, 10.0f, 0.92f);
    drawRibbedHose(g, { 90.0f, h - 22.0f }, { 200.0f, h + 4.0f }, { 290.0f, h - 38.0f }, { cx - 44.0f, h - 18.0f }, 8.0f, 0.85f);
    drawRibbedHose(g, { w - 90.0f, h - 22.0f }, { w - 200.0f, h + 4.0f }, { w - 290.0f, h - 38.0f }, { cx + 44.0f, h - 18.0f }, 8.0f, 0.85f);

    // Sculpted outer carapace frame
    g.setColour(juce::Colour::fromRGBA(168, 166, 146, 95));
    g.drawRoundedRectangle(bounds.reduced(8.0f), 16.0f, 1.8f);
    g.setColour(juce::Colour::fromRGBA(6, 7, 6, 210));
    g.drawRoundedRectangle(bounds.reduced(11.0f), 14.0f, 1.4f);

    // Title etching
    g.setColour(juce::Colour::fromRGB(224, 222, 204));
    g.setFont(juce::Font(juce::FontOptions(25.0f, juce::Font::bold)));
    g.drawText("XENOMORPH DELAY", 0, 14, getWidth(), 30, juce::Justification::centred);

    g.setColour(juce::Colour::fromRGBA(168, 208, 108, 195));
    g.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::plain)));
    g.drawText("BIOMECHANICAL  FEEDBACK  ORGANISM", 0, 40, getWidth(), 16, juce::Justification::centred);

    // Animated central biomechanical iris / core meter
    const float coreCy = 86.0f;
    const float pulse = 0.5f + 0.5f * std::sin(pulsePhase);
    const float meter = juce::jmin(smoothedMeter, 1.2f);
    const float glowR = 22.0f + meter * 30.0f + pulse * 4.0f;

    juce::ColourGradient coreGlow(
        juce::Colour::fromFloatRGBA(0.66f, 0.86f, 0.42f, 0.40f + 0.35f * meter),
        cx, coreCy,
        juce::Colour::fromFloatRGBA(0.0f, 0.0f, 0.0f, 0.0f),
        cx + glowR, coreCy + glowR * 0.65f, true);
    g.setGradientFill(coreGlow);
    g.fillEllipse(cx - glowR, coreCy - glowR * 0.58f, glowR * 2.0f, glowR * 1.16f);

    // Outer bone aperture ring
    g.setColour(juce::Colour::fromRGB(14, 15, 14));
    g.fillEllipse(cx - 46.0f, coreCy - 18.0f, 92.0f, 36.0f);
    g.setColour(juce::Colour::fromRGBA(192, 188, 168, 130));
    g.drawEllipse(cx - 46.0f, coreCy - 18.0f, 92.0f, 36.0f, 1.6f);

    // Counter-rotating organic inner ring segments
    g.setColour(juce::Colour::fromRGB(168, 212, 108));
    const float irisRx = 26.0f + meter * 12.0f;
    const float irisRy = 10.0f + meter * 4.5f;
    g.drawEllipse(cx - irisRx, coreCy - irisRy, irisRx * 2.0f, irisRy * 2.0f, 1.5f);

    for (int i = 0; i < 8; ++i)
    {
        const float a = static_cast<float>(i) * (kTwoPi / 8.0f) + pulsePhase * 0.4f;
        const float px = cx + std::cos(a) * 34.0f;
        const float py = coreCy + std::sin(a) * 13.0f;
        g.setColour(juce::Colour::fromRGBA(198, 228, 142, 140));
        g.fillEllipse(px - 1.8f, py - 1.8f, 3.6f, 3.6f);
    }

    // Three sculpted carapace control plates
    drawCarapacePlate(g, { 24.0f, 126.0f, 224.0f, 290.0f }, "TIME & LOOP");
    drawCarapacePlate(g, { 268.0f, 126.0f, 224.0f, 290.0f }, "BIOMECH");
    drawCarapacePlate(g, { 512.0f, 126.0f, 224.0f, 290.0f }, "TONE & OUT");
}

void XenomorphDelayEditor::resized()
{
    auto placeKnob = [](juce::Slider& s, juce::Label& l, int cx, int topY, int size)
    {
        l.setBounds(cx - 56, topY, 112, 18);
        s.setBounds(cx - size / 2, topY + 18, size, size + 18);
    };

    // Left plate: TIME & LOOP
    placeKnob(timeSlider, timeLabel, 84, 160, 86);
    placeKnob(feedbackSlider, feedbackLabel, 188, 160, 86);
    placeKnob(dampingSlider, dampingLabel, 136, 288, 86);

    // Center plate: BIOMECH
    placeKnob(bioWarpSlider, bioWarpLabel, 328, 160, 86);
    placeKnob(exoSlider, exoLabel, 432, 160, 86);
    placeKnob(acidSlider, acidLabel, 380, 288, 86);

    // Right plate: TONE & OUT
    placeKnob(spreadSlider, spreadLabel, 624, 160, 86);
    placeKnob(mixSlider, mixLabel, 624, 288, 86);
}
