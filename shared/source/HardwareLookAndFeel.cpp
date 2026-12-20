#include "HardwareLookAndFeel.h"
#include "PluginUIAssets.h"
#include <cmath>

namespace
{
constexpr int kTextureSize = 256;

const juce::Colour kPanelBase      { 0xFF33322E };
const juce::Colour kHeaderTop      { 0xFF2B2A26 };
const juce::Colour kHeaderBottom   { 0xFF21201D };
const juce::Colour kGrooveDark     { 0xFF151412 };
const juce::Colour kGrooveLight    { 0xFF494741 };
const juce::Colour kTextPrimary    { 0xFFE5E0D5 };
const juce::Colour kTextMuted      { 0xFF9F9A8E };
const juce::Colour kTitleText      { 0xFFD9D4C8 };
const juce::Colour kAccentAmber    { 0xFFD9953B };
const juce::Colour kPopupBg        { 0xFF252421 };
const juce::Colour kPopupBorder    { 0xFF47453F };
} // namespace

HardwareLookAndFeel::HardwareLookAndFeel()
    : regularTypeface(juce::Typeface::createSystemTypefaceFor(
          PluginUIAssets::SatoshiRegular_ttf,
          static_cast<size_t>(PluginUIAssets::SatoshiRegular_ttfSize))),
      mediumTypeface(juce::Typeface::createSystemTypefaceFor(
          PluginUIAssets::SatoshiMedium_ttf,
          static_cast<size_t>(PluginUIAssets::SatoshiMedium_ttfSize))),
      boldTypeface(juce::Typeface::createSystemTypefaceFor(
          PluginUIAssets::SatoshiBold_ttf,
          static_cast<size_t>(PluginUIAssets::SatoshiBold_ttfSize))),
      panelTexture(createBrushedPanelTexture()),
      logoImage(juce::ImageFileFormat::loadFrom(
          PluginUIAssets::AquaSlopperLogo_png,
          static_cast<size_t>(PluginUIAssets::AquaSlopperLogo_pngSize)))
{
    setColour(juce::PopupMenu::backgroundColourId, kPopupBg);
    setColour(juce::PopupMenu::textColourId, kTextPrimary);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, kAccentAmber.withAlpha(0.24f));
    setColour(juce::PopupMenu::highlightedTextColourId, kTextPrimary);
}

juce::Font HardwareLookAndFeel::makeRegularFont(float height) const
{
    return juce::Font(juce::FontOptions(regularTypeface).withHeight(height));
}

juce::Font HardwareLookAndFeel::makeMediumFont(float height) const
{
    return juce::Font(juce::FontOptions(mediumTypeface).withHeight(height));
}

juce::Font HardwareLookAndFeel::makeBoldFont(float height) const
{
    return juce::Font(juce::FontOptions(boldTypeface).withHeight(height));
}

juce::Image HardwareLookAndFeel::createBrushedPanelTexture()
{
    juce::Image img(juce::Image::ARGB, kTextureSize, kTextureSize, true);
    juce::Image::BitmapData data(img, juce::Image::BitmapData::writeOnly);

    uint32_t rng = 0x13579BDFu;
    auto nextFloat = [&rng]() -> float
    {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return static_cast<float>(rng & 0xFFFFu) / 65535.0f;
    };

    // Anodized brushed aluminium: strong horizontal micro-scratches (row bias)
    // with faint vertical variation, so the faceplate catches light across
    // horizontal grain instead of reading as flat grey.
    float columnBias[kTextureSize] {};
    for (int x = 0; x < kTextureSize; ++x)
        columnBias[x] = (nextFloat() - 0.5f) * 3.0f;

    const float baseR = static_cast<float>(kPanelBase.getRed());
    const float baseG = static_cast<float>(kPanelBase.getGreen());
    const float baseB = static_cast<float>(kPanelBase.getBlue());

    for (int y = 0; y < kTextureSize; ++y)
    {
        const float rowBias = (nextFloat() - 0.5f) * 7.0f;
        for (int x = 0; x < kTextureSize; ++x)
        {
            const float grain = (nextFloat() - 0.5f) * 4.0f;
            const float delta = columnBias[x] + rowBias + grain;
            const auto r = static_cast<juce::uint8>(juce::jlimit(0, 255, juce::roundToInt(baseR + delta)));
            const auto g = static_cast<juce::uint8>(juce::jlimit(0, 255, juce::roundToInt(baseG + delta)));
            const auto b = static_cast<juce::uint8>(juce::jlimit(0, 255, juce::roundToInt(baseB + delta)));
            data.setPixelColour(x, y, juce::Colour(r, g, b));
        }
    }

    return img;
}

void HardwareLookAndFeel::drawHardwarePanel(juce::Graphics& g, juce::Rectangle<int> bounds) const
{
    g.setTiledImageFill(panelTexture, 0, 0, 1.0f);
    g.fillRect(bounds);

    // Subtle top-to-bottom lighting vignette across faceplate
    juce::ColourGradient vignette(juce::Colours::white.withAlpha(0.035f), 0.0f, static_cast<float>(bounds.getY()),
                                  juce::Colours::black.withAlpha(0.18f), 0.0f, static_cast<float>(bounds.getBottom()), false);
    g.setGradientFill(vignette);
    g.fillRect(bounds);

    // Recessed outer edge bevel
    g.setColour(kGrooveDark.withAlpha(0.75f));
    g.drawRect(bounds, 1);
    g.setColour(kGrooveLight.withAlpha(0.35f));
    g.drawRect(bounds.reduced(1), 1);
}

void HardwareLookAndFeel::drawHeaderBar(juce::Graphics& g, juce::Rectangle<int> bounds, const juce::String& title) const
{
    juce::ColourGradient grad(kHeaderTop, 0.0f, static_cast<float>(bounds.getY()),
                              kHeaderBottom, 0.0f, static_cast<float>(bounds.getBottom()), false);
    g.setGradientFill(grad);
    g.fillRect(bounds);

    // Subtle texture overlay in header
    g.setTiledImageFill(panelTexture, 0, 0, 0.25f);
    g.fillRect(bounds);

    // Top rim highlight and bottom recessed seam
    g.setColour(kGrooveLight.withAlpha(0.45f));
    g.drawHorizontalLine(bounds.getY(), static_cast<float>(bounds.getX()), static_cast<float>(bounds.getRight()));
    g.setColour(kGrooveDark);
    g.drawHorizontalLine(bounds.getBottom() - 2, static_cast<float>(bounds.getX()), static_cast<float>(bounds.getRight()));
    g.setColour(kGrooveLight.withAlpha(0.42f));
    g.drawHorizontalLine(bounds.getBottom() - 1, static_cast<float>(bounds.getX()), static_cast<float>(bounds.getRight()));

    // Spaced uppercase hardware title on the left
    juce::String spacedTitle;
    const auto upper = title.toUpperCase();
    for (int i = 0; i < upper.length(); ++i)
    {
        if (i > 0)
            spacedTitle << ' ';
        spacedTitle << upper[i];
    }

    g.setColour(kTextPrimary);
    g.setFont(makeMediumFont(16.0f));
    g.drawText(spacedTitle, bounds.withTrimmedLeft(18).withTrimmedRight(80), juce::Justification::centredLeft, true);

    // AquaSlopper logo on the right (replaces the old indicator pill)
    if (logoImage.isValid())
    {
        auto logoHeight = static_cast<float>(bounds.getHeight()) - 8.0f;
        auto logoWidth = logoHeight * static_cast<float>(logoImage.getWidth())
                       / static_cast<float>(logoImage.getHeight());
        const auto maxLogoWidth = static_cast<float>(bounds.getWidth()) * 0.25f;
        if (logoWidth > maxLogoWidth)
        {
            logoWidth = maxLogoWidth;
            logoHeight = logoWidth * static_cast<float>(logoImage.getHeight())
                       / static_cast<float>(logoImage.getWidth());
        }
        const juce::Rectangle<float> logoBounds(static_cast<float>(bounds.getRight()) - 10.0f - logoWidth,
                                                static_cast<float>(bounds.getCentreY()) - logoHeight * 0.5f,
                                                logoWidth, logoHeight);
        g.drawImage(logoImage, logoBounds);
    }
}

void HardwareLookAndFeel::drawBrandLogo(juce::Graphics& g, juce::Rectangle<float> bounds) const
{
    if (!logoImage.isValid())
        return;

    const float scale = juce::jmin(bounds.getWidth() / static_cast<float>(logoImage.getWidth()),
                                   bounds.getHeight() / static_cast<float>(logoImage.getHeight()));
    const auto logoBounds = bounds.withSizeKeepingCentre(
        static_cast<float>(logoImage.getWidth()) * scale,
        static_cast<float>(logoImage.getHeight()) * scale);
    g.drawImage(logoImage, logoBounds);
}

void HardwareLookAndFeel::drawSectionDivider(juce::Graphics& g, int x, int topY, int bottomY) const
{
    g.setColour(kGrooveDark.withAlpha(0.85f));
    g.drawVerticalLine(x, static_cast<float>(topY), static_cast<float>(bottomY));
    g.setColour(kGrooveLight.withAlpha(0.40f));
    g.drawVerticalLine(x + 1, static_cast<float>(topY), static_cast<float>(bottomY));
}

void HardwareLookAndFeel::drawGroove(juce::Graphics& g, int y, int leftX, int rightX) const
{
    g.setColour(kGrooveDark);
    g.drawHorizontalLine(y, static_cast<float>(leftX), static_cast<float>(rightX));
    g.setColour(kGrooveLight);
    g.drawHorizontalLine(y + 1, static_cast<float>(leftX), static_cast<float>(rightX));
}

void HardwareLookAndFeel::drawSectionTitle(juce::Graphics& g, const juce::String& title,
                                           int x, int y, int w, int height) const
{
    g.setColour(kTitleText);
    g.setFont(makeBoldFont(13.5f));
    g.drawFittedText(title, x, y, w, height, juce::Justification::centred, 1, 0.82f);
}

namespace
{
const juce::Identifier knobStyleKey("hardwareKnobStyle");
using Knob = HardwareLookAndFeel::Knob;

// Local coordinates: skirt radius 40, twelve o'clock at angle zero. The moulding
// turns with the control; the light on the face stays fixed to the panel.
juce::Rectangle<float> disc(float r) { return { -r, -r, 2 * r, 2 * r }; }

void drawPointerKnob(juce::Graphics& g, Knob style, float angle, bool hover, float radius)
{
    const bool ivory = style == Knob::PointerIvory;
    const auto resin = ivory ? juce::Colour(0xFFDFD2AF) : style == Knob::PointerBrown
        ? juce::Colour(0xFF793F32) : style == Knob::PointerBlue
        ? juce::Colour(0xFF3D5A80) : juce::Colour(0xFF292724);
    const auto shine = resin.interpolatedWith(juce::Colours::white, ivory ? 0.48f : 0.19f);
    g.setGradientFill(juce::ColourGradient(resin, -15, -38, resin.darker(1.3f), 15, 38, false));
    g.fillEllipse(disc(40));
    g.setColour(resin.darker(1.5f));
    g.drawEllipse(disc(37), 1.4f);
    g.setGradientFill(juce::ColourGradient(shine, -14, -31, resin.darker(0.7f), 10, 34, false));
    g.fillEllipse(disc(35));

    const juce::Point<float> origin;
    const int ribs = radius < 25.0f ? 32 : 64;
    for (int i = 0; i < ribs; ++i)
    {
        const auto a = angle + juce::MathConstants<float>::twoPi * static_cast<float>(i) / static_cast<float>(ribs);
        g.setColour(juce::Colours::black.withAlpha(0.46f));
        g.drawLine({ origin.getPointOnCircumference(29, a), origin.getPointOnCircumference(35, a) }, 1.3f);
        g.setColour(juce::Colours::white.withAlpha(0.24f));
        g.drawLine({ origin.getPointOnCircumference(29, a + 0.04f), origin.getPointOnCircumference(35, a + 0.04f) });
    }
    g.setGradientFill(juce::ColourGradient(shine, -12, -23, resin, 10, 29, false));
    g.fillEllipse(disc(30));
    g.setColour(hover ? kAccentAmber : shine);
    g.drawEllipse(disc(30), 1.2f);

    juce::Path nose;
    nose.startNewSubPath(-8, -27);
    nose.lineTo(-2, -45);
    nose.quadraticTo(0, -48, 2, -45);
    nose.lineTo(8, -27);
    nose.closeSubPath();
    nose.applyTransform(juce::AffineTransform::rotation(angle));
    g.setColour(juce::Colours::black.withAlpha(0.45f));
    g.fillPath(nose, juce::AffineTransform::translation(1, 2));
    g.setGradientFill(juce::ColourGradient(shine, origin.getPointOnCircumference(30, angle - 0.2f),
                                           resin.darker(0.6f), origin.getPointOnCircumference(30, angle + 0.2f), false));
    g.fillPath(nose);
    g.setColour(ivory ? kGrooveDark : kTextPrimary);
    g.drawLine({ origin.getPointOnCircumference(19, angle), origin.getPointOnCircumference(45, angle) }, 2.8f);
}

void drawSilverKnob(juce::Graphics& g, float angle, bool hover)
{
    const juce::Point<float> origin;
    g.setGradientFill(juce::ColourGradient(kGrooveLight, -18, -40, kGrooveDark, 18, 40, false));
    g.fillEllipse(disc(40));
    g.setColour(juce::Colour(0xFF100F0E));
    g.drawEllipse(disc(39), 1.8f);

    // Broad lands separated by eight concave finger grips.
    constexpr float pitch = juce::MathConstants<float>::twoPi / 8.0f;
    constexpr float halfLand = 0.19f;
    juce::Path grip;
    grip.startNewSubPath(origin.getPointOnCircumference(33, angle - halfLand));
    for (int i = 0; i < 8; ++i)
    {
        const float a = angle + pitch * static_cast<float>(i);
        grip.quadraticTo(origin.getPointOnCircumference(35, a), origin.getPointOnCircumference(33, a + halfLand));
        grip.quadraticTo(origin.getPointOnCircumference(23, a + pitch * 0.5f),
                         origin.getPointOnCircumference(33, a + pitch - halfLand));
    }
    grip.closeSubPath();
    g.setColour(juce::Colours::black.withAlpha(0.68f));
    g.fillPath(grip, juce::AffineTransform::translation(0, 3));
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xFF494844), -17, -28, kGrooveDark, 14, 28, false));
    g.fillPath(grip);
    g.setColour(hover ? kAccentAmber : kTextMuted.withAlpha(0.5f));
    g.strokePath(grip, juce::PathStrokeType(1.1f));
    g.setColour(kGrooveDark);
    g.fillEllipse(disc(25));

    // Opposed highlights and fine circular tool marks on the turned aluminium.
    g.setColour(juce::Colour(0xFFB5B4B0));
    g.fillEllipse(disc(23));
    constexpr float arc = juce::MathConstants<float>::twoPi / 96.0f;
    juce::Path wedge;
    for (int i = 0; i < 96; ++i)
    {
        const float a = static_cast<float>(i) * arc;
        const float reflection = 0.5f + 0.5f * std::cos(4.0f * a + 0.6f);
        g.setColour(juce::Colour(0xFF828383).interpolatedWith(juce::Colour(0xFFF4F2ED), reflection));
        wedge.clear();
        wedge.addTriangle(origin, origin.getPointOnCircumference(23, a), origin.getPointOnCircumference(23, a + arc * 1.4f));
        g.fillPath(wedge);
    }
    g.setColour(juce::Colours::black.withAlpha(0.10f));
    for (float r = 3; r < 23; r += 2) g.drawEllipse(disc(r), 0.6f);
    g.setColour(kTextPrimary);
    g.drawEllipse(disc(23), 0.8f);
    // Crisp pointer with cast shadow so the setting reads at a glance.
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.drawLine({ origin.getPointOnCircumference(23, angle).translated(0.0f, 1.0f),
                 origin.getPointOnCircumference(40, angle).translated(0.0f, 1.0f) }, 4.2f);
    g.setColour(kTextPrimary);
    g.drawLine({ origin.getPointOnCircumference(23, angle), origin.getPointOnCircumference(40, angle) }, 3.2f);
}

void drawSilverRedKnob(juce::Graphics& g, float angle, bool hover)
{
    const juce::Point<float> origin;
    g.setGradientFill(juce::ColourGradient(kGrooveLight, -18, -40, kGrooveDark, 18, 40, false));
    g.fillEllipse(disc(40));
    g.setColour(juce::Colour(0xFF100F0E));
    g.drawEllipse(disc(39), 1.8f);

    // Compact dark-slate skirt around a radial-brushed silver cap.
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xFF525458), -16, -34, juce::Colour(0xFF1E1F22), 16, 34, false));
    g.fillEllipse(disc(36));
    g.setColour(hover ? kAccentAmber : kTextMuted.withAlpha(0.45f));
    g.drawEllipse(disc(36), 1.1f);
    g.setColour(kGrooveDark);
    g.fillEllipse(disc(31));

    g.setColour(juce::Colour(0xFFB8B8B5));
    g.fillEllipse(disc(29));
    constexpr float arc = juce::MathConstants<float>::twoPi / 48.0f;
    juce::Path wedge;
    for (int i = 0; i < 48; ++i)
    {
        const float a = static_cast<float>(i) * arc;
        const float reflection = 0.5f + 0.5f * std::cos(4.0f * a + 0.5f);
        g.setColour(juce::Colour(0xFF8B8E90).interpolatedWith(juce::Colour(0xFFF6F5F1), reflection));
        wedge.clear();
        wedge.addTriangle(origin, origin.getPointOnCircumference(29, a), origin.getPointOnCircumference(29, a + arc * 1.4f));
        g.fillPath(wedge);
    }
    g.setColour(juce::Colours::black.withAlpha(0.09f));
    for (float r = 6.0f; r < 29.0f; r += 6.0f) g.drawEllipse(disc(r), 0.7f);
    g.setColour(kTextPrimary.withAlpha(0.85f));
    g.drawEllipse(disc(29), 0.8f);

    // Signature crimson-red hairline pointer.
    const auto p0 = origin.getPointOnCircumference(8.0f, angle);
    const auto p1 = origin.getPointOnCircumference(38.0f, angle);
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.drawLine({ p0.translated(0.0f, 1.0f), p1.translated(0.0f, 1.0f) }, 3.8f);
    g.setColour(juce::Colour(0xFFE44C35));
    g.drawLine({ p0, p1 }, 3.0f);
    g.setColour(juce::Colour(0xFFFF7A62).withAlpha(0.75f));
    g.drawLine({ origin.getPointOnCircumference(11.0f, angle), origin.getPointOnCircumference(36.0f, angle) }, 1.1f);
}
} // namespace

void HardwareLookAndFeel::setKnobStyle(juce::Slider& slider, Knob style)
{
    slider.getProperties().set(knobStyleKey, static_cast<int>(style));
    slider.repaint();
}

void HardwareLookAndFeel::drawRotarySlider(juce::Graphics& g,
                                           int x, int y, int width, int height,
                                           float sliderPosProportional,
                                           float rotaryStartAngle,
                                           float rotaryEndAngle,
                                           juce::Slider& slider)
{
    const auto bounds = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                               static_cast<float>(width), static_cast<float>(height));
    const float cx = bounds.getCentreX();
    const float cy = bounds.getCentreY();
    const float outerRadius = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.48f;
    const float angle = rotaryStartAngle + sliderPosProportional * (rotaryEndAngle - rotaryStartAngle);

    // 1. Radial dial ticks around the perimeter
    int numTicks = 11;
    const double interval = slider.getInterval();
    const double span = slider.getMaximum() - slider.getMinimum();
    bool isDiscrete = false;
    if (interval > 0.0 && span > 0.0)
    {
        const int steps = juce::roundToInt(span / interval) + 1;
        if (steps >= 2 && steps <= 24)
        {
            numTicks = steps;
            isDiscrete = true;
        }
    }

    const float tickOuterR = outerRadius * 0.99f;
    for (int i = 0; i < numTicks; ++i)
    {
        const float t = (numTicks > 1) ? static_cast<float>(i) / static_cast<float>(numTicks - 1) : 0.0f;
        const float tickAngle = rotaryStartAngle + t * (rotaryEndAngle - rotaryStartAngle);
        const bool isEndpoint = (i == 0 || i == numTicks - 1);
        const float tickInnerR = outerRadius * (isEndpoint ? 0.81f : 0.86f);

        const float sinA = std::sin(tickAngle);
        const float cosA = -std::cos(tickAngle);
        const float x1 = cx + tickInnerR * sinA;
        const float y1 = cy + tickInnerR * cosA;
        const float x2 = cx + tickOuterR * sinA;
        const float y2 = cy + tickOuterR * cosA;

        const bool isActive = isDiscrete
            ? (std::abs(t - sliderPosProportional) < (0.5f / static_cast<float>(numTicks)))
            : (t <= sliderPosProportional + 0.001f);

        if (isActive && isDiscrete)
            g.setColour(kAccentAmber);
        else if (isActive)
            g.setColour(kTextPrimary.withAlpha(0.85f));
        else
            g.setColour(kTextMuted.withAlpha(0.55f));

        g.drawLine(x1, y1, x2, y2, isEndpoint ? 1.4f : 1.1f);
    }

    // 2. Soft drop shadow onto panel
    const float skirtRadius = outerRadius * 0.77f;
    for (int layer = 3; layer >= 1; --layer)
    {
        const float expand = static_cast<float>(layer) * 1.1f;
        const float alpha = 0.20f / static_cast<float>(layer);
        g.setColour(juce::Colours::black.withAlpha(alpha));
        g.fillEllipse(cx - skirtRadius - expand * 0.4f,
                      cy - skirtRadius + 2.2f * static_cast<float>(layer) * 0.55f,
                      (skirtRadius + expand * 0.4f) * 2.0f,
                      (skirtRadius + expand * 0.4f) * 2.0f);
    }

    const auto style = static_cast<Knob>(static_cast<int>(slider.getProperties().getWithDefault(knobStyleKey, 0)));
    if (style != Knob::Standard && skirtRadius > 0.0f)
    {
        juce::Graphics::ScopedSaveState saved(g);
        g.addTransform(juce::AffineTransform::scale(skirtRadius / 40.0f).translated(cx, cy));
        if (style == Knob::FlutedSilver)
            drawSilverKnob(g, angle, slider.isMouseOverOrDragging());
        else if (style == Knob::SilverRed)
            drawSilverRedKnob(g, angle, slider.isMouseOverOrDragging());
        else
            drawPointerKnob(g, style, angle, slider.isMouseOverOrDragging(), skirtRadius);
        return;
    }

    // 3. Fluted dark bakelite skirt (rotates subtly with knob angle)
    juce::Path skirt;
    constexpr int numFlutes = 10;
    constexpr int pathPoints = 96;
    for (int i = 0; i < pathPoints; ++i)
    {
        const float theta = juce::MathConstants<float>::twoPi * static_cast<float>(i) / static_cast<float>(pathPoints);
        const float flute = 0.945f + 0.055f * std::cos(static_cast<float>(numFlutes) * (theta - angle));
        const float r = skirtRadius * flute;
        const float px = cx + r * std::sin(theta);
        const float py = cy - r * std::cos(theta);
        if (i == 0)
            skirt.startNewSubPath(px, py);
        else
            skirt.lineTo(px, py);
    }
    skirt.closeSubPath();

    juce::ColourGradient skirtGrad(juce::Colour(0xFF31302C), cx, cy - skirtRadius,
                                   juce::Colour(0xFF141311), cx, cy + skirtRadius, false);
    g.setGradientFill(skirtGrad);
    g.fillPath(skirt);

    g.setColour(juce::Colour(0xFF56544D).withAlpha(0.45f));
    g.strokePath(skirt, juce::PathStrokeType(0.9f));

    // 4. Recessed inner groove + brushed top cap
    const float capRadius = skirtRadius * 0.72f;
    g.setColour(juce::Colour(0xFF100F0E));
    g.fillEllipse(cx - capRadius - 1.2f, cy - capRadius - 1.2f, (capRadius + 1.2f) * 2.0f, (capRadius + 1.2f) * 2.0f);

    juce::ColourGradient capGrad(juce::Colour(0xFF474540), cx - capRadius * 0.5f, cy - capRadius * 0.7f,
                                 juce::Colour(0xFF1E1D1A), cx + capRadius * 0.5f, cy + capRadius * 0.8f, false);
    g.setGradientFill(capGrad);
    g.fillEllipse(cx - capRadius, cy - capRadius, capRadius * 2.0f, capRadius * 2.0f);

    // Top rim highlight
    const float rimAlpha = slider.isMouseOverOrDragging() ? 0.80f : 0.48f;
    g.setColour(slider.isMouseOverOrDragging() ? kAccentAmber.withAlpha(0.75f) : juce::Colour(0xFF6B685F).withAlpha(rimAlpha));
    g.drawEllipse(cx - capRadius, cy - capRadius, capRadius * 2.0f, capRadius * 2.0f, 1.0f);

    // 5. Crisp ivory pointer line
    const float sinP = std::sin(angle);
    const float cosP = -std::cos(angle);
    const float pInner = capRadius * 0.24f;
    const float pOuter = skirtRadius * 0.88f;

    const float pointerWidth = juce::jmax(1.4f, outerRadius * 0.08f);
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.drawLine(cx + pInner * sinP, cy + pInner * cosP + 0.8f,
               cx + pOuter * sinP, cy + pOuter * cosP + 0.8f, pointerWidth + 0.4f);

    juce::Path pointer;
    pointer.startNewSubPath(cx + pInner * sinP, cy + pInner * cosP);
    pointer.lineTo(cx + pOuter * sinP, cy + pOuter * cosP);
    g.setColour(kTextPrimary);
    g.strokePath(pointer, juce::PathStrokeType(pointerWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void HardwareLookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                                           float sliderPos, float minPos, float maxPos,
                                           juce::Slider::SliderStyle style, juce::Slider& slider)
{
    if (style == juce::Slider::LinearHorizontal)
    {
        const float cy = static_cast<float>(y) + 0.5f * static_cast<float>(height);
        const float left = static_cast<float>(x);
        const float travel = static_cast<float>(width);

        // Recessed slot cut into the sheet metal with guide track and lip.
        g.setColour(kGrooveLight.withAlpha(0.85f));
        g.fillRoundedRectangle(left - 3.0f, cy - 3.0f, travel + 7.0f, 8.0f, 3.5f);
        g.setColour(kGrooveDark);
        g.fillRoundedRectangle(left - 4.0f, cy - 4.0f, travel + 7.0f, 8.0f, 3.5f);
        g.setColour(juce::Colour(0xFF0C0B0A));
        g.fillRoundedRectangle(left - 2.0f, cy - 2.5f, travel + 4.0f, 5.0f, 2.0f);
        g.setColour(juce::Colour(0xFF3A3833).withAlpha(0.9f));
        g.fillRect(left, cy - 0.5f, travel, 1.0f);
        for (int i = 0; i <= 10; ++i)
        {
            const float tx = left + travel * static_cast<float>(i) / 10.0f;
            const bool major = i % 5 == 0;
            const float end = major ? 21.0f : 18.0f;
            g.setColour(tx <= sliderPos ? kTextPrimary.withAlpha(0.85f) : kTextMuted.withAlpha(0.55f));
            g.drawLine(tx, cy - end, tx, cy - 9.0f, major ? 1.4f : 1.0f);
            g.drawLine(tx, cy + 9.0f, tx, cy + end, major ? 1.4f : 1.0f);
        }

        // Tall rectangular cap with sharp bevel and crisp centre index.
        const juce::Rectangle<float> cap(sliderPos - 8.0f, cy - 13.0f, 16.0f, 26.0f);
        g.setColour(juce::Colours::black.withAlpha(0.60f));
        g.fillRoundedRectangle(cap.expanded(1.0f).translated(0.0f, 2.5f), 1.0f);
        juce::ColourGradient face(juce::Colour(0xFF6E6B62), sliderPos, cap.getY(),
                                  kGrooveDark, sliderPos, cap.getBottom(), false);
        face.addColour(0.16, juce::Colour(0xFF474540));
        face.addColour(0.80, juce::Colour(0xFF242320));
        g.setGradientFill(face);
        g.fillRoundedRectangle(cap, 1.0f);
        g.setColour(juce::Colours::white.withAlpha(0.28f));
        g.drawVerticalLine(static_cast<int>(cap.getX()), cap.getY() + 1.0f, cap.getBottom() - 1.0f);
        g.setColour(slider.isMouseOverOrDragging() ? kAccentAmber.withAlpha(0.75f) : kGrooveLight);
        g.drawRoundedRectangle(cap, 1.0f, 1.0f);
        for (float offset : { -5.0f, -3.0f, 3.0f, 5.0f })
        {
            g.setColour(kGrooveDark);
            g.drawLine(sliderPos + offset, cy - 10.0f, sliderPos + offset, cy + 10.0f);
            g.setColour(juce::Colours::white.withAlpha(0.14f));
            g.drawLine(sliderPos + offset + 1.0f, cy - 10.0f, sliderPos + offset + 1.0f, cy + 10.0f);
        }
        g.setColour(juce::Colours::black.withAlpha(0.6f));
        g.fillRect(sliderPos - 1.0f + 1.0f, cy - 12.0f, 2.0f, 24.0f);
        g.setColour(kTextPrimary);
        g.fillRect(sliderPos - 1.0f, cy - 12.0f, 2.0f, 24.0f);
        return;
    }

    if (style != juce::Slider::LinearVertical)
    {
        juce::LookAndFeel_V4::drawLinearSlider(g, x, y, width, height, sliderPos, minPos, maxPos, style, slider);
        return;
    }

    // J8X opts into a slim, modern handle without changing other plugins.
    if (static_cast<bool>(slider.getProperties().getWithDefault("j8xModernFader", false)))
    {
        const float cx = static_cast<float>(x) + 0.5f * static_cast<float>(width);
        const float top = static_cast<float>(y);
        const float bottom = top + static_cast<float>(height);
        const float handleWidth = juce::jmax(4.0f, juce::jmin(16.0f, static_cast<float>(width) - 4.0f));
        g.setColour(juce::Colour(0xff111c20));
        g.fillRoundedRectangle(cx - 2.0f, top, 4.0f, static_cast<float>(height), 2.0f);
        g.setColour(juce::Colour(0xff38a9a9).withAlpha(0.75f));
        g.fillRoundedRectangle(cx - 1.0f, sliderPos, 2.0f, juce::jmax(0.0f, bottom - sliderPos), 1.0f);
        for (int i = 0; i <= 10; ++i)
        {
            const float markY = top + static_cast<float>(height) * static_cast<float>(i) / 10.0f;
            const float markWidth = i % 5 == 0 ? 3.0f : 2.0f;
            g.setColour(juce::Colour(0xffb3c7c7).withAlpha(0.55f));
            g.drawHorizontalLine(juce::roundToInt(markY), cx - 6.0f - markWidth, cx - 6.0f);
            g.drawHorizontalLine(juce::roundToInt(markY), cx + 6.0f, cx + 6.0f + markWidth);
        }
        const juce::Rectangle<float> handle(cx - handleWidth * 0.5f, sliderPos - 3.0f, handleWidth, 6.0f);
        g.setColour(juce::Colours::black.withAlpha(0.5f));
        g.fillRoundedRectangle(handle.translated(0.0f, 1.5f), 3.0f);
        g.setColour(slider.isMouseOverOrDragging() ? juce::Colour(0xff9df4ef) : juce::Colour(0xff8cbdbd));
        g.fillRoundedRectangle(handle, 3.0f);
        return;
    }

    // Preserve the fader's track and markings in narrow hardware columns.
    if (width > 0 && width < 46)
    {
        juce::Graphics::ScopedSaveState saved(g);
        const float scale = static_cast<float>(width) / 46.0f;
        g.addTransform(juce::AffineTransform::translation(-static_cast<float>(x), 0.0f)
                           .scaled(scale, 1.0f).translated(static_cast<float>(x), 0.0f));
        drawLinearSlider(g, x, y, 46, height, sliderPos, minPos, maxPos, style, slider);
        return;
    }

    const float cx = static_cast<float>(x) + 0.5f * static_cast<float>(width);
    const float top = static_cast<float>(y);
    const float travel = static_cast<float>(height);

    // Recessed slot cut into the sheet metal: dark dust-felt well, metal guide
    // track down the centre, and a lower lip highlight so it reads as a hole.
    g.setColour(kGrooveLight.withAlpha(0.85f));
    g.fillRoundedRectangle(cx - 4.0f, top - 3.0f, 8.0f, travel + 7.0f, 3.5f);
    g.setColour(kGrooveDark);
    g.fillRoundedRectangle(cx - 4.0f, top - 4.0f, 8.0f, travel + 7.0f, 3.5f);
    g.setColour(juce::Colour(0xFF0C0B0A));
    g.fillRoundedRectangle(cx - 2.5f, top - 2.0f, 5.0f, travel + 4.0f, 2.0f);
    g.setColour(juce::Colour(0xFF3A3833).withAlpha(0.9f));
    g.fillRect(cx - 0.5f, top, 1.0f, travel);
    g.setColour(juce::Colours::white.withAlpha(0.10f));
    g.fillRect(cx + 0.5f, top, 1.0f, travel);
    for (int i = 0; i <= 10; ++i)
    {
        const float ty = top + travel * static_cast<float>(i) / 10.0f;
        const bool major = i % 5 == 0;
        const float end = major ? 21.0f : 18.0f;
        g.setColour(ty >= sliderPos ? kTextPrimary.withAlpha(0.85f) : kTextMuted.withAlpha(0.55f));
        g.drawLine(cx - end, ty, cx - 9.0f, ty, major ? 1.4f : 1.0f);
        g.drawLine(cx + 9.0f, ty, cx + end, ty, major ? 1.4f : 1.0f);
    }

    // Small amber index arrow beside the slot, matching the value position.
    juce::Path marker;
    marker.startNewSubPath(cx - 25.0f, sliderPos);
    marker.lineTo(cx - 19.0f, sliderPos - 4.0f);
    marker.lineTo(cx - 19.0f, sliderPos + 4.0f);
    marker.closeSubPath();
    g.setColour(kAccentAmber);
    g.fillPath(marker);

    // Short, wide rectangular cap: sharp micro-bevel, cast shadow, and a crisp
    // centre white line so it reads as cast metal, not soft rubber.
    const juce::Rectangle<float> cap(cx - 13.0f, sliderPos - 8.0f, 26.0f, 16.0f);
    g.setColour(juce::Colours::black.withAlpha(0.60f));
    g.fillRoundedRectangle(cap.expanded(1.0f).translated(0.0f, 2.5f), 1.0f);
    juce::ColourGradient face(juce::Colour(0xFF6E6B62), cx, cap.getY(),
                              kGrooveDark, cx, cap.getBottom(), false);
    face.addColour(0.16, juce::Colour(0xFF474540));
    face.addColour(0.80, juce::Colour(0xFF242320));
    g.setGradientFill(face);
    g.fillRoundedRectangle(cap, 1.0f);
    g.setColour(juce::Colours::white.withAlpha(0.28f));
    g.drawHorizontalLine(static_cast<int>(cap.getY()), cap.getX() + 1.0f, cap.getRight() - 1.0f);
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.drawHorizontalLine(static_cast<int>(cap.getBottom()) - 1, cap.getX() + 1.0f, cap.getRight() - 1.0f);
    g.setColour(slider.isMouseOverOrDragging() ? kAccentAmber.withAlpha(0.75f) : kGrooveLight);
    g.drawRoundedRectangle(cap, 1.0f, 1.0f);
    for (float offset : { -5.0f, -3.0f, 3.0f, 5.0f })
    {
        g.setColour(kGrooveDark);
        g.drawLine(cx - 10.0f, sliderPos + offset, cx + 10.0f, sliderPos + offset);
        g.setColour(juce::Colours::white.withAlpha(0.14f));
        g.drawLine(cx - 10.0f, sliderPos + offset + 1.0f, cx + 10.0f, sliderPos + offset + 1.0f);
    }
    g.setColour(juce::Colours::black.withAlpha(0.6f));
    g.fillRect(cx - 12.0f, sliderPos - 1.0f + 1.0f, 24.0f, 2.0f);
    g.setColour(kTextPrimary);
    g.fillRect(cx - 12.0f, sliderPos - 1.0f, 24.0f, 2.0f);
}

juce::Font HardwareLookAndFeel::getPopupMenuFont()
{
    return makeRegularFont(13.0f);
}

void HardwareLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int width, int height)
{
    const auto area = juce::Rectangle<int>(0, 0, width, height);
    g.setColour(kPopupBg);
    g.fillRect(area);
    g.setColour(kPopupBorder);
    g.drawRect(area, 1);
}

void HardwareLookAndFeel::drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area,
                                            bool isSeparator, bool isActive, bool isHighlighted,
                                            bool isTicked, bool hasSubMenu,
                                            const juce::String& text, const juce::String& shortcutKeyText,
                                            const juce::Drawable* icon, const juce::Colour* textColour)
{
    juce::ignoreUnused(isTicked, hasSubMenu, shortcutKeyText, icon, textColour);

    if (isSeparator)
    {
        g.setColour(kPopupBorder);
        g.drawHorizontalLine(area.getCentreY(), static_cast<float>(area.getX() + 6), static_cast<float>(area.getRight() - 6));
        return;
    }

    if (isHighlighted && isActive)
    {
        g.setColour(kAccentAmber.withAlpha(0.24f));
        g.fillRect(area.reduced(2, 1));
    }

    g.setColour(isActive ? kTextPrimary : kTextMuted);
    g.setFont(makeMediumFont(12.5f));
    g.drawText(text, area.reduced(10, 0), juce::Justification::centredLeft, true);
}

void HardwareLookAndFeel::drawIndicatorLamp(juce::Graphics& g, juce::Rectangle<float> bounds,
                                             bool lit, juce::Colour colour) const
{
    const float d = juce::jmin(bounds.getWidth(), bounds.getHeight());
    const auto rim = bounds.withSizeKeepingCentre(d, d);
    const auto lens = rim.reduced(d * 0.15f);
    const auto centre = lens.getCentre();
    if (lit)
    {
        g.setGradientFill(juce::ColourGradient(colour.withAlpha(0.38f), centre.x, centre.y,
                                               colour.withAlpha(0.0f), centre.x + d, centre.y, true));
        g.fillEllipse(rim.expanded(d * 0.5f));
    }
    g.setColour(kGrooveLight);
    g.fillEllipse(rim.translated(0.0f, 0.8f));
    g.setColour(kGrooveDark);
    g.fillEllipse(rim);
    const auto core = lit ? colour.interpolatedWith(juce::Colours::white, 0.58f) : colour.darker(3.0f);
    juce::ColourGradient glass(core, centre.x, centre.y, lit ? colour.darker(0.55f) : kGrooveDark,
                               lens.getRight(), centre.y, true);
    glass.addColour(0.65, lit ? colour : colour.darker(4.0f));
    g.setGradientFill(glass);
    g.fillEllipse(lens);
    g.setColour(juce::Colours::white.withAlpha(lit ? 0.8f : 0.32f));
    g.fillEllipse(centre.x - d * 0.21f, centre.y - d * 0.23f, d * 0.24f, d * 0.13f);
}

void HardwareLookAndFeel::drawToggleLever(juce::Graphics& g, juce::Rectangle<float> bounds,
                                          bool up, bool highlighted) const
{
    const float cx = bounds.getCentreX();
    const float cy = bounds.getCentreY();
    const float u = juce::jmin(bounds.getWidth(), bounds.getHeight()) / 40.0f;
    const float tip = cy + (up ? -14.0f : 14.0f) * u;
    const auto socket = bounds.withSizeKeepingCentre(20 * u, 20 * u);
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.fillEllipse(socket.expanded(u).translated(0.0f, 1.5f * u));

    // Heavy faceted retaining nut, recessed washer and pivot.
    juce::Path nut;
    nut.addPolygon({ cx, cy }, 6, 12 * u);
    juce::ColourGradient steel(kTextMuted, cx, cy - 12 * u, kGrooveDark, cx, cy + 12 * u, false);
    steel.addColour(0.38, kGrooveLight);
    steel.addColour(0.78, juce::Colour(0xFF656158));
    g.setGradientFill(steel);
    g.fillPath(nut);
    g.setColour(juce::Colours::black.withAlpha(0.5f));
    g.strokePath(nut, juce::PathStrokeType(0.8f), juce::AffineTransform::translation(0.0f, 1.0f));
    g.setColour(highlighted ? kAccentAmber : kTextMuted.withAlpha(0.55f));
    g.strokePath(nut, juce::PathStrokeType(0.8f));
    g.setColour(kGrooveDark);
    g.fillEllipse(socket.reduced(2 * u));
    g.setColour(kGrooveLight);
    g.fillEllipse(socket.reduced(4 * u));
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.drawLine(cx + u, cy + 2 * u, cx + u, tip + 2 * u, 9 * u);

    // Polished tapered chrome lever with an elliptical end face.
    juce::Path stem;
    stem.startNewSubPath(cx - 2.6f * u, cy);
    stem.lineTo(cx - 4.5 * u, tip);
    stem.lineTo(cx + 4.5 * u, tip);
    stem.lineTo(cx + 2.6f * u, cy);
    stem.closeSubPath();
    juce::ColourGradient chrome(kGrooveDark, cx - 4.5 * u, cy, kGrooveLight, cx + 4.5 * u, cy, false);
    chrome.addColour(0.32, kTextPrimary);
    chrome.addColour(0.58, kTextMuted);
    chrome.addColour(0.83, kHeaderTop);
    g.setGradientFill(chrome);
    g.fillPath(stem);
    g.setColour(juce::Colours::white.withAlpha(0.35f));
    g.drawLine(juce::Line<float>(cx - 1.2f * u, cy, cx - 2.4f * u, tip), 1.0f);
    const juce::Rectangle<float> end(cx - 4.5 * u, tip - 2.8f * u, 9 * u, 5.6f * u);
    g.setColour(kTextMuted);
    g.fillEllipse(end);
    g.setColour(kTextPrimary);
    g.drawEllipse(end, 0.8f);
}

void HardwareLookAndFeel::drawLatch(juce::Graphics& g, juce::Rectangle<float> bounds, Finish finish,
                                    bool on, bool down, bool highlighted) const
{
    // Muted moulded keycaps; the inset lamp, not the cap colour, signals the state.
    juce::Colour pigment = kGrooveLight;
    switch (finish)
    {
        case Finish::Graphite: break;
        case Finish::Ivory: pigment = juce::Colour(0xFFC4BBA5); break;
        case Finish::Ochre: pigment = juce::Colour(0xFFB98541); break;
        case Finish::Brick: pigment = juce::Colour(0xFFA35743); break;
        case Finish::Sage: pigment = juce::Colour(0xFF77836B); break;
        case Finish::Slate: pigment = juce::Colour(0xFF617887); break;
    }
    const float u = juce::jmin(bounds.getWidth(), bounds.getHeight()) / 40.0f;
    const auto bezel = bounds.withSizeKeepingCentre(36 * u, 33 * u);
    g.setColour(kGrooveLight);
    g.fillRoundedRectangle(bezel.translated(0.0f, u), 2 * u);
    g.setColour(kGrooveDark);
    g.fillRoundedRectangle(bezel, 2 * u);
    const float travel = (down ? 3.0f : on ? 2.0f : 0.0f) * u;
    const auto cap = bezel.reduced(2 * u).withTrimmedTop(travel);
    g.setColour(pigment.darker(1.1f));
    g.fillRoundedRectangle(cap, 1.5f * u);
    const auto face = cap.withHeight(25 * u);
    const float cx = face.getCentreX();
    juce::ColourGradient enamel(pigment.brighter(0.38f), cx, face.getY(), pigment.darker(0.28f),
                                cx, face.getBottom(), false);
    enamel.addColour(0.12, pigment);
    enamel.addColour(0.72, pigment.darker(0.14f));
    enamel.addColour(0.95, pigment.brighter(0.1f));
    g.setGradientFill(enamel);
    g.fillRoundedRectangle(face, 1.5f * u);
    g.setColour(highlighted ? kAccentAmber : kTextPrimary.withAlpha(0.24f));
    g.drawRoundedRectangle(face, 1.5f * u, 0.8f);
    drawIndicatorLamp(g, { cx - 4 * u, face.getY() + 3 * u, 8 * u, 8 * u }, on);
    for (int i = 0; i < 3; ++i)
    {
        const float y = face.getY() + (16.0f + 2.0f * static_cast<float>(i)) * u;
        g.setColour(kGrooveDark.withAlpha(0.38f));
        g.drawLine(cx - 5 * u, y, cx + 5 * u, y, 0.8f);
        g.setColour(kTextPrimary.withAlpha(0.23f));
        g.drawLine(cx - 5 * u, y + u, cx + 5 * u, y + u, 0.8f);
    }
}

void HardwareLookAndFeel::drawVUMeter(juce::Graphics& g, juce::Rectangle<float> bounds,
                                      float needlePosition) const
{
    if (bounds.isEmpty()) return;
    juce::Graphics::ScopedSaveState saved(g);
    const float scale = juce::jmin(bounds.getWidth() / 300.0f, bounds.getHeight() / 170.0f);
    g.addTransform(juce::AffineTransform::scale(scale).translated(bounds.getCentreX() - 150.0f * scale,
                                                                 bounds.getCentreY() - 85.0f * scale));
    const juce::Colour ink(0xFF25221D), red(0xFFAC3025);
    const juce::Rectangle<float> frame(1, 1, 298, 168);
    g.setColour(kGrooveLight);
    g.fillRoundedRectangle(frame.translated(0, 1), 5);
    g.setColour(kGrooveDark);
    g.fillRoundedRectangle(frame, 5);
    g.setColour(kHeaderTop);
    g.fillRoundedRectangle(frame.reduced(2), 4);
    g.setColour(juce::Colours::black);
    g.fillRoundedRectangle(frame.reduced(6), 3);
    g.setColour(juce::Colour(0xFFECE2C8));
    g.fillRoundedRectangle(frame.reduced(9), 2);

    // Linear mechanical travel: the dB markings are not equally spaced.
    const juce::Point<float> pivot(150, 149);
    constexpr float sweep = 1.0f; // radians either side of vertical
    const auto angleFor = [](float db)
    {
        return sweep * (2.0f * std::pow(10.0f, (db - 3.0f) / 20.0f) - 1.0f);
    };
    const auto arc = [&](float from, float to, juce::Colour colour, float thickness)
    {
        juce::Path path;
        path.addCentredArc(pivot.x, pivot.y, 111, 111, 0, from, to, true);
        g.setColour(colour);
        g.strokePath(path, juce::PathStrokeType(thickness));
    };
    arc(-sweep, angleFor(0), ink, 1.5f);
    arc(angleFor(0), sweep, red, 3.5f);
    g.setFont(makeBoldFont(13));
    for (int db = -20; db <= 3; ++db)
    {
        if (db < -10 && db % 5 != 0) continue;
        const bool labelled = db == -20 || db == -10 || db == -7 || db == -5 || db == -3 || db >= -1;
        const float angle = angleFor(static_cast<float>(db));
        g.setColour(db > 0 ? red : ink);
        g.drawLine({ pivot.getPointOnCircumference(111, angle),
                     pivot.getPointOnCircumference(labelled ? 121.0f : 116.0f, angle) }, db == 0 ? 2.3f : 1.3f);
        if (labelled)
        {
            const auto pt = pivot.getPointOnCircumference(130, angle);
            const auto text = db > 0 ? "+" + juce::String(db) : juce::String(db);
            g.drawText(text, juce::Rectangle<float>(pt.x - 14, pt.y - 8, 28, 16), juce::Justification::centred, false);
        }
    }
    g.setColour(ink);
    g.setFont(makeBoldFont(19));
    g.drawText("VU", 126, 84, 48, 24, juce::Justification::centred);

    const float angle = sweep * (2.0f * juce::jlimit(0.0f, 1.0f, needlePosition) - 1.0f);
    const auto tip = pivot.getPointOnCircumference(119, angle);
    const auto edge = pivot.getPointOnCircumference(1.45f, angle + juce::MathConstants<float>::halfPi);
    g.setColour(juce::Colour(0xFFCB3022));
    juce::Path needle;
    needle.addTriangle(edge, pivot + (pivot - edge), tip);
    g.fillPath(needle);
    g.drawLine({ pivot, tip }, 0.85f);
    g.setColour(ink);
    g.fillEllipse(pivot.x - 8, pivot.y - 8, 16, 16);
    g.setColour(kGrooveLight);
    g.fillEllipse(pivot.x - 3, pivot.y - 3, 6, 6);
}

namespace
{
juce::Rectangle<float> adsrPlotBounds(juce::Rectangle<float> bounds) noexcept
{
    const float pad = juce::jmin(11.0f, juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.14f);
    return bounds.reduced(pad);
}
} // namespace

std::array<juce::Point<float>, 4> HardwareLookAndFeel::adsrNodePoints(juce::Rectangle<float> bounds,
                                                                      const ADSR& env)
{
    const auto plot = adsrPlotBounds(bounds);
    const float segW = plot.getWidth() * 0.28f;
    const float holdW = plot.getWidth() * 0.16f;
    const float a = juce::jlimit(0.0f, 1.0f, env.attack);
    const float d = juce::jlimit(0.0f, 1.0f, env.decay);
    const float s = juce::jlimit(0.0f, 1.0f, env.sustain);
    const float r = juce::jlimit(0.0f, 1.0f, env.release);

    const float ax = plot.getX() + a * segW;
    const float dx = ax + d * segW;
    const float sx = dx + holdW;
    const float rx = sx + r * segW;
    const float sy = plot.getBottom() - s * plot.getHeight();
    return {
        juce::Point<float>(ax, plot.getY()),
        juce::Point<float>(dx, sy),
        juce::Point<float>(sx, sy),
        juce::Point<float>(rx, plot.getBottom())
    };
}

HardwareLookAndFeel::ADSR HardwareLookAndFeel::dragADSRNode(juce::Rectangle<float> bounds, ADSR env,
                                                            int nodeIndex, juce::Point<float> pos)
{
    const auto plot = adsrPlotBounds(bounds);
    if (plot.getWidth() <= 1.0f || plot.getHeight() <= 1.0f)
        return env;

    const float segW = plot.getWidth() * 0.28f;
    const float holdW = plot.getWidth() * 0.16f;
    env.attack = juce::jlimit(0.0f, 1.0f, env.attack);
    env.decay = juce::jlimit(0.0f, 1.0f, env.decay);
    env.sustain = juce::jlimit(0.0f, 1.0f, env.sustain);
    env.release = juce::jlimit(0.0f, 1.0f, env.release);

    switch (nodeIndex)
    {
        case 0: // Attack (horizontal)
            env.attack = juce::jlimit(0.0f, 1.0f, (pos.x - plot.getX()) / segW);
            break;
        case 1: // Decay (horizontal) + Sustain (vertical)
        {
            const float ax = plot.getX() + env.attack * segW;
            env.decay = juce::jlimit(0.0f, 1.0f, (pos.x - ax) / segW);
            env.sustain = juce::jlimit(0.0f, 1.0f, (plot.getBottom() - pos.y) / plot.getHeight());
            break;
        }
        case 2: // Sustain plateau (vertical)
            env.sustain = juce::jlimit(0.0f, 1.0f, (plot.getBottom() - pos.y) / plot.getHeight());
            break;
        case 3: // Release (horizontal)
        {
            const float sx = plot.getX() + (env.attack + env.decay) * segW + holdW;
            env.release = juce::jlimit(0.0f, 1.0f, (pos.x - sx) / segW);
            break;
        }
        default:
            break;
    }
    return env;
}

void HardwareLookAndFeel::drawADSRDisplay(juce::Graphics& g, juce::Rectangle<float> bounds,
                                          const ADSR& env) const
{
    if (bounds.getWidth() < 24.0f || bounds.getHeight() < 20.0f)
        return;

    // Bevelled hardware chassis bezel matching drawVUMeter.
    g.setColour(kGrooveLight);
    g.fillRoundedRectangle(bounds.translated(0.0f, 1.0f), 5.0f);
    g.setColour(kGrooveDark);
    g.fillRoundedRectangle(bounds, 5.0f);
    g.setColour(kHeaderTop);
    g.fillRoundedRectangle(bounds.reduced(2.0f), 4.0f);
    g.setColour(juce::Colours::black);
    g.fillRoundedRectangle(bounds.reduced(5.0f), 3.0f);

    const auto glass = bounds.reduced(6.0f);
    juce::Path clip;
    clip.addRoundedRectangle(glass, 4.0f);

    {
        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(clip);

        // Wasp-style dark olive-green phosphor CRT glass with corner vignette.
        juce::ColourGradient phosphor(juce::Colour(0xFF1F4A2A), glass.getCentreX(), glass.getCentreY(),
                                      juce::Colour(0xFF0B1C10), glass.getX(), glass.getY(), true);
        phosphor.addColour(0.58, juce::Colour(0xFF16351E));
        g.setGradientFill(phosphor);
        g.fillRect(glass);

        // Subtle CRT graticule grid.
        g.setColour(juce::Colour(0xFF4F8E5D).withAlpha(0.18f));
        for (int i = 1; i < 4; ++i)
        {
            const float f = static_cast<float>(i) * 0.25f;
            g.drawHorizontalLine(static_cast<int>(glass.getY() + glass.getHeight() * f),
                                 glass.getX(), glass.getRight());
            g.drawVerticalLine(static_cast<int>(glass.getX() + glass.getWidth() * f),
                               glass.getY(), glass.getBottom());
        }

        // Faint horizontal scanlines.
        g.setColour(juce::Colours::black.withAlpha(0.09f));
        for (float sy = glass.getY(); sy < glass.getBottom(); sy += 3.0f)
            g.drawHorizontalLine(static_cast<int>(sy), glass.getX(), glass.getRight());

        // Curved glass reflection sheen along the top edge.
        juce::ColourGradient sheen(juce::Colours::white.withAlpha(0.10f), glass.getCentreX(), glass.getY(),
                                   juce::Colours::white.withAlpha(0.0f), glass.getCentreX(),
                                   glass.getY() + glass.getHeight() * 0.42f, false);
        g.setGradientFill(sheen);
        g.fillRect(glass.withHeight(glass.getHeight() * 0.42f));

        // ADSR curve + translucent warm phosphor fill.
        const auto plot = adsrPlotBounds(bounds);
        const auto pts = adsrNodePoints(bounds, env);
        const juce::Point<float> start(plot.getX(), plot.getBottom());

        juce::Path curve;
        curve.startNewSubPath(start);
        for (const auto& pt : pts) curve.lineTo(pt);

        juce::Path fillPath(curve);
        fillPath.lineTo(pts[3].x, plot.getBottom());
        fillPath.lineTo(start);
        fillPath.closeSubPath();
        g.setColour(juce::Colour(0xFFE85A34).withAlpha(0.15f));
        g.fillPath(fillPath);

        // Optional live envelope playhead.
        if (env.playhead >= 0.0f && env.playhead <= 1.0f)
        {
            const float px = plot.getX() + plot.getWidth() * env.playhead;
            g.setColour(kAccentAmber.withAlpha(0.30f));
            g.drawLine(px, plot.getY(), px, plot.getBottom(), 3.0f);
            g.setColour(juce::Colour(0xFFF3C24B).withAlpha(0.85f));
            g.drawLine(px, plot.getY(), px, plot.getBottom(), 1.0f);
        }

        // Vector phosphor glow + crisp core trace.
        const juce::PathStrokeType glowStroke(3.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        const juce::PathStrokeType coreStroke(1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        g.setColour(juce::Colour(0xFFE85A34).withAlpha(0.34f));
        g.strokePath(curve, glowStroke);
        g.setColour(juce::Colour(0xFFFF6638));
        g.strokePath(curve, coreStroke);

        // Active node vertical guide line.
        if (env.activeNode >= 0 && env.activeNode < 4)
        {
            const auto active = pts[static_cast<size_t>(env.activeNode)];
            g.setColour(juce::Colour(0xFFF3C24B).withAlpha(0.35f));
            g.drawLine(active.x, plot.getY(), active.x, plot.getBottom(), 1.0f);
        }

        // 4 golden-amber draggable corner nodes.
        for (size_t i = 0; i < pts.size(); ++i)
        {
            const bool hot = (env.activeNode == static_cast<int>(i));
            const float r = hot ? 4.8f : 3.6f;
            const auto pt = pts[i];
            if (hot)
            {
                g.setColour(juce::Colour(0xFFF3C24B).withAlpha(0.32f));
                g.fillEllipse(pt.x - 8.5f, pt.y - 8.5f, 17.0f, 17.0f);
            }
            g.setColour(juce::Colour(0xFF120B08));
            g.fillEllipse(pt.x - r - 1.1f, pt.y - r - 1.1f, (r + 1.1f) * 2.0f, (r + 1.1f) * 2.0f);
            g.setColour(hot ? juce::Colour(0xFFFFDF7A) : juce::Colour(0xFFF3C24B));
            g.fillEllipse(pt.x - r, pt.y - r, r * 2.0f, r * 2.0f);
            g.setColour(juce::Colours::white.withAlpha(0.65f));
            g.fillEllipse(pt.x - r * 0.45f, pt.y - r * 0.55f, r * 0.6f, r * 0.6f);
        }
    }

    // Crisp recessed inner glass rim shadow.
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.strokePath(clip, juce::PathStrokeType(1.4f));
}

void HardwareLookAndFeel::drawLedButton(juce::Graphics& g, juce::Rectangle<float> bounds,
                                        bool active, bool highlighted, juce::Colour colour) const
{
    if (bounds.isEmpty())
        return;

    const float cx = bounds.getCentreX();
    const float cy = bounds.getCentreY();
    const float u = juce::jmin(bounds.getWidth(), bounds.getHeight()) / 24.0f;
    const auto circle = [cx, cy](float r)
    {
        return juce::Rectangle<float>(cx - r, cy - r, r * 2.0f, r * 2.0f);
    };

    if (active)
    {
        g.setColour(colour.withAlpha(0.32f));
        g.fillEllipse(circle(10.8f * u));
    }

    // Bevelled circular bezel and recessed metal collar.
    g.setColour(kGrooveLight);
    g.fillEllipse(circle(9.2f * u).translated(0.0f, 0.8f * u));
    g.setColour(kGrooveDark);
    g.fillEllipse(circle(9.4f * u));
    juce::ColourGradient collar(juce::Colour(0xFF6B6A64), cx - 4.0f * u, cy - 8.0f * u,
                                juce::Colour(0xFF23221F), cx + 4.0f * u, cy + 8.0f * u, false);
    g.setGradientFill(collar);
    g.fillEllipse(circle(8.4f * u));
    g.setColour(highlighted ? kAccentAmber : juce::Colours::white.withAlpha(0.18f));
    g.drawEllipse(circle(8.4f * u), juce::jmax(0.75f, 0.8f * u));
    g.setColour(juce::Colours::black);
    g.fillEllipse(circle(6.4f * u));

    // Domed jewel LED lens.
    const float lensR = 5.4f * u;
    if (active)
    {
        juce::ColourGradient lens(colour.interpolatedWith(juce::Colours::white, 0.58f),
                                  cx - 1.4f * u, cy - 1.8f * u,
                                  colour.darker(0.95f), cx + lensR, cy + lensR, true);
        lens.addColour(0.45, colour);
        g.setGradientFill(lens);
        g.fillEllipse(circle(lensR));
        g.setColour(juce::Colours::white.withAlpha(0.78f));
        g.fillEllipse(cx - 2.3f * u, cy - 2.7f * u, 2.2f * u, 1.8f * u);
    }
    else
    {
        juce::ColourGradient lens(colour.darker(2.1f), cx - 1.2f * u, cy - 1.6f * u,
                                  juce::Colour(0xFF141110), cx + lensR, cy + lensR, true);
        g.setGradientFill(lens);
        g.fillEllipse(circle(lensR));
        g.setColour(juce::Colours::white.withAlpha(0.16f));
        g.fillEllipse(cx - 2.1f * u, cy - 2.4f * u, 1.9f * u, 1.5f * u);
    }
}

void HardwareLookAndFeel::drawGlyph(juce::Graphics& g, juce::Rectangle<float> bounds,
                                    Glyph glyph, bool lit) const
{
    if (bounds.getWidth() < 4.0f || bounds.getHeight() < 4.0f)
        return;

    const float pad = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.18f;
    const auto r = bounds.reduced(pad);
    const float x0 = r.getX(), x1 = r.getRight(), xm = r.getCentreX();
    const float y0 = r.getY(), y1 = r.getBottom(), ym = r.getCentreY();
    const float w = r.getWidth(), h = r.getHeight();

    juce::Path path;
    switch (glyph)
    {
        case Glyph::Sine:
            path.startNewSubPath(x0, ym);
            path.cubicTo(x0 + w * 0.18f, ym - h * 0.6667f, x0 + w * 0.32f, ym - h * 0.6667f, xm, ym);
            path.cubicTo(xm + w * 0.18f, ym + h * 0.6667f, xm + w * 0.32f, ym + h * 0.6667f, x1, ym);
            break;
        case Glyph::Triangle:
            path.startNewSubPath(x0, y1);
            path.lineTo(xm, y0);
            path.lineTo(x1, y1);
            break;
        case Glyph::Saw:
            path.startNewSubPath(x0, y1);
            path.lineTo(x1, y0);
            path.lineTo(x1, y1);
            break;
        case Glyph::Square:
            path.startNewSubPath(x0, y1);
            path.lineTo(x0, y0);
            path.lineTo(x1, y0);
            path.lineTo(x1, y1);
            break;
        case Glyph::Noise:
        {
            constexpr float xs[9] { 0.0f, 0.13f, 0.26f, 0.39f, 0.52f, 0.65f, 0.78f, 0.90f, 1.0f };
            constexpr float ys[9] { 0.0f, -0.95f, 0.70f, -0.45f, 1.0f, -0.82f, 0.58f, -0.35f, 0.15f };
            const float halfH = h * 0.5f;
            path.startNewSubPath(x0 + xs[0] * w, ym + ys[0] * halfH);
            for (int i = 1; i < 9; ++i)
                path.lineTo(x0 + xs[i] * w, ym + ys[i] * halfH);
            break;
        }
    }

    const float thickness = juce::jlimit(1.2f, 2.4f, juce::jmin(w, h) * 0.12f);
    const juce::PathStrokeType stroke(thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
    g.setColour(juce::Colours::black.withAlpha(0.42f));
    g.strokePath(path, stroke, juce::AffineTransform::translation(0.0f, 0.7f));
    g.setColour(lit ? kTextPrimary : kTextMuted);
    g.strokePath(path, stroke);
}

void HardwareLookAndFeel::drawScrew(juce::Graphics& g, float centreX, float centreY, float radius) const
{
    g.setColour(kGrooveDark);
    g.fillEllipse(centreX - radius - 0.6f, centreY - radius - 0.6f,
                  (radius + 0.6f) * 2.0f, (radius + 0.6f) * 2.0f);
    juce::ColourGradient metal(juce::Colour(0xFF77746C), centreX - radius * 0.4f, centreY - radius * 0.5f,
                               juce::Colour(0xFF282723), centreX + radius * 0.5f, centreY + radius * 0.6f, false);
    g.setGradientFill(metal);
    g.fillEllipse(centreX - radius, centreY - radius, radius * 2.0f, radius * 2.0f);
    g.setColour(juce::Colour(0xFF181714));
    g.drawLine(centreX - radius * 0.65f, centreY - radius * 0.25f,
               centreX + radius * 0.65f, centreY + radius * 0.25f, 1.15f);
    g.setColour(juce::Colours::white.withAlpha(0.18f));
    g.drawLine(centreX - radius * 0.65f, centreY - radius * 0.25f + 0.8f,
               centreX + radius * 0.65f, centreY + radius * 0.25f + 0.8f, 0.6f);
}

void HardwareLookAndFeel::drawVentGrille(juce::Graphics& g, juce::Rectangle<float> bounds) const
{
    const float slotW = 2.0f;
    const float pitch = 6.0f;
    const int count = juce::jmax(1, static_cast<int>(bounds.getWidth() / pitch));
    const float startX = bounds.getCentreX() - (static_cast<float>(count - 1) * pitch + slotW) * 0.5f;
    for (int i = 0; i < count; ++i)
    {
        const float sx = startX + static_cast<float>(i) * pitch;
        g.setColour(kGrooveLight.withAlpha(0.55f));
        g.fillRoundedRectangle(sx + 0.8f, bounds.getY() + 0.8f, slotW, bounds.getHeight(), 1.0f);
        g.setColour(juce::Colour(0xFF141311));
        g.fillRoundedRectangle(sx, bounds.getY(), slotW, bounds.getHeight(), 1.0f);
    }
}

void HardwareLookAndFeel::drawModuleBox(juce::Graphics& g, const juce::String& title,
                                        int x, int bodyY, int w, int bodyH, int tabWidth) const
{
    constexpr int tabH = 18;
    const int tw = tabWidth > 0 ? tabWidth
                                : juce::jmin(w - 14, juce::jmax(76, title.length() * 8 + 26));
    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(bodyY);
    const float fw = static_cast<float>(w);
    const float fh = static_cast<float>(bodyH);
    const float ftw = static_cast<float>(tw);

    juce::Path shell;
    shell.startNewSubPath(fx, fy - static_cast<float>(tabH) + 3.0f);
    shell.quadraticTo(fx, fy - static_cast<float>(tabH), fx + 3.0f, fy - static_cast<float>(tabH));
    shell.lineTo(fx + ftw - 4.0f, fy - static_cast<float>(tabH));
    shell.quadraticTo(fx + ftw, fy - static_cast<float>(tabH), fx + ftw + 2.0f, fy - static_cast<float>(tabH) + 4.0f);
    shell.lineTo(fx + ftw + 6.0f, fy);
    shell.lineTo(fx + fw - 4.0f, fy);
    shell.quadraticTo(fx + fw, fy, fx + fw, fy + 4.0f);
    shell.lineTo(fx + fw, fy + fh - 4.0f);
    shell.quadraticTo(fx + fw, fy + fh, fx + fw - 4.0f, fy + fh);
    shell.lineTo(fx + 4.0f, fy + fh);
    shell.quadraticTo(fx, fy + fh, fx, fy + fh - 4.0f);
    shell.closeSubPath();

    juce::ColourGradient fill(juce::Colour(0xFF393833).withAlpha(0.72f), fx, fy - static_cast<float>(tabH),
                              juce::Colour(0xFF282723).withAlpha(0.78f), fx, fy + fh, false);
    g.setGradientFill(fill);
    g.fillPath(shell);

    g.setColour(kGrooveDark.withAlpha(0.95f));
    g.strokePath(shell, juce::PathStrokeType(1.3f));
    g.setColour(juce::Colour(0xFF52504A).withAlpha(0.45f));
    g.strokePath(shell, juce::PathStrokeType(0.8f), juce::AffineTransform::translation(0.8f, 0.8f));

    g.setColour(kTitleText);
    g.setFont(makeBoldFont(10.5f));
    g.drawText(title, x + 10, bodyY - tabH + 1, tw - 14, tabH - 1, juce::Justification::centredLeft, false);
}

void HardwareLookAndFeel::drawModuleBoxTab(juce::Graphics& g, const juce::String& title,
                                           int tabX, int tabWidth, int bodyY) const
{
    constexpr int tabH = 18;
    const float fx = static_cast<float>(tabX);
    const float fy = static_cast<float>(bodyY);
    const float ftw = static_cast<float>(tabWidth);

    juce::Path tab;
    tab.startNewSubPath(fx - 4.0f, fy);
    tab.lineTo(fx, fy - static_cast<float>(tabH));
    tab.quadraticTo(fx + 2.0f, fy - static_cast<float>(tabH), fx + 5.0f, fy - static_cast<float>(tabH));
    tab.lineTo(fx + ftw - 4.0f, fy - static_cast<float>(tabH));
    tab.quadraticTo(fx + ftw, fy - static_cast<float>(tabH), fx + ftw + 2.0f, fy - static_cast<float>(tabH) + 4.0f);
    tab.lineTo(fx + ftw + 6.0f, fy);
    tab.closeSubPath();
    g.setColour(juce::Colour(0xFF393833).withAlpha(0.75f));
    g.fillPath(tab);
    g.setColour(kGrooveDark.withAlpha(0.95f));
    g.strokePath(tab, juce::PathStrokeType(1.3f));
    g.setColour(juce::Colour(0xFF52504A).withAlpha(0.45f));
    g.strokePath(tab, juce::PathStrokeType(0.7f), juce::AffineTransform::translation(0.8f, 0.8f));
    g.setColour(kTitleText);
    g.setFont(makeBoldFont(10.5f));
    g.drawText(title, tabX + 6, bodyY - tabH + 1, tabWidth - 8, tabH - 1, juce::Justification::centredLeft, false);
}

void HardwareLookAndFeel::drawOscilloscope(juce::Graphics& g, juce::Rectangle<float> bounds,
                                           const float* samples, int numSamples) const
{
    if (bounds.isEmpty() || samples == nullptr || numSamples < 2)
        return;

    // Bevelled bezel matching drawVUMeter / drawADSRDisplay.
    g.setColour(kGrooveLight);
    g.fillRoundedRectangle(bounds.translated(0.0f, 1.0f), 4.0f);
    g.setColour(juce::Colour(0xFF141311));
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(juce::Colour(0xFF1B1915));
    g.fillRoundedRectangle(bounds.reduced(3.0f), 3.0f);

    // Graticule: centre line + quarter divisions.
    g.setColour(juce::Colour(0xFF332D22));
    g.drawHorizontalLine(static_cast<int>(bounds.getCentreY()), bounds.getX() + 5.0f, bounds.getRight() - 5.0f);
    for (int gx = 1; gx < 4; ++gx)
    {
        const float px = bounds.getX() + bounds.getWidth() * static_cast<float>(gx) * 0.25f;
        g.drawVerticalLine(static_cast<int>(px), bounds.getY() + 5.0f, bounds.getBottom() - 5.0f);
    }

    // Amber phosphor trace with a soft glow underlay.
    juce::Path trace;
    const float midY = bounds.getCentreY();
    const float ampY = bounds.getHeight() * 0.40f;
    for (int i = 0; i < numSamples; ++i)
    {
        const float s = juce::jlimit(-1.0f, 1.0f, samples[i]);
        const float px = bounds.getX() + 5.0f
                       + (bounds.getWidth() - 10.0f) * static_cast<float>(i) / static_cast<float>(numSamples - 1);
        const float py = midY - s * ampY;
        if (i == 0)
            trace.startNewSubPath(px, py);
        else
            trace.lineTo(px, py);
    }
    g.setColour(juce::Colour(0xFFE3A145).withAlpha(0.28f));
    g.strokePath(trace, juce::PathStrokeType(3.2f));
    g.setColour(juce::Colour(0xFFF3BA60));
    g.strokePath(trace, juce::PathStrokeType(1.4f));
}

void HardwareLookAndFeel::drawLevelCell(juce::Graphics& g, juce::Rectangle<float> bounds,
                                        float level, const juce::String& label, juce::Colour colour) const
{
    if (bounds.isEmpty())
        return;
    level = juce::jlimit(0.0f, 1.0f, level);

    g.setColour(kGrooveDark);
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(juce::Colour(0xFF211F1B));
    g.fillRoundedRectangle(bounds.reduced(2.0f), 3.0f);

    drawIndicatorLamp(g, { bounds.getX() + 12.0f, bounds.getCentreY() - 9.0f, 18.0f, 18.0f },
                      level > 0.05f, colour.interpolatedWith(juce::Colour(0xFFFFD480), level));

    if (label.isNotEmpty())
    {
        g.setColour(kTitleText);
        g.setFont(makeMediumFont(10.0f));
        g.drawText(label, static_cast<int>(bounds.getX() + 36.0f), static_cast<int>(bounds.getY() + 8.0f),
                   static_cast<int>(bounds.getWidth() - 50.0f), 14, juce::Justification::left, false);
    }

    const juce::Rectangle<float> bar(bounds.getX() + 36.0f, bounds.getY() + 28.0f, bounds.getWidth() - 50.0f, 12.0f);
    g.setColour(juce::Colour(0xFF0E0D0B));
    g.fillRoundedRectangle(bar, 2.0f);
    if (level > 0.005f)
    {
        g.setColour(colour.withAlpha(0.35f + 0.65f * level));
        g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * level).reduced(1.0f), 1.5f);
    }
}

void HardwareLookAndFeel::drawWalnutCheek(juce::Graphics& g, juce::Rectangle<int> area, bool leftSide) const
{
    const auto f = area.toFloat();

    juce::ColourGradient woodBase(juce::Colour(0xFF4A2B18), f.getX(), f.getY(),
                                  juce::Colour(0xFF28160B), f.getRight(), f.getBottom(), false);
    woodBase.addColour(0.35, juce::Colour(0xFF5D3720));
    woodBase.addColour(0.70, juce::Colour(0xFF392011));
    g.setGradientFill(woodBase);
    g.fillRect(f);

    // Subtle vertical walnut grain streaks
    for (int i = 0; i < 10; ++i)
    {
        const float gx = f.getX() + 1.5f + static_cast<float>(i) * (f.getWidth() / 10.0f);
        const float alpha = (i % 3 == 0) ? 0.22f : 0.11f;
        g.setColour((i % 2 == 0) ? juce::Colour(0xFF1A0D06).withAlpha(alpha)
                                 : juce::Colour(0xFF7D4C2D).withAlpha(alpha));
        g.drawVerticalLine(juce::roundToInt(gx), f.getY(), f.getBottom());
    }

    // Beveled edge highlight & inner shadow against metal faceplate
    g.setColour(juce::Colour(0xFF8C5A38).withAlpha(0.38f));
    g.drawVerticalLine(leftSide ? area.getX() : area.getRight() - 2, f.getY(), f.getBottom());

    g.setColour(juce::Colour(0xFF0E0B09).withAlpha(0.90f));
    g.drawVerticalLine(leftSide ? area.getRight() - 1 : area.getX(), f.getY(), f.getBottom());
}

void HardwareLookAndFeel::drawProgramBank(juce::Graphics& g, juce::Rectangle<int> bounds, int activeProgram,
                                          const juce::String& programName, int hoveredIndex) const
{
    const auto b = bounds.toFloat();
    g.setColour(juce::Colour(0xFF1A1916));
    g.fillRoundedRectangle(b, 4.0f);
    g.setColour(juce::Colour(0xFF494741).withAlpha(0.55f));
    g.drawRoundedRectangle(b.reduced(0.5f), 4.0f, 1.0f);

    // Active program name LED strip on top
    g.setColour(juce::Colour(0xFF100E0C));
    g.fillRoundedRectangle(6.0f, 4.0f, b.getWidth() - 12.0f, 16.0f, 2.5f);
    g.setColour(juce::Colour(0xFFE3A145));
    g.setFont(makeBoldFont(10.5f));
    const juce::String progTitle = "PROG " + juce::String(activeProgram + 1) + "  •  " + programName.toUpperCase();
    g.drawText(progTitle, 10, 4, bounds.getWidth() - 20, 16, juce::Justification::centredLeft, true);

    for (int i = 0; i < 12; ++i)
    {
        const int col = i % 6;
        const int row = i / 6;
        const int padW = (bounds.getWidth() - 12 - 5 * 4) / 6;
        const int padH = 19;
        const auto r = juce::Rectangle<float>(6.0f + static_cast<float>(col * (padW + 4)),
                                              23.0f + static_cast<float>(row * (padH + 3)),
                                              static_cast<float>(padW), static_cast<float>(padH));

        const bool active = (i == activeProgram);
        const bool hot = (i == hoveredIndex);

        g.setColour(juce::Colour(0xFF0E0D0B));
        g.fillRoundedRectangle(r, 3.0f);

        const juce::Colour padTop = active ? juce::Colour(0xFF9C3426)
                                           : (hot ? juce::Colour(0xFF423F39) : juce::Colour(0xFF2D2B27));
        const juce::Colour padBot = active ? juce::Colour(0xFF6B2016)
                                           : juce::Colour(0xFF1D1C19);
        juce::ColourGradient grad(padTop, r.getCentreX(), r.getY(),
                                  padBot, r.getCentreX(), r.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(r.reduced(1.0f), 2.5f);

        g.setColour(active ? juce::Colour(0xFFE85A42) : juce::Colour(0xFF56534B).withAlpha(0.55f));
        g.drawRoundedRectangle(r.reduced(1.0f), 2.5f, 0.9f);

        // Small LED dot on active pad
        if (active)
        {
            g.setColour(juce::Colour(0xFFFFB25E));
            g.fillEllipse(r.getX() + 4.0f, r.getCentreY() - 2.0f, 4.0f, 4.0f);
        }

        g.setColour(active ? juce::Colour(0xFFFFEFE0) : juce::Colour(0xFFD9D4C8));
        g.setFont(makeBoldFont(10.0f));
        g.drawText(juce::String(i + 1), r.toNearestInt(), juce::Justification::centred, false);
    }
}

void HardwareLookAndFeel::drawMiniKeyboard(juce::Graphics& g, juce::Rectangle<int> bounds,
                                           const juce::MidiKeyboardState& keyState, int startNote, int endNote) const
{
    const auto b = bounds.toFloat();
    // Chassis bed: deep charcoal with a top rim highlight so the key bed
    // reads as a recessed well cut into the panel.
    juce::ColourGradient bed(juce::Colour(0xFF1E1D1A), b.getCentreX(), b.getY(),
                             juce::Colour(0xFF0E0D0B), b.getCentreX(), b.getBottom(), false);
    g.setGradientFill(bed);
    g.fillRoundedRectangle(b, 4.0f);
    g.setColour(kGrooveLight.withAlpha(0.5f));
    g.drawRoundedRectangle(b.reduced(0.5f), 4.0f, 1.0f);

    const float innerX = b.getX() + 3.0f;
    const float innerY = b.getY() + 3.0f;
    const float innerW = b.getWidth() - 6.0f;
    const float innerH = b.getHeight() - 6.0f;

    // Red/black felt strip lining the rear of the bed, behind the keys.
    {
        const float feltH = juce::jmin(7.0f, innerH * 0.10f);
        juce::ColourGradient felt(juce::Colour(0xFF3A1210), innerX, innerY,
                                  juce::Colour(0xFF0A0A0A), innerX, innerY + feltH, false);
        g.setGradientFill(felt);
        g.fillRect(innerX, innerY, innerW, feltH);
        g.setColour(juce::Colours::black.withAlpha(0.6f));
        g.drawHorizontalLine(static_cast<int>(innerY + feltH), innerX, innerX + innerW);
    }
    // Keep the felt visible behind the upper key lips.
    const float keyTop = innerY + 7.0f;
    const float keyHeight = innerH - 7.0f;

    auto isBlackKey = [](int midiNote) noexcept
    {
        const int n = midiNote % 12;
        return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
    };
    int numWhite = 0;
    for (int note = startNote; note <= endNote; ++note)
        if (!isBlackKey(note)) ++numWhite;
    if (numWhite == 0) return;
    const float whiteW = innerW / static_cast<float>(numWhite);

    // Pass 1: White keys — neutral white plastic with a key-lip bevel and
    // ambient-occlusion shadow in the gap to the next key.
    int whiteIdx = 0;
    for (int note = startNote; note <= endNote; ++note)
    {
        if (isBlackKey(note))
            continue;

        const float kx = innerX + static_cast<float>(whiteIdx) * whiteW;
        const juce::Rectangle<float> kr(kx + 0.5f, keyTop, whiteW - 1.0f, keyHeight);
        const bool down = keyState.isNoteOn(1, note);

        juce::ColourGradient grad(down ? juce::Colour(0xFFE3A145) : juce::Colour(0xFFF6F3EA),
                                  kr.getCentreX(), kr.getY(),
                                  down ? juce::Colour(0xFFB37424) : juce::Colour(0xFFCFC9B8),
                                  kr.getCentreX(), kr.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(kr, 1.5f);

        // Key-lip bevel: bright top edge, shaded bottom edge.
        g.setColour(juce::Colours::white.withAlpha(0.85f));
        g.drawHorizontalLine(static_cast<int>(kr.getY()) + 1, kr.getX() + 1.0f, kr.getRight() - 1.0f);
        g.setColour(juce::Colour(0xFF8A8578).withAlpha(0.8f));
        g.drawHorizontalLine(static_cast<int>(kr.getBottom()) - 2, kr.getX() + 1.0f, kr.getRight() - 1.0f);
        // Ambient occlusion in the inter-key gap.
        g.setColour(juce::Colours::black.withAlpha(0.45f));
        g.drawVerticalLine(static_cast<int>(kr.getRight()), kr.getY() + 2.0f, kr.getBottom() - 2.0f);
        g.setColour(juce::Colour(0xFF23211E).withAlpha(0.55f));
        g.drawRoundedRectangle(kr, 1.5f, 0.8f);
        ++whiteIdx;
    }

    // Pass 2: Black keys
    whiteIdx = 0;
    const float blackW = whiteW * 0.68f;
    const float blackH = keyHeight * 0.62f;
    for (int note = startNote; note <= endNote; ++note)
    {
        if (!isBlackKey(note))
        {
            ++whiteIdx;
            continue;
        }

        const float kx = innerX + static_cast<float>(whiteIdx) * whiteW - blackW * 0.5f;
        const juce::Rectangle<float> kr(kx, keyTop, blackW, blackH);
        const bool down = keyState.isNoteOn(1, note);

        // Cast shadow onto the white keys below and to the right.
        g.setColour(juce::Colours::black.withAlpha(0.45f));
        g.fillRoundedRectangle(kr.translated(1.5f, 3.0f), 1.5f);

        juce::ColourGradient grad(down ? juce::Colour(0xFFD9953B) : juce::Colour(0xFF3A3835),
                                  kr.getCentreX(), kr.getY(),
                                  down ? juce::Colour(0xFF8C5214) : juce::Colour(0xFF0A0A0A),
                                  kr.getCentreX(), kr.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(kr, 1.5f);

        // Top bevel highlight so the black key reads as raised plastic.
        g.setColour(juce::Colours::white.withAlpha(0.22f));
        g.drawHorizontalLine(static_cast<int>(kr.getY()) + 1, kr.getX() + 1.0f, kr.getRight() - 1.0f);
        g.setColour(juce::Colour(0xFF0A0908));
        g.drawRoundedRectangle(kr, 1.5f, 0.8f);
    }
}
