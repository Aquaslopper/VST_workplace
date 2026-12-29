#include "WelleLookAndFeel.h"
#include "WelleAssets.h"
#include "PluginUIAssets.h"

#include <algorithm>
#include <cmath>

namespace
{
using Palette = WelleLookAndFeel::Palette;

float clamp01(float v) noexcept
{
    return juce::jlimit(0.0f, 1.0f, v);
}

juce::String spaced(const juce::String& text)
{
    juce::String out;
    const auto upper = text.toUpperCase();
    for (int i = 0; i < upper.length(); ++i)
    {
        if (i > 0)
            out << ' ';
        out << upper[i];
    }
    return out;
}

bool isBlackKeyNote(int midiNote) noexcept
{
    const int n = midiNote % 12;
    return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
}

// Vertical brushed-metal panel gradient: lit top edge, mid steel body,
// deep base. Four smooth stops only — a metal plate is shaded by light,
// not by drawn texture. Shared by module boxes and frames so every plate
// reads as the same machined metal.
juce::ColourGradient makePanelMetal(juce::Rectangle<float> bounds)
{
    juce::ColourGradient grad(juce::Colour(Palette::metalTop).withAlpha(0.8f), bounds.getX(), bounds.getY(),
                              juce::Colour(Palette::metalDeep).withAlpha(0.8f), bounds.getX(), bounds.getBottom(), false);
    grad.addColour(0.28, juce::Colour(Palette::metalMid).withAlpha(0.8f));
    grad.addColour(0.62, juce::Colour(Palette::metalLow).withAlpha(0.8f));
    return grad;
}

// Fine, non-directional surface grain for the metal plates. Built once and
// drawn tiled, so the plates have a real material surface without a single
// drawn line — this is the texture an anodised plate has under the light.
const juce::Image& satinGrain()
{
    static const juce::Image grain = []
    {
        constexpr int size = 96;
        juce::Image img(juce::Image::ARGB, size, size, true);
        juce::Random rng(0x5A71C0);
        for (int y = 0; y < size; ++y)
        {
            for (int x = 0; x < size; ++x)
            {
                const float n = rng.nextFloat() * 2.0f - 1.0f;
                img.setPixelAt(x, y, n > 0.0f ? juce::Colours::white.withAlpha(n * 0.045f)
                                              : juce::Colours::black.withAlpha(-n * 0.055f));
            }
        }
        return img;
    }();

    return grain;
}

// Machined steel plate: the vertical steel gradient, shaded purely with
// light — a broad specular along the lit top edge, a faint bounce light in
// the lower corner, rolled shading at the side edges, the fine satin grain
// and the machined bevel lines. Shared by every plate in the editor so the
// module boxes and the program bank are the same metal.
void drawPanelPlate(juce::Graphics& g, juce::Rectangle<float> bounds, float cornerSize)
{
    g.setGradientFill(makePanelMetal(bounds));
    g.fillRoundedRectangle(bounds, cornerSize);

    g.saveState();
    juce::Path clip;
    clip.addRoundedRectangle(bounds, cornerSize);
    g.reduceClipRegion(clip);

    {
        const juce::Point<float> specCentre(bounds.getX() + bounds.getWidth() * 0.40f,
                                            bounds.getY() + bounds.getHeight() * 0.10f);
        const float specRadius = bounds.getWidth() * 0.85f;
        juce::ColourGradient spec(juce::Colours::white.withAlpha(0.16f),
                                  specCentre.x, specCentre.y,
                                  juce::Colours::transparentBlack,
                                  specCentre.x + specRadius, specCentre.y, true);
        g.setGradientFill(spec);
        g.fillRect(bounds);
    }

    {
        const juce::Point<float> bounceCentre(bounds.getX() + bounds.getWidth() * 0.85f,
                                              bounds.getBottom() - bounds.getHeight() * 0.02f);
        const float bounceRadius = bounds.getWidth() * 0.62f;
        juce::ColourGradient bounce(juce::Colours::white.withAlpha(0.06f),
                                    bounceCentre.x, bounceCentre.y,
                                    juce::Colours::transparentBlack,
                                    bounceCentre.x - bounceRadius, bounceCentre.y, true);
        g.setGradientFill(bounce);
        g.fillRect(bounds);
    }

    {
        juce::ColourGradient rolled(juce::Colours::black.withAlpha(0.20f), bounds.getX(), bounds.getY(),
                                    juce::Colours::black.withAlpha(0.22f), bounds.getRight(), bounds.getY(), false);
        rolled.addColour(0.09, juce::Colours::transparentBlack);
        rolled.addColour(0.91, juce::Colours::transparentBlack);
        g.setGradientFill(rolled);
        g.fillRect(bounds);
    }

    g.setTiledImageFill(satinGrain(), 0, 0, 1.0f);
    g.fillRect(bounds);
    g.restoreState();

    // Bevel: bright top edge, dark bottom edge.
    g.setColour(juce::Colour(Palette::bone).withAlpha(0.20f));
    g.drawHorizontalLine(static_cast<int>(bounds.getY()) + 1,
                         bounds.getX() + 7.0f, bounds.getRight() - 7.0f);
    g.setColour(juce::Colours::black.withAlpha(0.45f));
    g.drawHorizontalLine(static_cast<int>(bounds.getBottom()) - 2,
                         bounds.getX() + 7.0f, bounds.getRight() - 7.0f);
}

// Shared mini-keyboard geometry (see header comment). The editor's hit-test
// reproduces exactly these numbers; keep them together.
constexpr int kKbStartNote = 48;  // C3
constexpr int kKbEndNote = 84;    // C6 (inclusive)
constexpr int kKbWhiteKeys = 22;
constexpr float kKbInset = 3.0f;
constexpr float kKbBlackWidthRatio = 0.60f;
constexpr float kKbBlackHeightRatio = 0.62f;

} // namespace

WelleLookAndFeel::WelleLookAndFeel()
{
    logoImage = juce::ImageFileFormat::loadFrom(
        PluginUIAssets::AquaSlopperLogo_png,
        static_cast<size_t>(PluginUIAssets::AquaSlopperLogo_pngSize));

    setColour(juce::ResizableWindow::backgroundColourId, juce::Colour(Palette::inkDeep));
    setColour(juce::Label::textColourId, juce::Colour(Palette::bone));
    setColour(juce::Slider::textBoxTextColourId, juce::Colour(Palette::bone));
    setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour(juce::TextButton::textColourOffId, juce::Colour(Palette::bone));
    setColour(juce::TextButton::textColourOnId, juce::Colour(Palette::inkDeep));
    setColour(juce::TextButton::buttonColourId, juce::Colour(Palette::moduleTop));
    setColour(juce::ComboBox::textColourId, juce::Colour(Palette::bone));
    setColour(juce::ComboBox::arrowColourId, juce::Colour(Palette::tide));
    setColour(juce::ComboBox::backgroundColourId, juce::Colour(Palette::inkPanelLow));
    setColour(juce::ComboBox::outlineColourId, juce::Colour(Palette::tideDim));
    setColour(juce::PopupMenu::backgroundColourId, juce::Colour(Palette::inkPanelLow));
    setColour(juce::PopupMenu::textColourId, juce::Colour(Palette::bone));
    setColour(juce::PopupMenu::highlightedTextColourId, juce::Colour(Palette::bone));
    setColour(juce::PopupMenu::highlightedBackgroundColourId, juce::Colour(Palette::tide).withAlpha(0.22f));
    setColour(juce::TextEditor::textColourId, juce::Colour(Palette::bone));
    setColour(juce::TextEditor::backgroundColourId, juce::Colour(Palette::glassBottom));
    setColour(juce::TextEditor::highlightColourId, juce::Colour(Palette::tide).withAlpha(0.35f));
    setColour(juce::TextEditor::outlineColourId, juce::Colour(Palette::tideDim));
}

juce::Font WelleLookAndFeel::makeRegularFont(float height) const
{
    return juce::Font(juce::FontOptions().withHeight(height));
}

juce::Font WelleLookAndFeel::makeMediumFont(float height) const
{
    return juce::Font(juce::FontOptions().withHeight(height).withStyle("Medium"));
}

juce::Font WelleLookAndFeel::makeBoldFont(float height) const
{
    return juce::Font(juce::FontOptions().withHeight(height).withStyle("Bold"));
}

juce::Point<float> WelleLookAndFeel::polarPoint(juce::Point<float> centre, float radius, float angleRadians) noexcept
{
    // JUCE rotary convention: angle 0 at twelve o'clock, increasing clockwise.
    return { centre.x + radius * std::sin(angleRadians),
             centre.y - radius * std::cos(angleRadians) };
}

void WelleLookAndFeel::strokeSine(juce::Graphics& g, juce::Rectangle<float> bounds,
                                  float amplitudeScale, int cycles)
{
    if (bounds.getWidth() <= 1.0f || bounds.getHeight() <= 1.0f)
        return;

    const float cy = bounds.getCentreY();
    const float amp = bounds.getHeight() * 0.5f * amplitudeScale;
    const int steps = 48;
    juce::Path path;
    for (int i = 0; i <= steps; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const float x = bounds.getX() + t * bounds.getWidth();
        const float y = cy - amp * std::sin(juce::MathConstants<float>::twoPi * static_cast<float>(cycles) * t);
        if (i == 0)
            path.startNewSubPath(x, y);
        else
            path.lineTo(x, y);
    }
    g.strokePath(path, juce::PathStrokeType(1.4f));
}

//==============================================================================
void WelleLookAndFeel::drawMainPanel(juce::Graphics& g, juce::Rectangle<int> bounds) const
{
    // Faceplate artwork: the supplied dark tidal-grid texture, drawn
    // cover-fit (no distortion), then deepened with a translucent ink
    // gradient so the panels sit on a calm, dark chassis.
    const juce::Image bg = juce::ImageCache::getFromMemory(WelleAssets::welle_background_png,
                                                          static_cast<size_t>(WelleAssets::welle_background_pngSize));
    if (bg.isValid())
    {
        const float scale = juce::jmax(static_cast<float>(bounds.getWidth()) / static_cast<float>(bg.getWidth()),
                                       static_cast<float>(bounds.getHeight()) / static_cast<float>(bg.getHeight()));
        const int w = juce::roundToInt(static_cast<float>(bg.getWidth()) * scale);
        const int h = juce::roundToInt(static_cast<float>(bg.getHeight()) * scale);
        const int x = bounds.getX() + (bounds.getWidth() - w) / 2;
        const int y = bounds.getY() + (bounds.getHeight() - h) / 2;
        g.drawImage(bg, x, y, w, h, 0, 0, bg.getWidth(), bg.getHeight(), false);

        juce::ColourGradient veil(juce::Colour(Palette::inkPanelTop).withAlpha(0.38f),
                                  0.0f, static_cast<float>(bounds.getY()),
                                  juce::Colour(Palette::inkDeep).withAlpha(0.62f),
                                  0.0f, static_cast<float>(bounds.getBottom()), false);
        g.setGradientFill(veil);
        g.fillRect(bounds);
    }
    else
    {
        juce::ColourGradient grad(juce::Colour(Palette::inkPanelTop), 0.0f, static_cast<float>(bounds.getY()),
                                  juce::Colour(Palette::inkDeep), 0.0f, static_cast<float>(bounds.getBottom()), false);
        g.setGradientFill(grad);
        g.fillRect(bounds);
    }

    // Faint drawn contour waves drifting across the faceplate — the panel's
    // only ornament, and the literal reading of the name "Welle".
    g.setColour(juce::Colour(Palette::tide).withAlpha(0.028f));
    for (int row = 0; row < 12; ++row)
    {
        const float y = static_cast<float>(bounds.getY() + 58 + row * 44);
        if (y > static_cast<float>(bounds.getBottom() - 8))
            break;
        juce::Path contour;
        const int steps = 72;
        for (int i = 0; i <= steps; ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(steps);
            const float x = static_cast<float>(bounds.getX()) + t * static_cast<float>(bounds.getWidth());
            const float yy = y + 3.0f * std::sin(t * juce::MathConstants<float>::twoPi * 3.0f
                                                 + static_cast<float>(row) * 0.7f);
            if (i == 0)
                contour.startNewSubPath(x, yy);
            else
                contour.lineTo(x, yy);
        }
        g.strokePath(contour, juce::PathStrokeType(1.0f));
    }

    // Recessed outer edge.
    g.setColour(juce::Colours::black.withAlpha(0.8f));
    g.drawRect(bounds, 1);
    g.setColour(juce::Colour(Palette::bone).withAlpha(0.14f));
    g.drawRect(bounds.reduced(1), 1);

    // Corner brackets — the lab-instrument framing device.
    const float inset = 6.0f;
    const float len = 15.0f;
    const float x0 = static_cast<float>(bounds.getX()) + inset;
    const float y0 = static_cast<float>(bounds.getY()) + inset;
    const float x1 = static_cast<float>(bounds.getRight()) - inset;
    const float y1 = static_cast<float>(bounds.getBottom()) - inset;
    g.setColour(juce::Colour(Palette::tide).withAlpha(0.4f));
    g.drawLine(x0, y0, x0 + len, y0, 1.2f);
    g.drawLine(x0, y0, x0, y0 + len, 1.2f);
    g.drawLine(x1 - len, y0, x1, y0, 1.2f);
    g.drawLine(x1, y0, x1, y0 + len, 1.2f);
    g.drawLine(x0, y1 - len, x0, y1, 1.2f);
    g.drawLine(x0, y1, x0 + len, y1, 1.2f);
    g.drawLine(x1, y1 - len, x1, y1, 1.2f);
    g.drawLine(x1 - len, y1, x1, y1, 1.2f);
}

void WelleLookAndFeel::drawHeader(juce::Graphics& g, juce::Rectangle<int> bounds, const juce::String& title) const
{
    juce::ColourGradient grad(juce::Colour(0xFF0E2831), 0.0f, static_cast<float>(bounds.getY()),
                              juce::Colour(Palette::inkDeep), 0.0f, static_cast<float>(bounds.getBottom()), false);
    g.setGradientFill(grad);
    g.fillRect(bounds);

    // Waveform sigil at the left of the wordmark.
    const juce::Rectangle<float> sigil(static_cast<float>(bounds.getX() + 30),
                                       static_cast<float>(bounds.getCentreY()) - 7.0f,
                                       46.0f, 14.0f);
    g.setColour(juce::Colour(Palette::tide));
    strokeSine(g, sigil, 0.9f, 1);
    g.setColour(juce::Colour(Palette::coral));
    g.fillEllipse(juce::Rectangle<float>(sigil.getRight() - 3.0f, sigil.getCentreY() - 2.0f, 4.0f, 4.0f));

    g.setColour(juce::Colour(Palette::bone));
    g.setFont(makeBoldFont(16.0f).withExtraKerningFactor(0.12f));
    g.drawText(spaced(title), bounds.withTrimmedLeft(88).withTrimmedRight(230),
               juce::Justification::centredLeft, true);

    if (logoImage.isValid())
    {
        float logoH = static_cast<float>(bounds.getHeight()) - 8.0f;
        float logoW = logoH * static_cast<float>(logoImage.getWidth())
                    / static_cast<float>(logoImage.getHeight());
        const float maxLogoW = static_cast<float>(bounds.getWidth()) * 0.25f;
        if (logoW > maxLogoW)
        {
            logoW = maxLogoW;
            logoH = logoW * static_cast<float>(logoImage.getHeight())
                  / static_cast<float>(logoImage.getWidth());
        }
        const juce::Rectangle<float> logoBounds(static_cast<float>(bounds.getRight()) - 10.0f - logoW,
                                                static_cast<float>(bounds.getCentreY()) - logoH * 0.5f,
                                                logoW, logoH);
        g.drawImage(logoImage, logoBounds);
    }
    else
    {
        g.setColour(juce::Colour(Palette::tideMuted));
        g.setFont(makeMediumFont(10.0f).withExtraKerningFactor(0.18f));
        g.drawText("TIDAL POLYSYNTH", bounds.withTrimmedRight(18), juce::Justification::centredRight, true);
    }

    g.setColour(juce::Colour(Palette::tide).withAlpha(0.55f));
    g.drawHorizontalLine(bounds.getBottom() - 1, static_cast<float>(bounds.getX()), static_cast<float>(bounds.getRight()));
    g.setColour(juce::Colours::black.withAlpha(0.7f));
    g.drawHorizontalLine(bounds.getBottom() - 2, static_cast<float>(bounds.getX()), static_cast<float>(bounds.getRight()));
}

void WelleLookAndFeel::drawTidalRail(juce::Graphics& g, juce::Rectangle<int> bounds, bool leftSide) const
{
    juce::ColourGradient grad(juce::Colour(0xFF10303B), 0.0f, static_cast<float>(bounds.getY()),
                              juce::Colour(Palette::inkDeep), 0.0f, static_cast<float>(bounds.getBottom()), false);
    g.setGradientFill(grad);
    g.fillRect(bounds);

    // A rising contour line inside the rail — depth marks cast in the edge.
    const float cx = static_cast<float>(bounds.getCentreX());
    const float top = static_cast<float>(bounds.getY()) + 10.0f;
    const float bottom = static_cast<float>(bounds.getBottom()) - 10.0f;
    for (int k = 0; k < 3; ++k)
    {
        juce::Path contour;
        const int steps = 40;
        for (int i = 0; i <= steps; ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(steps);
            const float y = top + t * (bottom - top);
            const float x = cx + static_cast<float>(k - 1) * 4.0f
                            + 2.4f * std::sin(t * juce::MathConstants<float>::twoPi * 2.0f
                                              + static_cast<float>(k));
            if (i == 0)
                contour.startNewSubPath(x, y);
            else
                contour.lineTo(x, y);
        }
        g.setColour(juce::Colour(Palette::tide).withAlpha(k == 1 ? 0.32f : 0.16f));
        g.strokePath(contour, juce::PathStrokeType(1.0f));
    }

    // Inner edge line catching the light.
    g.setColour(juce::Colour(Palette::bone).withAlpha(0.16f));
    if (leftSide)
        g.drawVerticalLine(bounds.getRight() - 1, static_cast<float>(bounds.getY()), static_cast<float>(bounds.getBottom()));
    else
        g.drawVerticalLine(bounds.getX(), static_cast<float>(bounds.getY()), static_cast<float>(bounds.getBottom()));
}

void WelleLookAndFeel::drawRivet(juce::Graphics& g, float centreX, float centreY, float radius) const
{
    const juce::Rectangle<float> outer(centreX - radius, centreY - radius, radius * 2.0f, radius * 2.0f);
    juce::ColourGradient grad(juce::Colour(Palette::knobDish), centreX - radius * 0.5f, centreY - radius * 0.5f,
                              juce::Colour(Palette::inkDeep), centreX + radius * 0.5f, centreY + radius * 0.5f, false);
    g.setGradientFill(grad);
    g.fillEllipse(outer);
    g.setColour(juce::Colours::black.withAlpha(0.85f));
    g.drawEllipse(outer.reduced(0.5f), 1.0f);

    const auto slot = juce::Rectangle<float>(centreX - radius * 0.62f, centreY - radius * 0.16f,
                                             radius * 1.24f, radius * 0.32f);
    g.saveState();
    g.addTransform(juce::AffineTransform::translation(-centreX, -centreY)
                       .rotated(-0.5f).translated(centreX, centreY));
    g.setColour(juce::Colours::black.withAlpha(0.75f));
    g.fillRoundedRectangle(slot, radius * 0.16f);
    g.restoreState();
}

void WelleLookAndFeel::drawModuleBox(juce::Graphics& g, const juce::String& title, juce::Rectangle<float> bounds) const
{
    // Machined steel plate (shared with the program bank), then the module's
    // own outline, corner screws and engraved title band.
    drawPanelPlate(g, bounds, 5.0f);

    g.setColour(juce::Colour(Palette::inkDeep).withAlpha(0.9f));
    g.drawRoundedRectangle(bounds.reduced(0.5f), 5.0f, 1.0f);
    g.setColour(juce::Colour(Palette::tideDim).withAlpha(0.35f));
    g.drawRoundedRectangle(bounds.reduced(1.5f), 4.0f, 0.7f);

    // Corner screws (machined plate fixing).
    drawRivet(g, bounds.getX() + 6.5f, bounds.getY() + 6.5f, 2.4f);
    drawRivet(g, bounds.getRight() - 6.5f, bounds.getY() + 6.5f, 2.4f);
    drawRivet(g, bounds.getX() + 6.5f, bounds.getBottom() - 6.5f, 2.4f);
    drawRivet(g, bounds.getRight() - 6.5f, bounds.getBottom() - 6.5f, 2.4f);

    if (title.isNotEmpty())
    {
        const juce::Rectangle<float> glyph(bounds.getX() + 10.0f, bounds.getY() + 7.0f, 24.0f, 10.0f);
        g.setColour(juce::Colour(Palette::tide));
        strokeSine(g, glyph, 0.85f, 1);

        g.setColour(juce::Colour(Palette::bone));
        g.setFont(makeMediumFont(10.5f).withExtraKerningFactor(0.20f));
        g.drawText(title.toUpperCase(),
                   bounds.withTrimmedTop(4.0f).withTrimmedLeft(40.0f).withHeight(16.0f),
                   juce::Justification::centredLeft, true);

        // Engraved title rule. It must stay in the title band (above
        // module-Y + 24): the knob rows begin at module-Y + 26 or lower,
        // and the old +22 px rule with knobs at +16 struck through the
        // first knob label of every panel.
        g.setColour(juce::Colour(Palette::tide).withAlpha(0.8f));
        g.drawLine(bounds.getX() + 10.0f, bounds.getY() + 23.0f,
                   bounds.getX() + 10.0f + bounds.getWidth() * 0.55f,
                   bounds.getY() + 23.0f, 1.6f);
    }
}

void WelleLookAndFeel::drawWaveGlyph(juce::Graphics& g, juce::Rectangle<float> bounds, WaveGlyph glyph, bool lit) const
{
    const juce::Colour col = lit ? juce::Colour(Palette::tide) : juce::Colour(Palette::slateTick);
    g.setColour(col);
    const float x0 = bounds.getX();
    const float x1 = bounds.getRight();
    const float cy = bounds.getCentreY();
    const float amp = bounds.getHeight() * 0.42f;
    juce::Path path;

    auto point = [&path, x0, x1, cy](float t, float dy, bool first)
    {
        const float x = x0 + t * (x1 - x0);
        if (first)
            path.startNewSubPath(x, cy + dy);
        else
            path.lineTo(x, cy + dy);
    };

    bool first = true;
    const int steps = 32;
    for (int i = 0; i <= steps; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        float dy = 0.0f;
        switch (glyph)
        {
            case WaveGlyph::Sine:     dy = -amp * std::sin(juce::MathConstants<float>::twoPi * t); break;
            case WaveGlyph::Triangle: dy = -amp * (t < 0.5f ? (t * 4.0f - 1.0f) : (3.0f - t * 4.0f)); break;
            case WaveGlyph::Saw:      dy = -amp * (1.0f - 2.0f * t); break;
            case WaveGlyph::Pulse:    dy = (t < 0.12f || t > 0.62f) ? amp : -amp; break;
            case WaveGlyph::Square:   dy = (t < 0.5f ? -amp : amp); break;
            case WaveGlyph::Noise:
            {
                static constexpr float noiseSeq[] = { 0.3f, -0.8f, 0.55f, -0.2f, 0.9f, -0.45f, 0.1f, -0.95f, 0.65f, -0.35f };
                dy = amp * noiseSeq[i % 10];
                break;
            }
        }
        point(t, dy, first);
        first = false;
    }
    g.strokePath(path, juce::PathStrokeType(lit ? 1.8f : 1.3f));
}

//==============================================================================
juce::Rectangle<int> WelleLookAndFeel::programPadBounds(juce::Rectangle<int> bounds, int index) noexcept
{
    if (index < 0 || index >= programCols * 2)
        return {};

    const int padW = (bounds.getWidth() - 12 - 5 * 4) / programCols;
    if (padW <= 4)
        return {};

    const int col = index % programCols;
    const int row = index / programCols;
    return { bounds.getX() + 6 + col * (padW + 4),
             bounds.getY() + 24 + row * 24, padW, 20 };
}

void WelleLookAndFeel::drawProgramBank(juce::Graphics& g, juce::Rectangle<int> bounds, int activeProgram,
                                       const juce::String& programName, int hoveredIndex) const
{
    drawPanelPlate(g, bounds.toFloat(), 5.0f);
    g.setColour(juce::Colour(Palette::tideDim).withAlpha(0.55f));
    g.drawRoundedRectangle(bounds.toFloat().reduced(0.5f), 5.0f, 0.8f);

    g.setColour(juce::Colour(Palette::boneMuted));
    g.setFont(makeMediumFont(10.0f).withExtraKerningFactor(0.20f));
    g.drawText("PROGRAM", bounds.withHeight(22).withTrimmedLeft(10), juce::Justification::centredLeft, true);

    if (programName.isNotEmpty())
    {
        g.setColour(juce::Colour(Palette::tide));
        g.setFont(makeMediumFont(11.0f));
        g.drawText(programName, bounds.withHeight(22).withTrimmedRight(10), juce::Justification::centredRight, true);
    }

    for (int i = 0; i < programCols * 2; ++i)
    {
        const auto pad = programPadBounds(bounds, i);
        if (pad.isEmpty())
            continue;

        const bool active = (i == activeProgram);
        const bool hovered = (i == hoveredIndex);
        const auto pf = pad.toFloat();

        if (active)
        {
            g.setColour(juce::Colour(Palette::tide));
            g.fillRoundedRectangle(pf, 3.0f);
        }
        else
        {
            g.setColour(juce::Colours::black.withAlpha(hovered ? 0.45f : 0.62f));
            g.fillRoundedRectangle(pf, 3.0f);
            g.setColour(juce::Colour(hovered ? Palette::tide : Palette::tideDim).withAlpha(hovered ? 0.95f : 0.5f));
            g.drawRoundedRectangle(pf.reduced(0.5f), 3.0f, 0.8f);
        }

        g.setColour(active ? juce::Colour(Palette::inkDeep) : juce::Colour(Palette::boneMuted));
        g.setFont(makeBoldFont(11.0f));
        const juce::String number = juce::String(i + 1).paddedLeft('0', 2);
        g.drawText(number, pad.withHeight(pad.getHeight() - (active ? 3 : 0)),
                   juce::Justification::centred, true);

        if (active)
        {
            g.setColour(juce::Colour(Palette::coral));
            g.fillRect(juce::Rectangle<float>(pf.getCentreX() - 7.0f, pf.getBottom() - 3.0f, 14.0f, 2.0f));
        }
    }
}

//==============================================================================
void WelleLookAndFeel::drawMiniKeyboard(juce::Graphics& g, juce::Rectangle<int> bounds,
                                        const juce::MidiKeyboardState& keyState) const
{
    g.setGradientFill(makePanelMetal(bounds.toFloat()));
    g.fillRoundedRectangle(bounds.toFloat(), 5.0f);
    g.setColour(juce::Colour(Palette::tideDim).withAlpha(0.55f));
    g.drawRoundedRectangle(bounds.toFloat().reduced(0.5f), 5.0f, 0.8f);

    const float innerX = static_cast<float>(bounds.getX()) + kKbInset;
    const float innerY = static_cast<float>(bounds.getY()) + kKbInset;
    const float innerW = static_cast<float>(bounds.getWidth()) - 2.0f * kKbInset;
    const float innerH = static_cast<float>(bounds.getHeight()) - 2.0f * kKbInset;
    const float whiteW = innerW / static_cast<float>(kKbWhiteKeys);
    const float blackW = whiteW * kKbBlackWidthRatio;
    const float blackH = innerH * kKbBlackHeightRatio;

    // White keys — pearl with a pressed tide wash.
    int whiteIdx = 0;
    for (int note = kKbStartNote; note <= kKbEndNote; ++note)
    {
        if (isBlackKeyNote(note))
            continue;

        const juce::Rectangle<float> key(innerX + static_cast<float>(whiteIdx) * whiteW, innerY, whiteW, innerH);
        const bool pressed = keyState.isNoteOn(1, note);
        juce::ColourGradient keyGrad(juce::Colour(Palette::keyPearlTop), key.getX(), key.getY(),
                                     juce::Colour(Palette::keyPearlLow), key.getX(), key.getBottom(), false);
        g.setGradientFill(keyGrad);
        g.fillRect(key);
        if (pressed)
        {
            g.setColour(juce::Colour(Palette::tide).withAlpha(0.45f));
            g.fillRect(key);
        }
        g.setColour(juce::Colour(0xFF8E9484).withAlpha(0.7f));
        g.drawVerticalLine(key.getRight() - 0.5f, innerY, innerY + innerH);
        ++whiteIdx;
    }

    // Black keys — ink lacquer with a tide edge when pressed.
    whiteIdx = 0;
    for (int note = kKbStartNote; note <= kKbEndNote; ++note)
    {
        if (!isBlackKeyNote(note))
        {
            ++whiteIdx;
            continue;
        }

        const float kx = innerX + static_cast<float>(whiteIdx) * whiteW - blackW * 0.5f;
        const juce::Rectangle<float> key(kx, innerY, blackW, blackH);
        const bool pressed = keyState.isNoteOn(1, note);
        juce::ColourGradient keyGrad(juce::Colour(Palette::keyInkTop), kx, innerY,
                                     juce::Colour(Palette::keyInkLow), kx, innerY + blackH, false);
        g.setGradientFill(keyGrad);
        g.fillRoundedRectangle(key.reduced(0.5f, 0.0f), 2.0f);
        g.setColour(juce::Colour(pressed ? Palette::coral : Palette::tide).withAlpha(pressed ? 0.95f : 0.35f));
        g.drawRoundedRectangle(key.reduced(0.5f, 0.0f), 2.0f, 0.8f);
        if (pressed)
        {
            g.setColour(juce::Colour(Palette::coral).withAlpha(0.5f));
            g.fillRoundedRectangle(key.reduced(1.5f, 1.0f).withHeight(3.0f), 1.0f);
        }
    }

    g.setColour(juce::Colours::black.withAlpha(0.85f));
    g.drawRoundedRectangle(juce::Rectangle<float>(innerX, innerY, innerW, innerH), 2.0f, 0.8f);
}

//==============================================================================
void WelleLookAndFeel::drawOscilloscope(juce::Graphics& g, juce::Rectangle<float> bounds,
                                        const float* samples, int numSamples) const
{
    juce::ColourGradient glass(juce::Colour(Palette::glassTop), bounds.getX(), bounds.getY(),
                               juce::Colour(Palette::glassBottom), bounds.getX(), bounds.getBottom(), false);
    g.setGradientFill(glass);
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(juce::Colour(Palette::tideDim).withAlpha(0.5f));
    g.drawRoundedRectangle(bounds.reduced(0.5f), 4.0f, 0.8f);

    const auto inner = bounds.reduced(6.0f, 5.0f);
    g.setColour(juce::Colour(Palette::tide).withAlpha(0.13f));
    for (int i = 1; i < 8; ++i)
    {
        const float x = inner.getX() + inner.getWidth() * static_cast<float>(i) / 8.0f;
        g.drawVerticalLine(static_cast<int>(x), inner.getY(), inner.getBottom());
    }
    g.drawHorizontalLine(static_cast<int>(inner.getCentreY()), inner.getX(), inner.getRight());
    g.setColour(juce::Colour(Palette::tide).withAlpha(0.07f));
    g.drawHorizontalLine(static_cast<int>(inner.getY() + inner.getHeight() * 0.25f), inner.getX(), inner.getRight());
    g.drawHorizontalLine(static_cast<int>(inner.getY() + inner.getHeight() * 0.75f), inner.getX(), inner.getRight());

    if (samples == nullptr || numSamples < 2)
        return;

    juce::Path trace;
    for (int i = 0; i < numSamples; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(numSamples - 1);
        const float v = juce::jlimit(-1.0f, 1.0f, samples[i]);
        const float x = inner.getX() + t * inner.getWidth();
        const float y = inner.getCentreY() - v * inner.getHeight() * 0.46f;
        if (i == 0)
            trace.startNewSubPath(x, y);
        else
            trace.lineTo(x, y);
    }

    g.setColour(juce::Colour(Palette::tide).withAlpha(0.18f));
    g.strokePath(trace, juce::PathStrokeType(3.2f));
    g.setColour(juce::Colour(Palette::tide));
    g.strokePath(trace, juce::PathStrokeType(1.4f));
}

void WelleLookAndFeel::drawAdsrDisplay(juce::Graphics& g, juce::Rectangle<float> bounds, const AdsrCurve& env) const
{
    juce::ColourGradient glass(juce::Colour(Palette::glassTop), bounds.getX(), bounds.getY(),
                               juce::Colour(Palette::glassBottom), bounds.getX(), bounds.getBottom(), false);
    g.setGradientFill(glass);
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(juce::Colour(Palette::tideDim).withAlpha(0.5f));
    g.drawRoundedRectangle(bounds.reduced(0.5f), 4.0f, 0.8f);

    const auto inner = bounds.reduced(10.0f, 9.0f);
    const float bottom = inner.getBottom();
    const float top = inner.getY();
    const float sustainY = bottom - clamp01(env.sustain) * (bottom - top);

    const juce::Point<float> p0(inner.getX(), bottom);
    const juce::Point<float> p1(inner.getX() + inner.getWidth() * (0.06f + 0.18f * clamp01(env.attack)), top);
    const juce::Point<float> p2(p1.x + inner.getWidth() * (0.07f + 0.24f * clamp01(env.decay)), sustainY);
    const juce::Point<float> p3(inner.getRight() - inner.getWidth() * (0.05f + 0.13f * clamp01(env.release)), sustainY);
    const juce::Point<float> p4(inner.getRight(), bottom);

    g.setColour(juce::Colour(Palette::tide).withAlpha(0.10f));
    g.drawVerticalLine(static_cast<int>(p1.x), top, bottom);
    g.drawVerticalLine(static_cast<int>(p2.x), top, bottom);
    g.drawVerticalLine(static_cast<int>(p3.x), top, bottom);
    g.setColour(juce::Colour(Palette::tide).withAlpha(0.16f));
    g.drawHorizontalLine(static_cast<int>(sustainY), inner.getX(), inner.getRight());

    juce::Path trace;
    trace.startNewSubPath(p0.x, p0.y);
    trace.lineTo(p1.x, p1.y);
    trace.lineTo(p2.x, p2.y);
    trace.lineTo(p3.x, p3.y);
    trace.lineTo(p4.x, p4.y);

    g.setColour(juce::Colour(Palette::tide).withAlpha(0.20f));
    g.strokePath(trace, juce::PathStrokeType(3.0f));
    g.setColour(juce::Colour(Palette::tide));
    g.strokePath(trace, juce::PathStrokeType(1.5f));

    for (const auto p : { p1, p2, p3, p4 })
    {
        g.setColour(juce::Colour(Palette::coral));
        g.fillEllipse(juce::Rectangle<float>(p.x - 3.0f, p.y - 3.0f, 6.0f, 6.0f));
        g.setColour(juce::Colour(Palette::inkDeep));
        g.fillEllipse(juce::Rectangle<float>(p.x - 1.2f, p.y - 1.2f, 2.4f, 2.4f));
    }
}

void WelleLookAndFeel::drawIndicatorLamp(juce::Graphics& g, juce::Rectangle<float> bounds, bool lit,
                                         juce::Colour colour) const
{
    const float r = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.5f;
    if (r <= 1.0f)
        return;

    const auto disc = juce::Rectangle<float>(r * 2.0f, r * 2.0f).withCentre(bounds.getCentre());

    if (lit)
    {
        // Red bloom: a real glow that fades outwards, not a flat halo.
        const auto glowArea = disc.expanded(r * 0.7f);
        juce::ColourGradient bloom(colour.withAlpha(0.38f), disc.getCentreX(), disc.getCentreY(),
                                   juce::Colours::transparentBlack,
                                   disc.getCentreX() + r * 1.55f, disc.getCentreY(), true);
        g.setGradientFill(bloom);
        g.fillEllipse(glowArea);
    }

    g.setColour(juce::Colours::black.withAlpha(0.85f));
    g.fillEllipse(disc);

    if (lit)
    {
        // Glossy lens: saturated red above, deep red at the rim, plus a small
        // crisp specular — the shine of a lit LED rather than a flat disc.
        const auto lens = disc.reduced(1.0f);
        juce::ColourGradient grad(colour.interpolatedWith(juce::Colours::white, 0.25f),
                                  lens.getCentreX(), lens.getY() + r * 0.35f,
                                  colour.darker(0.62f), lens.getCentreX(), lens.getBottom(), true);
        g.setGradientFill(grad);
        g.fillEllipse(lens);

        g.setColour(juce::Colours::white.withAlpha(0.6f));
        g.fillEllipse(juce::Rectangle<float>(r * 0.42f, r * 0.3f)
                          .withCentre({ lens.getCentreX() - r * 0.22f, lens.getY() + r * 0.42f }));
    }
    else
    {
        g.setColour(colour.darker(0.6f).withAlpha(0.55f));
        g.fillEllipse(disc.reduced(1.0f));
        g.setColour(juce::Colours::white.withAlpha(0.14f));
        g.fillEllipse(juce::Rectangle<float>(r * 0.42f, r * 0.3f)
                          .withCentre({ disc.getCentreX() - r * 0.22f, disc.getY() + r * 0.4f }));
    }
}

void WelleLookAndFeel::drawLevelCell(juce::Graphics& g, juce::Rectangle<float> bounds, float level,
                                     const juce::String& label) const
{
    juce::ColourGradient grad(juce::Colour(Palette::glassTop), bounds.getX(), bounds.getY(),
                              juce::Colour(Palette::glassBottom), bounds.getX(), bounds.getBottom(), false);
    g.setGradientFill(grad);
    g.fillRoundedRectangle(bounds, 3.0f);
    g.setColour(juce::Colour(Palette::tideDim).withAlpha(0.45f));
    g.drawRoundedRectangle(bounds.reduced(0.5f), 3.0f, 0.7f);

    g.setColour(juce::Colour(Palette::boneMuted));
    g.setFont(makeBoldFont(10.0f));
    g.drawText(label, bounds.withTrimmedLeft(6.0f).withWidth(12.0f), juce::Justification::centredLeft, true);

    const auto bar = bounds.withTrimmedLeft(20.0f).withTrimmedRight(5.0f).reduced(0.0f, 3.0f);
    constexpr int segments = 14;
    const float segW = bar.getWidth() / static_cast<float>(segments);
    const int active = juce::roundToInt(clamp01(level) * static_cast<float>(segments));

    for (int i = 0; i < segments; ++i)
    {
        const auto seg = juce::Rectangle<float>(bar.getX() + static_cast<float>(i) * segW + 0.7f,
                                                bar.getY() + 1.0f, segW - 1.4f, bar.getHeight() - 2.0f);
        if (i < active)
            g.setColour(juce::Colour(i >= segments - 3 ? Palette::coral : Palette::tide));
        else
            g.setColour(juce::Colour(Palette::tideMuted).withAlpha(0.22f));
        g.fillRoundedRectangle(seg, 1.2f);
    }
}

//==============================================================================
void WelleLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                        float sliderPosProportional, float rotaryStartAngle,
                                        float rotaryEndAngle, juce::Slider& slider)
{
    const juce::Rectangle<float> bounds(static_cast<float>(x), static_cast<float>(y),
                                        static_cast<float>(width), static_cast<float>(height));
    const juce::Point<float> centre = bounds.getCentre();
    const float maxRadius = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.5f;
    if (maxRadius < 3.0f)
        return;

    const float pos = clamp01(sliderPosProportional);
    const float span = rotaryEndAngle - rotaryStartAngle;
    const float current = rotaryStartAngle + pos * span;
    const bool hovered = slider.isMouseOverOrDragging();

    // Cast shadow.
    g.setColour(juce::Colours::black.withAlpha(0.45f));
    const auto shadow = juce::Rectangle<float>(maxRadius * 1.56f, maxRadius * 1.56f)
                            .withCentre(centre + juce::Point<float>(0.0f, maxRadius * 0.10f));
    g.fillEllipse(shadow);

    // 1. Broken tick ring — the value scale, lit up to the current position.
    const float tickOuter = maxRadius * 0.98f;
    const float tickInner = maxRadius * 0.85f;
    constexpr int numTicks = 27;
    for (int i = 0; i <= numTicks; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(numTicks);
        const float a = rotaryStartAngle + t * span;
        const bool active = t <= pos + 0.001f;
        const bool major = (i == 0 || i == numTicks || i == numTicks / 2);
        const auto p0 = polarPoint(centre, tickInner, a);
        const auto p1 = polarPoint(centre, major ? tickOuter : tickInner + (tickOuter - tickInner) * 0.55f, a);

        if (active)
            g.setColour(juce::Colour(major ? Palette::bone : Palette::tide).withAlpha(major ? 0.95f : 0.85f));
        else
            g.setColour(juce::Colour(Palette::slateTick).withAlpha(0.55f));
        g.drawLine(p0.x, p0.y, p1.x, p1.y, major ? 1.4f : 1.0f);
    }

    // 2. Value arc just inside the ticks.
    {
        juce::Path arc;
        const int steps = 40;
        for (int i = 0; i <= steps; ++i)
        {
            const float a = rotaryStartAngle + pos * span * (static_cast<float>(i) / static_cast<float>(steps));
            const auto p = polarPoint(centre, maxRadius * 0.805f, a);
            if (i == 0)
                arc.startNewSubPath(p.x, p.y);
            else
                arc.lineTo(p.x, p.y);
        }
        g.setColour(juce::Colour(Palette::tide).withAlpha(0.9f));
        g.strokePath(arc, juce::PathStrokeType(2.0f));
    }

    // 3. Tide-dial body.
    const float bodyR = maxRadius * 0.74f;
    const auto body = juce::Rectangle<float>(bodyR * 2.0f, bodyR * 2.0f).withCentre(centre);
    juce::ColourGradient bodyGrad(juce::Colour(Palette::knobTop), centre.x, body.getY(),
                                  juce::Colour(Palette::knobBottom), centre.x, body.getBottom(), false);
    g.setGradientFill(bodyGrad);
    g.fillEllipse(body);
    g.setColour(juce::Colour(hovered ? Palette::bone : Palette::boneMuted).withAlpha(hovered ? 0.95f : 0.7f));
    g.drawEllipse(body.reduced(0.6f), 1.1f);

    // Knurling that turns with the value.
    constexpr int knurls = 28;
    for (int i = 0; i < knurls; ++i)
    {
        const float a = current + juce::MathConstants<float>::twoPi * static_cast<float>(i) / static_cast<float>(knurls);
        const auto p0 = polarPoint(centre, bodyR * 0.80f, a);
        const auto p1 = polarPoint(centre, bodyR * 0.97f, a);
        g.setColour(juce::Colours::black.withAlpha(0.4f));
        g.drawLine(p0.x, p0.y, p1.x, p1.y, 1.3f);
    }

    // Dished face, concentric with the dial so the knob sits perfectly centred.
    const auto dish = juce::Rectangle<float>(bodyR * 1.34f, bodyR * 1.34f).withCentre(centre);
    juce::ColourGradient dishGrad(juce::Colour(Palette::knobDish), dish.getX(), dish.getY(),
                                  juce::Colour(Palette::knobBottom), dish.getX(), dish.getBottom(), false);
    g.setGradientFill(dishGrad);
    g.fillEllipse(dish);
    g.setColour(juce::Colour(Palette::tide).withAlpha(0.35f));
    g.drawEllipse(dish.reduced(0.5f), 0.8f);

    // 4. Engraved pointer: a milled slot cut radially into the dial, with a
    // fine white line down its middle and a small coral buoy at the tip.
    // The direction is taken from polarPoint's rotary convention (0 = twelve
    // o'clock, clockwise), so the pointer always ends exactly where the lit
    // ticks and the value arc end. The slot is symmetric about that radius,
    // so nothing shifts sideways as the knob turns.
    {
        const auto dir = polarPoint(centre, 1.0f, current) - centre;   // rotary convention
        const juce::Point<float> across(std::cos(current), std::sin(current));

        const auto root = centre + dir * (bodyR * 0.32f);
        const auto tip = centre + dir * (bodyR * 0.88f);

        juce::Path slot;
        slot.startNewSubPath(root.x + across.x * 1.4f, root.y + across.y * 1.4f);
        slot.lineTo(tip.x + across.x * 0.9f, tip.y + across.y * 0.9f);
        slot.lineTo(tip.x - across.x * 0.9f, tip.y - across.y * 0.9f);
        slot.lineTo(root.x - across.x * 1.4f, root.y - across.y * 1.4f);
        slot.closeSubPath();

        g.setColour(juce::Colour(Palette::inkDeep).withAlpha(0.55f));
        g.fillPath(slot);

        g.setColour(juce::Colour(Palette::bone).withAlpha(0.9f));
        g.drawLine(root.x, root.y, tip.x, tip.y, 1.2f);

        const float markerR = juce::jmax(1.0f, bodyR * 0.045f);
        const auto marker = juce::Rectangle<float>(markerR * 2.0f, markerR * 2.0f).withCentre(tip);
        g.setColour(juce::Colour(Palette::coral));
        g.fillEllipse(marker);
    }

    // 5. Centre cap carrying the sigil's sine.
    const float capR = bodyR * 0.30f;
    const auto cap = juce::Rectangle<float>(capR * 2.0f, capR * 2.0f).withCentre(centre);
    g.setColour(juce::Colour(Palette::inkPanelLow));
    g.fillEllipse(cap);
    g.setColour(juce::Colour(Palette::tide).withAlpha(0.55f));
    g.drawEllipse(cap.reduced(0.5f), 0.8f);
    g.setColour(juce::Colour(Palette::bone).withAlpha(0.9f));
    strokeSine(g, juce::Rectangle<float>(centre.x - capR * 0.62f, centre.y - capR * 0.34f,
                                         capR * 1.24f, capR * 0.68f),
               0.9f, 1);

    if (!slider.isEnabled())
    {
        g.setColour(juce::Colours::black.withAlpha(0.4f));
        g.fillRoundedRectangle(bounds, 4.0f);
    }
}

void WelleLookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                                        float sliderPos, float minPos, float maxPos,
                                        juce::Slider::SliderStyle style, juce::Slider& slider)
{
    const bool vertical = (style == juce::Slider::LinearVertical || style == juce::Slider::LinearBarVertical);
    const juce::Rectangle<float> bounds(static_cast<float>(x), static_cast<float>(y),
                                        static_cast<float>(width), static_cast<float>(height));
    const juce::Point<float> centre = bounds.getCentre();
    const bool hovered = slider.isMouseOverOrDragging();

    if (vertical)
    {
        const float top = juce::jmin(minPos, maxPos);
        const float bottom = juce::jmax(minPos, maxPos);
        const float trackW = 4.0f;

        for (int i = 0; i <= 16; ++i)
        {
            const float ty = top + (bottom - top) * static_cast<float>(i) / 16.0f;
            const bool major = (i % 4 == 0);
            g.setColour(juce::Colour(major ? Palette::tideMuted : Palette::slateTick).withAlpha(major ? 0.8f : 0.5f));
            g.drawLine(centre.x - 9.0f, ty, centre.x - trackW * 0.5f - 2.0f, ty, 1.0f);
            g.drawLine(centre.x + trackW * 0.5f + 2.0f, ty, centre.x + 9.0f, ty, 1.0f);
        }

        g.setColour(juce::Colour(Palette::inkDeep));
        g.fillRoundedRectangle(juce::Rectangle<float>(centre.x - trackW * 0.5f, top, trackW, bottom - top), 2.0f);
        g.setColour(juce::Colour(Palette::tideDim).withAlpha(0.7f));
        g.drawRoundedRectangle(juce::Rectangle<float>(centre.x - trackW * 0.5f, top, trackW, bottom - top), 2.0f, 0.8f);

        const auto thumb = juce::Rectangle<float>(juce::jmin(bounds.getWidth() * 0.9f, 30.0f), 13.0f)
                               .withCentre({ centre.x, sliderPos });
        juce::ColourGradient thumbGrad(juce::Colour(Palette::moduleTop), thumb.getX(), thumb.getY(),
                                       juce::Colour(Palette::knobBottom), thumb.getX(), thumb.getBottom(), false);
        g.setGradientFill(thumbGrad);
        g.fillRoundedRectangle(thumb, 3.0f);
        g.setColour(juce::Colour(hovered ? Palette::bone : Palette::tideDim));
        g.drawRoundedRectangle(thumb.reduced(0.5f), 3.0f, 1.0f);
        g.setColour(juce::Colour(Palette::coral));
        g.drawLine(thumb.getX() + 4.0f, sliderPos, thumb.getRight() - 4.0f, sliderPos, 1.6f);
    }
    else
    {
        const float left = juce::jmin(minPos, maxPos);
        const float right = juce::jmax(minPos, maxPos);
        const float trackH = 4.0f;

        for (int i = 0; i <= 16; ++i)
        {
            const float tx = left + (right - left) * static_cast<float>(i) / 16.0f;
            const bool major = (i % 4 == 0);
            g.setColour(juce::Colour(major ? Palette::tideMuted : Palette::slateTick).withAlpha(major ? 0.8f : 0.5f));
            g.drawLine(tx, centre.y - 9.0f, tx, centre.y - trackH * 0.5f - 2.0f, 1.0f);
            g.drawLine(tx, centre.y + trackH * 0.5f + 2.0f, tx, centre.y + 9.0f, 1.0f);
        }

        g.setColour(juce::Colour(Palette::inkDeep));
        g.fillRoundedRectangle(juce::Rectangle<float>(left, centre.y - trackH * 0.5f, right - left, trackH), 2.0f);
        g.setColour(juce::Colour(Palette::tideDim).withAlpha(0.7f));
        g.drawRoundedRectangle(juce::Rectangle<float>(left, centre.y - trackH * 0.5f, right - left, trackH), 2.0f, 0.8f);

        const auto thumb = juce::Rectangle<float>(13.0f, juce::jmin(bounds.getHeight() * 0.9f, 30.0f))
                               .withCentre({ sliderPos, centre.y });
        juce::ColourGradient thumbGrad(juce::Colour(Palette::moduleTop), thumb.getX(), thumb.getY(),
                                       juce::Colour(Palette::knobBottom), thumb.getX(), thumb.getBottom(), false);
        g.setGradientFill(thumbGrad);
        g.fillRoundedRectangle(thumb, 3.0f);
        g.setColour(juce::Colour(hovered ? Palette::bone : Palette::tideDim));
        g.drawRoundedRectangle(thumb.reduced(0.5f), 3.0f, 1.0f);
        g.setColour(juce::Colour(Palette::coral));
        g.drawLine(sliderPos, thumb.getY() + 4.0f, sliderPos, thumb.getBottom() - 4.0f, 1.6f);
    }
}

void WelleLookAndFeel::drawToggleButton(juce::Graphics& g, juce::ToggleButton& button,
                                        bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    const auto bounds = button.getLocalBounds().toFloat();
    const float trackH = juce::jmin(bounds.getHeight() * 0.62f, 20.0f);
    const auto track = juce::Rectangle<float>(bounds.getWidth(), trackH)
                           .withCentre(bounds.getCentre().withY(bounds.getCentreY()));
    const bool on = button.getToggleState();

    juce::ColourGradient trackGrad(juce::Colour(Palette::glassTop), track.getX(), track.getY(),
                                   juce::Colour(Palette::inkDeep), track.getX(), track.getBottom(), false);
    g.setGradientFill(trackGrad);
    g.fillRoundedRectangle(track, trackH * 0.5f);
    g.setColour(juce::Colour(on ? Palette::tide : Palette::tideDim).withAlpha(on ? 0.95f : 0.6f));
    g.drawRoundedRectangle(track.reduced(0.5f), trackH * 0.5f, 1.0f);

    const float thumbD = trackH - 5.0f;
    const float thumbX = on ? (track.getRight() - thumbD - 2.5f) : (track.getX() + 2.5f);
    const auto thumb = juce::Rectangle<float>(thumbX, track.getCentreY() - thumbD * 0.5f, thumbD, thumbD);
    juce::ColourGradient thumbGrad(juce::Colour(Palette::knobDish), thumb.getX(), thumb.getY(),
                                   juce::Colour(Palette::knobBottom), thumb.getX(), thumb.getBottom(), false);
    g.setGradientFill(thumbGrad);
    g.fillEllipse(thumb);
    g.setColour(juce::Colour(on ? Palette::coral : Palette::boneMuted));
    g.drawEllipse(thumb, 1.0f);

    if (shouldDrawButtonAsHighlighted && !shouldDrawButtonAsDown)
    {
        g.setColour(juce::Colour(Palette::tide).withAlpha(0.25f));
        g.fillRoundedRectangle(track.expanded(1.5f, 1.5f), trackH * 0.5f + 1.5f);
    }
}

void WelleLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& backgroundColour,
                                            bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    const auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
    const auto face = shouldDrawButtonAsDown && button.isEnabled()
                          ? backgroundColour.darker(0.35f)
                          : (shouldDrawButtonAsHighlighted ? backgroundColour.brighter(0.18f) : backgroundColour);

    juce::ColourGradient grad(face.brighter(0.12f), bounds.getX(), bounds.getY(),
                              face.darker(0.25f), bounds.getX(), bounds.getBottom(), false);
    g.setGradientFill(grad);
    g.fillRoundedRectangle(bounds, 3.0f);
    g.setColour(juce::Colour(Palette::tideDim).withAlpha(0.8f));
    g.drawRoundedRectangle(bounds, 3.0f, 1.0f);
}

void WelleLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& button,
                                      bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    juce::Font font = getTextButtonFont(button, button.getHeight());
    g.setFont(font);

    const juce::Colour textColour = button.findColour(button.getToggleState()
                                                          ? juce::TextButton::textColourOnId
                                                          : juce::TextButton::textColourOffId)
                                        .withMultipliedAlpha(button.isEnabled() ? 1.0f : 0.5f);
    g.setColour(textColour);
    g.drawText(button.getButtonText(), button.getLocalBounds().reduced(4, 0),
               juce::Justification::centred, true);
    juce::ignoreUnused(shouldDrawButtonAsHighlighted, shouldDrawButtonAsDown);
}

juce::Font WelleLookAndFeel::getTextButtonFont(juce::TextButton& /*button*/, int buttonHeight)
{
    return makeMediumFont(static_cast<float>(juce::jmin(buttonHeight, 16)));
}

void WelleLookAndFeel::drawComboBox(juce::Graphics& g, int width, int height, bool isButtonDown,
                                    int buttonX, int /*buttonY*/, int buttonW, int buttonH, juce::ComboBox& box)
{
    const juce::Rectangle<float> bounds(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height));
    juce::ColourGradient grad(juce::Colour(Palette::moduleTop), 0.0f, 0.0f,
                              juce::Colour(Palette::inkPanelLow), 0.0f, bounds.getBottom(), false);
    g.setGradientFill(grad);
    g.fillRoundedRectangle(bounds.reduced(0.5f), 3.0f);
    g.setColour(juce::Colour(box.isEnabled() ? Palette::tideDim : Palette::tideMuted).withAlpha(0.85f));
    g.drawRoundedRectangle(bounds.reduced(0.5f), 3.0f, 1.0f);

    const float cx = static_cast<float>(buttonX) + static_cast<float>(buttonW) * 0.5f;
    const float cy = static_cast<float>(height) * 0.5f + (isButtonDown ? 1.0f : 0.0f);
    const float ah = static_cast<float>(buttonH) * 0.34f;
    juce::Path arrow;
    arrow.startNewSubPath(cx - ah * 0.7f, cy - ah * 0.4f);
    arrow.lineTo(cx + ah * 0.7f, cy - ah * 0.4f);
    arrow.lineTo(cx, cy + ah * 0.6f);
    arrow.closeSubPath();
    g.setColour(juce::Colour(Palette::tide));
    g.fillPath(arrow);
}

juce::Font WelleLookAndFeel::getComboBoxFont(juce::ComboBox& box)
{
    return makeMediumFont(static_cast<float>(box.getHeight() - 6));
}

void WelleLookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label)
{
    label.setBounds(8, 0, box.getWidth() - 26, box.getHeight());
    label.setFont(getComboBoxFont(box));
    label.setJustificationType(juce::Justification::centredLeft);
}

juce::Label* WelleLookAndFeel::createSliderTextBox(juce::Slider& slider)
{
    auto* label = new juce::Label();
    label->setFont(makeMediumFont(13.0f));
    label->setJustificationType(juce::Justification::centred);
    label->setColour(juce::Label::textColourId, slider.findColour(juce::Slider::textBoxTextColourId));
    label->setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    label->setColour(juce::Label::outlineColourId, juce::Colours::transparentBlack);
    return label;
}

void WelleLookAndFeel::fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    juce::ignoreUnused(editor);
    g.setColour(juce::Colour(Palette::glassBottom));
    g.fillRect(0, 0, width, height);
}

void WelleLookAndFeel::drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    g.setColour(editor.findColour(juce::TextEditor::outlineColourId));
    g.drawRect(juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)), 1.0f);
}

juce::Font WelleLookAndFeel::getLabelFont(juce::Label& label)
{
    return makeMediumFont(static_cast<float>(juce::jmax(11, label.getHeight() - 4)));
}

juce::Font WelleLookAndFeel::getPopupMenuFont()
{
    return makeMediumFont(13.0f);
}

void WelleLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int width, int height)
{
    g.setColour(juce::Colour(Palette::inkPanelLow));
    g.fillRect(0, 0, width, height);
    g.setColour(juce::Colour(Palette::tideDim).withAlpha(0.8f));
    g.drawRect(0.5f, 0.5f, static_cast<float>(width) - 1.0f, static_cast<float>(height) - 1.0f, 1.0f);
}

void WelleLookAndFeel::drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area,
                                         bool isSeparator, bool isActive, bool isHighlighted,
                                         bool isTicked, bool hasSubMenu,
                                         const juce::String& text, const juce::String& shortcutKeyText,
                                         const juce::Drawable* icon, const juce::Colour* textColour)
{
    if (isSeparator)
    {
        g.setColour(juce::Colour(Palette::tideDim).withAlpha(0.45f));
        g.drawHorizontalLine(area.getCentreY(), static_cast<float>(area.getX() + 8),
                             static_cast<float>(area.getRight() - 8));
        return;
    }

    const auto r = area.reduced(2, 1);
    if (isHighlighted && isActive)
    {
        g.setColour(juce::Colour(Palette::tide).withAlpha(0.22f));
        g.fillRect(r);
    }

    const auto colour = textColour != nullptr
                            ? *textColour
                            : (isActive ? juce::Colour(Palette::bone) : juce::Colour(Palette::boneMuted).withAlpha(0.55f));
    g.setColour(colour);
    g.setFont(getPopupMenuFont());

    auto textArea = r.reduced(12, 0);
    if (isTicked)
    {
        g.setColour(juce::Colour(Palette::coral));
        g.fillEllipse(juce::Rectangle<float>(static_cast<float>(textArea.getX() + 1),
                                             static_cast<float>(textArea.getCentreY()) - 2.5f, 5.0f, 5.0f));
        textArea.removeFromLeft(14);
    }

    if (icon != nullptr)
        icon->drawWithin(g, textArea.removeFromLeft(18).toFloat(), juce::RectanglePlacement::centred, 1.0f);

    g.drawText(text, textArea, juce::Justification::centredLeft, true);

    if (shortcutKeyText.isNotEmpty())
    {
        g.setColour(juce::Colour(Palette::boneMuted));
        g.setFont(getPopupMenuFont());
        g.drawText(shortcutKeyText, textArea.removeFromRight(70), juce::Justification::centredRight, true);
    }

    if (hasSubMenu)
    {
        const float cx = static_cast<float>(r.getRight() - 10);
        const float cy = static_cast<float>(r.getCentreY());
        juce::Path p;
        p.addTriangle(cx - 3.0f, cy - 3.5f, cx - 3.0f, cy + 3.5f, cx + 2.0f, cy);
        g.setColour(juce::Colour(Palette::tide));
        g.fillPath(p);
    }
}
