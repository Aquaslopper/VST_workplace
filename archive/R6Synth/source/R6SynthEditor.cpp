#include "R6SynthEditor.h"
#include "R6SynthArtwork.h"
#include "R6Parameters.h"
#include "R6Presets.h"

#include <cmath>

// Layout constants shared by paint() and resized() so the painted furniture
// (ribbons, separators, meter, footer) always lines up with the controls.
namespace
{
// Native canvas of the reference concept (design/R6.png, 1170x659).
// Layout coordinates below follow the measured reference grid scaled
// from 1672x941 by 1170/1672 (= 0.6998).
constexpr int width = 1170;
constexpr int height = 659;
// Window size: bigger than the native grid above. All layout coordinates
// stay in the 1170x659 grid (measured 1:1 from the artwork); paint() and
// the child components are scaled by uiScale to fill the window.
constexpr int editorWidth = 1200;
constexpr int editorHeight = 676;
constexpr float uiScale = static_cast<float>(editorWidth) / static_cast<float>(width);
constexpr int bannerHeight = 90;
// Row grid re-measured on design/R6.png at native size: OSC badges sit at
// y 142/200/258/316/371/424 and the Mod Matrix ribbon at 483, i.e. a 56 px
// row pitch from panel top 138 (the previous 57 px pitch from 140 drifted
// every boundary a couple of px lower, compounding down the panel).
constexpr int rowTop = 138;
constexpr int rowHeight = 56;
// Row panel frame measured on the artwork: top line at panel+2, bottom
// frame line at panel+52 (53 px tall). At 48 px the knob labels (ending
// ~panel+47) sat right on the panel's bottom line.
constexpr int rowPanelHeight = 53;
constexpr int mixerX = 954;
constexpr int mixerWidth = 208;
// Master zone divider inside the mixer panel (channels end above it).
constexpr int masterStripTop = 389;
constexpr int bottomY = 476;
constexpr int bottomHeight = 140;
constexpr int footerY = 625;
// Pitch knob label positions shared by all oscillator rows.
constexpr int pitchBoxX[3] = { 240, 287, 334 };
constexpr int pitchBoxWidth = 44;
constexpr int pitchBoxHeight = 20;

const juce::Colour goldBright { 0xffffb400 };
const juce::Colour goldPale { 0xffffdf7e };
// Knob value arc: deep saturated gold (sampled on the artwork's arcs),
// not the pale lemon the old ring used.
const juce::Colour goldArc { 0xffffc400 };
const juce::Colour goldArcCore { 0xffffe27a };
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
    return juce::String(value, 2); // plain number, as in the artwork's Fine box ("0.00")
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

// Shrink a font just enough for the text to fit the given width, so ribbon
// titles keep their padding and never touch or overflow the angled edge
// (drawFittedText alone would clip).
juce::Font fitFontToWidth(juce::Font font, const juce::String& text, float maxWidth)
{
    const auto width = juce::GlyphArrangement::getStringWidth(font, text);
    if (width > maxWidth && width > 0.0f)
        font.setHeight(font.getHeight() * maxWidth / width);
    return font;
}

// Section-header voice: bold italic lettering with a white-to-silver
// vertical gradient face and a dark drop shadow, as on the artwork's
// racing badges. The shadow pass uses the same shear as the face pass.
void drawSkewedGradientText(juce::Graphics& g, const juce::String& text, juce::Rectangle<float> area,
                            const juce::Font& font, juce::Justification justification, float shear = 0.16f)
{
    const auto fitted = fitFontToWidth(font, text, area.getWidth());
    drawSkewedText(g, text, area.translated(1.0f, 1.0f), fitted,
                   juce::Colours::black.withAlpha(0.55f), justification);

    juce::Graphics::ScopedSaveState saved(g);
    const auto centre = area.getCentre();
    g.addTransform(juce::AffineTransform(1.0f, -shear, shear * centre.y, 0.0f, 1.0f, 0.0f));
    auto gradient = juce::ColourGradient(juce::Colours::white, area.getTopLeft(),
                                         juce::Colour(0xffaebfd4), area.getBottomLeft(), false);
    g.setGradientFill(gradient);
    g.setFont(fitted);
    g.drawFittedText(text, area.toNearestInt(), justification, 1);
}

void drawRacingPanel(juce::Graphics& g, juce::Rectangle<float> bounds)
{
    // Layered soft drop shadow toward the bottom-right (top-left key light),
    // integer offsets so the shadow edges stay crisp at native size.
    for (int layer = 3; layer >= 1; --layer)
    {
        g.setColour(juce::Colours::black.withAlpha(0.13f / static_cast<float>(layer)));
        g.fillRoundedRectangle(bounds.translated(static_cast<float>(layer), static_cast<float>(layer) * 1.5f), 6.0f);
    }

    // Vertical dark navy metallic steel. Luminance follows the artwork
    // interior samples ((70,85,136) below the top border, quickly
    // falling to (49,64,113), (42,58,101) mid-panel) but the stops are
    // pushed toward saturated blue at the same luminance: the previous
    // sampled stops rendered grey-flat next to the artwork's richer,
    // weightier blue.
    auto gradient = juce::ColourGradient(juce::Colour(0xff42599c), bounds.getTopLeft(),
                                         juce::Colour(0xff0d2140), bounds.getBottomLeft(), false);
    gradient.addColour(0.12, juce::Colour(0xff2c4276));
    gradient.addColour(0.35, juce::Colour(0xff243a6e));
    gradient.addColour(0.65, juce::Colour(0xff182c54));
    g.setGradientFill(gradient);
    g.fillRoundedRectangle(bounds, 6.0f);

    {
        juce::Graphics::ScopedSaveState saved(g);
        juce::Path clip;
        clip.addRoundedRectangle(bounds, 6.0f);
        g.reduceClipRegion(clip);
        auto sheen = juce::ColourGradient(juce::Colours::white.withAlpha(0.06f), bounds.getX(), bounds.getY(),
                                          juce::Colours::white.withAlpha(0.0f), bounds.getX(), bounds.getY() + bounds.getHeight() * 0.30f, false);
        g.setGradientFill(sheen);
        g.fillRect(bounds);
    }

    g.setColour(inkOutline);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 6.0f, 1.0f);
    // Distinct 2 px bright cyan/light-blue frame (radius 6), full strength:
    // the artwork's top border samples (177,161,178)/(194,197,224) are a
    // near-opaque pale line, while the previous 1 px stroke at 50% alpha
    // over the gradient vanished into the panel fill.
    auto borderGradient = juce::ColourGradient(juce::Colour(0xffd9f1ff), bounds.getTopLeft(),
                                               juce::Colour(0xff5f9fd8), bounds.getBottomLeft(), false);
    borderGradient.addColour(0.5, juce::Colour(0xff9cc8f2));
    g.setGradientFill(borderGradient);
    g.drawRoundedRectangle(bounds.reduced(1.5f), 5.0f, 2.0f);
}

void drawSlantedRacingPanel(juce::Graphics& g, juce::Rectangle<float> bounds,
                            float slantLeft, float slantRight)
{
    auto makePath = [bounds, slantLeft, slantRight] (float inset, float radius)
    {
        const auto b = bounds.reduced(inset);
        const auto lTop = b.getX() + slantLeft;
        const auto lBot = b.getX();
        const auto rTop = b.getRight();
        const auto rBot = b.getRight() - slantRight;
        juce::Path p;
        p.startNewSubPath(lTop, b.getY());
        p.lineTo(rTop, b.getY());
        p.lineTo(rBot, b.getBottom());
        p.lineTo(lBot, b.getBottom());
        p.closeSubPath();
        return p.createPathWithRoundedCorners(radius);
    };

    const auto panelPath = makePath(0.0f, 6.0f);
    for (int layer = 3; layer >= 1; --layer)
    {
        g.setColour(juce::Colours::black.withAlpha(0.13f / static_cast<float>(layer)));
        juce::Path shadow = panelPath;
        shadow.applyTransform(juce::AffineTransform::translation(
            static_cast<float>(layer), static_cast<float>(layer) * 1.5f));
        g.fillPath(shadow);
    }

    // Same saturated navy/charcoal steel as drawRacingPanel (see there).
    auto gradient = juce::ColourGradient(juce::Colour(0xff42599c), bounds.getTopLeft(),
                                         juce::Colour(0xff0d2140), bounds.getBottomLeft(), false);
    gradient.addColour(0.12, juce::Colour(0xff2c4276));
    gradient.addColour(0.35, juce::Colour(0xff243a6e));
    gradient.addColour(0.65, juce::Colour(0xff182c54));
    g.setGradientFill(gradient);
    g.fillPath(panelPath);

    {
        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(panelPath);
        auto sheen = juce::ColourGradient(juce::Colours::white.withAlpha(0.06f), bounds.getX(), bounds.getY(),
                                          juce::Colours::white.withAlpha(0.0f), bounds.getX(), bounds.getY() + bounds.getHeight() * 0.30f, false);
        g.setGradientFill(sheen);
        g.fillRect(bounds);
    }

    g.setColour(inkOutline);
    g.strokePath(makePath(0.5f, 6.0f), juce::PathStrokeType(1.0f));
    // Same 2 px bright cyan frame as drawRacingPanel (see there).
    auto borderGradient = juce::ColourGradient(juce::Colour(0xffd9f1ff), bounds.getTopLeft(),
                                               juce::Colour(0xff5f9fd8), bounds.getBottomLeft(), false);
    borderGradient.addColour(0.5, juce::Colour(0xff9cc8f2));
    g.setGradientFill(borderGradient);
    g.strokePath(makePath(1.5f, 5.0f), juce::PathStrokeType(2.0f));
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
// Glossy moulded ribbon material from the artwork: layered soft drop
// shadow, hot-crimson-to-deep-red gradient, dark outline bevel, top gloss
// wash, three diagonal light streaks, and a bright catch-light on the top
// edge. (The previous single-gradient fill read as flat "paint" shapes.)
void paintGlossRibbon(juce::Graphics& g, const juce::Path& ribbon, juce::Rectangle<float> bounds)
{
    // Layered drop shadow (about 0 2px 4px at 60% near the ribbon's bottom
    // edge) so the badge pops off the dark panel instead of reading as
    // flat paint when the ribbons sit flush on the panel border.
    for (int layer = 4; layer >= 1; --layer)
    {
        g.setColour(juce::Colours::black.withAlpha(0.16f));
        juce::Path shadow = ribbon;
        shadow.applyTransform(juce::AffineTransform::translation(0.0f, static_cast<float>(layer) * 0.7f));
        g.fillPath(shadow);
    }

    // Glossy red-to-crimson vertical gradient: the bright top stop is
    // only a thin edge highlight (the artwork's face is deep crimson
    // below the top 2-3 px). Face stops are deepened toward the sampled
    // (196,11,60) / (171,10,49) so the red pops by saturation and depth
    // against the navy panels without getting brighter.
    auto gradient = juce::ColourGradient(juce::Colour(0xfff2214e), bounds.getTopLeft(),
                                         juce::Colour(0xff9e0628), bounds.getBottomLeft(), false);
    gradient.addColour(0.20, juce::Colour(0xffc90d38));
    gradient.addColour(0.55, juce::Colour(0xffb30a34));
    g.setGradientFill(gradient);
    g.fillPath(ribbon);
    // Crisp 1.5 px light-silver outer border (#E0F0FF): the previous 1 px
    // black stroke swallowed the ribbon edge against the dark panel.
    g.setColour(juce::Colour(0xffe0f0ff));
    g.strokePath(ribbon, juce::PathStrokeType(1.5f));

    {
        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(ribbon);

        // Thin pale edge line only (~3 px, as sampled on the artwork):
        // fading over 45% of the height washed the whole top of the
        // ribbon pale pink and made it look pasted over the panel.
        auto topGloss = juce::ColourGradient(juce::Colours::white.withAlpha(0.45f), bounds.getX(), bounds.getY(),
                                             juce::Colours::white.withAlpha(0.0f), bounds.getX(),
                                             bounds.getY() + 3.0f, false);
        g.setGradientFill(topGloss);
        g.fillRect(bounds);

        const auto streak = [&g, bounds] (float x0, float w, float alpha)
        {
            juce::Path p;
            p.startNewSubPath(bounds.getX() + x0, bounds.getY());
            p.lineTo(bounds.getX() + x0 + w, bounds.getY());
            p.lineTo(bounds.getX() + x0 + w - bounds.getHeight() * 0.55f, bounds.getBottom());
            p.lineTo(bounds.getX() + x0 - bounds.getHeight() * 0.55f, bounds.getBottom());
            p.closeSubPath();
            g.setColour(juce::Colours::white.withAlpha(alpha));
            g.fillPath(p);
        };
        streak(bounds.getWidth() * 0.10f, bounds.getWidth() * 0.30f, 0.05f);
        streak(bounds.getWidth() * 0.16f, bounds.getWidth() * 0.20f, 0.08f);
        streak(bounds.getWidth() * 0.22f, bounds.getWidth() * 0.10f, 0.12f);
    }

    g.setColour(juce::Colours::white.withAlpha(0.30f));
    g.drawHorizontalLine(bounds.getY() + 0.75f, bounds.getX() + 3.0f, bounds.getRight() - 6.0f);
}

void drawRibbon(juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& text,
                const juce::Font& font, float leftSlant = 0.0f)
{
    const auto slant = juce::jmin(14.0f, bounds.getWidth() * 0.16f);
    juce::Path ribbon;
    ribbon.startNewSubPath(bounds.getX() + leftSlant, bounds.getY());
    ribbon.lineTo(bounds.getRight(), bounds.getY());
    ribbon.lineTo(bounds.getRight() - slant, bounds.getBottom());
    ribbon.lineTo(bounds.getX(), bounds.getBottom());
    ribbon.closeSubPath();
    if (leftSlant > 0.0f)
        ribbon = ribbon.createPathWithRoundedCorners(4.0f);

    paintGlossRibbon(g, ribbon, bounds);

    // Generous padding (12 px left of the usable face, the slant plus
    // 10 px at the right) so the bold italic title never touches or
    // overflows the angled right edge; the font is fitted to the usable
    // width instead of clipping (see fitFontToWidth).
    const auto textArea = bounds.withTrimmedLeft(leftSlant + 12.0f)
                                 .withTrimmedRight(slant + 10.0f);
    drawSkewedGradientText(g, text, textArea, font, juce::Justification::centred);
}

// Oscillator badge as in the reference artwork: a slanted crimson tab in the
// upper part of the row with a small orange/yellow checker-flag swoosh
// tucked under its bottom-left corner (not a full-height rectangle).
void drawOscBadge(juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& text,
                  const juce::Font& font)
{
    // Geometry measured in the artwork: the tab sits flush with the panel
    // top — its pale edge line is the same line that runs across the panel
    // (panel top +2/+3 px) — and the tab is 31 px tall with a ~45 degree
    // diagonal right edge receding ~1 px per row. Starting the tab lower
    // and shorter left it floating mid-panel like a pasted-on banner. The
    // checker-flag swoosh sits beneath it, tapering to a point.
    const auto l = bounds.getX();
    const auto r = bounds.getRight();
    // Flush with the panel's top-left corner, overlapping the top border
    // line (the badge is painted after the panel frame on purpose).
    const auto t = bounds.getY();
    const auto tabB = t + 31.0f;
    const auto slantDx = 17.0f;
    const juce::Rectangle<float> tab(l, t, r - l, tabB - t);

    juce::Path path;
    path.startNewSubPath(l + 6.0f, t);
    path.lineTo(r - 6.0f, t);
    path.quadraticTo(r, t, r - 6.0f, t + 6.0f);
    path.lineTo(r - 6.0f - slantDx, tabB - 6.0f);
    path.quadraticTo(r - 6.0f - slantDx, tabB, r - 12.0f - slantDx, tabB);
    path.lineTo(l + 6.0f, tabB);
    path.quadraticTo(l, tabB, l, tabB - 6.0f);
    path.lineTo(l, t + 6.0f);
    path.quadraticTo(l, t, l + 6.0f, t);
    path.closeSubPath();

    // Layered drop shadow so the flush badge still pops off the panel
    // border it overlaps.
    for (int layer = 3; layer >= 1; --layer)
    {
        g.setColour(juce::Colours::black.withAlpha(0.14f));
        juce::Path shadow = path;
        shadow.applyTransform(juce::AffineTransform::translation(0.0f, static_cast<float>(layer) * 0.7f));
        g.fillPath(shadow);
    }

    // Same glossy red-to-crimson gradient and 1.5 px silver border as
    // paintGlossRibbon (deepened sampled crimson face, see there).
    auto gradient = juce::ColourGradient(juce::Colour(0xfff2214e), tab.getTopLeft(), juce::Colour(0xff9e0628), tab.getBottomLeft(), false);
    gradient.addColour(0.20, juce::Colour(0xffc90d38));
    gradient.addColour(0.55, juce::Colour(0xffb30a34));
    g.setGradientFill(gradient);
    g.fillPath(path);
    g.setColour(juce::Colour(0xffe0f0ff));
    g.strokePath(path, juce::PathStrokeType(1.5f));

    {
        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(path);
        juce::Path sheen;
        sheen.startNewSubPath(tab.getX() + tab.getWidth() * 0.16f, tab.getY());
        sheen.lineTo(tab.getX() + tab.getWidth() * 0.42f, tab.getY());
        sheen.lineTo(tab.getX() + tab.getWidth() * 0.08f, tab.getBottom());
        sheen.lineTo(tab.getX() - tab.getWidth() * 0.16f, tab.getBottom());
        sheen.closeSubPath();
        g.setColour(juce::Colours::white.withAlpha(0.10f));
        g.fillPath(sheen);
        // Thin pale edge line (~2-3 px, sampled): the artwork is deep red
        // a few px below the top edge; a 7 px white wash made the badge's
        // top third pale pink.
        auto topGlow = juce::ColourGradient(juce::Colours::white.withAlpha(0.45f), tab.getX(), tab.getY(),
                                            juce::Colours::white.withAlpha(0.0f), tab.getX(), tab.getY() + 3.0f, false);
        g.setGradientFill(topGlow);
        g.fillRect(tab);
    }

    // Label: bold, strongly italic (0.30 shear, like the artwork), with a
    // white-to-silver vertical gradient face and dark drop shadow, centred
    // in the tab's usable width (12 px left padding, clear of the
    // diagonal right edge).
    {
        juce::Graphics::ScopedSaveState saved(g);
        const auto cy = (t + tabB) * 0.5f;
        g.addTransform(juce::AffineTransform(1.0f, -0.30f, 0.30f * cy, 0.0f, 1.0f, 0.0f));
        const auto area = juce::Rectangle<float>(l + 12.0f, t, (r - slantDx - 10.0f) - (l + 12.0f), tabB - t);
        const auto fitted = fitFontToWidth(font, text, area.getWidth());
        g.setFont(fitted);
        g.setColour(juce::Colours::black.withAlpha(0.55f));
        g.drawFittedText(text, area.translated(1.0f, 1.0f).toNearestInt(), juce::Justification::centred, 1);
        auto textGradient = juce::ColourGradient(juce::Colours::white, area.getTopLeft(),
                                                 juce::Colour(0xffaebfd4), area.getBottomLeft(), false);
        g.setGradientFill(textGradient);
        g.drawFittedText(text, area.toNearestInt(), juce::Justification::centred, 1);
    }

    // Checker-flag pennant tucked under the tab's left corner, measured
    // on the artwork (panel left l, tab bottom tabB): top edge at
    // tabB+2 from l+1 to l+51, right edge slanting down-left to
    // (l+37, tabB+21), bottom edge back to (l+8, tabB+21), then a
    // diagonal cut up to the left edge at (l+1, tabB+15) — a tapered
    // speed pennant, not a rectangle. Pale gold at the hoist deepening
    // through orange to crimson at the fly (samples: (238,180,113) at
    // the hoist, (184,25,77) near the fly), with white checker squares
    // in diagonal bands sloping down-left; the gold hoist itself stays
    // checker-free, as in the artwork.
    {
        juce::Path swoosh;
        swoosh.startNewSubPath(l + 1.0f, tabB + 2.0f);
        swoosh.lineTo(l + 51.0f, tabB + 2.0f);
        swoosh.lineTo(l + 37.0f, tabB + 21.0f);
        swoosh.lineTo(l + 8.0f, tabB + 21.0f);
        swoosh.lineTo(l + 1.0f, tabB + 15.0f);
        swoosh.closeSubPath();
        auto swooshGradient = juce::ColourGradient(juce::Colour(0xfff5be74), l, tabB,
                                                   juce::Colour(0xffc80f3c), l + 51.0f, tabB, false);
        swooshGradient.addColour(0.45, juce::Colour(0xffef9a56));
        g.setGradientFill(swooshGradient);
        g.fillPath(swoosh);
        g.setColour(juce::Colours::black.withAlpha(0.25f));
        g.strokePath(swoosh, juce::PathStrokeType(1.0f));
        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(swoosh);
        // Rotate the checker grid about a point near the hoist so its
        // white-square chains run down-left at the artwork's ~29 degrees.
        // Squares left of a diagonal boundary (from l+38 at the top edge
        // to about l+20 at the bottom edge, measured on the artwork) are
        // skipped, leaving the gold hoist checker-free.
        const auto centreX = l + 14.0f;
        const auto centreY = tabB - 4.0f;
        const auto cell = 5.0f;
        const auto cosT = std::cos(0.30f);
        const auto sinT = std::sin(0.30f);
        g.addTransform(juce::AffineTransform::rotation(0.30f, centreX, centreY));
        g.setColour(juce::Colours::white.withAlpha(0.95f));
        for (int row = -3; row < 9; ++row)
        {
            for (int col = -5; col < 11; ++col)
            {
                if ((col + row) % 2 != 0) continue;
                const auto dx = col * cell;
                const auto dy = row * cell;
                const auto paintedX = centreX + dx * cosT - dy * sinT;
                const auto paintedY = centreY + dx * sinT + dy * cosT;
                const auto boundaryX = l + 38.0f - (paintedY - (tabB + 2.0f)) * 1.35f;
                if (paintedX < boundaryX) continue;
                g.fillRect(centreX + dx, centreY + dy, cell, cell);
            }
        }
    }
}

void drawMeterColumn(juce::Graphics& g, juce::Rectangle<float> bounds, float level)
{
    g.setColour(lcdBackground);
    g.fillRoundedRectangle(bounds, 2.0f);
    g.setColour(juce::Colour(0xff33507c));
    g.drawRoundedRectangle(bounds.reduced(0.5f), 2.0f, 1.0f);
    const auto lit = juce::jlimit(0, 10, juce::roundToInt(
        juce::jlimit(0.0f, 1.0f, (juce::Decibels::gainToDecibels(level, -48.0f) + 48.0f) / 48.0f) * 10.0f));
    const auto segmentHeight = (bounds.getHeight() - 9.0f * 1.5f) / 10.0f;
    for (int segment = 0; segment < 10; ++segment)
    {
        const auto y = bounds.getBottom() - segmentHeight - segment * (segmentHeight + 1.5f);
        g.setColour(segment < lit ? (segment >= 9 ? juce::Colour(0xffff2d4d)
                                                  : segment >= 7 ? juce::Colour(0xffffcf1a)
                                                                 : juce::Colour(0xff3fe83f))
                                  : juce::Colour(0xff33291d)); // unlit lamp glass, as in the artwork
        g.fillRoundedRectangle(bounds.getX() + 1.5f, y, bounds.getWidth() - 3.0f, segmentHeight, 1.0f);
    }
}

void drawFooter(juce::Graphics& g, HardwareLookAndFeel& hardware)
{
    const juce::Rectangle<float> bounds(0.0f, static_cast<float>(footerY), static_cast<float>(width),
                                        static_cast<float>(height - footerY));
    auto gradient = juce::ColourGradient(juce::Colour(0xff12253f), bounds.getTopLeft(),
                                         juce::Colour(0xff040912), bounds.getBottomLeft(), false);
    g.setGradientFill(gradient);
    g.fillRect(bounds);
    g.setColour(juce::Colour(0xffc7d6ea).withAlpha(0.65f));
    g.drawHorizontalLine(bounds.getY() + 0.5f, 0.0f, bounds.getWidth());
    g.setColour(crimsonTop);
    g.drawHorizontalLine(bounds.getY() + 1.5f, 0.0f, bounds.getWidth() * 0.55f);

    // Checker flag hard against the left edge, red RR logo beside it.
    drawCheckers(g, { 2.0f, bounds.getY() + 5.0f, 78.0f, 24.0f });
    drawSkewedText(g, "RR", { 88.0f, bounds.getY() + 3.0f, 60.0f, 28.0f },
                   hardware.makeBoldFont(28.0f), crimsonTop, juce::Justification::centredLeft);

    // Tapered speed stripes sweeping right from the logo, thinning out
    // toward the signature (white / crimson / white layered bands). Bolder
    // than before: full-strength white slash and a deeper red core band.
    const auto stripe = [&g, &bounds](float y0, float y1, float yTip, juce::Colour colour)
    {
        juce::Path path;
        path.startNewSubPath(160.0f, bounds.getY() + y0);
        path.lineTo(970.0f, bounds.getY() + yTip);
        path.lineTo(160.0f, bounds.getY() + y1);
        path.closeSubPath();
        g.setColour(colour);
        g.fillPath(path);
    };
    stripe(3.0f, 9.0f, 15.5f, juce::Colours::white);
    stripe(11.0f, 22.0f, 17.5f, crimsonTop);
    stripe(24.0f, 28.0f, 19.0f, juce::Colours::white);

    // One contiguous signature run at the far right: measured widths so
    // "RIDGE SYNTH" and the larger red "R-6" sit a few px apart.
    const auto titleFont = hardware.makeBoldFont(20.0f);
    const auto subFont = hardware.makeBoldFont(27.0f);
    const auto titleWidth = juce::GlyphArrangement::getStringWidth(titleFont, "RIDGE SYNTH");
    const auto subWidth = juce::GlyphArrangement::getStringWidth(subFont, "R-6");
    const auto signatureX = bounds.getRight() - 8.0f - titleWidth - 6.0f - subWidth;
    drawSkewedText(g, "RIDGE SYNTH", { signatureX, bounds.getY() + 6.0f, titleWidth + 4.0f, 22.0f },
                   titleFont, juce::Colours::white, juce::Justification::centredLeft);
    drawSkewedText(g, "R-6", { signatureX + titleWidth + 6.0f, bounds.getY() + 4.0f, subWidth + 4.0f, 26.0f },
                   subFont, crimsonTop, juce::Justification::centredLeft);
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
    setColour(juce::ComboBox::arrowColourId, juce::Colour(0xffe8f1fc));
    setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff0a1a30));
    setColour(juce::ComboBox::outlineColourId, inkOutline);
    setColour(juce::Slider::textBoxTextColourId, juce::Colour(0xffe8f0ff));
    // Readout backgrounds are decided per slider in createSliderTextBox:
    // pitch readouts sit in dark recessed boxes, Mod Matrix amounts print
    // straight on the panel with no box at all.
    setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour(juce::Slider::textBoxHighlightColourId, juce::Colour(0xff35486e));
}

juce::Font RacingLookAndFeel::getTextButtonFont(juce::TextButton& button, int buttonHeight)
{
    // Mod Matrix remove buttons: a bold × at reading size, not a tiny glyph.
    if (button.getButtonText() == utf8("\xc3\x97"))
        return hardware.makeBoldFont(17.0f);
    // Mod Matrix add button: a large glossy "+" glyph, as in the artwork.
    if (button.getButtonText() == "+")
        return hardware.makeBoldFont(16.0f);
    if (button.getButtonText() == "BYPASS")
        return hardware.makeBoldFont(8.5f);
    return hardware.makeBoldFont(juce::jmin(11.5f, static_cast<float>(buttonHeight) * 0.58f));
}

void RacingLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& button,
                                       bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    if (button.getProperties().contains("r6delete"))
    {
        // Mod Matrix row delete: bright white bold × with a soft shadow so
        // it stays readable on the panel (never dimmed into the background).
        const auto area = button.getLocalBounds();
        g.setFont(hardware.makeBoldFont(17.0f));
        g.setColour(juce::Colours::black.withAlpha(0.55f));
        g.drawFittedText(button.getButtonText(), area.translated(1, 1), juce::Justification::centred, 1);
        g.setColour(button.isEnabled() ? juce::Colours::white : juce::Colours::white.withAlpha(0.4f));
        g.drawFittedText(button.getButtonText(), area, juce::Justification::centred, 1);
        return;
    }
    if (button.getProperties().contains("r6bare"))
    {
        // Borderless header labels (UNDO / REDO): keep text crisp and legible
        // on the dark steel bar even when the undo stack is empty.
        g.setFont(hardware.makeBoldFont(12.0f));
        g.setColour(button.isEnabled() ? juce::Colours::white
                                       : juce::Colour(0xffeef4ff).withAlpha(0.72f));
        g.drawFittedText(button.getButtonText(), button.getLocalBounds(),
                         juce::Justification::centred, 1);
        return;
    }
    if (!button.getProperties().contains("r6tab"))
    {
        juce::LookAndFeel_V4::drawButtonText(g, button, shouldDrawButtonAsHighlighted, shouldDrawButtonAsDown);
        return;
    }
    // Racing tabs (ENVELOPES / LFOs / MACROS / Env 1-4) shear their label like
    // the painted ribbons so section headers share one italic voice.
    juce::Graphics::ScopedSaveState saved(g);
    const auto centreY = static_cast<float>(button.getHeight()) * 0.5f;
    g.addTransform(juce::AffineTransform(1.0f, -0.14f, 0.14f * centreY, 0.0f, 1.0f, 0.0f));

    if (button.getProperties().contains("r6sectab"))
    {
        // Section labels are drawn explicitly: bold, centred in the tab
        // (the reference voice is large and centred, not V2's top-aligned
        // fit), with the same white-to-silver gradient face and dark
        // shadow as the painted ribbons.
        g.setFont(hardware.makeBoldFont(15.5f));
        auto area = button.getLocalBounds();
        if (button.getToggleState())
            area.removeFromRight(8); // measured text centre after the slanted tab end
        g.setColour(juce::Colours::black.withAlpha(button.isEnabled() ? 0.55f : 0.30f));
        g.drawFittedText(button.getButtonText(), area.translated(1, 1), juce::Justification::centred, 1);
        auto gradient = juce::ColourGradient(juce::Colours::white, 0.0f, 0.0f,
                                             juce::Colour(0xffaebfd4), 0.0f, static_cast<float>(area.getHeight()), false);
        if (!button.isEnabled()) gradient.multiplyOpacity(0.5f);
        g.setGradientFill(gradient);
        g.drawFittedText(button.getButtonText(), area, juce::Justification::centred, 1);
        return;
    }

    juce::LookAndFeel_V4::drawButtonText(g, button, shouldDrawButtonAsHighlighted, shouldDrawButtonAsDown);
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
            const bool sectionTab = properties.contains("r6sectab");
            const auto slant = sectionTab ? 16.0f : juce::jmin(12.0f, bounds.getWidth() * 0.18f);
            juce::Path ribbon;
            ribbon.startNewSubPath(bounds.getX(), bounds.getY());
            ribbon.lineTo(bounds.getRight(), bounds.getY());
            ribbon.lineTo(bounds.getRight() - slant, bounds.getBottom());
            ribbon.lineTo(bounds.getX(), bounds.getBottom());
            ribbon.closeSubPath();
            if (sectionTab)
                ribbon = ribbon.createPathWithRoundedCorners(4.0f);
            { juce::Graphics::ScopedSaveState saved(g); if (!enabled) g.setOpacity(0.45f); paintGlossRibbon(g, ribbon, bounds); }
        }
        else
        {
            if (properties.contains("r6sectab"))
            {
                // Header-band underline beneath the section tabs (artwork).
                g.setColour(juce::Colours::black.withAlpha(0.45f));
                g.drawHorizontalLine(bounds.getBottom() - 0.5f, bounds.getX() + 2.0f, bounds.getRight() - 2.0f);
            }
            if (highlighted && enabled)
            {
                g.setColour(juce::Colours::white.withAlpha(0.28f));
                g.drawHorizontalLine(bounds.getBottom() - 1.5f, bounds.getX() + 3.0f, bounds.getRight() - 3.0f);
            }
        }
        return;
    }

    if (properties.contains("r6bare"))
    {
        // Borderless hit area (the favourite star lives inside the preset
        // display): draw the star only, with a faint hover wash.
        if (highlighted && enabled)
        {
            g.setColour(juce::Colours::white.withAlpha(0.14f));
            g.fillRoundedRectangle(bounds, 4.0f);
        }
        if (properties.contains("r6star"))
        {
            const auto centre = bounds.getCentre();
            const auto outer = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.38f;
            juce::Path star;
            for (int i = 0; i < 10; ++i)
            {
                const auto angle = -juce::MathConstants<float>::halfPi + i * juce::MathConstants<float>::pi / 5.0f;
                const auto radiusPoint = i % 2 == 0 ? outer : outer * 0.45f;
                const juce::Point<float> point(centre.x + radiusPoint * std::cos(angle), centre.y + radiusPoint * std::sin(angle));
                i == 0 ? star.startNewSubPath(point.x, point.y) : star.lineTo(point.x, point.y);
            }
            star.closeSubPath();
            if (toggled)
            {
                // Favourited: solid bright star with a dark keyline (the
                // artwork's filled favourite state), never a dim grey fill.
                g.setColour(juce::Colours::black.withAlpha(0.45f));
                auto starShadow = star;
                starShadow.applyTransform(juce::AffineTransform::translation(0.0f, 1.0f));
                g.fillPath(starShadow);
                g.setColour(juce::Colours::white);
                g.fillPath(star);
                g.setColour(juce::Colour(0xff8a6d1f).withAlpha(0.6f));
                g.strokePath(star, juce::PathStrokeType(0.7f));
            }
            else
            {
                // Not favourited: bright outline star on the dark display.
                g.setColour(juce::Colour(0xffe8f1fc));
                g.strokePath(star, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
        }
        return;
    }

    const auto radius = juce::jmin(4.0f, bounds.getHeight() * 0.32f);
    juce::Colour top, bottom;
    if (toggled && properties.contains("r6amber"))
    {
        top = juce::Colour(0xffffd23e); bottom = juce::Colour(0xffc97b06);
    }
    else if (toggled && properties.contains("r6mute"))
    {
        // Muted, deep red for latched Mute (not the neon active-tab red).
        top = juce::Colour(0xffb02a44); bottom = juce::Colour(0xff6e0a24);
    }
    else if (toggled)
    {
        top = crimsonTop; bottom = crimsonBottom;
    }
    else if (properties.contains("r6blue"))
    {
        // BROWSER (and the Mod Matrix "+") stand apart in the reference's
        // glossy bright blue.
        top = juce::Colour(0xff6ea8ff); bottom = juce::Colour(0xff2b62d8);
    }
    else
    {
        top = juce::Colour(0xff4a74b3); bottom = juce::Colour(0xff1a3159);
    }
    if (down) std::swap(top, bottom);
    if (highlighted && !toggled) { top = top.brighter(0.10f); bottom = bottom.brighter(0.10f); }

    // Segmented controls (A/B cluster) share square inner corners so the
    // three buttons read as one switch, not three loose boxes.
    const int segment = properties.contains("r6seg") ? static_cast<int>(properties["r6seg"]) : 0;
    juce::Path buttonPath;
    if (segment != 0)
        buttonPath.addRoundedRectangle(bounds.getX(), bounds.getY(), bounds.getWidth(), bounds.getHeight(),
                                       radius, radius,
                                       segment == 1, segment == 3, segment == 1, segment == 3);
    else
        buttonPath.addRoundedRectangle(bounds, radius);

    auto gradient = juce::ColourGradient(top, bounds.getTopLeft(), bottom, bounds.getBottomLeft(), false);
    // Soft drop shadow (bottom-right, under the top-left key light) so the
    // button sits on the panel instead of being pasted onto it.
    if (enabled && !down)
    {
        g.setColour(juce::Colours::black.withAlpha(0.30f));
        auto shadowPath = buttonPath;
        shadowPath.applyTransform(juce::AffineTransform::translation(0.0f, 1.5f));
        g.fillPath(shadowPath);
    }
    { juce::Graphics::ScopedSaveState saved(g); if (!enabled) g.setOpacity(0.45f); g.setGradientFill(gradient); g.fillPath(buttonPath); }

    {
        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(buttonPath);
        auto sheen = juce::ColourGradient(juce::Colours::white.withAlpha(0.20f), bounds.getX(), bounds.getY(),
                                          juce::Colours::white.withAlpha(0.0f), bounds.getX(), bounds.getY() + bounds.getHeight() * 0.55f, false);
        g.setGradientFill(sheen);
        g.fillRect(bounds);
    }

    g.setColour(inkOutline.withAlpha(enabled ? 1.0f : 0.5f));
    g.strokePath(buttonPath, juce::PathStrokeType(1.0f));
    g.setColour(juce::Colours::white.withAlpha(enabled ? 0.42f : 0.12f));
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
        if (toggled)
        {
            g.setColour(juce::Colours::white);
            g.fillPath(star);
        }
        else
        {
            g.setColour(juce::Colour(0xffe8f1fc));
            g.strokePath(star, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
    }
}

void RacingLookAndFeel::drawComboBox(juce::Graphics& g, int boxWidth, int boxHeight, bool buttonDown,
                                     int, int, int, int, juce::ComboBox& box)
{
    const auto bounds = juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(boxWidth), static_cast<float>(boxHeight)).reduced(0.5f);
    auto gradient = juce::ColourGradient(juce::Colour(0xff2c4f85), bounds.getTopLeft(),
                                         buttonDown ? juce::Colour(0xff18325c) : juce::Colour(0xff0d1f3a), bounds.getBottomLeft(), false);
    g.setGradientFill(gradient);
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.drawHorizontalLine(bounds.getY() + 1.0f, bounds.getX() + 4.0f, bounds.getRight() - 4.0f);
    g.setColour(juce::Colours::white.withAlpha(0.20f));
    g.drawHorizontalLine(bounds.getBottom() - 1.0f, bounds.getX() + 4.0f, bounds.getRight() - 4.0f);
    g.setColour(inkOutline);
    g.drawRoundedRectangle(bounds, 4.0f, 1.0f);

    // Solid filled arrowhead (not a wireframe chevron). Boxes marked
    // "r6nochev" (Transpose in GLOBAL) carry no chevron in the artwork.
    if (box.getProperties().contains("r6nochev"))
        return;
    const auto centreX = static_cast<float>(boxWidth) - 11.0f;
    const auto centreY = static_cast<float>(boxHeight) * 0.5f + (buttonDown ? 1.0f : 0.0f);
    juce::Path triangle;
    triangle.startNewSubPath(centreX - 4.5f, centreY - 2.5f);
    triangle.lineTo(centreX + 4.5f, centreY - 2.5f);
    triangle.lineTo(centreX, centreY + 3.5f);
    triangle.closeSubPath();
    g.setColour(juce::Colour(0xffe8f1fc));
    g.fillPath(triangle);
}

juce::Font RacingLookAndFeel::getComboBoxFont(juce::ComboBox& box)
{
    return hardware.makeBoldFont(juce::jmin(11.5f, static_cast<float>(box.getHeight()) * 0.60f));
}

void RacingLookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label)
{
    const auto indent = box.getProperties().contains("r6glyph") ? 34 : 4;
    const auto arrowReserve = box.getProperties().contains("r6nochev") ? 8 : 20;
    label.setBounds(indent, 1, juce::jmax(10, box.getWidth() - indent - arrowReserve), box.getHeight() - 2);
    label.setFont(getComboBoxFont(box));
    label.setJustificationType(box.getJustificationType());
}

juce::Label* RacingLookAndFeel::createSliderTextBox(juce::Slider& slider)
{
    auto* label = LookAndFeel_V4::createSliderTextBox(slider);
    // Pitch boxes are painted by the editor (recessed gradient box + micro
    // stepper arrows at the right edge), so the label itself stays clear.
    label->setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    label->setColour(juce::Label::outlineColourId, juce::Colours::transparentBlack);
    label->setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff0a1230));
    label->setColour(juce::TextEditor::outlineColourId, juce::Colour(0xff46619f));
    if (slider.getProperties().contains("r6amount"))
        label->setJustificationType(juce::Justification::centred); // amounts centre in their column
    if (slider.getProperties().contains("r6pitchbox"))
    {
        label->setJustificationType(juce::Justification::centred);
        label->setBorderSize(juce::BorderSize<int>(0));
    }
    const auto fontSize = juce::jlimit(9.5f, 12.0f, static_cast<float>(slider.getTextBoxHeight()) * 0.9f);
    label->setFont(slider.getProperties().contains("r6amount")
                       ? hardware.makeBoldFont(12.0f) // amount reads as a printed value, like the reference
                       : slider.getProperties().contains("r6pitchbox")
                           ? hardware.makeBoldFont(12.0f) // pitch readouts print bold, like the artwork
                           : hardware.makeMediumFont(fontSize));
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

    // Value-arc span (from centre for bipolar controls such as Pan).
    // Path::addArc needs startAsNewSubPath=true, or its first implicit lineTo
    // starts at (0, 0) and spikes across the knob.
    const bool bipolar = slider.getProperties().contains("r6bipolar");
    const auto arcStart = bipolar ? (startAngle + endAngle) * 0.5f : startAngle;
    const auto from = bipolar ? juce::jmin(arcStart, angle) : arcStart;
    const auto to = bipolar ? juce::jmax(arcStart, angle) : angle;

    // The knob fills its slider bounds (1 px shadow margin): a dark 3D cap
    // inside a metallic bezel, gold value arc in the bezel track, and a
    // crisp pointer line on the cap — the artwork's knob, part for part.
    const auto bodyRadius = outerRadius - 1.0f;
    const auto faceRadius = outerRadius * 0.74f;

    // Drop shadow toward the bottom-right (top-left key light), softened in
    // three layers so the cap sits on the panel.
    for (int layer = 3; layer >= 1; --layer)
    {
        g.setColour(juce::Colours::black.withAlpha(0.16f / static_cast<float>(layer)));
        const auto r = bodyRadius + static_cast<float>(layer) * 0.7f;
        g.fillEllipse(centre.x - r + static_cast<float>(layer) * 0.6f,
                      centre.y - r + static_cast<float>(layer) * 0.9f, r * 2.0f, r * 2.0f);
    }

    // Mod Matrix amount: a plain black knob with a white dot as its pointer.
    if (slider.getProperties().contains("r6amount"))
    {
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff2b2e35), centre.x, centre.y - bodyRadius,
                                               juce::Colour(0xff050608), centre.x, centre.y + bodyRadius, false));
        g.fillEllipse(centre.x - bodyRadius, centre.y - bodyRadius, bodyRadius * 2.0f, bodyRadius * 2.0f);
        g.setColour(juce::Colour(0xff8d99ae));
        g.drawEllipse(centre.x - bodyRadius, centre.y - bodyRadius, bodyRadius * 2.0f, bodyRadius * 2.0f, 1.0f);

        const auto dotRadius = bodyRadius * 0.2f;
        const auto dot = centre.getPointOnCircumference(bodyRadius * 0.6f, angle);
        g.setColour(juce::Colours::white);
        g.fillEllipse(dot.x - dotRadius, dot.y - dotRadius, dotRadius * 2.0f, dotRadius * 2.0f);
        return;
    }

    // Metallic bezel: bright silver at the top-left falling to dark steel
    // at the bottom-right, with a dark keyline on the outer edge.
    {
        auto bezel = juce::ColourGradient(juce::Colour(0xfff0f4fa), centre.x - bodyRadius, centre.y - bodyRadius,
                                          juce::Colour(0xff232c3e), centre.x + bodyRadius, centre.y + bodyRadius, false);
        bezel.addColour(0.42, juce::Colour(0xff8d99ae));
        bezel.addColour(0.72, juce::Colour(0xff454f63));
        g.setGradientFill(bezel);
        g.fillEllipse(centre.x - bodyRadius, centre.y - bodyRadius, bodyRadius * 2.0f, bodyRadius * 2.0f);
        g.setColour(juce::Colours::black.withAlpha(0.65f));
        g.drawEllipse(centre.x - bodyRadius, centre.y - bodyRadius, bodyRadius * 2.0f, bodyRadius * 2.0f, 1.0f);
    }

    // Cap: radial gradient focussed top-left (the moulded dome highlight),
    // falling to near-black at the rim — a solid cap, not a flat disc.
    // Colours sampled on the artwork's caps: dark navy at the light side
    // (centre about RGB 41,49,70), near-black at the bottom-right rim.
    {
        const auto focus = juce::Point<float>(centre.x - faceRadius * 0.38f, centre.y - faceRadius * 0.42f);
        auto face = juce::ColourGradient(juce::Colour(0xff39465e), focus,
                                         juce::Colour(0xff0c1320),
                                         juce::Point<float>(centre.x + faceRadius, centre.y + faceRadius), false);
        face.addColour(0.45, juce::Colour(0xff232f45));
        face.addColour(0.75, juce::Colour(0xff141c2c));
        g.setGradientFill(face);
        g.fillEllipse(centre.x - faceRadius, centre.y - faceRadius, faceRadius * 2.0f, faceRadius * 2.0f);
        g.setColour(juce::Colours::black.withAlpha(0.70f));
        g.drawEllipse(centre.x - faceRadius, centre.y - faceRadius, faceRadius * 2.0f, faceRadius * 2.0f, 1.0f);
    }

    // Subtle inner metallic bevel on the cap (replaces the old specular spot).
    g.setColour(juce::Colour(0xff6b7c9c).withAlpha(0.32f));
    g.drawEllipse(centre.x - faceRadius + 1.0f, centre.y - faceRadius + 1.0f,
                  (faceRadius - 1.0f) * 2.0f, (faceRadius - 1.0f) * 2.0f, 0.9f);

    // Thin gold value arc in the bezel track, from the minimum position to
    // the exact value. Drawn as a filled annulus sector (flat radial ends,
    // no bloomed round caps) with a pale gold core line down its middle.
    if (std::abs(to - from) > 0.001f)
    {
        const auto arcRadius = (bodyRadius + faceRadius) * 0.5f;
        const auto arcWidth = juce::jlimit(1.6f, outerRadius * 0.16f, 3.4f);
        const auto sector = [centre, arcRadius, arcWidth, from, to] (float width)
        {
            const auto rOut = arcRadius + width * 0.5f;
            const auto rIn = arcRadius - width * 0.5f;
            juce::Path path;
            path.addArc(centre.x - rOut, centre.y - rOut, rOut * 2.0f, rOut * 2.0f, from, to, true);
            path.addArc(centre.x - rIn, centre.y - rIn, rIn * 2.0f, rIn * 2.0f, to, from, false);
            path.closeSubPath();
            return path;
        };
        g.setColour(goldArc);
        g.fillPath(sector(arcWidth));
        g.setColour(goldArcCore.withAlpha(0.85f));
        g.fillPath(sector(arcWidth * 0.38f));
    }

    // Pointer line on the cap marking the exact value: a single crisp,
    // short radial tick near the rim (gold; bright silver for a centred
    // bipolar control such as Pan, whose arc is then empty). No end dots
    // and no centre cap — in the artwork the tick is a short mark near the
    // rim, thin enough to stay distinct from the specular hotspot beside
    // it rather than merging into a thick bar.
    {
        const auto sinP = std::sin(angle);
        const auto cosP = -std::cos(angle);
        const auto tickWidth = juce::jlimit(1.2f, faceRadius * 0.13f, 1.9f);
        const auto r1 = faceRadius * 0.55f;
        const auto r2 = faceRadius * 0.88f;
        const bool centredBipolar = bipolar && std::abs(position - 0.5f) < 0.001f;
        const auto tickColour = centredBipolar ? juce::Colour(0xfff4f7ff) : juce::Colour(0xffffd23e);
        const auto drawTick = [&g, centre, sinP, cosP, r1, r2, tickWidth] (float dx, float dy, juce::Colour colour)
        {
            g.setColour(colour);
            g.drawLine(centre.x + r1 * sinP + dx, centre.y + r1 * cosP + dy,
                       centre.x + r2 * sinP + dx, centre.y + r2 * cosP + dy, tickWidth);
        };
        drawTick(0.8f, 0.8f, juce::Colours::black.withAlpha(0.45f));
        drawTick(0.0f, 0.0f, tickColour);
    }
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

    // One clean cycle per glyph at this size (three saw teeth in 24 px
    // read as an "NN" scribble). Each case starts its own sub-path.
    path.startNewSubPath(left, mid);
    switch (waveKind)
    {
        case 1: // Saw: two slanted teeth (second lower), as drawn in the artwork
            path.startNewSubPath(left, bottom);
            path.lineTo(at(0.30f), top);
            path.lineTo(at(0.44f), bottom);
            path.lineTo(at(0.62f), top + (bottom - top) * 0.30f);
            path.lineTo(at(0.78f), bottom);
            path.lineTo(right, top + (bottom - top) * 0.65f);
            break;
        case 2: // Pulse (narrow single pulse)
            path.startNewSubPath(left, mid);
            path.lineTo(at(0.18f), mid);
            path.lineTo(at(0.18f), top);
            path.lineTo(at(0.38f), top);
            path.lineTo(at(0.38f), mid);
            path.lineTo(right, mid);
            break;
        case 3: // Square
            path.startNewSubPath(left, bottom);
            path.lineTo(at(0.25f), bottom);
            path.lineTo(at(0.25f), top);
            path.lineTo(at(0.50f), top);
            path.lineTo(at(0.50f), bottom);
            path.lineTo(at(0.75f), bottom);
            path.lineTo(at(0.75f), top);
            path.lineTo(right, top);
            break;
        case 4: // Triangle
            path.startNewSubPath(left, mid);
            path.lineTo(at(0.25f), top);
            path.lineTo(at(0.50f), bottom);
            path.lineTo(at(0.75f), top);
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
    const auto knee = slopeIndex == 0 ? 0.36f : 0.52f;
    const auto drop = slopeIndex == 0 ? 0.60f : 1.0f;
    // 12 dB/oct falls away gently; 24 dB/oct stays flat past a later knee,
    // then drops steeply to the bottom (exponent > 1 keeps the early fall slow).
    const auto exponent = slopeIndex == 0 ? 0.65f : 2.4f;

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
    const auto area = getLocalBounds().toFloat().reduced(2.0f, 1.5f);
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

    if (kind == Kind::filterSlope)
    {
        juce::Path filled = path;
        filled.lineTo(area.getRight(), area.getBottom());
        filled.lineTo(area.getX(), area.getBottom());
        filled.closeSubPath();
        g.setColour(juce::Colours::white.withAlpha(0.30f));
        g.fillPath(filled);
    }

    g.setColour(juce::Colours::white);
    g.strokePath(path, juce::PathStrokeType(1.9f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

//==============================================================================

R6SynthEditor::R6SynthEditor(R6SynthProcessor& p)
    : AudioProcessorEditor(p), processor(p),
      header(juce::ImageCache::getFromMemory(R6SynthArtwork::R6_png, R6SynthArtwork::R6_pngSize)),
      backgroundPlate(juce::ImageCache::getFromMemory(R6SynthArtwork::background_png, R6SynthArtwork::background_pngSize))
{
    setLookAndFeel(&lookAndFeel);
    favoriteButton.getProperties().set("r6star", true);
    favoriteButton.getProperties().set("r6bare", true);
    undoButton.getProperties().set("r6bare", true); // borderless text labels (INIT keeps its pill)
    redoButton.getProperties().set("r6bare", true);
    browseButton.getProperties().set("r6blue", true);
    addRoute.getProperties().set("r6blue", true); // glossy bright blue in the artwork
    compareButton.getProperties().set("r6seg", 1);
    slotA.getProperties().set("r6seg", 2);
    slotB.getProperties().set("r6seg", 3);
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
    // Recover the factory-preset stepper position from a restored state:
    // "Init" is the plain init patch (stock preset 0), any other stock name
    // is matched directly. File presets keep -1 until a file is loaded.
    {
        const auto restoredName = processor.parameters.state.getProperty("presetName", "Init").toString();
        if (restoredName == "Init")
            currentStockPreset = 0;
        else
            for (int i = 0; i < static_cast<int>(r6::stockPresets().size()); ++i)
                if (restoredName == r6::stockPresets()[static_cast<size_t>(i)].name)
                    currentStockPreset = i;
    }

    static constexpr const char* ids[] = { "octave", "semitone", "fine", "level", "pan", "cutoff", "resonance", "drive", "keytrack" };
    static constexpr const char* names[] = { "Octave", "Semitone", "Fine", "Level", "Pan", "Cutoff", "Resonance", "Drive", "Key Trk" };
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        for (int n = 0; n < 9; ++n)
        {
            auto& control = oscillatorControls[static_cast<size_t>(i)][static_cast<size_t>(n)];
            addControl(control, "osc" + juce::String(i + 1) + "_" + ids[n], names[n], nullptr,
                       0, n < 3, false);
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
        bindPopup(box, prefix + "waveform");
        waveformAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            processor.parameters, prefix + "waveform", box);

        auto& mode = filterModes[static_cast<size_t>(i)];
        mode.addItemList(juce::StringArray { "12 dB/oct", "24 dB/oct" }, 1);
        mode.getProperties().set("r6glyph", true);
        mode.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(mode);
        filterGlyphs[static_cast<size_t>(i)] = std::make_unique<GlyphOverlay>(GlyphOverlay::Kind::filterSlope, mode);
        addAndMakeVisible(*filterGlyphs[static_cast<size_t>(i)]);
        bindPopup(mode, prefix + "filtermode");
        filterModeAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, prefix + "filtermode", mode);

        auto& bypass = filterBypassButtons[static_cast<size_t>(i)];
        bypass.setButtonText("BYPASS");
        bypass.setTooltip("Toggle filter bypass");
        bypass.setClickingTogglesState(true);
        bypass.getProperties().set("r6amber", true);
        addAndMakeVisible(bypass);
        bindPopup(bypass, prefix + "filterbypass");
        filterBypassAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            processor.parameters, prefix + "filterbypass", bypass);

        addControl(mixerControls[static_cast<size_t>(i)], prefix + "mixer", "", nullptr, 0, true, false);
        mixerControls[static_cast<size_t>(i)].slider.setNumDecimalPlacesToDisplay(0);
        mixerControls[static_cast<size_t>(i)].slider.setTextValueSuffix("%");
        auto& mute = muteButtons[static_cast<size_t>(i)];
        auto& solo = soloButtons[static_cast<size_t>(i)];
        mute.setButtonText("M"); solo.setButtonText("S");
        solo.getProperties().set("r6amber", true);
        mute.getProperties().set("r6mute", true);
        mute.setClickingTogglesState(true); solo.setClickingTogglesState(true);
        addAndMakeVisible(mute); addAndMakeVisible(solo);
        bindPopup(mute, prefix + "mute");
        bindPopup(solo, prefix + "solo");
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
        tab.getProperties().set("r6sectab", true); // centred bold section label, drawn explicitly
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
        tab.getProperties().set("r6tab", true);
        tab.onClick = [this, e] { selectedEnvelope = e; updateEnvelopeSelection(); };
        envelopePage.addAndMakeVisible(tab);
        const auto prefix = e == 0 ? juce::String() : "env" + juce::String(e + 1) + "_";
        for (int i = 0; i < 5; ++i)
        {
            auto& control = envelopeControls[static_cast<size_t>(e)][static_cast<size_t>(i)];
            addControl(control, prefix + envIds[i], envNames[i], &envelopePage, 0, false, false);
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
        bindPopup(mode, e == 0 ? "envmode" : prefix + "mode");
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
        styleLabel(lfoShapeLabels[static_cast<size_t>(l)], "Shape", &lfoPage);
        addControl(lfoControls[static_cast<size_t>(l)][0], prefix + "rate", "Rate", &lfoPage, 0, false, false);
        lfoControls[static_cast<size_t>(l)][0].slider.textFromValueFunction = [](double value)
        {
            return juce::String(value, 2) + " Hz";
        };
        refreshSliderText(lfoControls[static_cast<size_t>(l)][0].slider);
        addControl(lfoControls[static_cast<size_t>(l)][1], prefix + "delay", "Delay", &lfoPage, 0, false, false);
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
        bindPopup(shape, prefix + "shape");
        lfoShapeAttachments[static_cast<size_t>(l)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, prefix + "shape", shape);
        auto& sync = lfoSyncs[static_cast<size_t>(l)];
        sync.setButtonText("Sync"); sync.setClickingTogglesState(true);
        sync.getProperties().set("r6amber", true);
        lfoPage.addAndMakeVisible(sync);
        bindPopup(sync, prefix + "sync");
        lfoSyncAttachments[static_cast<size_t>(l)] = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(processor.parameters, prefix + "sync", sync);
    }
    for (int i = 0; i < r6::macroCount; ++i)
    {
        addControl(macroControls[static_cast<size_t>(i)], "macro" + juce::String(i + 1),
                   "Macro " + juce::String(i + 1), &macroPage, 0, false, false);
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
        bindPopup(source, prefix + "source");
        bindPopup(destination, prefix + "destination");
        routeSourceAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, prefix + "source", source);
        routeDestinationAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, prefix + "destination", destination);
        auto& amount = routeAmounts[static_cast<size_t>(i)];
        addControl(amount, prefix + "amount", "", &matrixPage);
        amount.slider.getProperties().set("r6amount", true); // before setTextBoxStyle: the L&F reads it at creation
        // Textbox wide enough for the full signed value ("+0.50"): the old
        // 38 px box clipped every amount to "+0..".
        amount.slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 52, 18);
        amount.slider.textFromValueFunction = &formatAmount;
        amount.slider.valueFromTextFunction = &parseAmount;
        refreshSliderText(amount.slider);
        auto& remove = routeRemove[static_cast<size_t>(i)];
        remove.getProperties().set("r6bare", true); // borderless × glyph, no box
        remove.getProperties().set("r6delete", true); // drawn bright white by the LookAndFeel
        remove.setButtonText(utf8("\xc3\x97")); // multiplication sign
        remove.onClick = [this, i] { removeRoute(i); };
        matrixPage.addAndMakeVisible(remove);
    }
    bindPopup(addRoute, "modrows");
    addRoute.onClick = [this]
    {
        const auto count = static_cast<int>(processor.parameters.getRawParameterValue("modrows")->load());
        const auto next = juce::jmin(r6::routeCount, count + 1);
        setParameter("modrows", static_cast<float>(next));
        routePageOffset = ((next - 1) / 4) * 4;
        refreshRoutes();
    };
    addAndMakeVisible(addRoute);
    previousRoutePage.getProperties().set("r6bare", true); // borderless pager, no grey boxes in the header
    nextRoutePage.getProperties().set("r6bare", true);
    previousRoutePage.onClick = [this] { routePageOffset = juce::jmax(0, routePageOffset - 4); refreshRoutes(); };
    nextRoutePage.onClick = [this] { routePageOffset += 4; refreshRoutes(); };
    addAndMakeVisible(previousRoutePage);
    addAndMakeVisible(nextRoutePage);
    styleLabel(routePageLabel, "");

    addControl(master, "master", "Level", nullptr, 0, false, false);
    master.slider.setNumDecimalPlacesToDisplay(1);
    master.slider.setTextValueSuffix(" dB");
    addControl(glideControl, "glide", "Glide", nullptr, 0, true, false);
    glideControl.slider.textFromValueFunction = &formatTimeMs;
    glideControl.slider.valueFromTextFunction = &parseTimeMs;
    refreshSliderText(glideControl.slider);
    addControl(detuneControl, "detune", "Detune", nullptr, 0, true, false);
    detuneControl.slider.textFromValueFunction = &formatDetune;
    refreshSliderText(detuneControl.slider);
    addControl(spreadControl, "spread", "Spread", nullptr, 0, true, false);
    spreadControl.slider.setNumDecimalPlacesToDisplay(0);
    spreadControl.slider.setTextValueSuffix("%");
    refreshSliderText(spreadControl.slider);

    voiceMode.addItemList(juce::StringArray { "Poly", "Mono", "Unison" }, 1);
    glideMode.addItemList(juce::StringArray { "Portamento", "Always" }, 1);
    addAndMakeVisible(voiceMode); addAndMakeVisible(glideMode);
    bindPopup(voiceMode, "voicemode");
    voiceModeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, "voicemode", voiceMode);
    bindPopup(glideMode, "glidemode");
    glideModeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, "glidemode", glideMode);

    styleLabel(polyphonyLabel, "Polyphony");
    for (int voices = 1; voices <= 16; ++voices) polyphony.addItem(juce::String(voices), voices);
    addAndMakeVisible(polyphony);
    bindPopup(polyphony, "polyphony");
    polyphonyAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, "polyphony", polyphony);

    // Discrete Global values are dropdowns (as in the concept), not micro-knobs.
    styleLabel(voiceModeLabel, "Voice Mode");
    styleLabel(bendLabel, "Pitch Bend");
    styleLabel(transposeLabel, "Transpose");
    styleLabel(glideModeLabel, "Glide Mode");
    styleLabel(unisonLabel, "Unison");
    for (int value = -24; value <= 24; ++value)
        transposeBox.addItem(value > 0 ? "+" + juce::String(value) : juce::String(value), value + 25);
    transposeBox.getProperties().set("r6nochev", true); // the artwork's Transpose box has no chevron
    transposeBox.setJustificationType(juce::Justification::centred); // its value centres in the box
    addAndMakeVisible(transposeBox);
    bindPopup(transposeBox, "transpose");
    transposeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, "transpose", transposeBox);
    for (int value = 0; value <= 24; ++value)
        bendBox.addItem(utf8("\xc2\xb1") + juce::String(value), value + 1); // plus-minus sign
    addAndMakeVisible(bendBox);
    bindPopup(bendBox, "bendrange");
    bendAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, "bendrange", bendBox);
    for (int value = 1; value <= r6::maxUnison; ++value)
        unisonBox.addItem(juce::String(value), value);
    addAndMakeVisible(unisonBox);
    bindPopup(unisonBox, "unison");
    unisonAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, "unison", unisonBox);

    setSection(0);
    refreshRoutes();
    setSize(editorWidth, editorHeight);
    startTimerHz(30);
}

R6SynthEditor::~R6SynthEditor() { setLookAndFeel(nullptr); }

void R6SynthEditor::showParameterMenu(const juce::String& id, juce::Component& target)
{
    auto* parameter = processor.parameters.getParameter(id);
    if (parameter == nullptr) return;
    juce::PopupMenu menu;
    if (auto* context = getHostContext())
        if (auto hostMenu = context->getContextMenuForParameter(parameter))
            menu = hostMenu->getEquivalentPopupMenu();
    if (menu.getNumItems() > 0) menu.addSeparator();
    const juce::Component::SafePointer<R6SynthEditor> safe(this);
    menu.addItem("Reset to Default", [safe, id]
    {
        if (safe != nullptr)
            if (auto* p = safe->processor.parameters.getParameter(id))
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost(p->getDefaultValue());
                p->endChangeGesture();
            }
    });
    menu.setLookAndFeel(&lookAndFeel);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&target).withMousePosition());
}

void R6SynthEditor::styleLabel(juce::Label& label, const juce::String& text, juce::Component* parent)
{
    label.setText(text, juce::dontSendNotification);
    // Crisp pale-steel lettering at the artwork's contrast — the previous
    // medium grey-blue read at half strength.
    label.setColour(juce::Label::textColourId, juce::Colour(0xfff4f9ff));
    label.setJustificationType(juce::Justification::centred);
    label.setFont(hardwareLookAndFeel.makeBoldFont(10.5f));
    (parent != nullptr ? *parent : static_cast<juce::Component&>(*this)).addAndMakeVisible(label);
}

void R6SynthEditor::addControl(Control& control, const juce::String& id, const juce::String& label, juce::Component* parent,
                               int textBoxWidth, bool labelAbove, bool showTextBox)
{
    styleLabel(control.label, label, parent);
    // Pitch-stack labels sit over a value box in a narrow cell; keep those
    // a touch smaller (medium) so "Semitone" fits its 44 px column. Every
    // other label prints bold, like the artwork's pale-steel lettering.
    control.label.setFont(labelAbove && showTextBox
                              ? hardwareLookAndFeel.makeMediumFont(10.0f)
                              : hardwareLookAndFeel.makeBoldFont(10.5f));
    auto& owner = parent != nullptr ? *parent : static_cast<juce::Component&>(*this);
    // Parent the slider BEFORE setting its text-box style: the textbox label
    // is created at that moment and inherits its LookAndFeel from the parent
    // chain. Created while unparented it falls back to JUCE's default grey
    // scheme (the white-outlined pitch readouts).
    owner.addAndMakeVisible(control.slider);
    control.slider.setSliderStyle(juce::Slider::RotaryVerticalDrag);
    if (showTextBox)
    {
        // Mark the slider BEFORE styling: setTextBoxStyle creates the label
        // immediately, and createSliderTextBox reads "r6pitchbox" to decide
        // between a dark recessed box and a borderless readout.
        control.slider.getProperties().set("r6pitchbox", true);
        control.slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, textBoxWidth, pitchBoxHeight);
    }
    else
    {
        control.slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        control.slider.setPopupDisplayEnabled(true, true, this);
    }
    bindPopup(control.slider, id);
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
        // Label over the control (pitch stack, GLOBAL knobs): the slider
        // fills the rest of the cell; callers size the cell so the knob
        // stays square and clear of the label glyphs.
        control.label.setBounds(area.removeFromTop(11));
        control.slider.setBounds(area);
    }
    else
    {
        // One rule for every knob: square knob centred in the cell, label
        // on a shared baseline directly underneath (2 px gap, no textbox
        // stealing knob diameter or colliding with the label).
        const auto diameter = juce::jmin(area.getWidth(), area.getHeight() - 13);
        control.slider.setBounds(area.getX() + (area.getWidth() - diameter) / 2, area.getY(), diameter, diameter);
        control.label.setBounds(area.getX(), area.getY() + diameter + 2, area.getWidth(), 11);
    }
}

void R6SynthEditor::paint(juce::Graphics& g)
{
    // Everything below is drawn in the native 1170x659 grid, scaled into
    // the larger editor window.
    g.addTransform(juce::AffineTransform::scale(uiScale, uiScale));

    // Base plate: the supplied background artwork. Its banner scene flows
    // down into the toolbar opening (the road stays visible between the
    // button clusters) and the footer is baked into the plate. Fallback:
    // procedural navy field + banner crop if the plate is absent.
    if (backgroundPlate.isValid())
    {
        g.drawImage(backgroundPlate, 0, 0, width, height, 0, 0, backgroundPlate.getWidth(), backgroundPlate.getHeight());
        if (header.isValid())
        {
            // Reference banner and footer, drawn 1:1 from the artwork: the
            // big car and heavy title up top, the bold speed-stripe footer
            // below. (The plate's own banner/footer are smaller and flatter;
            // at native size these slices are pixel-identical to the art.)
            g.drawImage(header, 0, 0, width, 95, 0, 0, header.getWidth(), 95);
            g.drawImage(header, 0, footerY, width, height - footerY,
                        0, footerY, header.getWidth(), height - footerY);
        }
    }
    else
    {
    auto background = juce::ColourGradient(juce::Colour(0xff0e1e42), 0.0f, 0.0f,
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
    } // fallback plate

    // Preset bar, built the way the artwork is: the banner scene runs in
    // one piece from the banner (rows 0-94) down through the bar opening
    // (rows 95-127 at native coordinates — car underbody, smoke, guardrail
    // and road between the SAVE AS and INIT clusters), and panel material
    // exists only behind the two control clusters. The previous version
    // drew a full-width panel first and pasted a shaded rectangle over the
    // middle: the strip hid the lower car and read as a dark beam bolted
    // across the artwork, severing the scene at the bar's top edge.
    if (header.isValid())
    {
        g.drawImage(header, 0, 95, width, 33, 0, 95, header.getWidth(), 33);
        // Symmetric trapezoidal cutout framing the car underbody, with a
        // deeper navy steel tone matching the road shadow in the artwork.
        auto drawPresetWing = [&g] (const juce::Path& path, juce::Rectangle<float> bounds)
        {
            const auto rounded = path.createPathWithRoundedCorners(5.0f);
            auto grad = juce::ColourGradient(juce::Colour(0xff233a68), bounds.getTopLeft(),
                                             juce::Colour(0xff0b1730), bounds.getBottomLeft(), false);
            grad.addColour(0.5, juce::Colour(0xff152646));
            g.setGradientFill(grad);
            g.fillPath(rounded);
            g.setColour(inkOutline);
            g.strokePath(rounded, juce::PathStrokeType(1.0f));
            g.setColour(juce::Colour(0xff8fb0dc).withAlpha(0.42f));
            g.strokePath(rounded, juce::PathStrokeType(0.8f));
        };

        constexpr float slant = 16.0f;
        juce::Path leftWing;
        leftWing.startNewSubPath(8.0f, 95.0f);
        leftWing.lineTo(548.0f - slant, 95.0f);
        leftWing.lineTo(548.0f, 128.0f);
        leftWing.lineTo(8.0f, 128.0f);
        leftWing.closeSubPath();
        drawPresetWing(leftWing, { 8.0f, 95.0f, 540.0f, 33.0f });

        juce::Path rightWing;
        rightWing.startNewSubPath(868.0f + slant, 95.0f);
        rightWing.lineTo(1162.0f, 95.0f);
        rightWing.lineTo(1162.0f, 128.0f);
        rightWing.lineTo(868.0f, 128.0f);
        rightWing.closeSubPath();
        drawPresetWing(rightWing, { 868.0f, 95.0f, 294.0f, 33.0f });
        // The panel's bright bottom rim line (artwork row 129) stays
        // continuous across the opening, under the scene.
        g.setColour(juce::Colour(0xffa8c8ec).withAlpha(0.50f));
        g.drawHorizontalLine(129.0f, 548.0f, 868.0f);
        g.setColour(juce::Colour(0xffa8c8ec).withAlpha(0.32f));
        g.drawHorizontalLine(130.0f, 548.0f, 868.0f);
    }
    else
    {
        drawRacingPanel(g, { 8.0f, 95.0f, 1154.0f, 33.0f });
    }

    // Compact recessed name display (star inside its right end).
    {
        g.setColour(lcdBackground);
        g.fillRoundedRectangle(168.0f, 100.0f, 216.0f, 22.0f, 4.0f);
        g.setColour(juce::Colours::black.withAlpha(0.7f));
        g.drawHorizontalLine(101.0f, 172.0f, 380.0f);
        g.setColour(juce::Colour(0xff2a4a76));
        g.drawHorizontalLine(121.0f, 172.0f, 380.0f);
        g.setColour(inkOutline);
        g.drawRoundedRectangle(168.0f, 100.0f, 216.0f, 22.0f, 4.0f, 1.0f);
        // Favourite star sits in its own sub-box at the display's right end.
        g.setColour(juce::Colour(0xff33507c));
        g.drawRoundedRectangle(346.5f, 101.5f, 32.0f, 20.0f, 3.0f, 1.0f);
        g.setColour(juce::Colours::black.withAlpha(0.55f));
        g.drawVerticalLine(346.0f, 102.0f, 121.0f);
    }

    // Oscillator / filter rows share one row grid (measured reference grid).
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        const auto y = static_cast<float>(rowTop + i * rowHeight);
        // Dark channel before the FILTER panel (measured: OSC steel ends
        // ~497, gold edge ~499, channel 501-506, FILTER steel from ~510).
        // OSC right edge and FILTER left edge share a tight parallel 8 px
        // diagonal slant with a crisp 6 px channel matching the artwork.
        drawSlantedRacingPanel(g, { 8.0f, y, 496.0f, static_cast<float>(rowPanelHeight) }, 0.0f, 8.0f);
        drawOscBadge(g, { 8.0f, y, 106.0f, static_cast<float>(rowPanelHeight) },
                     "OSC " + juce::String(i + 1), hardwareLookAndFeel.makeBoldFont(17.5f));
        drawSlantedRacingPanel(g, { 502.0f, y, 440.0f, static_cast<float>(rowPanelHeight) }, 8.0f, 0.0f);
        // Flush with the panel's top-left corner, overlapping the top
        // border: the ribbon's left edge lies along the panel's slanted
        // left edge (top-left point on the corner, lower-left tip on the
        // slant), 22 px tall like every other ribbon.
        drawRibbon(g, { 507.0f, y, 143.0f, 22.0f },
                   "FILTER " + juce::String(i + 1) + " " + utf8("\xe2\x80\x93") + " LADDER",
                   hardwareLookAndFeel.makeBoldFont(13.5f), 3.0f);

    }

    // Mixer: one tall panel aligned with the six rows. Full-width crimson
    // header band, six channel rows on their own 36 px grid, then a lighter
    // master zone below the divider with hero knob and stereo LED meter.
    const auto mixerBottom = static_cast<float>(rowTop + 5 * rowHeight + rowPanelHeight);
    const juce::Rectangle<float> mixerPanel(static_cast<float>(mixerX), static_cast<float>(rowTop),
                                            static_cast<float>(mixerWidth), mixerBottom - static_cast<float>(rowTop));
    drawRacingPanel(g, mixerPanel);
    {
        // Full-width header band (as in the artwork, sampled red across
        // the whole panel at y 141-160), 22 px tall, sharing the glossy
        // ribbon material: spec gradient, 1.5 px silver border, drop
        // shadow, gradient title text with 12 px left padding.
        const juce::Rectangle<float> band(static_cast<float>(mixerX + 2), static_cast<float>(rowTop + 2),
                                          static_cast<float>(mixerWidth - 4), 22.0f);
        const auto slant = 14.0f;
        juce::Path ribbon;
        ribbon.startNewSubPath(band.getX(), band.getY());
        ribbon.lineTo(band.getRight(), band.getY());
        ribbon.lineTo(band.getRight() - slant, band.getBottom());
        ribbon.lineTo(band.getX(), band.getBottom());
        ribbon.closeSubPath();
        paintGlossRibbon(g, ribbon, band);
        drawSkewedGradientText(g, "MIXER", { band.getX() + 12.0f, band.getY(), 90.0f, band.getHeight() },
                               hardwareLookAndFeel.makeBoldFont(15.0f), juce::Justification::centredLeft);
    }
    // Lighter master zone (clipped to the panel, borders redrawn after).
    {
        juce::Graphics::ScopedSaveState saved(g);
        juce::Path clip;
        clip.addRoundedRectangle(mixerPanel, 6.0f);
        g.reduceClipRegion(clip);
        auto zone = juce::ColourGradient(juce::Colour(0xff3365b8).withAlpha(0.70f),
                                         static_cast<float>(mixerX), static_cast<float>(masterStripTop),
                                         juce::Colour(0xff1d3a6e).withAlpha(0.30f),
                                         static_cast<float>(mixerX), mixerBottom, false);
        g.setGradientFill(zone);
        g.fillRect(static_cast<float>(mixerX), static_cast<float>(masterStripTop),
                   static_cast<float>(mixerWidth), mixerBottom - static_cast<float>(masterStripTop));
    }
    g.setColour(inkOutline);
    g.drawRoundedRectangle(mixerPanel.reduced(0.5f), 6.0f, 1.0f);
    // Same 2 px bright cyan frame as every other panel (the master-zone
    // wash above covers the bottom frame, so it is redrawn here).
    auto mixerBorder = juce::ColourGradient(juce::Colour(0xffd9f1ff), mixerPanel.getTopLeft(),
                                            juce::Colour(0xff5f9fd8), mixerPanel.getBottomLeft(), false);
    mixerBorder.addColour(0.5, juce::Colour(0xff9cc8f2));
    g.setGradientFill(mixerBorder);
    g.drawRoundedRectangle(mixerPanel.reduced(1.5f), 5.0f, 2.0f);

    g.setFont(hardwareLookAndFeel.makeBoldFont(11.5f));
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        const auto cy = 186 + i * 37;
        g.setColour(juce::Colours::white);
        g.drawText("OSC " + juce::String(i + 1), mixerX + 12, cy - 11, 76, 22, juce::Justification::centredLeft);
        if (i + 1 < r6::oscillatorCount)
        {
            // Slanted separator under each channel row, following the
            // artwork's italic angle (rises slightly to the right).
            g.setColour(juce::Colour(0xff9fc0e8).withAlpha(0.30f));
            g.drawLine(static_cast<float>(mixerX + 10), static_cast<float>(cy + 17),
                       static_cast<float>(mixerX + mixerWidth - 26), static_cast<float>(cy + 12), 1.0f);
        }
    }

    // Master zone: divider, skewed label, hero knob (label under the knob,
    // placed in resized()) and the stereo LED meter beside it.
    g.setColour(juce::Colour(0xff7fd4ff).withAlpha(0.5f));
    g.drawHorizontalLine(static_cast<float>(masterStripTop), static_cast<float>(mixerX + 8),
                         static_cast<float>(mixerX + mixerWidth - 8));
    drawSkewedText(g, "MASTER", { static_cast<float>(mixerX + 12), static_cast<float>(masterStripTop + 11), 96.0f, 20.0f },
                   hardwareLookAndFeel.makeBoldFont(16.5f), juce::Colours::white, juce::Justification::centredLeft);
    drawMeterColumn(g, { 1122.0f, static_cast<float>(masterStripTop + 15), 8.0f, 53.0f }, displayedPeakLeft);
    drawMeterColumn(g, { 1133.0f, static_cast<float>(masterStripTop + 15), 8.0f, 53.0f }, displayedPeakRight);

    // Bottom command centre panels (Mod Matrix is always visible).
    drawRacingPanel(g, { 8.0f, static_cast<float>(bottomY), 340.0f, static_cast<float>(bottomHeight) });
    // Flush with the panel's top-left corner (overlapping the top border),
    // 22 px tall like every other ribbon.
    drawRibbon(g, { 8.0f, static_cast<float>(bottomY), 118.0f, 22.0f },
               "MOD MATRIX", hardwareLookAndFeel.makeBoldFont(16.0f));
    drawRacingPanel(g, { 356.0f, static_cast<float>(bottomY), 450.0f, static_cast<float>(bottomHeight) });
    // Continuous angular tab rail measured from design/R6.png: top edge
    // x=356..655 at y=482, bottom edge x=356..638 at y=504. The earlier
    // rounded capsule stopped at the MACROS button and does not match the art.
    {
        const float railTop = static_cast<float>(bottomY + 6);
        const float railBottom = railTop + 22.0f;
        juce::Path rail;
        rail.startNewSubPath(356.0f, railTop);
        rail.lineTo(655.0f, railTop);
        rail.lineTo(638.0f, railBottom);
        rail.lineTo(356.0f, railBottom);
        rail.closeSubPath();
        auto railFill = juce::ColourGradient(juce::Colour(0xff1b315c), 356.0f, railTop,
                                             juce::Colour(0xff17294d), 356.0f, railBottom, false);
        g.setGradientFill(railFill);
        g.fillPath(rail);
        g.setColour(inkOutline.withAlpha(0.75f));
        g.strokePath(rail, juce::PathStrokeType(1.0f));
        g.setColour(juce::Colour(0xffa8c8ec).withAlpha(0.62f));
        g.strokePath(rail, juce::PathStrokeType(1.0f));
        // Slanted separator from the LFO field into MACROS, measured at
        // x=580 top / x=558 bottom in the reference.
        g.setColour(juce::Colour(0xff9ab8e0).withAlpha(0.30f));
        g.drawLine(580.0f, railTop + 1.0f, 558.0f, railBottom - 1.0f, 1.0f);
    }
    drawRacingPanel(g, { 814.0f, static_cast<float>(bottomY), 348.0f, static_cast<float>(bottomHeight) });
    drawRibbon(g, { 814.0f, static_cast<float>(bottomY), 100.0f, 22.0f },
               "GLOBAL", hardwareLookAndFeel.makeBoldFont(16.0f));

    if (!backgroundPlate.isValid())
        drawFooter(g, hardwareLookAndFeel); // baked into the plate otherwise
}

void R6SynthEditor::resized()
{
    // All bounds below use the native grid. Clear earlier transforms before
    // laying out again; the single scale transform is applied at the end.
    for (auto* child : getChildren())
        child->setTransform(juce::AffineTransform{});

    // Preset bar: compact display with the star inside it, SAVE cluster tight
    // to its right, and one contiguous segmented A/B switch at the far right.
    browseButton.setBounds(14, 100, 86, 22);
    previousButton.setBounds(114, 100, 24, 22);
    nextButton.setBounds(140, 100, 24, 22);
    presetName.setBounds(176, 100, 168, 22);
    favoriteButton.setBounds(348, 101, 29, 20);
    saveButton.setBounds(390, 100, 52, 22);
    saveAsButton.setBounds(446, 100, 66, 22);
    // Match the reference's compact INIT / UNDO / REDO group inside the
    // right banner wing; the old INIT began before the wing's slanted edge.
    initButton.setBounds(910, 100, 44, 22);
    undoButton.setBounds(960, 100, 44, 22);
    redoButton.setBounds(1004, 100, 40, 22);
    compareButton.setBounds(1044, 100, 40, 22);
    slotA.setBounds(1086, 100, 28, 22);
    slotB.setBounds(1116, 100, 28, 22);

    // Row geometry measured from the reference artwork (native 1170x659):
    // waveform combo right of the badge, pitch dial+value stacks, then
    // Level/Pan with knob centres on the panel midline and labels sharing
    // one baseline. Filter knobs follow the same rule (Cutoff larger,
    // centres aligned, labels on the same baseline).
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        const int y = rowTop + i * rowHeight;
        waveformLabels[static_cast<size_t>(i)].setBounds(108, y + 9, 120, 13);
        waveforms[static_cast<size_t>(i)].setBounds(108, y + 25, 120, 20);
        waveformGlyphs[static_cast<size_t>(i)]->setBounds(111, y + 28, 28, 15);
        for (int n = 0; n < 3; ++n)
        {
            auto& control = oscillatorControls[static_cast<size_t>(i)][static_cast<size_t>(n)];
            control.label.setBounds(pitchBoxX[n], y + 3, pitchBoxWidth, 12);
            control.slider.setBounds(pitchBoxX[n] + (pitchBoxWidth - 26) / 2, y + 17, 26, 26);
        }
        // Level (centre x 409) and Pan (centre x 464), knob centres on the
        // panel midline (measured in the artwork: rim centre y 159 on row 1).
        // Labels sit at +37 so the glyphs clear the panel's bottom line.
        auto& level = oscillatorControls[static_cast<size_t>(i)][3];
        level.slider.setBounds(391, y + 2, 36, 36);
        level.label.setBounds(385, y + 37, 48, 10);
        auto& pan = oscillatorControls[static_cast<size_t>(i)][4];
        pan.slider.setBounds(446, y + 2, 36, 36);
        pan.label.setBounds(440, y + 37, 48, 10);

        filterModes[static_cast<size_t>(i)].setBounds(527, y + 25, 105, 20);
        filterGlyphs[static_cast<size_t>(i)]->setBounds(530, y + 28, 28, 15);
        filterBypassButtons[static_cast<size_t>(i)].setBounds(634, y + 25, 40, 20);
        // Filter knob centres x 694 / 762 / 830 / 896 (comfortable margin
        // inside the 508..942 panel so Key Trk never touches the border).
        auto& cutoff = oscillatorControls[static_cast<size_t>(i)][5];
        // 34 px knob centred on the row midline (artwork arc top at y+6):
        // the previous 40 px knob at y+0 touched/overflowed the panel's
        // top border. Centre (694, y+20) is unchanged, so the Cutoff
        // centre stays exactly on the OSC/FILTER row axis.
        cutoff.slider.setBounds(677, y + 3, 34, 34);
        // Label on the same baseline as the other filter labels, still
        // finishing above the panel's bottom frame.
        cutoff.label.setBounds(666, y + 38, 56, 10);
        static constexpr int filterCentres[] = { 762, 830, 896 };
        for (int n = 0; n < 3; ++n)
        {
            auto& knob = oscillatorControls[static_cast<size_t>(i)][static_cast<size_t>(n + 6)];
            knob.slider.setBounds(filterCentres[n] - 16, y + 4, 32, 32);
            knob.label.setBounds(filterCentres[n] - 28, y + 38, 56, 10);
        }

        // Mixer channel rows on the artwork grid (knob centres measured at
        // y 186 + i*37; OSC 6 clears the master divider at 389).
        const int cy = 186 + i * 37;
        placeControl(mixerControls[static_cast<size_t>(i)], { 1041, cy - 16, 32, 32 });
        soloButtons[static_cast<size_t>(i)].setBounds(1088, cy - 9, 20, 18);
        muteButtons[static_cast<size_t>(i)].setBounds(1112, cy - 9, 20, 18);
    }
    // Master hero knob: centre (1070, 417), label centred underneath.
    placeControl(master, { 1043, 392, 56, 62 }, false);

    // Header widgets follow the artwork: 30x20 add button at (308, 484),
    // with the page counter and arrows laid out to its left.
    routePageLabel.setBounds(212, bottomY + 3, 46, 18);
    previousRoutePage.setBounds(262, bottomY + 3, 20, 18);
    nextRoutePage.setBounds(284, bottomY + 3, 20, 18);
    addRoute.setBounds(308, bottomY + 8, 30, 20);
    matrixPage.setBounds(16, bottomY + 27, 324, 106);
    routeSourceLabel.setBounds(2, 2, 92, 12);
    routeAmountLabel.setBounds(100, 2, 60, 12);
    routeDestinationLabel.setBounds(166, 2, 124, 12);

    // Section tabs sit INSIDE the panel top (a few px below the rim, like
    // every other banner in the artwork) — they must not break the border.
    // Match the reference title positions: ENVELOPES text centre x=414,
    // LFOs centre x=519, MACROS centre x=611; the final strip tapers at x=638.
    sectionTabs[0].setBounds(356, bottomY + 6, 124, 22);
    sectionTabs[1].setBounds(480, bottomY + 6, 78, 22);
    sectionTabs[2].setBounds(580, bottomY + 6, 62, 22);
    envelopePage.setBounds(364, bottomY + 27, 434, 106);
    lfoPage.setBounds(364, bottomY + 27, 434, 106);
    macroPage.setBounds(364, bottomY + 27, 434, 106);
    envelopeGraph.setBounds(6, 25, 170, 75); // measured artwork graph box x370-539 y533-608 (page at 364,508)
    for (int e = 0; e < 4; ++e)
    {
        envelopeTabs[static_cast<size_t>(e)].setBounds(2 + e * 53, 2, 49, 19);
        envelopeModes[static_cast<size_t>(e)].setBounds(310, 2, 100, 20);
    }
    envelopeModeLabel.setBounds(268, 4, 38, 16);
    layoutEnvelopeControls();

    for (int l = 0; l < r6::lfoCount; ++l)
    {
        const int y = 2 + l * 50;
        lfoTitleLabels[static_cast<size_t>(l)].setBounds(2, y + 16, 42, 14);
        placeControl(lfoControls[static_cast<size_t>(l)][0], { 50, y + 8, 64, 42 }, false);
        placeControl(lfoControls[static_cast<size_t>(l)][1], { 120, y + 8, 64, 42 }, false);
        lfoShapeLabels[static_cast<size_t>(l)].setBounds(194, y + 2, 132, 10);
        lfoShapes[static_cast<size_t>(l)].setBounds(194, y + 14, 132, 20);
        lfoGlyphs[static_cast<size_t>(l)]->setBounds(197, y + 16, 28, 16);
        lfoSyncs[static_cast<size_t>(l)].setBounds(348, y + 14, 72, 20);
    }
    for (int i = 0; i < r6::macroCount; ++i)
        placeControl(macroControls[static_cast<size_t>(i)], { 16 + i * 104, 36, 88, 51 }, false);

    // GLOBAL: two aligned rows. Labels share one baseline per row, combos
    // share one height and width rhythm, knobs sit on the combo centreline.
    // GLOBAL rows measured from the artwork: row 1 labels share the +28
    // baseline, combos sit at +46 with centres on the Glide knob centre;
    // row 2 labels at +86, combos at +104, Detune/Spread knob centres at
    // x 1038 / 1102 on the combo centreline.
    polyphonyLabel.setBounds(830, bottomY + 28, 58, 13);
    polyphony.setBounds(830, bottomY + 46, 54, 21);
    voiceModeLabel.setBounds(894, bottomY + 28, 68, 13);
    voiceMode.setBounds(894, bottomY + 46, 68, 21);
    bendLabel.setBounds(972, bottomY + 28, 58, 13);
    bendBox.setBounds(972, bottomY + 46, 48, 21);
    transposeLabel.setBounds(1030, bottomY + 28, 49, 13);
    transposeBox.setBounds(1030, bottomY + 46, 46, 21);
    glideControl.label.setBounds(1086, bottomY + 28, 36, 13);
    glideControl.slider.setBounds(1091, bottomY + 43, 26, 26);

    glideModeLabel.setBounds(836, bottomY + 84, 88, 13);
    glideMode.setBounds(836, bottomY + 98, 88, 21);
    unisonLabel.setBounds(940, bottomY + 84, 56, 13);
    unisonBox.setBounds(940, bottomY + 98, 56, 21);
    // Detune/Spread knob centres (1038/1105) sit on the combo centreline
    // (bottomY + 108), as measured in the artwork.
    detuneControl.label.setBounds(1018, bottomY + 82, 40, 11);
    detuneControl.slider.setBounds(1022, bottomY + 92, 32, 32);
    spreadControl.label.setBounds(1082, bottomY + 82, 40, 11);
    spreadControl.slider.setBounds(1089, bottomY + 92, 32, 32);

    // Component transforms scale both bounds and position relative to the
    // parent's origin. Keep the native bounds untouched and apply the scale
    // exactly once, matching paint() as well as JUCE's inverse hit-testing.
    for (auto* child : getChildren())
        child->setTransform(juce::AffineTransform::scale(uiScale, uiScale));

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
    // The meter is painted in the native grid, so its repaint rectangle must
    // use the same single scale as paint() and the child components.
    repaint(juce::roundToInt(1120.0f * uiScale),
            juce::roundToInt(static_cast<float>(masterStripTop + 13) * uiScale),
            juce::roundToInt(25.0f * uiScale),
            juce::roundToInt(59.0f * uiScale));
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
    const int cellWidth = count >= 5 ? 42 : count == 4 ? 52 : 64;
    const int gap = count >= 5 ? 4 : count == 4 ? 6 : 12;
    const int totalWidth = count * cellWidth + (count - 1) * gap;
    int x = 188 + (232 - totalWidth) / 2;
    for (int index : order)
    {
        auto& control = envelopeControls[static_cast<size_t>(selectedEnvelope)][static_cast<size_t>(index)];
        if ((index == 1 && !showHold) || (index == 3 && !showSustain))
        {
            control.label.setVisible(false);
            control.slider.setVisible(false);
            continue;
        }
        // Keep all stage knobs and labels comfortably inside the 434x106
        // envelopePage bounds (right margin >= 14 px, bottom margin >= 14 px).
        placeControl(control, { x, 36, cellWidth, 56 }, false);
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
        const int y = 19 + (i - routePageOffset) * 22;
        routeSources[static_cast<size_t>(i)].setBounds(2, y, 92, 18);
        routeAmounts[static_cast<size_t>(i)].slider.setBounds(100, y - 2, 60, 22);
        routeAmounts[static_cast<size_t>(i)].label.setVisible(false);
        routeDestinations[static_cast<size_t>(i)].setBounds(166, y, 124, 18);
        routeRemove[static_cast<size_t>(i)].setBounds(294, y, 20, 18);
        routeSources[static_cast<size_t>(i)].setVisible(visible);
        routeDestinations[static_cast<size_t>(i)].setVisible(visible);
        routeAmounts[static_cast<size_t>(i)].slider.setVisible(visible);
        routeRemove[static_cast<size_t>(i)].setVisible(visible);
    }
    const bool hasMultiplePages = lastRouteCount > 4;
    const bool canGoPrevious = routePageOffset > 0;
    const bool canGoNext = routePageOffset + 4 < lastRouteCount;
    routePageLabel.setText(juce::String(routePageOffset + 1) + "-" + juce::String(juce::jmin(lastRouteCount, routePageOffset + 4))
                               + " / " + juce::String(lastRouteCount), juce::dontSendNotification);
    // The artwork shows only the "+" add button; the pager arrows appear
    // only when there is actually a second page of routes.
    previousRoutePage.setVisible(hasMultiplePages);
    nextRoutePage.setVisible(hasMultiplePages);
    routePageLabel.setVisible(hasMultiplePages);
    previousRoutePage.setEnabled(canGoPrevious);
    nextRoutePage.setEnabled(canGoNext);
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
    favoriteButton.setToggleState(static_cast<bool>(processor.parameters.state.getProperty("favorite", true)), juce::dontSendNotification);
    slotA.setToggleState(processor.getComparisonSlot() == 0, juce::dontSendNotification);
    slotB.setToggleState(processor.getComparisonSlot() == 1, juce::dontSendNotification);
    undoButton.setEnabled(processor.undoManager.canUndo());
    redoButton.setEnabled(processor.undoManager.canRedo());
}
void R6SynthEditor::showPresetBrowser()
{
    juce::PopupMenu menu;
    menu.addItem(1, "Browse files...");
    juce::PopupMenu factoryMenu;
    const auto& presets = r6::stockPresets();
    for (int i = 0; i < static_cast<int>(presets.size()); ++i)
        factoryMenu.addItem(10000 + i, presets[static_cast<size_t>(i)].name);
    menu.addSubMenu("Factory Presets", factoryMenu);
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
        else if (result >= 10000 && result - 10000 < static_cast<int>(r6::stockPresets().size())) safe->loadStockPreset(result - 10000);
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
    currentStockPreset = -1;
    processor.parameters.state.setProperty("presetName", file.getFileNameWithoutExtension(), nullptr);
    processor.parameters.state.setProperty("favorite", favorites->getBoolValue(file.getFullPathName(),
                                           static_cast<bool>(processor.parameters.state.getProperty("favorite", true))), nullptr);
    updatePresetDisplay();
}
void R6SynthEditor::loadStockPreset(int index)
{
    const auto& presets = r6::stockPresets();
    if (index < 0 || index >= static_cast<int>(presets.size())) return;
    const auto& preset = presets[static_cast<size_t>(index)];

    // Stock values are sparse deltas from the factory defaults: reset every
    // parameter first (exactly like INIT) so unlisted oscillators, envelopes
    // and mod rows never leak through from the previous patch.
    processor.undoManager.beginNewTransaction(preset.name);
    for (auto* parameter : processor.getParameters())
    {
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost(parameter->getDefaultValue());
        parameter->endChangeGesture();
    }

    int highestRoute = 0;
    for (const auto& [id, value] : preset.values)
    {
        jassert(processor.parameters.getParameter(id) != nullptr);
        setParameter(id, value);
        // "mod1_..." .. "mod8_...": make sure the row is active in the engine.
        if (juce::String(id).startsWith("mod"))
            highestRoute = juce::jmax(highestRoute, juce::String(id).substring(3, 4).getIntValue());
    }
    if (highestRoute > 0)
        setParameter("modrows", static_cast<float>(juce::jmax(4, highestRoute)));

    processor.parameters.state.setProperty("presetName", preset.name, nullptr);
    processor.parameters.state.setProperty("favorite", false, nullptr);
    currentPresetFile = juce::File();
    currentStockPreset = index;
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
    // With no file preset loaded, the stepper cycles the factory presets;
    // once a file preset is loaded it steps through that file's folder.
    if (currentPresetFile == juce::File())
    {
        const auto count = static_cast<int>(r6::stockPresets().size());
        if (count == 0) return;
        const int next = currentStockPreset < 0 ? (direction > 0 ? 0 : count - 1)
                                                : (currentStockPreset + direction + count) % count;
        loadStockPreset(next);
        return;
    }
    auto directory = currentPresetFile.getParentDirectory();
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
    currentStockPreset = 0; // INIT is the same patch as stock preset 0
    updatePresetDisplay();
}
void R6SynthEditor::switchSlot(int next)
{
    if (processor.switchComparison(next))
    {
        currentPresetFile = juce::File();
        currentStockPreset = -1;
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

    // Plot inset: the curve starts clear of the bezel (never glued to it).
    const auto plotLeft = area.getX() + 8.0f;
    const auto plotRight = area.getRight() - 6.0f;
    const auto plotTop = area.getY() + 6.0f;
    const auto plotBottom = area.getBottom() - 6.0f;

    // Blueprint grid, kept faint and even.
    g.setColour(juce::Colour(0xff7fd4ff).withAlpha(0.07f));
    for (int i = 1; i < 8; ++i)
    {
        const auto x = plotLeft + (plotRight - plotLeft) * static_cast<float>(i) / 8.0f;
        g.drawVerticalLine(x, plotTop, plotBottom);
    }
    for (int i = 1; i < 4; ++i)
    {
        const auto y = plotTop + (plotBottom - plotTop) * static_cast<float>(i) / 4.0f;
        g.drawHorizontalLine(y, plotLeft, plotRight);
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
    const auto x = [&](double time) { return plotLeft + static_cast<float>(time / total) * (plotRight - plotLeft); };
    const auto bottom = plotBottom, top = plotTop;
    const auto sustainY = bottom - static_cast<float>(mode == 1 ? 0.0 : sustain) * (bottom - top);

    juce::Path line;
    line.startNewSubPath(x(0), bottom);
    line.lineTo(x(attack), top);
    line.lineTo(x(attack + holdTime), top);
    // Exponential decay into the sustain plateau, as drawn in the artwork.
    const auto decayEnd = attack + holdTime + decay;
    for (int i = 1; i <= 16; ++i)
    {
        const auto f = static_cast<float>(i) / 16.0f;
        line.lineTo(x(attack + holdTime + decay * f),
                    sustainY + (top - sustainY) * std::pow(1.0f - f, 2.2f));
    }
    line.lineTo(x(decayEnd + sustainTime), sustainY);
    // Release eases into the floor, again following the artwork curve.
    for (int i = 1; i <= 16; ++i)
    {
        const auto f = static_cast<float>(i) / 16.0f;
        line.lineTo(x(decayEnd + sustainTime + release * f),
                    sustainY + (bottom - sustainY) * (1.0f - std::pow(1.0f - f, 2.0f)));
    }

    // Translucent amber area fill under the curve.
    juce::Path filled = line;
    filled.lineTo(x(total), bottom);
    filled.closeSubPath();
    auto fillGradient = juce::ColourGradient(goldBright.withAlpha(0.38f), 0.0f, top,
                                             goldBright.withAlpha(0.03f), 0.0f, bottom, false);
    g.setGradientFill(fillGradient);
    g.fillPath(filled);

    // Glowing gold stroke: wide soft halo, main line, hot core.
    g.setColour(goldBright.withAlpha(0.18f));
    g.strokePath(line, juce::PathStrokeType(5.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour(goldBright);
    g.strokePath(line, juce::PathStrokeType(2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour(goldPale);
    g.strokePath(line, juce::PathStrokeType(1.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Node dots at the stage corners: round gold nodes with a hot core.
    const juce::Point<float> nodes[] { { x(attack), top }, { x(attack + holdTime + decay), sustainY },
                                       { x(attack + holdTime + decay + sustainTime), sustainY } };
    for (const auto& node : nodes)
    {
        g.setColour(goldBright);
        g.fillEllipse(node.x - 3.2f, node.y - 3.2f, 6.4f, 6.4f);
        g.setColour(juce::Colours::black.withAlpha(0.5f));
        g.drawEllipse(node.x - 3.2f, node.y - 3.2f, 6.4f, 6.4f, 1.0f);
        g.setColour(juce::Colours::white);
        g.fillEllipse(node.x - 1.1f, node.y - 1.1f, 2.2f, 2.2f);
    }
}
