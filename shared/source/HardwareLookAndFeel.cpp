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

void HardwareLookAndFeel::drawLinearSlider(juce::Graphics& g,
                                           int x, int y, int width, int height,
                                           float sliderPos,
                                           float minSliderPos,
                                           float maxSliderPos,
                                           const juce::Slider::SliderStyle style,
                                           juce::Slider& slider)
{
    const bool vertical = style == juce::Slider::LinearVertical;
    const bool horizontal = style == juce::Slider::LinearHorizontal;

    if (!vertical && !horizontal)
    {
        juce::LookAndFeel_V2::drawLinearSlider(g, x, y, width, height,
                                               sliderPos, minSliderPos, maxSliderPos, style, slider);
        return;
    }

    const auto bounds = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                               static_cast<float>(width), static_cast<float>(height));
    const bool hover = slider.isMouseOverOrDragging();

    // Same tick logic as the rotary dial: discrete steps vs continuous scale.
    int numTicks = 11;
    bool isDiscrete = false;
    const double interval = slider.getInterval();
    const double span = slider.getMaximum() - slider.getMinimum();
    if (interval > 0.0 && span > 0.0)
    {
        const int steps = juce::roundToInt(span / interval) + 1;
        if (steps >= 2 && steps <= 24)
        {
            numTicks = steps;
            isDiscrete = true;
        }
    }

    constexpr float tickZone = 9.0f;
    constexpr float grooveThickness = 8.0f;
    constexpr float capThickness = 16.0f;
    constexpr float capLength = 22.0f;

    juce::Rectangle<float> groove;
    juce::Rectangle<float> tickArea;
    float prop = 0.0f;

    if (vertical)
    {
        tickArea = bounds.withTrimmedLeft(tickZone);
        const float travel = tickArea.getHeight() - 12.0f;
        groove = juce::Rectangle<float>(tickArea.getCentreX() - grooveThickness * 0.5f,
                                        tickArea.getY() + 6.0f,
                                        grooveThickness, juce::jmax(travel, 1.0f));
        prop = (groove.getBottom() - sliderPos) / groove.getHeight();
    }
    else
    {
        tickArea = bounds.withTrimmedBottom(tickZone);
        const float travel = tickArea.getWidth() - 12.0f;
        groove = juce::Rectangle<float>(tickArea.getX() + 6.0f,
                                        tickArea.getCentreY() - grooveThickness * 0.5f,
                                        juce::jmax(travel, 1.0f), grooveThickness);
        prop = (sliderPos - groove.getX()) / groove.getWidth();
    }
    prop = juce::jlimit(0.0f, 1.0f, prop);

    // 1. Scale ticks along the groove (same active/inactive/amber language as the dial)
    for (int i = 0; i < numTicks; ++i)
    {
        const float t = (numTicks > 1) ? static_cast<float>(i) / static_cast<float>(numTicks - 1) : 0.0f;
        const bool isEndpoint = (i == 0 || i == numTicks - 1);
        const float len = isEndpoint ? 7.0f : 5.0f;
        const bool isActive = isDiscrete
            ? (std::abs(t - prop) < (0.5f / static_cast<float>(numTicks)))
            : (t <= prop + 0.001f);

        if (isActive && isDiscrete)
            g.setColour(kAccentAmber);
        else if (isActive)
            g.setColour(kTextPrimary.withAlpha(0.85f));
        else
            g.setColour(kTextMuted.withAlpha(0.55f));

        if (vertical)
        {
            const float ty = groove.getBottom() - t * groove.getHeight();
            const float tx = bounds.getX() + 1.0f;
            g.drawLine(tx, ty, tx + len, ty, isEndpoint ? 1.4f : 1.1f);
        }
        else
        {
            const float tx = groove.getX() + t * groove.getWidth();
            const float ty = bounds.getBottom() - 1.0f;
            g.drawLine(tx, ty, tx, ty - len, isEndpoint ? 1.4f : 1.1f);
        }
    }

    // 2. Recessed groove
    g.setColour(kGrooveDark);
    g.fillRoundedRectangle(groove, 3.0f);
    g.setColour(kGrooveLight.withAlpha(0.35f));
    g.drawRoundedRectangle(groove, 3.0f, 1.0f);

    // 3. Bakelite cap — same materials as the rotary knob: shadow, brushed
    //    gradient, rim highlight, ivory marker.
    juce::Rectangle<float> cap;
    if (vertical)
    {
        // JUCE spans sliderPos over the whole rect; keep the cap inside the groove.
        const float centreY = juce::jlimit(groove.getY() + capLength * 0.5f,
                                           groove.getBottom() - capLength * 0.5f,
                                           sliderPos);
        cap = juce::Rectangle<float>(groove.getCentreX() - capThickness * 0.5f,
                                     centreY - capLength * 0.5f,
                                     capThickness, capLength);
    }
    else
    {
        const float centreX = juce::jlimit(groove.getX() + capLength * 0.5f,
                                           groove.getRight() - capLength * 0.5f,
                                           sliderPos);
        cap = juce::Rectangle<float>(centreX - capLength * 0.5f,
                                     groove.getCentreY() - capThickness * 0.5f,
                                     capLength, capThickness);
    }

    g.setColour(juce::Colours::black.withAlpha(0.35f));
    g.fillRoundedRectangle(cap.translated(0.0f, 2.0f), 3.5f);

    juce::ColourGradient capGrad(juce::Colour(0xFF474540),
                                 cap.getX(), cap.getY(),
                                 juce::Colour(0xFF1E1D1A),
                                 cap.getRight(), cap.getBottom(), false);
    g.setGradientFill(capGrad);
    g.fillRoundedRectangle(cap, 3.5f);

    g.setColour(hover ? kAccentAmber.withAlpha(0.75f)
                      : juce::Colour(0xFF6B685F).withAlpha(0.48f));
    g.drawRoundedRectangle(cap, 3.5f, 1.0f);

    // 4. Ivory position marker with drop line, matching the dial pointer
    if (vertical)
    {
        const float my = cap.getCentreY();
        g.setColour(juce::Colours::black.withAlpha(0.55f));
        g.drawLine(cap.getX() + 3.0f, my + 0.8f, cap.getRight() - 3.0f, my + 0.8f, 2.2f);
        g.setColour(kTextPrimary);
        g.drawLine(cap.getX() + 3.0f, my, cap.getRight() - 3.0f, my, 1.8f);
    }
    else
    {
        const float mx = cap.getCentreX();
        g.setColour(juce::Colours::black.withAlpha(0.55f));
        g.drawLine(mx + 0.8f, cap.getY() + 3.0f, mx + 0.8f, cap.getBottom() - 3.0f, 2.2f);
        g.setColour(kTextPrimary);
        g.drawLine(mx, cap.getY() + 3.0f, mx, cap.getBottom() - 3.0f, 1.8f);
    }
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
