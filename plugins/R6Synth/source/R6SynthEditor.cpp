#include "R6SynthEditor.h"
#include "R6SynthArtwork.h"
#include "R6Parameters.h"

#include <cmath>

// Layout constants shared by paint() and resized() so the painted furniture
// (ribbons, separators, meter, footer) always lines up with the controls.
namespace
{
constexpr int width = 1170;
constexpr int height = 659;
constexpr int bannerHeight = 88;
constexpr int rowTop = 126;
constexpr int rowHeight = 51;
constexpr int rowPanelHeight = 47;
constexpr int mixerX = 954;
constexpr int mixerWidth = 208;
constexpr int masterStripTop = 434;
constexpr int bottomY = 482;
constexpr int bottomHeight = 152;
constexpr int footerY = 638;

const juce::Colour goldBright { 0xffffb400 };
const juce::Colour goldPale { 0xffffdf7e };
const juce::Colour crimsonTop { 0xffff2d4d };
const juce::Colour crimsonBottom { 0xff9e0a2a };
const juce::Colour inkOutline { 0xff04070e };
const juce::Colour lcdBackground { 0xff040c1a };
const juce::Colour lcdText { 0xfff5c86e };

juce::String utf8(const char* text) { return juce::String(juce::CharPointer_UTF8(text)); }

// ---------- value formatting: every readout carries a unit ----------

juce::String formatCutoff(double value)
{
    return value >= 1000.0 ? juce::String(value / 1000.0, 2) + " kHz"
                           : juce::String(juce::roundToInt(value)) + " Hz";
}
double parseCutoff(const juce::String& text)
{
    const auto number = text.trim().getDoubleValue();
    return text.toLowerCase().containsChar('k') ? number * 1000.0 : number;
}
juce::String formatTimeMs(double value)
{
    return value >= 1000.0 ? juce::String(value / 1000.0, 2) + " s"
                           : juce::String(juce::roundToInt(value)) + " ms";
}
double parseTimeMs(const juce::String& text)
{
    const auto trimmed = text.trim().toLowerCase();
    const auto number = trimmed.getDoubleValue();
    return trimmed.endsWith("ms") ? number : trimmed.endsWithChar('s') || trimmed.endsWithChar('S') ? number * 1000.0 : number;
}
juce::String formatPan(double value)
{
    if (std::abs(value) < 5.0) return "C";
    return juce::String(juce::roundToInt(std::abs(value))) + (value < 0.0 ? "L" : "R");
}
double parsePan(const juce::String& text)
{
    const auto trimmed = text.trim().toUpperCase();
    if (trimmed == "C") return 0.0;
    const auto number = std::abs(trimmed.getDoubleValue());
    return trimmed.endsWithChar('L') ? -number : number;
}
juce::String formatAmount(double value)
{
    if (value == 0.0) return "0.00";
    return juce::String(value < 0.0 ? "-" : "+") + juce::String(std::abs(value) / 100.0, 2);
}
double parseAmount(const juce::String& text)
{
    const auto number = text.trim().getDoubleValue();
    return std::abs(number) <= 2.0 ? number * 100.0 : number;
}
juce::String formatDetune(double value)
{
    return juce::String(juce::roundToInt(value)) + " ct";
}
double parseDetune(const juce::String& text)
{
    return text.getDoubleValue();
}

// The APVTS attachment sets the slider's text-box label during construction,
// before the unit formatting above is assigned afterwards. Re-run the label
// update (via a temporary suffix change, which Slider uses as its refresh
// trigger) so the readout shows the formatted value from the first paint.
void refreshSliderText(juce::Slider& slider)
{
    const auto suffix = slider.getTextValueSuffix();
    slider.setTextValueSuffix(suffix + "\x01");
    slider.setTextValueSuffix(suffix);
}

// ---------- painted furniture helpers ----------

void drawSkewedText(juce::Graphics& g, const juce::String& text, juce::Rectangle<float> area,
                    const juce::Font& font, juce::Colour colour, juce::Justification justification)
{
    juce::Graphics::ScopedSaveState saved(g);
    const auto centre = area.getCentre();
    g.addTransform(juce::AffineTransform(1.0f, -0.16f, 0.16f * centre.y, 0.0f, 1.0f, 0.0f));
    g.setFont(font);
    g.setColour(colour);
    g.drawFittedText(text, area.toNearestInt(), justification, 1);
}

void drawRacingPanel(juce::Graphics& g, juce::Rectangle<float> bounds, bool goldBottom = false)
{
    g.setColour(juce::Colours::black.withAlpha(0.42f));
    g.fillRoundedRectangle(bounds.translated(0.0f, 2.5f), 6.0f);

    auto gradient = juce::ColourGradient(juce::Colour(0xff3d6196), bounds.getTopLeft(),
                                         juce::Colour(0xff0d1e3a), bounds.getBottomRight(), false);
    gradient.addColour(0.45, juce::Colour(0xff22406e));
    g.setGradientFill(gradient);
    g.fillRoundedRectangle(bounds, 6.0f);

    {
        juce::Graphics::ScopedSaveState saved(g);
        juce::Path clip;
        clip.addRoundedRectangle(bounds, 6.0f);
        g.reduceClipRegion(clip);
        auto sheen = juce::ColourGradient(juce::Colours::white.withAlpha(0.10f), bounds.getX(), bounds.getY(),
                                          juce::Colours::white.withAlpha(0.0f), bounds.getX(), bounds.getY() + bounds.getHeight() * 0.55f, false);
        g.setGradientFill(sheen);
        g.fillRect(bounds);
    }

    g.setColour(inkOutline);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 6.0f, 1.0f);
    g.setColour(juce::Colour(0xff8fb4e2).withAlpha(0.30f));
    g.drawRoundedRectangle(bounds.reduced(1.5f), 5.0f, 1.0f);
    g.setColour(juce::Colour(0xff7fd4ff).withAlpha(0.28f));
    g.drawHorizontalLine(bounds.getY() + 1.5f, bounds.getX() + 7.0f, bounds.getRight() - 7.0f);
    if (goldBottom)
    {
        g.setColour(juce::Colour(0xffd9a441).withAlpha(0.55f));
        g.drawHorizontalLine(bounds.getBottom() - 2.0f, bounds.getX() + 7.0f, bounds.getRight() - 7.0f);
    }
}

void drawCheckers(juce::Graphics& g, juce::Rectangle<float> area)
{
    const auto square = area.getHeight() / 2.0f;
    const auto columns = juce::roundToInt(area.getWidth() / square);
    for (int row = 0; row < 2; ++row)
        for (int col = 0; col < columns; ++col)
        {
            g.setColour((col + row) % 2 == 0 ? juce::Colours::white.withAlpha(0.92f)
                                             : juce::Colours::black.withAlpha(0.85f));
            g.fillRect(area.getX() + col * square, area.getY() + row * square, square, square);
        }
}

// Slanted racing ribbon. The right edge leans back (parallelogram) and the
// title is skewed so it looks like it is moving.
void drawRibbon(juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& text,
                const juce::Font& font, bool checkersAtBottom)
{
    const auto slant = juce::jmin(14.0f, bounds.getWidth() * 0.16f);
    juce::Path ribbon;
    ribbon.startNewSubPath(bounds.getX(), bounds.getY());
    ribbon.lineTo(bounds.getRight(), bounds.getY());
    ribbon.lineTo(bounds.getRight() - slant, bounds.getBottom());
    ribbon.lineTo(bounds.getX(), bounds.getBottom());
    ribbon.closeSubPath();

    auto gradient = juce::ColourGradient(crimsonTop, bounds.getTopLeft(),
                                         checkersAtBottom ? juce::Colour(0xffff7d1a) : crimsonBottom,
                                         bounds.getBottomLeft(), false);
    if (checkersAtBottom) gradient.addColour(0.55, juce::Colour(0xffd60f35));
    g.setGradientFill(gradient);
    g.fillPath(ribbon);
    g.setColour(juce::Colours::white.withAlpha(0.38f));
    g.drawHorizontalLine(bounds.getY() + 1.0f, bounds.getX() + 2.0f, bounds.getRight() - slant - 1.0f);

    drawSkewedText(g, text,
                   bounds.withTrimmedRight(slant * 0.6f).reduced(4.0f, 0.0f),
                   font, juce::Colours::white, juce::Justification::centred);
    if (checkersAtBottom)
        drawCheckers(g, { bounds.getX() + 3.0f, bounds.getBottom() - 11.0f, 28.0f, 10.0f });
}

void drawMeterColumn(juce::Graphics& g, juce::Rectangle<float> bounds, float level)
{
    g.setColour(lcdBackground);
    g.fillRoundedRectangle(bounds, 2.0f);
    const auto lit = juce::jlimit(0, 10, juce::roundToInt(
        juce::jlimit(0.0f, 1.0f, (juce::Decibels::gainToDecibels(level, -48.0f) + 48.0f) / 48.0f) * 10.0f));
    const auto segmentHeight = (bounds.getHeight() - 9.0f * 1.5f) / 10.0f;
    for (int segment = 0; segment < 10; ++segment)
    {
        const auto y = bounds.getBottom() - segmentHeight - segment * (segmentHeight + 1.5f);
        g.setColour(segment < lit ? (segment >= 9 ? juce::Colour(0xffff2d4d)
                                                  : segment >= 7 ? juce::Colour(0xffffd23e)
                                                                 : juce::Colour(0xff2ee66b))
                                  : juce::Colour(0xff14304d));
        g.fillRoundedRectangle(bounds.getX() + 1.5f, y, bounds.getWidth() - 3.0f, segmentHeight, 1.0f);
    }
}

void drawFooter(juce::Graphics& g, HardwareLookAndFeel& hardware)
{
    const juce::Rectangle<float> bounds(0.0f, static_cast<float>(footerY), static_cast<float>(width), 21.0f);
    auto gradient = juce::ColourGradient(juce::Colour(0xff12253f), bounds.getTopLeft(),
                                         juce::Colour(0xff040912), bounds.getBottomLeft(), false);
    g.setGradientFill(gradient);
    g.fillRect(bounds);
    g.setColour(juce::Colour(0xffc7d6ea).withAlpha(0.65f));
    g.drawHorizontalLine(bounds.getY() + 0.5f, 0.0f, bounds.getWidth());
    g.setColour(crimsonTop);
    g.drawHorizontalLine(bounds.getY() + 1.5f, 0.0f, bounds.getWidth() * 0.42f);

    drawCheckers(g, { 6.0f, bounds.getY() + 4.0f, 56.0f, 12.0f });
    drawSkewedText(g, "RR", { 72.0f, bounds.getY() + 1.0f, 44.0f, 19.0f },
                   hardware.makeBoldFont(17.0f), crimsonTop, juce::Justification::centredLeft);

    // Diagonal speed stripes sweeping in from the left.
    for (int i = 0; i < 3; ++i)
    {
        const auto x = 138.0f + i * 26.0f;
        juce::Path stripe;
        stripe.startNewSubPath(x, bounds.getBottom() - 3.0f);
        stripe.lineTo(x + 40.0f + i * 34.0f, bounds.getBottom() - 3.0f);
        stripe.lineTo(x + 52.0f + i * 34.0f, bounds.getY() + 5.0f);
        stripe.lineTo(x + 14.0f, bounds.getY() + 5.0f);
        stripe.closeSubPath();
        g.setColour(i == 1 ? crimsonTop : juce::Colours::white.withAlpha(0.88f));
        g.fillPath(stripe);
    }

    drawSkewedText(g, "RIDGE SYNTH ", { 880.0f, bounds.getY() + 1.0f, 200.0f, 19.0f },
                   hardware.makeBoldFont(13.0f), juce::Colours::white, juce::Justification::right);
    drawSkewedText(g, "R-6", { 1080.0f, bounds.getY() + 1.0f, 78.0f, 19.0f },
                   hardware.makeBoldFont(13.0f), crimsonTop, juce::Justification::right);
}
} // namespace

//==============================================================================
// RacingLookAndFeel

RacingLookAndFeel::RacingLookAndFeel(HardwareLookAndFeel& hardwareToUse) : hardware(hardwareToUse)
{
    setColour(juce::TextButton::textColourOffId, juce::Colour(0xffe9eff8));
    setColour(juce::TextButton::textColourOnId, juce::Colours::white);
    setColour(juce::TextButton::buttonColourId, juce::Colour(0xff2a4a76));
    setColour(juce::ComboBox::textColourId, juce::Colour(0xffeef4fc));
    setColour(juce::ComboBox::arrowColourId, juce::Colour(0xffc9d6ea));
    setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff0a1a30));
    setColour(juce::ComboBox::outlineColourId, inkOutline);
    setColour(juce::Slider::textBoxTextColourId, lcdText);
    setColour(juce::Slider::textBoxBackgroundColourId, lcdBackground);
    setColour(juce::Slider::textBoxOutlineColourId, juce::Colour(0xff0d2138));
    setColour(juce::Slider::textBoxHighlightColourId, juce::Colour(0xff35486e));
}

juce::Font RacingLookAndFeel::getTextButtonFont(juce::TextButton&, int buttonHeight)
{
    return hardware.makeMediumFont(juce::jmin(12.0f, static_cast<float>(buttonHeight) * 0.62f));
}

void RacingLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour&,
                                             bool highlighted, bool down)
{
    auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
    const auto& properties = button.getProperties();
    const bool enabled = button.isEnabled();
    const bool toggled = button.getToggleState();

    if (properties.contains("r6tab"))
    {
        if (toggled)
        {
            const auto slant = juce::jmin(12.0f, bounds.getWidth() * 0.18f);
            juce::Path ribbon;
            ribbon.startNewSubPath(bounds.getX(), bounds.getY());
            ribbon.lineTo(bounds.getRight(), bounds.getY());
            ribbon.lineTo(bounds.getRight() - slant, bounds.getBottom());
            ribbon.lineTo(bounds.getX(), bounds.getBottom());
            ribbon.closeSubPath();
            auto gradient = juce::ColourGradient(crimsonTop, bounds.getTopLeft(), crimsonBottom, bounds.getBottomLeft(), false);
            { juce::Graphics::ScopedSaveState saved(g); if (!enabled) g.setOpacity(0.45f); g.setGradientFill(gradient); g.fillPath(ribbon); }
            g.setColour(juce::Colours::white.withAlpha(0.35f));
            g.drawHorizontalLine(bounds.getY() + 1.0f, bounds.getX() + 2.0f, bounds.getRight() - slant - 1.0f);
        }
        else if (highlighted && enabled)
        {
            g.setColour(juce::Colours::white.withAlpha(0.28f));
            g.drawHorizontalLine(bounds.getBottom() - 1.5f, bounds.getX() + 3.0f, bounds.getRight() - 3.0f);
        }
        return;
    }

    const auto radius = juce::jmin(4.0f, bounds.getHeight() * 0.32f);
    juce::Colour top, bottom;
    if (toggled && properties.contains("r6amber"))
    {
        top = juce::Colour(0xffffd23e); bottom = juce::Colour(0xffc97b06);
    }
    else if (toggled)
    {
        top = crimsonTop; bottom = crimsonBottom;
    }
    else
    {
        top = juce::Colour(0xff3d639b); bottom = juce::Colour(0xff16294d);
    }
    if (down) std::swap(top, bottom);
    if (highlighted && !toggled) { top = top.brighter(0.10f); bottom = bottom.brighter(0.10f); }

    auto gradient = juce::ColourGradient(top, bounds.getTopLeft(), bottom, bounds.getBottomLeft(), false);
    { juce::Graphics::ScopedSaveState saved(g); if (!enabled) g.setOpacity(0.45f); g.setGradientFill(gradient); g.fillRoundedRectangle(bounds, radius); }

    {
        juce::Graphics::ScopedSaveState saved(g);
        juce::Path clip;
        clip.addRoundedRectangle(bounds, radius);
        g.reduceClipRegion(clip);
        auto sheen = juce::ColourGradient(juce::Colours::white.withAlpha(0.20f), bounds.getX(), bounds.getY(),
                                          juce::Colours::white.withAlpha(0.0f), bounds.getX(), bounds.getY() + bounds.getHeight() * 0.55f, false);
        g.setGradientFill(sheen);
        g.fillRect(bounds);
    }

    g.setColour(inkOutline.withAlpha(enabled ? 1.0f : 0.5f));
    g.drawRoundedRectangle(bounds, radius, 1.0f);
    g.setColour(juce::Colours::white.withAlpha(enabled ? 0.32f : 0.12f));
    g.drawHorizontalLine(bounds.getY() + 1.0f, bounds.getX() + radius, bounds.getRight() - radius);

    if (properties.contains("r6star"))
    {
        const auto centre = bounds.getCentre();
        const auto outer = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.36f;
        juce::Path star;
        for (int i = 0; i < 10; ++i)
        {
            const auto angle = -juce::MathConstants<float>::halfPi + i * juce::MathConstants<float>::pi / 5.0f;
            const auto radiusPoint = i % 2 == 0 ? outer : outer * 0.45f;
            const juce::Point<float> point(centre.x + radiusPoint * std::cos(angle), centre.y + radiusPoint * std::sin(angle));
            i == 0 ? star.startNewSubPath(point.x, point.y) : star.lineTo(point.x, point.y);
        }
        star.closeSubPath();
        g.setColour(toggled ? juce::Colour(0xffffe9a8) : juce::Colour(0xffc9d6ea).withAlpha(0.9f));
        g.fillPath(star);
    }
}

void RacingLookAndFeel::drawComboBox(juce::Graphics& g, int boxWidth, int boxHeight, bool buttonDown,
                                     int, int, int, int, juce::ComboBox&)
{
    const auto bounds = juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(boxWidth), static_cast<float>(boxHeight)).reduced(0.5f);
    auto gradient = juce::ColourGradient(juce::Colour(0xff23406c), bounds.getTopLeft(),
                                         buttonDown ? juce::Colour(0xff122c52) : juce::Colour(0xff0a1a30), bounds.getBottomLeft(), false);
    g.setGradientFill(gradient);
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.drawHorizontalLine(bounds.getY() + 1.0f, bounds.getX() + 4.0f, bounds.getRight() - 4.0f);
    g.setColour(juce::Colours::white.withAlpha(0.12f));
    g.drawHorizontalLine(bounds.getBottom() - 1.0f, bounds.getX() + 4.0f, bounds.getRight() - 4.0f);
    g.setColour(inkOutline);
    g.drawRoundedRectangle(bounds, 4.0f, 1.0f);

    // Solid filled arrowhead (not a wireframe chevron).
    const auto centreX = static_cast<float>(boxWidth) - 11.0f;
    const auto centreY = static_cast<float>(boxHeight) * 0.5f + (buttonDown ? 1.0f : 0.0f);
    juce::Path triangle;
    triangle.startNewSubPath(centreX - 5.0f, centreY - 2.5f);
    triangle.lineTo(centreX + 5.0f, centreY - 2.5f);
    triangle.lineTo(centreX, centreY + 3.5f);
    triangle.closeSubPath();
    g.setColour(juce::Colour(0xffd3dfef));
    g.fillPath(triangle);
}

juce::Font RacingLookAndFeel::getComboBoxFont(juce::ComboBox& box)
{
    return hardware.makeMediumFont(juce::jmin(12.5f, static_cast<float>(box.getHeight()) * 0.66f));
}

void RacingLookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label)
{
    const auto indent = box.getProperties().contains("r6glyph") ? 30 : 4;
    label.setBounds(indent, 1, juce::jmax(10, box.getWidth() - indent - 20), box.getHeight() - 2);
    label.setFont(getComboBoxFont(box));
    label.setJustificationType(box.getJustificationType());
}

juce::Label* RacingLookAndFeel::createSliderTextBox(juce::Slider& slider)
{
    auto* label = LookAndFeel_V4::createSliderTextBox(slider);
    label->setFont(hardware.makeMediumFont(9.5f));
    return label;
}

void RacingLookAndFeel::fillTextEditorBackground(juce::Graphics& g, int editorWidth, int editorHeight, juce::TextEditor&)
{
    g.setColour(lcdBackground);
    g.fillRect(0, 0, editorWidth, editorHeight);
}

void RacingLookAndFeel::drawTextEditorOutline(juce::Graphics& g, int editorWidth, int editorHeight, juce::TextEditor&)
{
    g.setColour(juce::Colours::black.withAlpha(0.7f));
    g.drawHorizontalLine(0.0f, 0.0f, static_cast<float>(editorWidth));
    g.setColour(juce::Colour(0xff33507c));
    g.drawHorizontalLine(static_cast<float>(editorHeight - 1), 0.0f, static_cast<float>(editorWidth));
}

void RacingLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int sliderWidth, int sliderHeight,
                                         float position, float startAngle, float endAngle, juce::Slider& slider)
{
    const auto bounds = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                               static_cast<float>(sliderWidth), static_cast<float>(sliderHeight));
    const auto centre = bounds.getCentre();
    const auto outerRadius = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.5f;
    if (outerRadius < 3.0f) return;

    const auto angle = startAngle + position * (endAngle - startAngle);
    const auto arcRadius = outerRadius * 0.90f;
    const auto arcWidth = juce::jlimit(1.6f, outerRadius * 0.24f, 4.5f);
    const auto toJuceAngle = [](float sliderAngle) { return static_cast<double>(sliderAngle) - juce::MathConstants<double>::halfPi; };

    // Unfilled track groove.
    {
        juce::Path track;
        track.addArc(centre.x - arcRadius, centre.y - arcRadius, arcRadius * 2.0f, arcRadius * 2.0f,
                     toJuceAngle(startAngle), toJuceAngle(endAngle));
        g.setColour(juce::Colour(0xff0a1526).withAlpha(0.85f));
        g.strokePath(track, juce::PathStrokeType(arcWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Blazing amber value arc (from centre for bipolar controls such as Pan).
    const bool bipolar = slider.getProperties().contains("r6bipolar");
    const auto arcStart = bipolar ? (startAngle + endAngle) * 0.5f : startAngle;
    const auto from = bipolar ? juce::jmin(arcStart, angle) : arcStart;
    const auto to = bipolar ? juce::jmax(arcStart, angle) : angle;
    if (std::abs(to - from) > 0.001f)
    {
        juce::Path arc;
        arc.addArc(centre.x - arcRadius, centre.y - arcRadius, arcRadius * 2.0f, arcRadius * 2.0f,
                   toJuceAngle(from), toJuceAngle(to));
        g.setColour(juce::Colour(0xffff8f00).withAlpha(0.30f));
        g.strokePath(arc, juce::PathStrokeType(arcWidth * 2.1f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour(goldBright);
        g.strokePath(arc, juce::PathStrokeType(arcWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour(goldPale);
        g.strokePath(arc, juce::PathStrokeType(arcWidth * 0.45f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Silver endpoint ticks.
    for (float tickAngle : { startAngle, endAngle })
    {
        const auto sinA = std::sin(tickAngle);
        const auto cosA = -std::cos(tickAngle);
        g.setColour(juce::Colour(0xffc7d2e4).withAlpha(0.8f));
        g.drawLine(centre.x + (arcRadius - arcWidth * 0.9f) * sinA, centre.y + (arcRadius - arcWidth * 0.9f) * cosA,
                   centre.x + (arcRadius + arcWidth * 0.9f) * sinA, centre.y + (arcRadius + arcWidth * 0.9f) * cosA, 1.2f);
    }

    const auto bodyRadius = outerRadius * 0.80f;
    for (int layer = 3; layer >= 1; --layer)
    {
        g.setColour(juce::Colours::black.withAlpha(0.16f / static_cast<float>(layer)));
        g.fillEllipse(centre.x - bodyRadius - layer * 0.8f, centre.y - bodyRadius + layer * 0.7f,
                      (bodyRadius + layer * 0.8f) * 2.0f, (bodyRadius + layer * 0.8f) * 2.0f);
    }

    // Metallic outer ring.
    {
        auto ring = juce::ColourGradient(juce::Colour(0xffeef2f8), centre.x - bodyRadius, centre.y - bodyRadius,
                                         juce::Colour(0xff596476), centre.x + bodyRadius, centre.y + bodyRadius, false);
        ring.addColour(0.45, juce::Colour(0xff8b96a9));
        ring.addColour(0.75, juce::Colour(0xffd7dee8));
        g.setGradientFill(ring);
        g.fillEllipse(centre.x - bodyRadius, centre.y - bodyRadius, bodyRadius * 2.0f, bodyRadius * 2.0f);
    }

    // Glossy jet-black face.
    const auto faceRadius = bodyRadius * 0.82f;
    {
        auto face = juce::ColourGradient(juce::Colour(0xff454f63), centre.x - faceRadius, centre.y - faceRadius,
                                         juce::Colour(0xff05070c), centre.x + faceRadius, centre.y + faceRadius, false);
        g.setGradientFill(face);
        g.fillEllipse(centre.x - faceRadius, centre.y - faceRadius, faceRadius * 2.0f, faceRadius * 2.0f);
    }

    // Domed glass highlight.
    {
        juce::Graphics::ScopedSaveState saved(g);
        juce::Path clip;
        clip.addEllipse(centre.x - faceRadius, centre.y - faceRadius, faceRadius * 2.0f, faceRadius * 2.0f);
        g.reduceClipRegion(clip);
        auto glass = juce::ColourGradient(juce::Colours::white.withAlpha(0.22f), centre.x, centre.y - faceRadius,
                                          juce::Colours::white.withAlpha(0.0f), centre.x, centre.y + faceRadius * 0.25f, false);
        g.setGradientFill(glass);
        g.fillEllipse(centre.x - faceRadius * 0.92f, centre.y - faceRadius * 1.05f, faceRadius * 1.7f, faceRadius * 1.25f);
    }

    // Pointer line and centre cap.
    const auto sinP = std::sin(angle);
    const auto cosP = -std::cos(angle);
    const auto pointerWidth = juce::jmax(1.3f, outerRadius * 0.07f);
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.drawLine(centre.x + faceRadius * 0.18f * sinP, centre.y + faceRadius * 0.18f * cosP + 0.8f,
               centre.x + faceRadius * 0.78f * sinP, centre.y + faceRadius * 0.78f * cosP + 0.8f, pointerWidth + 0.5f);
    g.setColour(juce::Colour(0xfffff3d6));
    g.drawLine(centre.x + faceRadius * 0.18f * sinP, centre.y + faceRadius * 0.18f * cosP,
               centre.x + faceRadius * 0.78f * sinP, centre.y + faceRadius * 0.78f * cosP, pointerWidth);
    g.setColour(juce::Colour(0xff9aa7ba));
    g.fillEllipse(centre.x - faceRadius * 0.12f, centre.y - faceRadius * 0.12f, faceRadius * 0.24f, faceRadius * 0.24f);
}

void RacingLookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int sliderWidth, int sliderHeight,
                                         float sliderPos, float, float, juce::Slider::SliderStyle style, juce::Slider& slider)
{
    if (style != juce::Slider::LinearHorizontal)
    {
        LookAndFeel_V4::drawLinearSlider(g, x, y, sliderWidth, sliderHeight, sliderPos, 0.0f, 0.0f, style, slider);
        return;
    }

    const auto centreY = static_cast<float>(y) + static_cast<float>(sliderHeight) * 0.5f;
    const auto left = static_cast<float>(x);
    const auto track = juce::Rectangle<float>(left, centreY - 3.0f, static_cast<float>(sliderWidth), 6.0f);

    juce::Path trackPath;
    trackPath.addRoundedRectangle(track, 3.0f);
    g.setColour(lcdBackground);
    g.fillPath(trackPath);
    g.setColour(juce::Colour(0xff24406b));
    g.strokePath(trackPath, juce::PathStrokeType(1.0f));

    const bool bipolar = slider.getMinimum() < 0.0 && slider.getMaximum() > 0.0;
    const auto fillFrom = bipolar ? track.getCentreX() : track.getX();
    const auto fillTo = juce::jlimit(track.getX(), track.getRight(), sliderPos);
    if (std::abs(fillTo - fillFrom) > 1.0f)
    {
        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(trackPath);
        auto fill = juce::ColourGradient(goldPale, fillFrom, track.getY(), goldBright, fillTo, track.getY(), false);
        g.setGradientFill(fill);
        g.fillRect(juce::jmin(fillFrom, fillTo), track.getY(), std::abs(fillTo - fillFrom), track.getHeight());
    }
    if (bipolar)
    {
        g.setColour(juce::Colours::white.withAlpha(0.75f));
        g.drawVerticalLine(track.getCentreX(), centreY - 4.0f, centreY + 4.0f);
    }

    if (sliderHeight >= 18)
    {
        const auto thumb = juce::Rectangle<float>(sliderPos - 5.5f, centreY - 8.0f, 11.0f, 16.0f);
        auto face = juce::ColourGradient(juce::Colour(0xffd7dee8), thumb.getTopLeft(),
                                         juce::Colour(0xff5a6577), thumb.getBottomRight(), false);
        g.setGradientFill(face);
        g.fillRoundedRectangle(thumb, 2.0f);
        g.setColour(inkOutline);
        g.drawRoundedRectangle(thumb, 2.0f, 1.0f);
        g.setColour(goldBright);
        g.drawLine(sliderPos, thumb.getY() + 2.0f, sliderPos, thumb.getBottom() - 2.0f, 2.0f);
    }
    else
    {
        g.setColour(juce::Colours::white);
        g.fillRoundedRectangle(sliderPos - 2.0f, centreY - 5.0f, 4.0f, 10.0f, 1.0f);
    }
}

juce::Font RacingLookAndFeel::getPopupMenuFont()
{
    return hardware.makeMediumFont(12.5f);
}

void RacingLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int menuWidth, int menuHeight)
{
    const juce::Rectangle<int> area(0, 0, menuWidth, menuHeight);
    auto gradient = juce::ColourGradient(juce::Colour(0xff16294d), 0.0f, 0.0f,
                                         juce::Colour(0xff0a1626), 0.0f, static_cast<float>(menuHeight), false);
    g.setGradientFill(gradient);
    g.fillRect(area);
    g.setColour(juce::Colour(0xff33507c));
    g.drawRect(area, 1);
}

void RacingLookAndFeel::drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area,
                                          bool isSeparator, bool isActive, bool isHighlighted,
                                          bool isTicked, bool hasSubMenu,
                                          const juce::String& text, const juce::String&,
                                          const juce::Drawable* icon, const juce::Colour* textColour)
{
    juce::ignoreUnused(hasSubMenu, icon, textColour);
    if (isSeparator)
    {
        g.setColour(juce::Colour(0xff33507c));
        g.drawHorizontalLine(area.getCentreY(), static_cast<float>(area.getX() + 6), static_cast<float>(area.getRight() - 6));
        return;
    }

    if (isHighlighted && isActive)
    {
        g.setColour(goldBright.withAlpha(0.22f));
        g.fillRoundedRectangle(area.reduced(2, 1).toFloat(), 3.0f);
    }
    if (isTicked)
    {
        const auto centre = area.withWidth(18).getCentre().toFloat();
        juce::Path tick;
        tick.startNewSubPath(centre.x - 4.0f, centre.y);
        tick.lineTo(centre.x - 1.0f, centre.y + 3.0f);
        tick.lineTo(centre.x + 4.0f, centre.y - 4.0f);
        g.setColour(goldBright);
        g.strokePath(tick, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    g.setColour(isActive ? juce::Colours::white : juce::Colour(0xffb9cbe4));
    g.setFont(hardware.makeMediumFont(12.5f));
    g.drawText(text, area.reduced(isTicked ? 20 : 10, 0), juce::Justification::centredLeft, true);
}

//==============================================================================
// Combo glyph overlays

namespace
{
void buildWavePath(juce::Path& path, juce::Rectangle<float> area, int waveKind)
{
    const auto top = area.getY() + 1.5f;
    const auto bottom = area.getBottom() - 1.5f;
    const auto mid = (top + bottom) * 0.5f;
    const auto left = area.getX();
    const auto right = area.getRight();
    const auto at = [left, right](float fraction) { return left + fraction * (right - left); };

    path.startNewSubPath(left, mid);
    switch (waveKind)
    {
        case 1: // Saw
            path.lineTo(at(0.25f), bottom);
            path.lineTo(at(0.25f), top);
            path.lineTo(at(0.50f), bottom);
            path.lineTo(at(0.50f), top);
            path.lineTo(at(0.75f), bottom);
            path.lineTo(at(0.75f), top);
            break;
        case 2: // Pulse (narrow)
            path.lineTo(at(0.18f), bottom);
            path.lineTo(at(0.18f), top);
            path.lineTo(at(0.34f), top);
            path.lineTo(at(0.34f), bottom);
            path.lineTo(right, bottom);
            break;
        case 3: // Square
            path.lineTo(at(0.25f), bottom);
            path.lineTo(at(0.25f), top);
            path.lineTo(at(0.75f), top);
            path.lineTo(at(0.75f), bottom);
            path.lineTo(right, bottom);
            break;
        case 4: // Triangle
            path.lineTo(at(0.25f), bottom);
            path.lineTo(at(0.50f), top);
            path.lineTo(at(0.75f), bottom);
            path.lineTo(right, mid);
            break;
        case 5: // Noise (fixed deterministic sequence)
        {
            static constexpr float heights[] { 0.2f, 0.8f, 0.35f, 0.65f, 0.15f, 0.9f, 0.45f, 0.55f, 0.25f, 0.75f, 0.4f, 0.85f };
            for (int i = 0; i < 12; ++i)
                path.lineTo(at(static_cast<float>(i + 1) / 12.0f), top + heights[i] * (bottom - top));
            break;
        }
        default: // Sine
            for (int i = 1; i <= 20; ++i)
            {
                const auto fraction = static_cast<float>(i) / 20.0f;
                path.lineTo(at(fraction), mid - std::sin(fraction * juce::MathConstants<float>::twoPi) * (mid - top));
            }
            break;
    }
}

void buildFilterCurvePath(juce::Path& path, juce::Rectangle<float> area, int slopeIndex)
{
    const auto top = area.getY() + 1.5f;
    const auto bottom = area.getBottom() - 1.5f;
    const auto left = area.getX();
    const auto right = area.getRight();
    const auto knee = 0.32f;
    const auto drop = slopeIndex == 0 ? 0.62f : 1.0f;
    const auto exponent = slopeIndex == 0 ? 1.25 : 0.8;

    path.startNewSubPath(left, top);
    for (int i = 1; i <= 16; ++i)
    {
        const auto fraction = static_cast<float>(i) / 16.0f;
        const auto fall = fraction <= knee ? 0.0f : std::pow((fraction - knee) / (1.0f - knee), exponent) * drop;
        path.lineTo(left + fraction * (right - left), top + fall * (bottom - top));
    }
}
} // namespace

void R6SynthEditor::GlyphOverlay::paint(juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat().reduced(1.0f);
    const auto index = combo.getSelectedItemIndex();
    juce::Path path;
    if (kind == Kind::filterSlope)
        buildFilterCurvePath(path, area, index);
    else if (kind == Kind::lfoShape)
    {
        static constexpr int mapping[] { 0, 4, 1, 3 }; // Sine, Triangle, Saw, Square -> wave kinds
        buildWavePath(path, area, mapping[juce::jlimit(0, 3, index)]);
    }
    else
        buildWavePath(path, area, index);

    g.setColour(juce::Colour(0xffdfe9f7).withAlpha(0.95f));
    g.strokePath(path, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

//==============================================================================

R6SynthEditor::R6SynthEditor(R6SynthProcessor& p)
    : AudioProcessorEditor(p), processor(p),
      header(juce::ImageCache::getFromMemory(R6SynthArtwork::R6_png, R6SynthArtwork::R6_pngSize))
{
    setLookAndFeel(&lookAndFeel);
    favoriteButton.getProperties().set("r6star", true);
    for (auto* button : { &browseButton, &previousButton, &nextButton, &favoriteButton, &saveButton, &saveAsButton,
                          &initButton, &undoButton, &redoButton, &compareButton, &slotA, &slotB })
        addAndMakeVisible(*button);
    presetName.setColour(juce::Label::textColourId, juce::Colours::white);
    presetName.setJustificationType(juce::Justification::centredLeft);
    presetName.setFont(hardwareLookAndFeel.makeMediumFont(13.0f));
    addAndMakeVisible(presetName);
    juce::PropertiesFile::Options favoriteOptions;
    favoriteOptions.applicationName = "R6-Synth";
    favoriteOptions.filenameSuffix = "favorites";
    favoriteOptions.folderName = "R6-Synth";
    favoriteOptions.osxLibrarySubFolder = "Application Support";
    favorites = std::make_unique<juce::PropertiesFile>(favoriteOptions);
    browseButton.onClick = [this] { showPresetBrowser(); };
    previousButton.onClick = [this] { stepPreset(-1); };
    nextButton.onClick = [this] { stepPreset(1); };
    favoriteButton.setClickingTogglesState(true);
    favoriteButton.onClick = [this]
    {
        const auto marked = favoriteButton.getToggleState();
        processor.parameters.state.setProperty("favorite", marked, nullptr);
        if (currentPresetFile != juce::File()) favorites->setValue(currentPresetFile.getFullPathName(), marked);
    };
    saveButton.onClick = [this] { savePreset(false); };
    saveAsButton.onClick = [this] { savePreset(true); };
    initButton.onClick = [this] { initialisePreset(); };
    undoButton.onClick = [this] { processor.parameters.copyState(); processor.undoManager.undo(); updatePresetDisplay(); };
    redoButton.onClick = [this] { processor.parameters.copyState(); processor.undoManager.redo(); updatePresetDisplay(); };
    compareButton.onClick = [this] { switchSlot(1 - processor.getComparisonSlot()); };
    slotA.onClick = [this] { switchSlot(0); };
    slotB.onClick = [this] { switchSlot(1); };
    processor.initialiseComparison();
    updatePresetDisplay();

    static constexpr const char* ids[] = { "octave", "semitone", "fine", "level", "pan", "cutoff", "resonance", "drive", "keytrack" };
    static constexpr const char* names[] = { "Octave", "Semitone", "Fine", "Level", "Pan", "Cutoff", "Resonance", "Drive", "Key Trk" };
    static constexpr int textWidths[] = { 38, 42, 44, 50, 50, 58, 48, 48, 48 };
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        for (int n = 0; n < 9; ++n)
        {
            auto& control = oscillatorControls[static_cast<size_t>(i)][static_cast<size_t>(n)];
            addControl(control, "osc" + juce::String(i + 1) + "_" + ids[n], names[n], nullptr,
                       textWidths[n], n < 5);
            auto& slider = control.slider;
            switch (n)
            {
                case 0: case 1:
                    slider.setNumDecimalPlacesToDisplay(0);
                    slider.getProperties().set("r6bipolar", true);
                    break;
                case 2:
                    slider.setNumDecimalPlacesToDisplay(2);
                    slider.textFromValueFunction = &formatDetune;
                    slider.valueFromTextFunction = &parseDetune;
                    slider.getProperties().set("r6bipolar", true);
                    break;
                case 3:
                    slider.setNumDecimalPlacesToDisplay(0);
                    slider.setTextValueSuffix("%");
                    break;
                case 4:
                    slider.textFromValueFunction = &formatPan;
                    slider.valueFromTextFunction = &parsePan;
                    slider.getProperties().set("r6bipolar", true);
                    break;
                case 5:
                    slider.textFromValueFunction = &formatCutoff;
                    slider.valueFromTextFunction = &parseCutoff;
                    break;
                case 6: case 8:
                    slider.setNumDecimalPlacesToDisplay(0);
                    slider.setTextValueSuffix("%");
                    break;
                case 7:
                    slider.setNumDecimalPlacesToDisplay(1);
                    slider.setTextValueSuffix(" dB");
                    break;
                default:
                    break;
            }
            refreshSliderText(slider);
        }
        styleLabel(waveformLabels[static_cast<size_t>(i)], "Waveform");
        waveformLabels[static_cast<size_t>(i)].setJustificationType(juce::Justification::centredLeft);

        auto& box = waveforms[static_cast<size_t>(i)];
        box.addItemList(juce::StringArray { "Sine", "Saw", "Pulse", "Square", "Triangle", "Noise" }, 1);
        box.getProperties().set("r6glyph", true);
        box.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(box);
        waveformGlyphs[static_cast<size_t>(i)] = std::make_unique<GlyphOverlay>(GlyphOverlay::Kind::waveform, box);
        addAndMakeVisible(*waveformGlyphs[static_cast<size_t>(i)]);
        const auto prefix = "osc" + juce::String(i + 1) + "_";
        waveformAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            processor.parameters, prefix + "waveform", box);

        auto& mode = filterModes[static_cast<size_t>(i)];
        mode.addItemList(juce::StringArray { "12 dB/oct", "24 dB/oct" }, 1);
        mode.getProperties().set("r6glyph", true);
        mode.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(mode);
        filterGlyphs[static_cast<size_t>(i)] = std::make_unique<GlyphOverlay>(GlyphOverlay::Kind::filterSlope, mode);
        addAndMakeVisible(*filterGlyphs[static_cast<size_t>(i)]);
        filterModeAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, prefix + "filtermode", mode);

        addControl(mixerControls[static_cast<size_t>(i)], prefix + "mixer", "", nullptr, 0, true, false);
        mixerControls[static_cast<size_t>(i)].slider.setNumDecimalPlacesToDisplay(0);
        mixerControls[static_cast<size_t>(i)].slider.setTextValueSuffix("%");
        auto& mute = muteButtons[static_cast<size_t>(i)];
        auto& solo = soloButtons[static_cast<size_t>(i)];
        mute.setButtonText("M"); solo.setButtonText("S");
        solo.getProperties().set("r6amber", true);
        mute.setClickingTogglesState(true); solo.setClickingTogglesState(true);
        addAndMakeVisible(mute); addAndMakeVisible(solo);
        muteAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(processor.parameters, prefix + "mute", mute);
        soloAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(processor.parameters, prefix + "solo", solo);
    }

    // Bottom command centre: ENVELOPES / LFOs / MACROS tabs live inside the
    // envelope panel; the Mod Matrix is its own always-visible panel.
    static constexpr const char* sectionNames[] = { "ENVELOPES", "LFOs", "MACROS" };
    for (int i = 0; i < 3; ++i)
    {
        auto& tab = sectionTabs[static_cast<size_t>(i)];
        tab.setButtonText(sectionNames[i]);
        tab.setClickingTogglesState(true);
        tab.setRadioGroupId(9302);
        tab.getProperties().set("r6tab", true);
        tab.onClick = [this, i] { setSection(i); };
        addAndMakeVisible(tab);
    }
    addAndMakeVisible(envelopePage);
    addAndMakeVisible(lfoPage);
    addAndMakeVisible(macroPage);
    addAndMakeVisible(matrixPage);

    static constexpr const char* envIds[] = { "attack", "hold", "decay", "sustain", "release" };
    static constexpr const char* envNames[] = { "Attack", "Hold", "Decay", "Sustain", "Release" };
    envelopePage.addAndMakeVisible(envelopeGraph);
    styleLabel(envelopeModeLabel, "Mode", &envelopePage);
    for (int e = 0; e < 4; ++e)
    {
        auto& tab = envelopeTabs[static_cast<size_t>(e)];
        tab.setButtonText("Env " + juce::String(e + 1));
        tab.setClickingTogglesState(true);
        tab.setRadioGroupId(9301);
        tab.onClick = [this, e] { selectedEnvelope = e; updateEnvelopeSelection(); };
        envelopePage.addAndMakeVisible(tab);
        const auto prefix = e == 0 ? juce::String() : "env" + juce::String(e + 1) + "_";
        for (int i = 0; i < 5; ++i)
        {
            auto& control = envelopeControls[static_cast<size_t>(e)][static_cast<size_t>(i)];
            addControl(control, prefix + envIds[i], envNames[i], &envelopePage, i == 3 ? 52 : 48, false);
            if (i == 3)
            {
                control.slider.setNumDecimalPlacesToDisplay(0);
                control.slider.setTextValueSuffix("%");
            }
            else
            {
                control.slider.textFromValueFunction = &formatTimeMs;
                control.slider.valueFromTextFunction = &parseTimeMs;
            }
            refreshSliderText(control.slider);
        }
        auto& mode = envelopeModes[static_cast<size_t>(e)];
        mode.addItemList(juce::StringArray { "ADSR", "AD", "AHDSR" }, 1);
        envelopePage.addAndMakeVisible(mode);
        envelopeModeAttachments[static_cast<size_t>(e)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            processor.parameters, e == 0 ? "envmode" : prefix + "mode", mode);
    }
    envelopeTabs[0].setToggleState(true, juce::dontSendNotification);
    updateEnvelopeSelection();

    for (int l = 0; l < r6::lfoCount; ++l)
    {
        const auto prefix = "lfo" + juce::String(l + 1) + "_";
        styleLabel(lfoTitleLabels[static_cast<size_t>(l)], "LFO " + juce::String(l + 1), &lfoPage);
        lfoTitleLabels[static_cast<size_t>(l)].setJustificationType(juce::Justification::centredLeft);
        addControl(lfoControls[static_cast<size_t>(l)][0], prefix + "rate", "Rate", &lfoPage, 56, true);
        lfoControls[static_cast<size_t>(l)][0].slider.textFromValueFunction = [](double value)
        {
            return juce::String(value, 2) + " Hz";
        };
        refreshSliderText(lfoControls[static_cast<size_t>(l)][0].slider);
        addControl(lfoControls[static_cast<size_t>(l)][1], prefix + "delay", "Delay", &lfoPage, 56, true);
        lfoControls[static_cast<size_t>(l)][1].slider.textFromValueFunction = &formatTimeMs;
        lfoControls[static_cast<size_t>(l)][1].slider.valueFromTextFunction = &parseTimeMs;
        refreshSliderText(lfoControls[static_cast<size_t>(l)][1].slider);
        auto& shape = lfoShapes[static_cast<size_t>(l)];
        shape.addItemList(juce::StringArray { "Sine", "Triangle", "Saw", "Square" }, 1);
        shape.getProperties().set("r6glyph", true);
        shape.setJustificationType(juce::Justification::centredLeft);
        lfoPage.addAndMakeVisible(shape);
        lfoGlyphs[static_cast<size_t>(l)] = std::make_unique<GlyphOverlay>(GlyphOverlay::Kind::lfoShape, shape);
        lfoPage.addAndMakeVisible(*lfoGlyphs[static_cast<size_t>(l)]);
        lfoShapeAttachments[static_cast<size_t>(l)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, prefix + "shape", shape);
        auto& sync = lfoSyncs[static_cast<size_t>(l)];
        sync.setButtonText("Sync"); sync.setClickingTogglesState(true);
        sync.getProperties().set("r6amber", true);
        lfoPage.addAndMakeVisible(sync);
        lfoSyncAttachments[static_cast<size_t>(l)] = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(processor.parameters, prefix + "sync", sync);
    }
    for (int i = 0; i < r6::macroCount; ++i)
    {
        addControl(macroControls[static_cast<size_t>(i)], "macro" + juce::String(i + 1),
                   "Macro " + juce::String(i + 1), &macroPage, 48, false);
        macroControls[static_cast<size_t>(i)].slider.setNumDecimalPlacesToDisplay(0);
        macroControls[static_cast<size_t>(i)].slider.setTextValueSuffix("%");
        refreshSliderText(macroControls[static_cast<size_t>(i)].slider);
    }

    styleLabel(routeSourceLabel, "Source", &matrixPage);
    styleLabel(routeAmountLabel, "Amount", &matrixPage);
    styleLabel(routeDestinationLabel, "Destination", &matrixPage);
    for (auto* label : { &routeSourceLabel, &routeAmountLabel, &routeDestinationLabel })
        label->setJustificationType(juce::Justification::centredLeft);
    for (int i = 0; i < r6::routeCount; ++i)
    {
        const auto prefix = "mod" + juce::String(i + 1) + "_";
        auto& source = routeSources[static_cast<size_t>(i)];
        auto& destination = routeDestinations[static_cast<size_t>(i)];
        source.addItemList(r6::modulationSources(), 1);
        destination.addItemList(r6::modulationDestinations(), 1);
        matrixPage.addAndMakeVisible(source); matrixPage.addAndMakeVisible(destination);
        routeSourceAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, prefix + "source", source);
        routeDestinationAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, prefix + "destination", destination);
        auto& amount = routeAmounts[static_cast<size_t>(i)];
        addControl(amount, prefix + "amount", "", &matrixPage);
        amount.slider.setSliderStyle(juce::Slider::LinearHorizontal);
        amount.slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 42, 18);
        amount.slider.textFromValueFunction = &formatAmount;
        amount.slider.valueFromTextFunction = &parseAmount;
        refreshSliderText(amount.slider);
        auto& remove = routeRemove[static_cast<size_t>(i)];
        remove.setButtonText(utf8("\xc3\x97")); // multiplication sign
        remove.onClick = [this, i] { removeRoute(i); };
        matrixPage.addAndMakeVisible(remove);
    }
    addRoute.onClick = [this]
    {
        const auto count = static_cast<int>(processor.parameters.getRawParameterValue("modrows")->load());
        const auto next = juce::jmin(r6::routeCount, count + 1);
        setParameter("modrows", static_cast<float>(next));
        routePageOffset = ((next - 1) / 4) * 4;
        refreshRoutes();
    };
    addAndMakeVisible(addRoute);
    previousRoutePage.onClick = [this] { routePageOffset = juce::jmax(0, routePageOffset - 4); refreshRoutes(); };
    nextRoutePage.onClick = [this] { routePageOffset += 4; refreshRoutes(); };
    addAndMakeVisible(previousRoutePage);
    addAndMakeVisible(nextRoutePage);
    styleLabel(routePageLabel, "");

    addControl(master, "master", "", nullptr, 0, true, false);
    master.slider.setNumDecimalPlacesToDisplay(1);
    master.slider.setTextValueSuffix(" dB");
    addControl(glideControl, "glide", "Glide", nullptr, 34, true);
    glideControl.slider.textFromValueFunction = &formatTimeMs;
    glideControl.slider.valueFromTextFunction = &parseTimeMs;
    refreshSliderText(glideControl.slider);
    addControl(detuneControl, "detune", "Detune", nullptr, 48, true);
    detuneControl.slider.textFromValueFunction = &formatDetune;
    refreshSliderText(detuneControl.slider);
    addControl(spreadControl, "spread", "Spread", nullptr, 48, true);
    spreadControl.slider.setNumDecimalPlacesToDisplay(0);
    spreadControl.slider.setTextValueSuffix("%");
    refreshSliderText(spreadControl.slider);

    voiceMode.addItemList(juce::StringArray { "Poly", "Mono", "Unison" }, 1);
    glideMode.addItemList(juce::StringArray { "Portamento", "Always" }, 1);
    addAndMakeVisible(voiceMode); addAndMakeVisible(glideMode);
    voiceModeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, "voicemode", voiceMode);
    glideModeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, "glidemode", glideMode);

    styleLabel(polyphonyLabel, "Polyphony");
    for (int voices = 1; voices <= 16; ++voices) polyphony.addItem(juce::String(voices), voices);
    addAndMakeVisible(polyphony);
    polyphonyAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, "polyphony", polyphony);

    // Discrete Global values are dropdowns (as in the concept), not micro-knobs.
    styleLabel(voiceModeLabel, "Voice Mode");
    styleLabel(bendLabel, "Pitch Bend");
    styleLabel(transposeLabel, "Transpose");
    styleLabel(glideModeLabel, "Glide Mode");
    styleLabel(unisonLabel, "Unison");
    for (int value = -24; value <= 24; ++value)
        transposeBox.addItem(value > 0 ? "+" + juce::String(value) : juce::String(value), value + 25);
    addAndMakeVisible(transposeBox);
    transposeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, "transpose", transposeBox);
    for (int value = 0; value <= 24; ++value)
        bendBox.addItem(utf8("\xc2\xb1") + juce::String(value), value + 1); // plus-minus sign
    addAndMakeVisible(bendBox);
    bendAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, "bendrange", bendBox);
    for (int value = 1; value <= r6::maxUnison; ++value)
        unisonBox.addItem(juce::String(value), value);
    addAndMakeVisible(unisonBox);
    unisonAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, "unison", unisonBox);

    setSection(0);
    refreshRoutes();
    setSize(width, height);
    startTimerHz(30);
}

R6SynthEditor::~R6SynthEditor() { setLookAndFeel(nullptr); }

void R6SynthEditor::styleLabel(juce::Label& label, const juce::String& text, juce::Component* parent)
{
    label.setText(text, juce::dontSendNotification);
    label.setColour(juce::Label::textColourId, juce::Colour(0xffcfe0f5));
    label.setJustificationType(juce::Justification::centred);
    label.setFont(hardwareLookAndFeel.makeMediumFont(9.5f));
    (parent != nullptr ? *parent : static_cast<juce::Component&>(*this)).addAndMakeVisible(label);
}

void R6SynthEditor::addControl(Control& control, const juce::String& id, const juce::String& label, juce::Component* parent,
                               int textBoxWidth, bool labelAbove, bool showTextBox)
{
    juce::ignoreUnused(labelAbove);
    styleLabel(control.label, label, parent);
    control.label.setFont(hardwareLookAndFeel.makeMediumFont(10.0f));
    auto& owner = parent != nullptr ? *parent : static_cast<juce::Component&>(*this);
    control.slider.setSliderStyle(juce::Slider::RotaryVerticalDrag);
    if (showTextBox)
        control.slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, textBoxWidth, 11);
    else
    {
        control.slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        control.slider.setPopupDisplayEnabled(true, true, this);
    }
    owner.addAndMakeVisible(control.slider);
    control.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(processor.parameters, id, control.slider);
}

void R6SynthEditor::placeControl(Control& control, juce::Rectangle<int> area, bool labelAbove)
{
    if (control.label.getText().isEmpty())
    {
        control.label.setVisible(false);
        control.slider.setBounds(area);
        return;
    }
    control.label.setVisible(true);
    if (labelAbove)
    {
        control.label.setBounds(area.removeFromTop(10));
        control.slider.setBounds(area);
    }
    else
    {
        control.slider.setBounds(area.withHeight(area.getHeight() - 10));
        control.label.setBounds(area.getX(), area.getBottom() - 10, area.getWidth(), 10);
    }
}

void R6SynthEditor::paint(juce::Graphics& g)
{
    auto background = juce::ColourGradient(juce::Colour(0xff16294d), 0.0f, 0.0f,
                                           juce::Colour(0xff050b18), 0.0f, static_cast<float>(height), false);
    g.setGradientFill(background);
    g.fillAll();

    // Banner inside its metallic chassis frame, with a molded divider below.
    if (header.isValid())
        g.drawImage(header, 0, 0, width, bannerHeight, 0, 0, header.getWidth(), bannerHeight);
    else
    {
        g.setColour(juce::Colour(0xff1c3560));
        g.fillRect(0, 0, width, bannerHeight);
    }
    {
        auto frame = juce::ColourGradient(juce::Colour(0xffd7e3f2), 0.0f, 0.0f,
                                          juce::Colour(0xff22385e), static_cast<float>(width), static_cast<float>(bannerHeight), false);
        frame.addColour(0.5, juce::Colour(0xff5f7fae));
        g.setGradientFill(frame);
        g.drawRect(1, 1, width - 2, bannerHeight - 2, 2);
    }
    {
        auto divider = juce::ColourGradient(juce::Colour(0xffd7e3f2), 0.0f, static_cast<float>(bannerHeight),
                                            juce::Colour(0xff22385e), 0.0f, static_cast<float>(bannerHeight + 5), false);
        divider.addColour(0.5, juce::Colour(0xff5f7fae));
        g.setGradientFill(divider);
        g.fillRect(0, bannerHeight, width, 5);
        g.setColour(juce::Colours::black.withAlpha(0.6f));
        g.drawHorizontalLine(static_cast<float>(bannerHeight + 5), 0.0f, static_cast<float>(width));
    }

    // Preset bar: recessed name display, tight button clusters, brand in the middle gap.
    drawRacingPanel(g, { 8.0f, 95.0f, 1154.0f, 27.0f });
    {
        g.setColour(lcdBackground);
        g.fillRoundedRectangle(158.0f, 99.0f, 340.0f, 19.0f, 3.0f);
        g.setColour(juce::Colours::black.withAlpha(0.7f));
        g.drawHorizontalLine(100.0f, 161.0f, 495.0f);
        g.setColour(juce::Colour(0xff2a4a76));
        g.drawHorizontalLine(117.0f, 161.0f, 495.0f);
        g.setColour(inkOutline);
        g.drawRoundedRectangle(158.0f, 99.0f, 340.0f, 19.0f, 3.0f, 1.0f);
    }
    drawSkewedText(g, "RIDGE SYNTH R-6", { 680.0f, 99.0f, 180.0f, 19.0f },
                   hardwareLookAndFeel.makeBoldFont(11.0f), juce::Colour(0xff9fc0e8).withAlpha(0.55f), juce::Justification::centred);

    // Oscillator / filter rows and the mixer share one row grid.
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        const auto y = static_cast<float>(rowTop + i * rowHeight);
        drawRacingPanel(g, { 8.0f, y, 488.0f, static_cast<float>(rowPanelHeight) });
        drawRibbon(g, { 10.0f, y + 2.0f, 84.0f, static_cast<float>(rowPanelHeight - 4) },
                   "OSC " + juce::String(i + 1), hardwareLookAndFeel.makeBoldFont(15.0f), true);
        drawRacingPanel(g, { 504.0f, y, 442.0f, static_cast<float>(rowPanelHeight) }, true);
        drawRibbon(g, { 506.0f, y + 2.0f, 140.0f, 15.0f },
                   "FILTER " + juce::String(i + 1) + " " + utf8("\xe2\x80\x93") + " LADDER",
                   hardwareLookAndFeel.makeBoldFont(11.0f), false);
    }

    drawRacingPanel(g, { static_cast<float>(mixerX), static_cast<float>(rowTop), static_cast<float>(mixerWidth),
                         static_cast<float>(masterStripTop + 44 - rowTop) });
    drawRibbon(g, { static_cast<float>(mixerX + 2), static_cast<float>(rowTop + 2), 104.0f, 17.0f },
               "MIXER", hardwareLookAndFeel.makeBoldFont(12.0f), false);
    g.setFont(hardwareLookAndFeel.makeMediumFont(11.0f));
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        const auto y = rowTop + i * rowHeight;
        g.setColour(juce::Colour(0xffe8eef8));
        g.drawText("OSC " + juce::String(i + 1), mixerX + 10, y + 14, 52, 18, juce::Justification::centredLeft);
        g.setColour(juce::Colours::white.withAlpha(0.14f));
        g.drawHorizontalLine(static_cast<float>(y + rowPanelHeight + 2), static_cast<float>(mixerX + 10),
                             static_cast<float>(mixerX + mixerWidth - 10));
    }

    // Master strip at the foot of the Mixer: hero knob + stereo LED meter.
    g.setColour(juce::Colour(0xff7fd4ff).withAlpha(0.45f));
    g.drawHorizontalLine(static_cast<float>(masterStripTop), static_cast<float>(mixerX + 8),
                         static_cast<float>(mixerX + mixerWidth - 8));
    drawSkewedText(g, "MASTER", { static_cast<float>(mixerX + 8), static_cast<float>(masterStripTop + 8), 64.0f, 14.0f },
                   hardwareLookAndFeel.makeBoldFont(13.0f), juce::Colours::white, juce::Justification::centredLeft);
    g.setColour(juce::Colour(0xff9db4d4));
    g.setFont(hardwareLookAndFeel.makeMediumFont(8.5f));
    g.drawText("Level", mixerX + 8, masterStripTop + 24, 64, 10, juce::Justification::centredLeft);
    drawMeterColumn(g, { 1100.0f, static_cast<float>(masterStripTop + 6), 17.0f, 32.0f }, displayedPeakLeft);
    drawMeterColumn(g, { 1121.0f, static_cast<float>(masterStripTop + 6), 17.0f, 32.0f }, displayedPeakRight);

    // Bottom command centre panels (Mod Matrix is always visible).
    drawRacingPanel(g, { 8.0f, static_cast<float>(bottomY), 362.0f, static_cast<float>(bottomHeight) });
    drawRibbon(g, { 10.0f, static_cast<float>(bottomY + 2), 132.0f, 19.0f },
               "MOD MATRIX", hardwareLookAndFeel.makeBoldFont(12.0f), false);
    drawRacingPanel(g, { 378.0f, static_cast<float>(bottomY), 452.0f, static_cast<float>(bottomHeight) });
    drawRacingPanel(g, { 838.0f, static_cast<float>(bottomY), 324.0f, static_cast<float>(bottomHeight) });
    drawRibbon(g, { 840.0f, static_cast<float>(bottomY + 2), 96.0f, 19.0f },
               "GLOBAL", hardwareLookAndFeel.makeBoldFont(12.0f), false);

    drawFooter(g, hardwareLookAndFeel);
}

void R6SynthEditor::resized()
{
    browseButton.setBounds(14, 99, 84, 19);
    previousButton.setBounds(102, 99, 24, 19);
    nextButton.setBounds(130, 99, 24, 19);
    presetName.setBounds(166, 99, 324, 19);
    favoriteButton.setBounds(502, 99, 28, 19);
    saveButton.setBounds(534, 99, 52, 19);
    saveAsButton.setBounds(590, 99, 68, 19);
    initButton.setBounds(882, 99, 52, 19);
    undoButton.setBounds(938, 99, 56, 19);
    redoButton.setBounds(998, 99, 56, 19);
    compareButton.setBounds(1058, 99, 44, 19);
    slotA.setBounds(1106, 99, 26, 19);
    slotB.setBounds(1136, 99, 26, 19);

    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        const int y = rowTop + i * rowHeight;
        waveformLabels[static_cast<size_t>(i)].setBounds(100, y + 3, 108, 10);
        waveforms[static_cast<size_t>(i)].setBounds(98, y + 15, 112, 20);
        waveformGlyphs[static_cast<size_t>(i)]->setBounds(102, y + 18, 24, 14);
        placeControl(oscillatorControls[static_cast<size_t>(i)][0], { 216, y + 2, 38, 45 });
        placeControl(oscillatorControls[static_cast<size_t>(i)][1], { 260, y + 2, 42, 45 });
        placeControl(oscillatorControls[static_cast<size_t>(i)][2], { 308, y + 2, 46, 45 });
        placeControl(oscillatorControls[static_cast<size_t>(i)][3], { 362, y + 2, 54, 45 }, false);
        placeControl(oscillatorControls[static_cast<size_t>(i)][4], { 424, y + 2, 54, 45 }, false);
        filterModes[static_cast<size_t>(i)].setBounds(510, y + 19, 124, 20);
        filterGlyphs[static_cast<size_t>(i)]->setBounds(514, y + 22, 24, 14);
        for (int n = 0; n < 4; ++n)
            placeControl(oscillatorControls[static_cast<size_t>(i)][static_cast<size_t>(n + 5)],
                         { 644 + n * 72, y + 2, 62, 45 }, false);
        placeControl(mixerControls[static_cast<size_t>(i)], { 1026, y + 9, 44, 28 });
        soloButtons[static_cast<size_t>(i)].setBounds(1076, y + 12, 24, 22);
        muteButtons[static_cast<size_t>(i)].setBounds(1104, y + 12, 24, 22);
    }
    placeControl(master, { 1030, masterStripTop + 3, 44, 36 });

    // Mod Matrix header pager + add button, clear of the ribbon.
    previousRoutePage.setBounds(252, bottomY + 3, 20, 17);
    routePageLabel.setBounds(274, bottomY + 3, 48, 17);
    nextRoutePage.setBounds(324, bottomY + 3, 20, 17);
    addRoute.setBounds(346, bottomY + 3, 20, 17);
    matrixPage.setBounds(16, bottomY + 28, 346, 118);
    routeSourceLabel.setBounds(0, 0, 88, 12);
    routeAmountLabel.setBounds(94, 0, 84, 12);
    routeDestinationLabel.setBounds(184, 0, 124, 12);

    sectionTabs[0].setBounds(386, bottomY + 3, 118, 19);
    sectionTabs[1].setBounds(508, bottomY + 3, 64, 19);
    sectionTabs[2].setBounds(576, bottomY + 3, 72, 19);
    envelopePage.setBounds(384, bottomY + 26, 440, 122);
    lfoPage.setBounds(384, bottomY + 26, 440, 122);
    macroPage.setBounds(384, bottomY + 26, 440, 122);
    envelopeGraph.setBounds(2, 28, 168, 90);
    for (int e = 0; e < 4; ++e)
    {
        envelopeTabs[static_cast<size_t>(e)].setBounds(2 + e * 50, 2, 46, 18);
        envelopeModes[static_cast<size_t>(e)].setBounds(338, 2, 98, 20);
    }
    envelopeModeLabel.setBounds(300, 4, 36, 16);
    layoutEnvelopeControls();

    for (int l = 0; l < r6::lfoCount; ++l)
    {
        const int y = 8 + l * 58;
        lfoTitleLabels[static_cast<size_t>(l)].setBounds(2, y + 16, 44, 14);
        placeControl(lfoControls[static_cast<size_t>(l)][0], { 52, y, 64, 54 });
        placeControl(lfoControls[static_cast<size_t>(l)][1], { 122, y, 64, 54 });
        lfoShapes[static_cast<size_t>(l)].setBounds(196, y + 16, 116, 22);
        lfoGlyphs[static_cast<size_t>(l)]->setBounds(200, y + 20, 24, 14);
        lfoSyncs[static_cast<size_t>(l)].setBounds(322, y + 16, 66, 22);
    }
    for (int i = 0; i < r6::macroCount; ++i)
        placeControl(macroControls[static_cast<size_t>(i)], { 44 + i * 92, 8, 76, 104 }, false);

    polyphonyLabel.setBounds(848, bottomY + 26, 54, 10);
    polyphony.setBounds(846, bottomY + 38, 58, 20);
    voiceModeLabel.setBounds(910, bottomY + 26, 70, 10);
    voiceMode.setBounds(910, bottomY + 38, 74, 20);
    bendLabel.setBounds(990, bottomY + 26, 64, 10);
    bendBox.setBounds(990, bottomY + 38, 68, 20);
    transposeLabel.setBounds(1060, bottomY + 26, 50, 10);
    transposeBox.setBounds(1060, bottomY + 38, 52, 20);
    placeControl(glideControl, { 1112, bottomY + 24, 40, 40 });

    glideModeLabel.setBounds(848, bottomY + 84, 104, 10);
    glideMode.setBounds(848, bottomY + 96, 108, 20);
    unisonLabel.setBounds(962, bottomY + 84, 56, 10);
    unisonBox.setBounds(962, bottomY + 96, 60, 20);
    placeControl(detuneControl, { 1028, bottomY + 84, 52, 52 });
    placeControl(spreadControl, { 1086, bottomY + 84, 52, 52 });

    refreshRoutes();
}

void R6SynthEditor::timerCallback()
{
    float peakLeft = 0.0f, peakRight = 0.0f;
    processor.takePeaks(peakLeft, peakRight);
    displayedPeakLeft = juce::jmax(peakLeft, displayedPeakLeft * 0.88f);
    displayedPeakRight = juce::jmax(peakRight, displayedPeakRight * 0.88f);

    const auto count = static_cast<int>(processor.parameters.getRawParameterValue("modrows")->load());
    if (count != lastRouteCount) refreshRoutes();

    for (auto& glyph : waveformGlyphs) glyph->repaint();
    for (auto& glyph : filterGlyphs) glyph->repaint();
    for (auto& glyph : lfoGlyphs) if (glyph != nullptr) glyph->repaint();

    const auto mode = envelopeModes[static_cast<size_t>(selectedEnvelope)].getSelectedItemIndex();
    if (mode != lastEnvelopeMode)
    {
        lastEnvelopeMode = mode;
        if (selectedSection == 0) layoutEnvelopeControls();
    }

    envelopeGraph.repaint();
    updatePresetDisplay();
    repaint(1096, masterStripTop + 2, 46, 44);
}

void R6SynthEditor::setSection(int index)
{
    selectedSection = index;
    for (int i = 0; i < 3; ++i)
        sectionTabs[static_cast<size_t>(i)].setToggleState(i == index, juce::dontSendNotification);
    envelopePage.setVisible(index == 0);
    lfoPage.setVisible(index == 1);
    macroPage.setVisible(index == 2);
    if (index == 0) updateEnvelopeSelection();
}

void R6SynthEditor::updateEnvelopeSelection()
{
    for (int e = 0; e < 4; ++e)
    {
        const bool visible = e == selectedEnvelope;
        envelopeTabs[static_cast<size_t>(e)].setToggleState(visible, juce::dontSendNotification);
        envelopeModes[static_cast<size_t>(e)].setVisible(visible);
        if (!visible)
            for (auto& control : envelopeControls[static_cast<size_t>(e)])
            {
                control.label.setVisible(false);
                control.slider.setVisible(false);
            }
    }
    envelopeModeLabel.setVisible(true);
    lastEnvelopeMode = envelopeModes[static_cast<size_t>(selectedEnvelope)].getSelectedItemIndex();
    layoutEnvelopeControls();
    envelopeGraph.repaint();
}

void R6SynthEditor::layoutEnvelopeControls()
{
    // Stage knobs that do not exist in the selected mode are hidden and the
    // remaining knobs spread out to fill the space: Hold only exists in
    // AHDSR, Sustain does not exist in AD. The panel, the graph and the Mode
    // dropdown therefore never contradict each other.
    const auto mode = envelopeModes[static_cast<size_t>(selectedEnvelope)].getSelectedItemIndex();
    const bool showHold = mode == 2;
    const bool showSustain = mode != 1;
    static constexpr int order[] = { 0, 1, 2, 3, 4 }; // Attack, Hold, Decay, Sustain, Release
    const int count = (showHold ? 1 : 0) + (showSustain ? 1 : 0) + 3;
    const int cellWidth = count >= 5 ? 48 : count == 4 ? 56 : 64;
    const int gap = count >= 5 ? 5 : 12;
    const int totalWidth = count * cellWidth + (count - 1) * gap;
    int x = 176 + (260 - totalWidth) / 2;
    for (int index : order)
    {
        auto& control = envelopeControls[static_cast<size_t>(selectedEnvelope)][static_cast<size_t>(index)];
        if ((index == 1 && !showHold) || (index == 3 && !showSustain))
        {
            control.label.setVisible(false);
            control.slider.setVisible(false);
            continue;
        }
        placeControl(control, { x, 28, cellWidth, 92 }, false);
        control.label.setVisible(true);
        control.slider.setVisible(true);
        x += cellWidth + gap;
    }
    envelopeGraph.repaint();
}
void R6SynthEditor::setParameter(const juce::String& id, float value)
{
    if (auto* parameter = processor.parameters.getParameter(id))
    {
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
        parameter->endChangeGesture();
    }
}
void R6SynthEditor::refreshRoutes()
{
    lastRouteCount = juce::jlimit(1, r6::routeCount, static_cast<int>(processor.parameters.getRawParameterValue("modrows")->load()));
    // The always-visible matrix shows four routes at a time; the pager steps
    // through the remaining slots (routes 5-8) without hiding the matrix.
    const auto maxOffset = lastRouteCount > 4 ? ((lastRouteCount - 1) / 4) * 4 : 0;
    routePageOffset = juce::jlimit(0, maxOffset, (routePageOffset / 4) * 4);
    for (int i = 0; i < r6::routeCount; ++i)
    {
        const auto visible = i >= routePageOffset && i < routePageOffset + 4 && i < lastRouteCount;
        const int y = 16 + (i - routePageOffset) * 24;
        routeSources[static_cast<size_t>(i)].setBounds(0, y, 88, 20);
        routeAmounts[static_cast<size_t>(i)].slider.setBounds(94, y, 84, 20);
        routeAmounts[static_cast<size_t>(i)].label.setVisible(false);
        routeDestinations[static_cast<size_t>(i)].setBounds(184, y, 124, 20);
        routeRemove[static_cast<size_t>(i)].setBounds(312, y, 18, 20);
        routeSources[static_cast<size_t>(i)].setVisible(visible);
        routeDestinations[static_cast<size_t>(i)].setVisible(visible);
        routeAmounts[static_cast<size_t>(i)].slider.setVisible(visible);
        routeRemove[static_cast<size_t>(i)].setVisible(visible);
    }
    routePageLabel.setText(juce::String(routePageOffset + 1) + "-" + juce::String(juce::jmin(lastRouteCount, routePageOffset + 4))
                               + " / " + juce::String(lastRouteCount), juce::dontSendNotification);
    previousRoutePage.setEnabled(routePageOffset > 0);
    nextRoutePage.setEnabled(routePageOffset + 4 < lastRouteCount);
    addRoute.setEnabled(lastRouteCount < r6::routeCount);
}
void R6SynthEditor::removeRoute(int index)
{
    if (index < 0 || index >= lastRouteCount) return;
    static constexpr const char* fields[] { "source", "destination", "amount" };
    for (int i = index; i < lastRouteCount; ++i)
        for (const auto* field : fields)
        {
            const auto dst = "mod" + juce::String(i + 1) + "_" + field;
            const auto src = "mod" + juce::String(i + 2) + "_" + field;
            const auto value = i + 1 < lastRouteCount ? processor.parameters.getRawParameterValue(src)->load() : 0.0f;
            setParameter(dst, value);
        }
    if (lastRouteCount > 1) setParameter("modrows", static_cast<float>(lastRouteCount - 1));
    refreshRoutes();
}

void R6SynthEditor::updatePresetDisplay()
{
    const auto name = processor.parameters.state.getProperty("presetName", "Init").toString();
    if (presetName.getText() != name) presetName.setText(name, juce::dontSendNotification);
    favoriteButton.setToggleState(static_cast<bool>(processor.parameters.state.getProperty("favorite", false)), juce::dontSendNotification);
    slotA.setToggleState(processor.getComparisonSlot() == 0, juce::dontSendNotification);
    slotB.setToggleState(processor.getComparisonSlot() == 1, juce::dontSendNotification);
    undoButton.setEnabled(processor.undoManager.canUndo());
    redoButton.setEnabled(processor.undoManager.canRedo());
}
void R6SynthEditor::showPresetBrowser()
{
    juce::PopupMenu menu;
    menu.addItem(1, "Browse files...");
    juce::PopupMenu favoriteMenu;
    juce::Array<juce::File> files;
    const auto& properties = favorites->getAllProperties();
    const auto keys = properties.getAllKeys();
    for (const auto& key : keys)
    {
        if (!favorites->getBoolValue(key)) continue;
        const juce::File file(key);
        if (!file.existsAsFile()) continue;
        files.add(file);
        favoriteMenu.addItem(100 + files.size() - 1, file.getFileNameWithoutExtension());
    }
    if (!files.isEmpty()) menu.addSubMenu("Favorites", favoriteMenu);
    juce::Component::SafePointer<R6SynthEditor> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&browseButton), [safe, files](int result)
    {
        if (safe == nullptr) return;
        if (result == 1) safe->browsePreset();
        else if (result >= 100 && result - 100 < files.size()) safe->loadPreset(files[result - 100]);
    });
}
void R6SynthEditor::browsePreset()
{
    auto directory = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("R6-Synth/Presets");
    directory.createDirectory();
    presetChooser = std::make_unique<juce::FileChooser>("Load R6 preset", directory, "*.r6preset");
    juce::Component::SafePointer<R6SynthEditor> safe(this);
    presetChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe](const juce::FileChooser& chooser)
        {
            if (safe == nullptr) return;
            const auto file = chooser.getResult();
            safe->presetChooser.reset();
            if (file != juce::File()) safe->loadPreset(file);
        });
}
void R6SynthEditor::loadPreset(const juce::File& file)
{
    if (!file.existsAsFile() || file.getSize() <= 0 || file.getSize() > 4 * 1024 * 1024) return;
    juce::MemoryBlock data;
    if (!file.loadFileAsData(data) || !processor.restoreState(data.getData(), static_cast<int>(data.getSize()))) return;
    currentPresetFile = file;
    processor.parameters.state.setProperty("presetName", file.getFileNameWithoutExtension(), nullptr);
    processor.parameters.state.setProperty("favorite", favorites->getBoolValue(file.getFullPathName(),
                                           static_cast<bool>(processor.parameters.state.getProperty("favorite", false))), nullptr);
    updatePresetDisplay();
}
void R6SynthEditor::savePreset(bool saveAs)
{
    if (!saveAs && currentPresetFile != juce::File())
    {
        juce::MemoryBlock data;
        processor.getStateInformation(data);
        if (!currentPresetFile.replaceWithData(data.getData(), data.getSize()))
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "R6-Synth", "Could not save the preset.");
        return;
    }
    auto directory = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("R6-Synth/Presets");
    directory.createDirectory();
    presetChooser = std::make_unique<juce::FileChooser>("Save R6 preset", directory.getChildFile("New Preset.r6preset"), "*.r6preset");
    juce::Component::SafePointer<R6SynthEditor> safe(this);
    presetChooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
        [safe](const juce::FileChooser& chooser)
        {
            if (safe == nullptr) return;
            auto file = chooser.getResult();
            safe->presetChooser.reset();
            if (file == juce::File()) return;
            if (!file.hasFileExtension("r6preset")) file = juce::File(file.getFullPathName() + ".r6preset");
            const auto oldName = safe->processor.parameters.state.getProperty("presetName", "Init");
            safe->processor.parameters.state.setProperty("presetName", file.getFileNameWithoutExtension(), nullptr);
            juce::MemoryBlock data;
            safe->processor.getStateInformation(data);
            if (file.replaceWithData(data.getData(), data.getSize()))
            {
                safe->currentPresetFile = file;
                safe->favorites->setValue(file.getFullPathName(), safe->favoriteButton.getToggleState());
            }
            else
            {
                safe->processor.parameters.state.setProperty("presetName", oldName, nullptr);
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "R6-Synth", "Could not save the preset.");
            }
            safe->updatePresetDisplay();
        });
}
void R6SynthEditor::stepPreset(int direction)
{
    auto directory = currentPresetFile == juce::File()
        ? juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("R6-Synth/Presets")
        : currentPresetFile.getParentDirectory();
    auto files = directory.findChildFiles(juce::File::findFiles, false, "*.r6preset");
    files.sort();
    if (files.isEmpty()) return;
    const int current = files.indexOf(currentPresetFile);
    const int next = current < 0 ? (direction > 0 ? 0 : files.size() - 1)
                                 : (current + direction + files.size()) % files.size();
    loadPreset(files[next]);
}
void R6SynthEditor::initialisePreset()
{
    processor.undoManager.beginNewTransaction("Init");
    for (auto* parameter : processor.getParameters())
    {
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost(parameter->getDefaultValue());
        parameter->endChangeGesture();
    }
    processor.parameters.state.setProperty("presetName", "Init", nullptr);
    processor.parameters.state.setProperty("favorite", false, nullptr);
    currentPresetFile = juce::File();
    updatePresetDisplay();
}
void R6SynthEditor::switchSlot(int next)
{
    if (processor.switchComparison(next))
    {
        currentPresetFile = juce::File();
        updatePresetDisplay();
    }
}


void R6SynthEditor::EnvelopeGraph::paint(juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat().reduced(2.0f);
    // Recessed bezel with shadowed top edge and a lit bottom inner edge.
    g.setColour(juce::Colour(0xff050b16));
    g.fillRoundedRectangle(area, 4.0f);
    g.setColour(juce::Colour(0xff1d3a5f));
    g.drawRoundedRectangle(area.reduced(0.5f), 4.0f, 1.0f);
    g.setColour(juce::Colours::black.withAlpha(0.6f));
    g.drawHorizontalLine(area.getY() + 1.0f, area.getX() + 4.0f, area.getRight() - 4.0f);

    // Blueprint grid.
    g.setColour(juce::Colour(0xff7fd4ff).withAlpha(0.10f));
    for (int i = 1; i < 8; ++i)
    {
        const auto x = area.getX() + area.getWidth() * static_cast<float>(i) / 8.0f;
        g.drawVerticalLine(x, area.getY() + 3.0f, area.getBottom() - 3.0f);
    }
    for (int i = 1; i < 4; ++i)
    {
        const auto y = area.getY() + area.getHeight() * static_cast<float>(i) / 4.0f;
        g.drawHorizontalLine(y, area.getX() + 3.0f, area.getRight() - 3.0f);
    }

    const auto& controls = owner.envelopeControls[static_cast<size_t>(owner.selectedEnvelope)];
    const auto attack = controls[0].slider.getValue() * 0.001;
    const auto hold = controls[1].slider.getValue() * 0.001;
    const auto decay = controls[2].slider.getValue() * 0.001;
    const auto sustain = controls[3].slider.getValue() * 0.01;
    const auto release = controls[4].slider.getValue() * 0.001;
    const auto mode = owner.envelopeModes[static_cast<size_t>(owner.selectedEnvelope)].getSelectedItemIndex();
    // Hold plateau exists only in AHDSR mode, matching the visible knobs.
    const auto holdTime = mode == 2 ? hold : 0.0;
    const auto sustainTime = mode == 1 ? 0.0 : 0.5;
    const auto total = juce::jmax(0.001, attack + holdTime + decay + sustainTime + release);
    const auto x = [&](double time) { return area.getX() + 3.0f + static_cast<float>(time / total) * (area.getWidth() - 6.0f); };
    const auto bottom = area.getBottom() - 3.0f, top = area.getY() + 3.0f;
    const auto sustainY = bottom - static_cast<float>(mode == 1 ? 0.0 : sustain) * (bottom - top);

    juce::Path line;
    line.startNewSubPath(x(0), bottom);
    line.lineTo(x(attack), top);
    line.lineTo(x(attack + holdTime), top);
    line.lineTo(x(attack + holdTime + decay), sustainY);
    line.lineTo(x(attack + holdTime + decay + sustainTime), sustainY);
    line.lineTo(x(total), bottom);

    // Translucent amber area fill under the curve.
    juce::Path filled = line;
    filled.lineTo(x(total), bottom);
    filled.closeSubPath();
    auto fillGradient = juce::ColourGradient(goldBright.withAlpha(0.30f), 0.0f, top,
                                             goldBright.withAlpha(0.02f), 0.0f, bottom, false);
    g.setGradientFill(fillGradient);
    g.fillPath(filled);

    // Glowing gold stroke: wide soft halo, main line, hot core.
    g.setColour(goldBright.withAlpha(0.18f));
    g.strokePath(line, juce::PathStrokeType(5.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour(goldBright);
    g.strokePath(line, juce::PathStrokeType(2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour(goldPale);
    g.strokePath(line, juce::PathStrokeType(1.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Node dots at the stage corners.
    const juce::Point<float> nodes[] { { x(attack), top }, { x(attack + holdTime + decay), sustainY },
                                       { x(attack + holdTime + decay + sustainTime), sustainY } };
    for (const auto& node : nodes)
    {
        g.setColour(goldPale);
        g.fillEllipse(node.x - 2.5f, node.y - 2.5f, 5.0f, 5.0f);
        g.setColour(juce::Colours::black.withAlpha(0.5f));
        g.drawEllipse(node.x - 2.5f, node.y - 2.5f, 5.0f, 5.0f, 1.0f);
    }
}
