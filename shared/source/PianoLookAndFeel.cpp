#include "PianoLookAndFeel.h"

#include <cmath>

PianoLookAndFeel::PianoLookAndFeel()
{
    setColour(juce::ResizableWindow::backgroundColourId, juce::Colour(Palette::background));
    setColour(juce::Label::textColourId, juce::Colour(Palette::textPrimary));
    setColour(juce::Slider::textBoxTextColourId, juce::Colour(Palette::textPrimary));
    setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour(juce::PopupMenu::backgroundColourId, juce::Colour(Palette::panelSurface));
    setColour(juce::PopupMenu::textColourId, juce::Colour(Palette::textPrimary));
    setColour(juce::PopupMenu::highlightedTextColourId, juce::Colour(Palette::goldBright));
    setColour(juce::PopupMenu::highlightedBackgroundColourId, juce::Colour(Palette::goldGlow));
}

juce::Font PianoLookAndFeel::makeRegularFont(float height) const
{
    return juce::Font(juce::FontOptions().withHeight(height));
}

juce::Font PianoLookAndFeel::makeMediumFont(float height) const
{
    return juce::Font(juce::FontOptions().withHeight(height).withStyle("Medium"));
}

juce::Font PianoLookAndFeel::makeBoldFont(float height) const
{
    return juce::Font(juce::FontOptions().withHeight(height).withStyle("Bold"));
}

void PianoLookAndFeel::setKnobStyle(juce::Slider& slider, Knob style)
{
    slider.getProperties().set(kKnobStyleProp, static_cast<int>(style));
}

PianoLookAndFeel::Knob PianoLookAndFeel::getKnobStyle(const juce::Slider& slider)
{
    const auto& props = slider.getProperties();
    if (!props.contains(kKnobStyleProp))
        return Knob::Standard;

    const int raw = static_cast<int>(props[kKnobStyleProp]);
    switch (raw)
    {
        case static_cast<int>(Knob::Large):        return Knob::Large;
        case static_cast<int>(Knob::Small):        return Knob::Small;
        case static_cast<int>(Knob::CenterDetent): return Knob::CenterDetent;
        default:                                   return Knob::Standard;
    }
}

void PianoLookAndFeel::drawPianoPanel(juce::Graphics& g, juce::Rectangle<int> bounds) const
{
    g.setColour(juce::Colour(Palette::background));
    g.fillRect(bounds);

    // Extremely subtle satin outer frame
    auto inner = bounds.toFloat().reduced(0.5f);
    g.setColour(juce::Colour(Palette::goldMuted).withAlpha(0.35f));
    g.drawRect(inner, 1.0f);
}

void PianoLookAndFeel::drawHeaderBar(juce::Graphics& g, juce::Rectangle<int> bounds,
                                     const juce::String& title) const
{
    g.setColour(juce::Colour(Palette::panelSurface));
    g.fillRect(bounds);

    // Razor-thin bottom hairline divider
    g.setColour(juce::Colour(Palette::goldMuted).withAlpha(0.55f));
    g.drawHorizontalLine(bounds.getBottom() - 1,
                         static_cast<float>(bounds.getX()),
                         static_cast<float>(bounds.getRight()));

    // Centered widely-tracked title
    g.setColour(juce::Colour(Palette::textPrimary));
    g.setFont(makeMediumFont(15.0f).withExtraKerningFactor(0.18f));
    g.drawText(title.toUpperCase(), bounds, juce::Justification::centred, false);
}

void PianoLookAndFeel::drawGroove(juce::Graphics& g, int y, int leftX, int rightX) const
{
    g.setColour(juce::Colour(Palette::goldMuted).withAlpha(0.45f));
    g.drawHorizontalLine(y, static_cast<float>(leftX), static_cast<float>(rightX));
}

void PianoLookAndFeel::drawSectionDivider(juce::Graphics& g, int x, int topY, int bottomY) const
{
    g.setColour(juce::Colour(Palette::goldMuted).withAlpha(0.45f));
    g.drawVerticalLine(x, static_cast<float>(topY), static_cast<float>(bottomY));
}

void PianoLookAndFeel::drawSectionTitle(juce::Graphics& g, const juce::String& title,
                                        int x, int y, int w, int height) const
{
    g.setColour(juce::Colour(Palette::textMuted));
    g.setFont(makeMediumFont(10.5f).withExtraKerningFactor(0.22f));
    g.drawText(title.toUpperCase(), x, y, w, height, juce::Justification::centred, false);
}

void PianoLookAndFeel::drawModuleBox(juce::Graphics& g, const juce::String& title,
                                     juce::Rectangle<float> bounds) const
{
    g.setColour(juce::Colour(Palette::panelSurface).withAlpha(0.5f));
    g.fillRoundedRectangle(bounds, 2.0f);

    g.setColour(juce::Colour(Palette::goldMuted).withAlpha(0.5f));
    g.drawRoundedRectangle(bounds.reduced(0.5f), 2.0f, 0.8f);

    if (title.isNotEmpty())
    {
        auto titleArea = juce::Rectangle<float>(bounds.getX() + 10.0f,
                                                bounds.getY() + 6.0f,
                                                bounds.getWidth() - 20.0f,
                                                16.0f);
        g.setColour(juce::Colour(Palette::textMuted));
        g.setFont(makeMediumFont(10.0f).withExtraKerningFactor(0.2f));
        g.drawText(title.toUpperCase(), titleArea, juce::Justification::centred, false);

        g.setColour(juce::Colour(Palette::goldMuted).withAlpha(0.3f));
        g.drawHorizontalLine(static_cast<int>(titleArea.getBottom() + 2.0f),
                             bounds.getX() + 14.0f,
                             bounds.getRight() - 14.0f);
    }
}

void PianoLookAndFeel::drawRotarySlider(juce::Graphics& g,
                                        int x, int y, int width, int height,
                                        float sliderPosProportional,
                                        float rotaryStartAngle,
                                        float rotaryEndAngle,
                                        juce::Slider& slider)
{
    const auto style = getKnobStyle(slider);
    const auto bounds = juce::Rectangle<int>(x, y, width, height).toFloat().reduced(2.0f);
    const auto centre = bounds.getCentre();
    const float maxRadius = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.5f;

    // Proportions for the engraved tick ring and inner lacquer cap
    const float outerTickRadius = maxRadius * 0.98f;
    const float innerTickRadius = maxRadius * (style == Knob::Small ? 0.82f : 0.86f);
    const float capRadius       = maxRadius * (style == Knob::Small ? 0.72f : 0.76f);

    const float rimThickness = (style == Knob::Large) ? 1.8f
                             : (style == Knob::Small) ? 1.1f
                             : 1.4f;

    const float pointerThickness = (style == Knob::Large) ? 2.0f
                                 : (style == Knob::Small) ? 1.2f
                                 : 1.6f;

    const int numTicks = (style == Knob::Large) ? 72
                       : (style == Knob::Small) ? 40
                       : 60;

    // 1. Fine engraved radial tick marks around the knob
    const float angleSpan = rotaryEndAngle - rotaryStartAngle;
    const float currentAngle = rotaryStartAngle + sliderPosProportional * angleSpan;

    for (int i = 0; i <= numTicks; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(numTicks);
        const float tickAngle = rotaryStartAngle + t * angleSpan;
        const bool isMajor = (i == 0 || i == numTicks || (style == Knob::CenterDetent && i == numTicks / 2));
        const bool isActive = (style == Knob::CenterDetent)
                                ? ((t >= 0.5f && t <= sliderPosProportional) || (t <= 0.5f && t >= sliderPosProportional))
                                : (t <= sliderPosProportional + 0.001f);

        const float r0 = innerTickRadius;
        const float r1 = isMajor ? outerTickRadius : (innerTickRadius + (outerTickRadius - innerTickRadius) * 0.85f);

        const float sinA = std::sin(tickAngle);
        const float cosA = -std::cos(tickAngle);

        const juce::Point<float> p0(centre.x + r0 * sinA, centre.y + r0 * cosA);
        const juce::Point<float> p1(centre.x + r1 * sinA, centre.y + r1 * cosA);

        const float alpha = isActive ? 0.9f : 0.45f;
        g.setColour(juce::Colour(isMajor ? Palette::goldPrimary : Palette::goldEngraved).withAlpha(alpha));
        g.drawLine(p0.x, p0.y, p1.x, p1.y, isMajor ? 1.0f : 0.65f);
    }

    // 2. Subtle satin black lacquer cap (flat orthographic feel, no artificial glare)
    const auto capRect = juce::Rectangle<float>(capRadius * 2.0f, capRadius * 2.0f).withCentre(centre);
    juce::ColourGradient capGrad(juce::Colour(Palette::lacquerTop),
                                 centre.x, capRect.getY(),
                                 juce::Colour(Palette::lacquerBottom),
                                 centre.x, capRect.getBottom(),
                                 false);
    g.setGradientFill(capGrad);
    g.fillEllipse(capRect);

    // 3. Razor-thin brushed champagne-gold outer rim
    g.setColour(juce::Colour(slider.isMouseOverOrDragging() ? Palette::goldBright : Palette::goldPrimary));
    g.drawEllipse(capRect.reduced(rimThickness * 0.5f), rimThickness);

    // 4. Fine straight gold indicator pointer extending inward from the rim
    const float pointerOuter = capRadius - rimThickness * 0.9f;
    const float pointerInner = capRadius * 0.48f;
    const float sinP = std::sin(currentAngle);
    const float cosP = -std::cos(currentAngle);

    g.setColour(juce::Colour(Palette::goldBright));
    g.drawLine(centre.x + pointerInner * sinP,
               centre.y + pointerInner * cosP,
               centre.x + pointerOuter * sinP,
               centre.y + pointerOuter * cosP,
               pointerThickness);
}

void PianoLookAndFeel::drawLinearSlider(juce::Graphics& g,
                                        int x, int y, int width, int height,
                                        float sliderPos, float minPos, float maxPos,
                                        juce::Slider::SliderStyle style,
                                        juce::Slider& slider)
{
    const bool isVertical = (style == juce::Slider::LinearVertical
                          || style == juce::Slider::LinearBarVertical);

    const auto bounds = juce::Rectangle<int>(x, y, width, height).toFloat();
    const auto centre = bounds.getCentre();
    const bool hovered = slider.isMouseOverOrDragging();

    if (isVertical)
    {
        const float trackW = 4.0f;
        const float trackTop = juce::jmin(minPos, maxPos);
        const float trackBottom = juce::jmax(minPos, maxPos);
        const float trackH = trackBottom - trackTop;

        // Parallel fine engraved gold ticks on both sides
        const int numTicks = 24;
        for (int i = 0; i <= numTicks; ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(numTicks);
            const float ty = trackTop + t * trackH;
            const bool isMajor = (i == 0 || i == numTicks || i == numTicks / 2);
            const float tickLen = isMajor ? 8.0f : 5.0f;
            const float gap = trackW * 0.5f + 5.0f;

            g.setColour(juce::Colour(isMajor ? Palette::goldPrimary : Palette::goldEngraved)
                            .withAlpha(isMajor ? 0.85f : 0.45f));
            g.drawLine(centre.x - gap - tickLen, ty, centre.x - gap, ty, isMajor ? 0.9f : 0.6f);
            g.drawLine(centre.x + gap, ty, centre.x + gap + tickLen, ty, isMajor ? 0.9f : 0.6f);
        }

        // Recessed matte black track groove
        const auto groove = juce::Rectangle<float>(centre.x - trackW * 0.5f, trackTop, trackW, trackH);
        g.setColour(juce::Colour(Palette::trackGroove));
        g.fillRoundedRectangle(groove, 1.5f);
        g.setColour(juce::Colour(Palette::goldMuted).withAlpha(0.6f));
        g.drawRoundedRectangle(groove, 1.5f, 0.7f);

        // Flat black lacquer rectangular fader cap with thin gold rim
        const float capW = juce::jmin(bounds.getWidth() * 0.88f, 34.0f);
        const float capH = 14.0f;
        const auto cap = juce::Rectangle<float>(capW, capH).withCentre({ centre.x, sliderPos });

        juce::ColourGradient capGrad(juce::Colour(Palette::lacquerTop), cap.getX(), cap.getY(),
                                     juce::Colour(Palette::lacquerBottom), cap.getX(), cap.getBottom(), false);
        g.setGradientFill(capGrad);
        g.fillRoundedRectangle(cap, 1.5f);

        g.setColour(juce::Colour(hovered ? Palette::goldBright : Palette::goldPrimary));
        g.drawRoundedRectangle(cap.reduced(0.5f), 1.5f, 1.1f);

        // Fine horizontal gold center line on the cap
        g.setColour(juce::Colour(Palette::goldBright));
        g.drawLine(cap.getX() + 4.0f, sliderPos, cap.getRight() - 4.0f, sliderPos, 1.3f);
    }
    else
    {
        const float trackH = 4.0f;
        const float trackLeft = juce::jmin(minPos, maxPos);
        const float trackRight = juce::jmax(minPos, maxPos);
        const float trackW = trackRight - trackLeft;

        // Parallel fine engraved gold ticks above and below
        const int numTicks = 24;
        for (int i = 0; i <= numTicks; ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(numTicks);
            const float tx = trackLeft + t * trackW;
            const bool isMajor = (i == 0 || i == numTicks || i == numTicks / 2);
            const float tickLen = isMajor ? 8.0f : 5.0f;
            const float gap = trackH * 0.5f + 5.0f;

            g.setColour(juce::Colour(isMajor ? Palette::goldPrimary : Palette::goldEngraved)
                            .withAlpha(isMajor ? 0.85f : 0.45f));
            g.drawLine(tx, centre.y - gap - tickLen, tx, centre.y - gap, isMajor ? 0.9f : 0.6f);
            g.drawLine(tx, centre.y + gap, tx, centre.y + gap + tickLen, isMajor ? 0.9f : 0.6f);
        }

        // Recessed matte black track groove
        const auto groove = juce::Rectangle<float>(trackLeft, centre.y - trackH * 0.5f, trackW, trackH);
        g.setColour(juce::Colour(Palette::trackGroove));
        g.fillRoundedRectangle(groove, 1.5f);
        g.setColour(juce::Colour(Palette::goldMuted).withAlpha(0.6f));
        g.drawRoundedRectangle(groove, 1.5f, 0.7f);

        // Flat black lacquer rectangular fader cap with thin gold rim
        const float capW = 14.0f;
        const float capH = juce::jmin(bounds.getHeight() * 0.88f, 34.0f);
        const auto cap = juce::Rectangle<float>(capW, capH).withCentre({ sliderPos, centre.y });

        juce::ColourGradient capGrad(juce::Colour(Palette::lacquerTop), cap.getX(), cap.getY(),
                                     juce::Colour(Palette::lacquerBottom), cap.getX(), cap.getBottom(), false);
        g.setGradientFill(capGrad);
        g.fillRoundedRectangle(cap, 1.5f);

        g.setColour(juce::Colour(hovered ? Palette::goldBright : Palette::goldPrimary));
        g.drawRoundedRectangle(cap.reduced(0.5f), 1.5f, 1.1f);

        // Fine vertical gold center line on the cap
        g.setColour(juce::Colour(Palette::goldBright));
        g.drawLine(sliderPos, cap.getY() + 4.0f, sliderPos, cap.getBottom() - 4.0f, 1.3f);
    }
}

void PianoLookAndFeel::drawLatchButton(juce::Graphics& g,
                                       juce::Rectangle<float> bounds,
                                       LatchStyle style,
                                       bool on,
                                       bool down,
                                       bool highlighted) const
{
    const auto r = down ? bounds.reduced(1.0f) : bounds;
    const auto centre = r.getCentre();
    const auto borderColour = juce::Colour((on || highlighted) ? Palette::goldBright : Palette::goldPrimary);

    juce::ColourGradient faceGrad(juce::Colour(on ? 0xFF1D1B18 : Palette::lacquerTop),
                                  r.getX(), r.getY(),
                                  juce::Colour(Palette::lacquerBottom),
                                  r.getX(), r.getBottom(), false);

    switch (style)
    {
        case LatchStyle::Square:
        {
            g.setGradientFill(faceGrad);
            g.fillRoundedRectangle(r, 2.0f);
            g.setColour(borderColour.withAlpha(on ? 1.0f : 0.7f));
            g.drawRoundedRectangle(r.reduced(0.5f), 2.0f, 1.0f);

            // Inner hairline accent frame
            g.setColour(juce::Colour(Palette::goldMuted).withAlpha(on ? 0.8f : 0.35f));
            g.drawRoundedRectangle(r.reduced(4.0f), 1.0f, 0.6f);

            // Fine horizontal indicator bar
            const float barW = r.getWidth() * 0.42f;
            const auto bar = juce::Rectangle<float>(barW, 2.0f).withCentre(centre);
            g.setColour(on ? juce::Colour(Palette::goldBright) : juce::Colour(Palette::goldMuted).withAlpha(0.5f));
            g.fillRect(bar);
            break;
        }

        case LatchStyle::Circle:
        {
            const float d = juce::jmin(r.getWidth(), r.getHeight());
            const auto circle = juce::Rectangle<float>(d, d).withCentre(centre);

            g.setGradientFill(faceGrad);
            g.fillEllipse(circle);
            g.setColour(borderColour.withAlpha(on ? 1.0f : 0.7f));
            g.drawEllipse(circle.reduced(0.5f), 1.0f);

            // Subtle inner engraved ring
            g.setColour(juce::Colour(Palette::goldMuted).withAlpha(on ? 0.75f : 0.35f));
            g.drawEllipse(circle.reduced(4.0f), 0.6f);

            drawIndicatorDot(g, centre, juce::jmax(2.2f, d * 0.1f), on);
            break;
        }

        case LatchStyle::WideSwitch:
        {
            g.setGradientFill(faceGrad);
            g.fillRoundedRectangle(r, 2.0f);
            g.setColour(borderColour.withAlpha(on ? 1.0f : 0.7f));
            g.drawRoundedRectangle(r.reduced(0.5f), 2.0f, 1.0f);

            // Indicator bar along the top edge
            const float barW = r.getWidth() * 0.55f;
            const auto bar = juce::Rectangle<float>(barW, 2.0f)
                                 .withCentre({ centre.x, r.getY() + 6.0f });
            g.setColour(on ? juce::Colour(Palette::goldBright) : juce::Colour(Palette::goldMuted).withAlpha(0.4f));
            g.fillRect(bar);
            break;
        }

        case LatchStyle::PillToggle:
        {
            const float radius = r.getHeight() * 0.5f;
            g.setColour(juce::Colour(Palette::trackGroove));
            g.fillRoundedRectangle(r, radius);
            g.setColour(borderColour.withAlpha(on ? 0.95f : 0.6f));
            g.drawRoundedRectangle(r.reduced(0.5f), radius, 1.0f);

            // Sliding satin black thumb with gold rim
            const float thumbD = r.getHeight() - 6.0f;
            const float thumbX = on ? (r.getRight() - thumbD - 3.0f) : (r.getX() + 3.0f);
            const auto thumb = juce::Rectangle<float>(thumbX, r.getY() + 3.0f, thumbD, thumbD);

            g.setColour(juce::Colour(Palette::lacquerTop));
            g.fillEllipse(thumb);
            g.setColour(juce::Colour(on ? Palette::goldBright : Palette::goldPrimary));
            g.drawEllipse(thumb, 1.0f);
            break;
        }
    }
}

void PianoLookAndFeel::drawIndicatorDot(juce::Graphics& g,
                                        juce::Point<float> centre,
                                        float radius,
                                        bool lit) const
{
    const auto dotRect = juce::Rectangle<float>(radius * 2.0f, radius * 2.0f).withCentre(centre);
    if (lit)
    {
        g.setColour(juce::Colour(Palette::goldGlow));
        g.fillEllipse(dotRect.expanded(radius * 0.8f));
        g.setColour(juce::Colour(Palette::goldBright));
        g.fillEllipse(dotRect);
    }
    else
    {
        g.setColour(juce::Colour(Palette::goldMuted).withAlpha(0.45f));
        g.drawEllipse(dotRect, 0.8f);
    }
}

juce::Font PianoLookAndFeel::getPopupMenuFont()
{
    return makeRegularFont(13.0f);
}

void PianoLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int width, int height)
{
    g.setColour(juce::Colour(Palette::panelSurface));
    g.fillRect(0, 0, width, height);
    g.setColour(juce::Colour(Palette::goldMuted).withAlpha(0.7f));
    g.drawRect(0.5f, 0.5f, static_cast<float>(width) - 1.0f, static_cast<float>(height) - 1.0f, 0.8f);
}

void PianoLookAndFeel::drawPopupMenuItem(juce::Graphics& g,
                                         const juce::Rectangle<int>& area,
                                         bool isSeparator, bool isActive, bool isHighlighted,
                                         bool isTicked, bool hasSubMenu,
                                         const juce::String& text,
                                         const juce::String& shortcutKeyText,
                                         const juce::Drawable* icon,
                                         const juce::Colour* textColour)
{
    if (isSeparator)
    {
        g.setColour(juce::Colour(Palette::goldMuted).withAlpha(0.4f));
        g.drawHorizontalLine(area.getCentreY(),
                             static_cast<float>(area.getX() + 8),
                             static_cast<float>(area.getRight() - 8));
        return;
    }

    auto r = area.reduced(2, 1);
    if (isHighlighted && isActive)
    {
        g.setColour(juce::Colour(Palette::goldGlow));
        g.fillRect(r);
    }

    const auto col = textColour != nullptr ? *textColour
                   : isActive ? juce::Colour(isHighlighted ? Palette::goldBright : Palette::textPrimary)
                              : juce::Colour(Palette::textMuted).withAlpha(0.5f);

    g.setColour(col);
    g.setFont(getPopupMenuFont());

    auto textArea = r.reduced(12, 0);
    if (isTicked)
    {
        drawIndicatorDot(g, { static_cast<float>(textArea.getX() + 3), static_cast<float>(textArea.getCentreY()) }, 2.5f, true);
        textArea.removeFromLeft(14);
    }

    if (icon != nullptr)
        icon->drawWithin(g, textArea.removeFromLeft(18).toFloat(), juce::RectanglePlacement::centred, 1.0f);

    g.drawText(text, textArea, juce::Justification::centredLeft, true);

    if (shortcutKeyText.isNotEmpty())
    {
        g.setColour(juce::Colour(Palette::textMuted));
        g.drawText(shortcutKeyText, textArea, juce::Justification::centredRight, true);
    }

    if (hasSubMenu)
    {
        const float cx = static_cast<float>(r.getRight() - 10);
        const float cy = static_cast<float>(r.getCentreY());
        juce::Path p;
        p.addTriangle(cx - 3.0f, cy - 3.5f, cx - 3.0f, cy + 3.5f, cx + 2.0f, cy);
        g.fillPath(p);
    }
}
