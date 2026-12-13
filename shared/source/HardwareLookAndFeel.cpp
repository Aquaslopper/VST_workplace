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
      panelTexture(createBrushedPanelTexture())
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

    float columnBias[kTextureSize] {};
    for (int x = 0; x < kTextureSize; ++x)
        columnBias[x] = (nextFloat() - 0.5f) * 6.0f;

    const float baseR = static_cast<float>(kPanelBase.getRed());
    const float baseG = static_cast<float>(kPanelBase.getGreen());
    const float baseB = static_cast<float>(kPanelBase.getBlue());

    for (int y = 0; y < kTextureSize; ++y)
    {
        const float rowBias = (nextFloat() - 0.5f) * 1.5f;
        for (int x = 0; x < kTextureSize; ++x)
        {
            const float grain = (nextFloat() - 0.5f) * 5.0f;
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

    // Monark-style recessed hardware indicator pill on the right
    const auto pill = juce::Rectangle<float>(static_cast<float>(bounds.getRight() - 56),
                                             static_cast<float>(bounds.getCentreY() - 4),
                                             38.0f, 8.0f);
    g.setColour(kGrooveDark);
    g.fillRoundedRectangle(pill, 4.0f);
    g.setColour(kGrooveLight.withAlpha(0.45f));
    g.drawRoundedRectangle(pill, 4.0f, 1.0f);

    const auto bar = pill.reduced(3.0f, 2.5f);
    g.setColour(kTextPrimary.withAlpha(0.90f));
    g.fillRoundedRectangle(bar, 1.5f);
}

void HardwareLookAndFeel::drawSectionDivider(juce::Graphics& g, int x, int topY, int bottomY) const
{
    g.setColour(kGrooveDark.withAlpha(0.85f));
    g.drawVerticalLine(x, static_cast<float>(topY), static_cast<float>(bottomY));
    g.setColour(kGrooveLight.withAlpha(0.40f));
    g.drawVerticalLine(x + 1, static_cast<float>(topY), static_cast<float>(bottomY));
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
    if (style != juce::Slider::LinearVertical)
    {
        juce::LookAndFeel_V4::drawLinearSlider(g, x, y, width, height, sliderPos, minPos, maxPos, style, slider);
        return;
    }

    const float cx = static_cast<float>(x) + 0.5f * static_cast<float>(width);
    const float top = static_cast<float>(y);
    const float travel = static_cast<float>(height);

    // Recessed slot with a lower lip and paired silk-screen graduations.
    g.setColour(kGrooveLight);
    g.fillRoundedRectangle(cx - 3.5f, top - 3.0f, 7.0f, travel + 7.0f, 3.5f);
    g.setColour(kGrooveDark);
    g.fillRoundedRectangle(cx - 3.5f, top - 4.0f, 7.0f, travel + 7.0f, 3.5f);
    g.setColour(juce::Colour(0xFF0C0B0A));
    g.fillRoundedRectangle(cx - 2.0f, top - 2.0f, 4.0f, travel + 4.0f, 2.0f);
    for (int i = 0; i <= 10; ++i)
    {
        const float ty = top + travel * static_cast<float>(i) / 10.0f;
        const bool major = i % 5 == 0;
        const float end = major ? 21.0f : 18.0f;
        g.setColour(ty >= sliderPos ? kTextPrimary.withAlpha(0.85f) : kTextMuted.withAlpha(0.55f));
        g.drawLine(cx - end, ty, cx - 9.0f, ty, major ? 1.4f : 1.0f);
        g.drawLine(cx + 9.0f, ty, cx + end, ty, major ? 1.4f : 1.0f);
    }

    // Short, wide ribbed cap with a bevel and an ivory index at the actual value.
    const juce::Rectangle<float> cap(cx - 13.0f, sliderPos - 8.0f, 26.0f, 16.0f);
    g.setColour(juce::Colours::black.withAlpha(0.45f));
    g.fillRoundedRectangle(cap.expanded(1.0f).translated(0.0f, 2.0f), 2.0f);
    juce::ColourGradient face(juce::Colour(0xFF68655D), cx, cap.getY(),
                              kGrooveDark, cx, cap.getBottom(), false);
    face.addColour(0.16, juce::Colour(0xFF474540));
    face.addColour(0.80, juce::Colour(0xFF242320));
    g.setGradientFill(face);
    g.fillRoundedRectangle(cap, 1.5f);
    g.setColour(slider.isMouseOverOrDragging() ? kAccentAmber.withAlpha(0.75f) : kGrooveLight);
    g.drawRoundedRectangle(cap, 1.5f, 1.0f);
    for (float offset : { -5.0f, -3.0f, 3.0f, 5.0f })
    {
        g.setColour(kGrooveDark);
        g.drawLine(cx - 10.0f, sliderPos + offset, cx + 10.0f, sliderPos + offset);
        g.setColour(juce::Colours::white.withAlpha(0.12f));
        g.drawLine(cx - 10.0f, sliderPos + offset + 1.0f, cx + 10.0f, sliderPos + offset + 1.0f);
    }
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

    // Faceted retaining nut, recessed washer and pivot.
    juce::Path nut;
    nut.addPolygon({ cx, cy }, 6, 11 * u);
    juce::ColourGradient steel(kTextMuted, cx, cy - 11 * u, kGrooveDark, cx, cy + 11 * u, false);
    steel.addColour(0.38, kGrooveLight);
    steel.addColour(0.78, juce::Colour(0xFF656158));
    g.setGradientFill(steel);
    g.fillPath(nut);
    g.setColour(highlighted ? kAccentAmber : kTextMuted.withAlpha(0.55f));
    g.strokePath(nut, juce::PathStrokeType(0.8f));
    g.setColour(kGrooveDark);
    g.fillEllipse(socket.reduced(2 * u));
    g.setColour(kGrooveLight);
    g.fillEllipse(socket.reduced(4 * u));
    g.setColour(juce::Colours::black.withAlpha(0.5f));
    g.drawLine(cx + u, cy + 2 * u, cx + u, tip + 2 * u, 8 * u);

    // Polished tapered lever with an elliptical end face.
    juce::Path stem;
    stem.startNewSubPath(cx - 2.4f * u, cy);
    stem.lineTo(cx - 4 * u, tip);
    stem.lineTo(cx + 4 * u, tip);
    stem.lineTo(cx + 2.4f * u, cy);
    stem.closeSubPath();
    juce::ColourGradient chrome(kGrooveDark, cx - 4 * u, cy, kGrooveLight, cx + 4 * u, cy, false);
    chrome.addColour(0.32, kTextPrimary);
    chrome.addColour(0.58, kTextMuted);
    chrome.addColour(0.83, kHeaderTop);
    g.setGradientFill(chrome);
    g.fillPath(stem);
    const juce::Rectangle<float> end(cx - 4 * u, tip - 2.6f * u, 8 * u, 5.2f * u);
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
    const auto bezel = bounds.withSizeKeepingCentre(21 * u, 33 * u);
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
