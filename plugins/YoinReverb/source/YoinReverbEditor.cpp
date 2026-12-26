#include "YoinReverbEditor.h"
#include "YoinReverbAssets.h"

#include <cmath>

namespace
{
// Woodblock / Washi palette harmonized with assets/background.png
const juce::Colour kInkDark       { 0xFF1A222E }; // Deep sumi-indigo ink
const juce::Colour kInkMuted      { 0xFF3E4A5C }; // Faded indigo ink
const juce::Colour kIndigoTrack   { 0xFF28425E }; // Bokashi track fill
const juce::Colour kParchmentLite { 0xFFEFE4CC }; // Warm highlight over dark cedar/indigo
const juce::Colour kParchmentMid  { 0xFFD9C9A8 }; // Subtle recessed backing
const juce::Colour kVermilion     { 0xFFB83E2E }; // Hanafuda Card A seal accent
const juce::Colour kGoldSeal      { 0xFFC48E33 }; // Hanafuda Card B seal accent
const juce::Colour kSilverLight   { 0xFFE4E6E8 };
const juce::Colour kSilverMid     { 0xFFB2B8BE };
const juce::Colour kSilverDark    { 0xFF4A5058 };

// Exact vertical/horizontal crop coordinates inside assets/twelve_cards.png (2268x279)
constexpr int kCardSrcX0   = 25;
constexpr int kCardSrcStep = 186;
constexpr int kCardSrcY    = 9;
constexpr int kCardSrcW    = 171;
constexpr int kCardSrcH    = 264;

void drawRoundedKnobBody(juce::Graphics& g, juce::Rectangle<float> bounds, float angleRad,
                         bool isMini, bool hovered)
{
    const auto centre = bounds.getCentre();
    const float radius = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.5f - (isMini ? 2.5f : 4.0f);
    if (radius <= 2.0f)
        return;

    // Subtle indigo wash halo matching layout.png
    juce::ColourGradient halo(
        kIndigoTrack.withAlpha(hovered ? 0.30f : 0.18f), centre.x + 1.5f, centre.y + 2.5f,
        juce::Colours::transparentBlack, centre.x + radius * 1.45f, centre.y + radius * 1.45f, true);
    g.setGradientFill(halo);
    g.fillEllipse(centre.x - radius * 1.28f, centre.y - radius * 1.28f, radius * 2.56f, radius * 2.56f);

    // Soft cast shadow on washi paper
    g.setColour(juce::Colour(0x6610151C));
    g.fillEllipse(centre.x - radius + 1.5f, centre.y - radius + 2.8f, radius * 2.0f, radius * 2.0f);

    // Outer chamfered obsidian rim
    juce::ColourGradient rim(
        juce::Colour(0xFF404854), centre.x - radius * 0.6f, centre.y - radius * 0.7f,
        juce::Colour(0xFF0D1116), centre.x + radius * 0.7f, centre.y + radius * 0.8f, true);
    g.setGradientFill(rim);
    g.fillEllipse(centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f);

    // Inner matte black cap
    const float capR = radius * 0.82f;
    juce::ColourGradient cap(
        juce::Colour(0xFF282E38), centre.x - capR * 0.5f, centre.y - capR * 0.55f,
        juce::Colour(0xFF101318), centre.x + capR * 0.6f, centre.y + capR * 0.7f, true);
    g.setGradientFill(cap);
    g.fillEllipse(centre.x - capR, centre.y - capR, capR * 2.0f, capR * 2.0f);

    // Crisp rim line
    g.setColour(hovered ? kParchmentLite.withAlpha(0.55f) : juce::Colour(0xFF555E6B).withAlpha(0.45f));
    g.drawEllipse(centre.x - capR, centre.y - capR, capR * 2.0f, capR * 2.0f, 0.9f);

    // Crisp ivory indicator needle
    const float sinA = std::sin(angleRad);
    const float cosA = -std::cos(angleRad);
    const float r0 = capR * (isMini ? 0.25f : 0.34f);
    const float r1 = capR * 0.93f;
    g.setColour(kParchmentLite);
    g.drawLine(centre.x + sinA * r0, centre.y + cosA * r0,
               centre.x + sinA * r1, centre.y + cosA * r1,
               isMini ? 1.8f : 2.3f);
}

void drawSilverFaderThumb(juce::Graphics& g, float cx, float cy, float w, float h)
{
    const juce::Rectangle<float> r(cx - w * 0.5f, cy - h * 0.5f, w, h);
    g.setColour(juce::Colour(0x5510141A));
    g.fillRoundedRectangle(r.translated(1.0f, 1.8f), 2.5f);

    juce::ColourGradient metal(
        kSilverLight, r.getX(), r.getY(),
        kSilverDark, r.getX(), r.getBottom(), false);
    g.setGradientFill(metal);
    g.fillRoundedRectangle(r, 2.5f);

    // Central highlight band & tactile ridges matching layout.png
    g.setColour(kSilverMid.withAlpha(0.75f));
    g.fillRect(r.reduced(2.0f, h * 0.32f));

    g.setColour(kInkDark.withAlpha(0.80f));
    g.drawRoundedRectangle(r, 2.5f, 1.0f);
    for (int i = -1; i <= 1; ++i)
    {
        const float lx = cx + static_cast<float>(i) * (w * 0.24f);
        g.setColour(i == 0 ? kInkDark.withAlpha(0.7f) : kSilverDark.withAlpha(0.65f));
        g.drawVerticalLine(static_cast<int>(std::round(lx)), r.getY() + 3.0f, r.getBottom() - 3.0f);
    }
}

void drawHandRuledLine(juce::Graphics& g, float x1, float y1, float x2, float y2, juce::Colour c, float w = 1.0f)
{
    g.setColour(c);
    g.drawLine(x1, y1, x2, y2, w);
}
} // namespace

//==============================================================================
class YoinReverbEditor::WashiLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    WashiLookAndFeel()
    {
        setColour(juce::PopupMenu::backgroundColourId, juce::Colour(0xFFEDE1C5));
        setColour(juce::PopupMenu::textColourId, kInkDark);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, kIndigoTrack);
        setColour(juce::PopupMenu::highlightedTextColourId, kParchmentLite);
    }

    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPosProportional, float rotaryStartAngle,
                          float rotaryEndAngle, juce::Slider& slider) override
    {
        const auto bounds = juce::Rectangle<int>(x, y, width, height).toFloat();
        const float angle = rotaryStartAngle + sliderPosProportional * (rotaryEndAngle - rotaryStartAngle);
        const bool isMini = (juce::jmin(width, height) <= 44);

        // Subtle outer calibration arc on larger knobs
        if (!isMini)
        {
            const auto c = bounds.getCentre();
            const float arcR = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.5f - 1.5f;
            juce::Path bgArc;
            bgArc.addCentredArc(c.x, c.y, arcR, arcR, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
            g.setColour(kInkDark.withAlpha(0.28f));
            g.strokePath(bgArc, juce::PathStrokeType(1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            if (sliderPosProportional > 0.005f)
            {
                juce::Path valArc;
                valArc.addCentredArc(c.x, c.y, arcR, arcR, 0.0f, rotaryStartAngle, angle, true);
                g.setColour(kIndigoTrack.withAlpha(0.85f));
                g.strokePath(valArc, juce::PathStrokeType(1.9f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
        }

        drawRoundedKnobBody(g, bounds, angle, isMini, slider.isMouseOverOrDragging());
    }

    void drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPos, float, float, juce::Slider::SliderStyle, juce::Slider&) override
    {
        const float cy = static_cast<float>(y) + static_cast<float>(height) * 0.5f;
        const float trackX = static_cast<float>(x) + 4.0f;
        const float trackW = static_cast<float>(width) - 8.0f;
        const float trackH = (height <= 22) ? 4.5f : 6.0f;
        const juce::Rectangle<float> track(trackX, cy - trackH * 0.5f, trackW, trackH);

        // Recessed slate track with bokashi indigo active fill
        g.setColour(juce::Colour(0xFF9EA6AC).withAlpha(0.82f));
        g.fillRoundedRectangle(track, trackH * 0.5f);

        const float fillW = juce::jlimit(0.0f, trackW, sliderPos - trackX);
        if (fillW > 0.5f)
        {
            juce::ColourGradient grad(kInkDark, trackX, cy, kIndigoTrack.brighter(0.2f), trackX + fillW, cy, false);
            g.setGradientFill(grad);
            g.fillRoundedRectangle(trackX, track.getY(), fillW, trackH, trackH * 0.5f);
        }

        g.setColour(kInkDark.withAlpha(0.55f));
        g.drawRoundedRectangle(track, trackH * 0.5f, 0.9f);

        const float thumbW = (height <= 22) ? 14.0f : 18.0f;
        const float thumbH = (height <= 22) ? 17.0f : 20.0f;
        const float clampedCx = juce::jlimit(trackX + thumbW * 0.3f, track.getRight() - thumbW * 0.3f, sliderPos);
        drawSilverFaderThumb(g, clampedCx, cy, thumbW, thumbH);
    }
};

//==============================================================================
// Host-automation & right-click context-menu aware rotary knob
class YoinReverbEditor::ParamKnob final : public juce::Slider
{
public:
    ParamKnob(YoinReverbEditor& owner, juce::RangedAudioParameter& parameter,
              juce::String shortLabel, bool centerLabelOverlay)
        : juce::Slider(juce::Slider::RotaryVerticalDrag, juce::Slider::NoTextBox),
          editor(owner),
          param(parameter),
          label(std::move(shortLabel)),
          overlayText(centerLabelOverlay)
    {
        setRange(0.0, 1.0, 0.0);
        setRotaryParameters(juce::MathConstants<float>::pi * 1.25f,
                            juce::MathConstants<float>::pi * 2.75f, true);
        setMouseDragSensitivity(135);
        setScrollWheelEnabled(true);
        setDoubleClickReturnValue(true, static_cast<double>(param.getDefaultValue()));
        setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);

        onDragStart = [this]
        {
            isDragging = true;
            param.beginChangeGesture();
        };
        onValueChange = [this]
        {
            if (!isSyncing)
            {
                if (!isDragging)
                    param.beginChangeGesture();
                param.setValueNotifyingHost(static_cast<float>(getValue()));
                if (!isDragging)
                    param.endChangeGesture();
            }
            editor.setHoverReadout(param.getName(24) + ": " + param.getCurrentValueAsText());
            repaint();
        };
        onDragEnd = [this]
        {
            if (isDragging)
            {
                param.endChangeGesture();
                isDragging = false;
            }
        };
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            editor.showContextMenuForParameter(param, *this);
            return;
        }
        juce::Slider::mouseDown(e);
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            return;
        param.beginChangeGesture();
        param.setValueNotifyingHost(param.getDefaultValue());
        param.endChangeGesture();
        setValue(static_cast<double>(param.getDefaultValue()), juce::dontSendNotification);
        editor.setHoverReadout(param.getName(24) + ": " + param.getCurrentValueAsText());
        repaint();
    }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        if (std::abs(wheel.deltaY) <= 0.0f)
            return;
        const float step = wheel.deltaY * (e.mods.isShiftDown() ? 0.03f : 0.12f);
        const float next = juce::jlimit(0.0f, 1.0f, param.getValue() + step);
        param.beginChangeGesture();
        param.setValueNotifyingHost(next);
        param.endChangeGesture();
        setValue(static_cast<double>(next), juce::dontSendNotification);
        editor.setHoverReadout(param.getName(24) + ": " + param.getCurrentValueAsText());
        repaint();
    }

    void mouseEnter(const juce::MouseEvent&) override
    {
        editor.setHoverReadout(param.getName(24) + ": " + param.getCurrentValueAsText());
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        juce::Slider::paint(g);
        if (overlayText && label.isNotEmpty())
        {
            // Matches Panel II layout.png: crisp parchment pill tag centered over the knob
            const auto pill = getLocalBounds().toFloat().withSizeKeepingCentre(
                static_cast<float>(juce::jmin(getWidth() - 8, 52)), 16.0f);
            g.setColour(juce::Colour(0xE8EDE2CB));
            g.fillRoundedRectangle(pill, 2.0f);
            g.setColour(kInkDark.withAlpha(0.28f));
            g.drawRoundedRectangle(pill, 2.0f, 0.7f);
            g.setColour(kInkDark);
            g.setFont(juce::Font(juce::FontOptions().withHeight(11.0f).withStyle("Bold")));
            g.drawFittedText(label, pill.toNearestInt(), juce::Justification::centred, 1);
        }
    }

    void syncFromParam()
    {
        if (isDragging)
            return;
        const double pv = static_cast<double>(param.getValue());
        if (std::abs(getValue() - pv) > 1e-4)
        {
            isSyncing = true;
            setValue(pv, juce::dontSendNotification);
            isSyncing = false;
        }
    }

    juce::String getReadout() const { return param.getCurrentValueAsText(); }

private:
    YoinReverbEditor& editor;
    juce::RangedAudioParameter& param;
    juce::String label;
    bool overlayText = false;
    bool isDragging = false;
    bool isSyncing = false;
};

//==============================================================================
// Host-automation & right-click context-menu aware horizontal slider
class YoinReverbEditor::ParamSlider final : public juce::Slider
{
public:
    ParamSlider(YoinReverbEditor& owner, juce::RangedAudioParameter& parameter)
        : juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox),
          editor(owner),
          param(parameter)
    {
        setRange(0.0, 1.0, 0.0);
        setScrollWheelEnabled(true);
        setDoubleClickReturnValue(true, static_cast<double>(param.getDefaultValue()));
        setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);

        onDragStart = [this]
        {
            isDragging = true;
            param.beginChangeGesture();
        };
        onValueChange = [this]
        {
            if (!isSyncing)
            {
                if (!isDragging)
                    param.beginChangeGesture();
                param.setValueNotifyingHost(static_cast<float>(getValue()));
                if (!isDragging)
                    param.endChangeGesture();
            }
            editor.setHoverReadout(param.getName(24) + ": " + param.getCurrentValueAsText());
        };
        onDragEnd = [this]
        {
            if (isDragging)
            {
                param.endChangeGesture();
                isDragging = false;
            }
        };
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            editor.showContextMenuForParameter(param, *this);
            return;
        }
        juce::Slider::mouseDown(e);
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            return;
        param.beginChangeGesture();
        param.setValueNotifyingHost(param.getDefaultValue());
        param.endChangeGesture();
        setValue(static_cast<double>(param.getDefaultValue()), juce::dontSendNotification);
        editor.setHoverReadout(param.getName(24) + ": " + param.getCurrentValueAsText());
    }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        if (std::abs(wheel.deltaY) <= 0.0f)
            return;
        const float step = wheel.deltaY * (e.mods.isShiftDown() ? 0.03f : 0.10f);
        const float next = juce::jlimit(0.0f, 1.0f, param.getValue() + step);
        param.beginChangeGesture();
        param.setValueNotifyingHost(next);
        param.endChangeGesture();
        setValue(static_cast<double>(next), juce::dontSendNotification);
        editor.setHoverReadout(param.getName(24) + ": " + param.getCurrentValueAsText());
    }

    void mouseEnter(const juce::MouseEvent&) override
    {
        editor.setHoverReadout(param.getName(24) + ": " + param.getCurrentValueAsText());
    }

    void syncFromParam()
    {
        if (isDragging)
            return;
        const double pv = static_cast<double>(param.getValue());
        if (std::abs(getValue() - pv) > 1e-4)
        {
            isSyncing = true;
            setValue(pv, juce::dontSendNotification);
            isSyncing = false;
        }
    }

private:
    YoinReverbEditor& editor;
    juce::RangedAudioParameter& param;
    bool isDragging = false;
    bool isSyncing = false;
};

//==============================================================================
// Live topology-reactive 16-hexagon FDN scattering lattice matching the active
// Hanafuda card(s), exact delay-line ratios, Givens orthogonal cross-feed pairs,
// spectral damping tint, and per-line live audio energy.
class YoinReverbEditor::FdnHexVisualizer final : public juce::Component
{
public:
    FdnHexVisualizer(PluginProcessor& processor,
                     const std::array<float, PluginProcessor::kNumFdnLines>& levels)
        : proc(processor), energies(levels)
    {
        setInterceptsMouseClicks(false, false);
    }

    void paint(juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat();
        const auto topo = proc.getCardTopologySnapshot();

        const float frameBottom = bounds.getBottom() - 32.0f;
        const juce::Rectangle<float> frame(bounds.getX() + 1.0f, bounds.getY() + 2.0f,
                                           bounds.getWidth() - 2.0f, frameBottom - bounds.getY() - 2.0f);

        // Subtle ink wash backdrop tint reflecting card high-frequency openness/darkness
        const float darkNorm = juce::jlimit(0.0f, 1.0f, static_cast<float>((topo.dampHighOffset + 0.25) / 0.60));
        const float warmNorm = juce::jlimit(0.0f, 1.0f, static_cast<float>((0.15 - topo.dampLowOffset) / 0.30));
        const auto cardTint = juce::Colour(0xFFC5CFD8)   // Crisp pale frost-slate (Jan Matsu)
                                .interpolatedWith(kGoldSeal.brighter(0.25f), warmNorm * 0.32f)
                                .interpolatedWith(kIndigoTrack.darker(0.25f), darkNorm * 0.55f);

        g.setColour(cardTint.withAlpha(0.14f + darkNorm * 0.08f));
        g.fillRoundedRectangle(frame, 3.0f);
        g.setColour(kInkDark.withAlpha(0.28f));
        g.drawRoundedRectangle(frame, 3.0f, 0.9f);

        // Spatial expansion driven directly by card delayScale (0.68x tight Jan -> 1.35x vast Aug)
        const float spread = juce::jlimit(0.76f, 1.06f, static_cast<float>(0.68 + (topo.delayScale - 0.65) * 0.52));
        const float baseCellW = (frame.getWidth() - 10.0f) / 4.0f;
        const float baseCellH = (frame.getHeight() - 10.0f) / 4.0f;
        const float cellW = baseCellW * spread;
        const float cellH = baseCellH * spread;
        const float baseHexR = juce::jmin(baseCellW, baseCellH) * 0.42f;
        const auto gridCentre = frame.getCentre();
        const float originX = gridCentre.x - cellW * 1.5f;
        const float originY = gridCentre.y - cellH * 1.5f;

        const float mix = juce::jlimit(0.0f, 1.0f, static_cast<float>(topo.matrixMix));
        const float theta = mix * (juce::MathConstants<float>::pi * 0.5f);

        // Compute exact per-node position shifted subtly by lineRatios[i] (clamped inside frame)
        std::array<juce::Point<float>, PluginProcessor::kNumFdnLines> centres {};
        std::array<float, PluginProcessor::kNumFdnLines> hexRadii {};
        for (int row = 0; row < 4; ++row)
        {
            for (int col = 0; col < 4; ++col)
            {
                const int idx = row * 4 + col;
                const float ratio = static_cast<float>(topo.lineRatios[static_cast<size_t>(idx)]);
                const float ratioDelta = juce::jlimit(-0.22f, 0.26f, ratio - 1.0f);

                const float r = juce::jlimit(baseHexR * 0.56f, baseHexR * 1.10f,
                                             baseHexR * (0.76f + 0.18f * static_cast<float>(topo.delayScale) * ratio - 0.08f)
                                             + ratioDelta * 12.0f);
                hexRadii[static_cast<size_t>(idx)] = r;

                float px = originX + static_cast<float>(col) * cellW;
                float py = originY + static_cast<float>(row) * cellH;
                // Push longer delay nodes outward from centre along their radial vector
                const float dx = px - gridCentre.x;
                const float dy = py - gridCentre.y;
                const float radialPull = 1.0f + ratioDelta * 0.42f;
                px = juce::jlimit(frame.getX() + r + 2.0f, frame.getRight() - r - 2.0f, gridCentre.x + dx * radialPull);
                py = juce::jlimit(frame.getY() + r + 2.0f, frame.getBottom() - r - 2.0f, gridCentre.y + dy * radialPull);
                centres[static_cast<size_t>(idx)] = { px, py };
            }
        }

        // 1. Base FWHT orthogonal butterfly connections (dim slightly as Givens cross-feed takes over)
        g.setColour(kIndigoTrack.withAlpha(0.32f * (1.0f - mix * 0.55f)));
        for (int row = 0; row < 4; ++row)
        {
            for (int col = 0; col < 4; ++col)
            {
                const auto p = centres[static_cast<size_t>(row * 4 + col)];
                if (col + 1 < 4)
                    g.drawLine(p.x, p.y, centres[static_cast<size_t>(row * 4 + col + 1)].x, p.y, 0.8f);
                if (row + 1 < 4)
                    g.drawLine(p.x, p.y, p.x, centres[static_cast<size_t>((row + 1) * 4 + col)].y, 0.8f);
            }
        }

        // 2. ACTUAL Givens Stage 1 cross-feed pairs (i <-> kPermIdx[i], i = 0,2,4,...,14)
        if (mix > 0.01f)
        {
            const float s1 = std::sin(theta);
            for (int i = 0; i < PluginProcessor::kNumFdnLines; i += 2)
            {
                const int j = PluginProcessor::getFdnScatterPair(i);
                if (i == j)
                    continue;
                const auto p = centres[static_cast<size_t>(i)];
                const auto q = centres[static_cast<size_t>(j)];
                const float pairEnergy = juce::jmax(energies[static_cast<size_t>(i)],
                                                    energies[static_cast<size_t>(j)]);
                const float alpha = juce::jlimit(0.12f, 0.90f, s1 * (0.36f + pairEnergy * 0.50f));
                g.setColour(kVermilion.withAlpha(alpha));
                juce::Path arc;
                arc.startNewSubPath(p);
                const auto mid = (p + q) * 0.5f;
                const auto perp = juce::Point<float>(-(q.y - p.y), q.x - p.x) * (0.14f * s1);
                arc.quadraticTo(mid + perp, q);
                g.strokePath(arc, juce::PathStrokeType(0.95f + pairEnergy * 0.9f));
            }

            // 3. ACTUAL Givens Stage 2 half-swap couplings (i <-> i + 8)
            const float s2 = std::sin(theta * 0.73f);
            for (int i = 0; i < 8; ++i)
            {
                const auto p = centres[static_cast<size_t>(i)];
                const auto q = centres[static_cast<size_t>(i + 8)];
                const float pairEnergy = juce::jmax(energies[static_cast<size_t>(i)],
                                                    energies[static_cast<size_t>(i + 8)]);
                g.setColour(kGoldSeal.withAlpha(juce::jlimit(0.08f, 0.65f, s2 * (0.28f + pairEnergy * 0.35f))));
                g.drawLine(p.x, p.y, q.x, q.y, 0.7f + pairEnergy * 0.6f);
            }
        }

        // 4. Draw the 16 individual FDN hexagons (rotated slightly by matrixMix & sized by lineRatios[i])
        const float hexTwist = (juce::MathConstants<float>::pi / 6.0f) + mix * 0.26f;
        for (int i = 0; i < PluginProcessor::kNumFdnLines; ++i)
        {
            const auto c = centres[static_cast<size_t>(i)];
            const float r = hexRadii[static_cast<size_t>(i)];
            const float lvl = juce::jlimit(0.0f, 1.0f, energies[static_cast<size_t>(i)]);
            const float ratio = static_cast<float>(topo.lineRatios[static_cast<size_t>(i)]);
            const float ratioNorm = juce::jlimit(0.0f, 1.0f, (ratio - 0.78f) / 0.48f);

            juce::Path hex;
            for (int v = 0; v < 6; ++v)
            {
                const float a = hexTwist + static_cast<float>(v) * (juce::MathConstants<float>::twoPi / 6.0f);
                const float px = c.x + std::cos(a) * r;
                const float py = c.y + std::sin(a) * r;
                if (v == 0) hex.startNewSubPath(px, py);
                else        hex.lineTo(px, py);
            }
            hex.closeSubPath();

            // Fill reflects card spectral tone + individual line delay ratio + live audio pulse
            const auto baseHexFill = cardTint.interpolatedWith(kIndigoTrack, ratioNorm * 0.45f)
                                             .interpolatedWith(kGoldSeal, lvl * 0.70f);
            g.setColour(baseHexFill.withAlpha(0.24f + ratioNorm * 0.16f + lvl * 0.42f));
            g.fillPath(hex);

            const auto strokeCol = kInkDark.interpolatedWith(kVermilion, mix * 0.28f + lvl * 0.45f);
            g.setColour(strokeCol.withAlpha(0.70f + lvl * 0.25f));
            g.strokePath(hex, juce::PathStrokeType(0.95f + lvl * 0.5f));

            const float dotR = 1.5f + ratioNorm * 0.7f + lvl * 2.0f;
            g.setColour(lvl > 0.28f ? kVermilion : (mix > 0.5f ? kGoldSeal.darker(0.3f) : kInkDark));
            g.fillEllipse(c.x - dotR, c.y - dotR, dotR * 2.0f, dotR * 2.0f);
        }

        // Caption + live topology readout
        g.setColour(kInkDark);
        g.setFont(juce::Font(juce::FontOptions().withHeight(11.5f).withStyle("Bold")));
        g.drawText("FDN x 16", static_cast<int>(bounds.getX()), static_cast<int>(frameBottom + 2.0f),
                   static_cast<int>(bounds.getWidth()), 15, juce::Justification::centred, false);

        const juce::String mixText = (mix <= 0.01f)
            ? ("FWHT  " + juce::String(topo.delayScale, 2) + "x")
            : ("GIVENS " + juce::String(static_cast<int>(std::round(mix * 100.0f))) + "%  "
               + juce::String(topo.delayScale, 2) + "x");
        g.setColour(kInkMuted);
        g.setFont(juce::Font(juce::FontOptions().withHeight(9.5f)));
        g.drawText(mixText, static_cast<int>(bounds.getX()), static_cast<int>(frameBottom + 16.0f),
                   static_cast<int>(bounds.getWidth()), 13, juce::Justification::centred, false);
    }

private:
    PluginProcessor& proc;
    const std::array<float, PluginProcessor::kNumFdnLines>& energies;
};

//==============================================================================
// Interactive strip of the exact 12 Hanafuda cards from assets/12cards.png
class YoinReverbEditor::CardStrip final : public juce::Component
{
public:
    CardStrip(YoinReverbEditor& owner, PluginProcessor& processor,
              const std::array<juce::Image, PluginProcessor::kNumCards>& images)
        : editor(owner), proc(processor), cards(images)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    int cardIndexAt(int x) const noexcept
    {
        if (getWidth() <= 0)
            return -1;
        const float slotW = static_cast<float>(getWidth()) / static_cast<float>(PluginProcessor::kNumCards);
        const int idx = static_cast<int>(static_cast<float>(x) / slotW);
        return (idx >= 0 && idx < PluginProcessor::kNumCards) ? idx : -1;
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        const int idx = cardIndexAt(e.x);
        if (idx < 0)
            return;

        if (e.mods.isPopupMenu())
        {
            editor.showCardContextMenu(idx, *this);
            return;
        }

        const bool pickB = e.mods.isShiftDown();
        auto* targetParam = pickB ? proc.getCardBParam() : proc.getCardAParam();
        if (targetParam != nullptr)
        {
            targetParam->beginChangeGesture();
            targetParam->setValueNotifyingHost(targetParam->convertTo0to1(static_cast<float>(idx)));
            targetParam->endChangeGesture();
        }
        // Selecting Card B while morph is at 0% would have zero audible effect; auto-blend to 50%.
        if (pickB && proc.getCardMorphParam() != nullptr && proc.getCardMorphParam()->get() <= 0.5f)
        {
            auto* morphParam = proc.getCardMorphParam();
            morphParam->beginChangeGesture();
            morphParam->setValueNotifyingHost(0.5f);
            morphParam->endChangeGesture();
        }
        editor.syncAllControls();
        if (editor.fdnVisualizer != nullptr)
            editor.fdnVisualizer->repaint();
        editor.repaint(kBottomBarRect);
        repaint();
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        const int idx = cardIndexAt(e.x);
        if (idx != hoveredCard)
        {
            hoveredCard = idx;
            editor.setHoveredCard(idx);
            if (idx >= 0)
                editor.setHoverReadout("Click = Card A  |  Shift+Click / R-Click = Card B");
            repaint();
        }
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        hoveredCard = -1;
        editor.setHoveredCard(-1);
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        const int activeA = proc.getCardAParam() != nullptr ? proc.getCardAParam()->getIndex() : 0;
        const int activeB = proc.getCardBParam() != nullptr ? proc.getCardBParam()->getIndex() : 7;
        const float morph = proc.getCardMorphParam() != nullptr ? proc.getCardMorphParam()->get() * 0.01f : 0.0f;

        const float slotW = static_cast<float>(getWidth()) / static_cast<float>(PluginProcessor::kNumCards);
        const float h = static_cast<float>(getHeight());

        for (int i = 0; i < PluginProcessor::kNumCards; ++i)
        {
            const bool isA = (i == activeA);
            const bool isB = (i == activeB && morph > 0.005f);
            const bool isBStandby = (i == activeB && morph <= 0.005f);
            const bool isHov = (i == hoveredCard);

            const float padX = 2.0f;
            const float padTop = (isA || isB) ? 1.5f : (isHov ? 2.5f : 5.0f);
            const float padBot = (isA || isB) ? 1.5f : 3.0f;
            const juce::Rectangle<float> dst(static_cast<float>(i) * slotW + padX, padTop,
                                             slotW - padX * 2.0f, h - padTop - padBot);

            const auto& img = cards[static_cast<size_t>(i)];
            if (img.isValid())
            {
                // CRITICAL: reset Graphics opacity before EVERY drawImage()!
                // JUCE multiplies image alpha by the previous setColour() alpha; leaving
                // a translucent overlay colour active fades every subsequent card.
                g.setOpacity(1.0f);
                g.drawImage(img, dst, juce::RectanglePlacement::centred | juce::RectanglePlacement::onlyReduceInSize);
            }

            if (isA)
            {
                g.setColour(kVermilion);
                g.drawRect(dst.expanded(0.5f), 2.2f);
                drawSealTag(g, dst.getX() + 2.0f, dst.getY() + 2.0f, "A", kVermilion);
            }
            else if (isB)
            {
                g.setColour(kGoldSeal);
                g.drawRect(dst.expanded(0.5f), 2.2f);
                drawSealTag(g, dst.getRight() - 15.0f, dst.getY() + 2.0f, "B", kGoldSeal);
            }
            else if (isBStandby)
            {
                g.setColour(kGoldSeal.withAlpha(0.75f));
                g.drawRect(dst, 1.3f);
                drawSealTag(g, dst.getRight() - 15.0f, dst.getY() + 2.0f, "B", kGoldSeal.withAlpha(0.75f));
            }
            else if (isHov)
            {
                g.setColour(kIndigoTrack.withAlpha(0.90f));
                g.drawRect(dst, 1.8f);
            }
        }
    }

private:
    static void drawSealTag(juce::Graphics& g, float x, float y, const char* letter, juce::Colour fill)
    {
        const juce::Rectangle<float> tag(x, y, 13.0f, 13.0f);
        g.setColour(fill);
        g.fillRoundedRectangle(tag, 2.0f);
        g.setColour(kParchmentLite);
        g.setFont(juce::Font(juce::FontOptions().withHeight(9.5f).withStyle("Bold")));
        g.drawText(letter, tag.toNearestInt(), juce::Justification::centred, false);
    }

    YoinReverbEditor& editor;
    PluginProcessor& proc;
    const std::array<juce::Image, PluginProcessor::kNumCards>& cards;
    int hoveredCard = -1;
};

//==============================================================================
YoinReverbEditor::YoinReverbEditor(PluginProcessor& processor)
    : BasePluginEditor(processor, CustomPanel {}),
      proc(processor),
      washiLnf(std::make_unique<WashiLookAndFeel>())
{
    // Load exact user-provided artwork from embedded binary data
    backgroundImage = juce::ImageCache::getFromMemory(
        YoinReverbAssets::background_png, YoinReverbAssets::background_pngSize);

    const auto fullCards = juce::ImageCache::getFromMemory(
        YoinReverbAssets::twelve_cards_png, YoinReverbAssets::twelve_cards_pngSize);

    if (fullCards.isValid())
    {
        for (int i = 0; i < PluginProcessor::kNumCards; ++i)
        {
            const juce::Rectangle<int> src(kCardSrcX0 + i * kCardSrcStep, kCardSrcY, kCardSrcW, kCardSrcH);
            cardImages[static_cast<size_t>(i)] = fullCards.getClippedImage(src);
        }
    }

    auto makeKnob = [this](juce::RangedAudioParameter* p, const juce::String& shortName, bool overlay)
    {
        auto k = std::make_unique<ParamKnob>(*this, *p, shortName, overlay);
        k->setLookAndFeel(washiLnf.get());
        addAndMakeVisible(*k);
        return k;
    };

    auto makeSlider = [this](juce::RangedAudioParameter* p)
    {
        auto s = std::make_unique<ParamSlider>(*this, *p);
        s->setLookAndFeel(washiLnf.get());
        addAndMakeVisible(*s);
        return s;
    };

    // Panel I: The Registration Notch
    preDelayKnob   = makeKnob(proc.getPreDelayParam(),   "PRE-DELAY",   false);
    earlyLevelKnob = makeKnob(proc.getEarlyLevelParam(), "EARLY LEVEL", false);
    edgeSoftSlider = makeSlider(proc.getEarlyEdgeParam());

    // Panel II: Bokashi in Code (labels sit cleanly ABOVE each knob, never on top)
    washKnob  = makeKnob(proc.getWashParam(),  "WASH",  false);
    decayKnob = makeKnob(proc.getDecayParam(), "DECAY", false);
    sizeKnob  = makeKnob(proc.getSizeParam(),  "SIZE",  false);
    fdnVisualizer = std::make_unique<FdnHexVisualizer>(proc, fdnLevels);
    addAndMakeVisible(*fdnVisualizer);

    // Panel III: Absorbency of Paper
    dampHighSlider = makeSlider(proc.getDampHighParam());
    dampMidSlider  = makeSlider(proc.getDampMidParam());
    dampLowSlider  = makeSlider(proc.getDampLowParam());
    harmonicsKnob  = makeKnob(proc.getHarmonicsParam(), "harmonics", false);
    modDepthKnob   = makeKnob(proc.getModDepthParam(),  "DEPTH",     false);
    modRateKnob    = makeKnob(proc.getModRateParam(),   "RATE",      false);
    dryKnob        = makeKnob(proc.getDryParam(),       "DRY",       false);
    wetKnob        = makeKnob(proc.getWetParam(),       "WET",       false);

    // Bottom Strip: The Twelve Cards
    cardStrip = std::make_unique<CardStrip>(*this, proc, cardImages);
    addAndMakeVisible(*cardStrip);
    cardMorphSlider = makeSlider(proc.getCardMorphParam());

    setSize(kCanvasWidth, kCanvasHeight);
    resized();
}

YoinReverbEditor::~YoinReverbEditor()
{
    juce::PopupMenu::dismissAllActiveMenus();
    for (auto* c : { static_cast<juce::Slider*>(preDelayKnob.get()),
                     static_cast<juce::Slider*>(earlyLevelKnob.get()),
                     static_cast<juce::Slider*>(edgeSoftSlider.get()),
                     static_cast<juce::Slider*>(washKnob.get()),
                     static_cast<juce::Slider*>(decayKnob.get()),
                     static_cast<juce::Slider*>(sizeKnob.get()),
                     static_cast<juce::Slider*>(dampHighSlider.get()),
                     static_cast<juce::Slider*>(dampMidSlider.get()),
                     static_cast<juce::Slider*>(dampLowSlider.get()),
                     static_cast<juce::Slider*>(harmonicsKnob.get()),
                     static_cast<juce::Slider*>(modDepthKnob.get()),
                     static_cast<juce::Slider*>(modRateKnob.get()),
                     static_cast<juce::Slider*>(dryKnob.get()),
                     static_cast<juce::Slider*>(wetKnob.get()),
                     static_cast<juce::Slider*>(cardMorphSlider.get()) })
    {
        if (c != nullptr)
            c->setLookAndFeel(nullptr);
    }
}

void YoinReverbEditor::setHoverReadout(const juce::String& text)
{
    if (hoverStatus != text)
    {
        hoverStatus = text;
        repaint(kBottomBarRect);
    }
}

void YoinReverbEditor::setHoveredCard(int cardIndex)
{
    if (hoveredCardIndex != cardIndex)
    {
        hoveredCardIndex = cardIndex;
        if (cardIndex < 0)
            hoverStatus.clear();
        repaint(kBottomBarRect);
    }
}

void YoinReverbEditor::showCardContextMenu(int cardIndex, juce::Component& target)
{
    auto* cardAParam = proc.getCardAParam();
    auto* cardBParam = proc.getCardBParam();
    if (cardAParam == nullptr || cardBParam == nullptr)
        return;

    juce::PopupMenu menu;
    menu.setLookAndFeel(washiLnf.get());
    const auto cardName = PluginProcessor::getCardDisplayName(cardIndex);
    menu.addItem(1, "Set Card A (Primary): " + cardName, true, cardAParam->getIndex() == cardIndex);
    menu.addItem(2, "Set Card B (Collage Blend): " + cardName, true, cardBParam->getIndex() == cardIndex);
    menu.addSeparator();
    menu.addItem(3, "DAW Automation / Context Menu (Card A)...");

    juce::Component::SafePointer<YoinReverbEditor> safeThis(this);
    juce::Component::SafePointer<juce::Component> safeTarget(&target);
    menu.showMenuAsync(
        juce::PopupMenu::Options().withTargetComponent(&target).withMousePosition(),
        [safeThis, safeTarget, cardIndex](int result)
        {
            if (safeThis == nullptr || result == 0)
                return;
            if (result == 1)
            {
                auto* p = safeThis->proc.getCardAParam();
                p->beginChangeGesture();
                p->setValueNotifyingHost(p->convertTo0to1(static_cast<float>(cardIndex)));
                p->endChangeGesture();
                safeThis->cardStrip->repaint();
                if (safeThis->fdnVisualizer != nullptr)
                    safeThis->fdnVisualizer->repaint();
                safeThis->repaint(kBottomBarRect);
            }
            else if (result == 2)
            {
                auto* p = safeThis->proc.getCardBParam();
                p->beginChangeGesture();
                p->setValueNotifyingHost(p->convertTo0to1(static_cast<float>(cardIndex)));
                p->endChangeGesture();
                if (auto* morphParam = safeThis->proc.getCardMorphParam(); morphParam != nullptr && morphParam->get() <= 0.5f)
                {
                    morphParam->beginChangeGesture();
                    morphParam->setValueNotifyingHost(0.5f);
                    morphParam->endChangeGesture();
                }
                safeThis->syncAllControls();
                safeThis->cardStrip->repaint();
                if (safeThis->fdnVisualizer != nullptr)
                    safeThis->fdnVisualizer->repaint();
                safeThis->repaint(kBottomBarRect);
            }
            else if (result == 3 && safeTarget != nullptr)
            {
                safeThis->showContextMenuForParameter(*safeThis->proc.getCardAParam(), *safeTarget);
            }
        });
}

void YoinReverbEditor::showHeaderMenu(juce::Component&)
{
    juce::PopupMenu menu;
    menu.setLookAndFeel(washiLnf.get());
    menu.addItem(1, "Reset All Parameters to Default");

    juce::Component::SafePointer<YoinReverbEditor> safeThis(this);
    menu.showMenuAsync(
        juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(),
        [safeThis](int result)
        {
            if (safeThis == nullptr || result != 1)
                return;
            for (auto* p : safeThis->proc.getParameters())
            {
                if (p == nullptr) continue;
                p->beginChangeGesture();
                p->setValueNotifyingHost(p->getDefaultValue());
                p->endChangeGesture();
            }
            safeThis->syncAllControls();
            safeThis->cardStrip->repaint();
            safeThis->repaint();
        });
}

void YoinReverbEditor::syncAllControls()
{
    preDelayKnob->syncFromParam();
    earlyLevelKnob->syncFromParam();
    edgeSoftSlider->syncFromParam();
    washKnob->syncFromParam();
    decayKnob->syncFromParam();
    sizeKnob->syncFromParam();
    dampHighSlider->syncFromParam();
    dampMidSlider->syncFromParam();
    dampLowSlider->syncFromParam();
    harmonicsKnob->syncFromParam();
    modDepthKnob->syncFromParam();
    modRateKnob->syncFromParam();
    dryKnob->syncFromParam();
    wetKnob->syncFromParam();
    cardMorphSlider->syncFromParam();
}

void YoinReverbEditor::mouseDown(const juce::MouseEvent& e)
{
    if (kTopBadgeRect.contains(e.getPosition()))
        showHeaderMenu(*this);
}

void YoinReverbEditor::refreshMeters()
{
    syncAllControls();

    // Repaint painted text readouts & cards whenever any parameter changed (incl. host automation)
    juce::String digest;
    for (auto* p : proc.getParameters())
        if (p != nullptr)
            digest << p->getCurrentValueAsText() << '|';
    const bool paramsChanged = (digest != lastReadoutDigest);
    if (paramsChanged)
    {
        lastReadoutDigest = digest;
        repaint();
        if (cardStrip != nullptr)
            cardStrip->repaint();
        if (fdnVisualizer != nullptr)
            fdnVisualizer->repaint();
    }

    bool changed = false;
    for (int i = 0; i < PluginProcessor::kNumFdnLines; ++i)
    {
        const float next = proc.getFdnChannelEnergy(i);
        if (std::abs(next - fdnLevels[static_cast<size_t>(i)]) > 0.004f)
        {
            fdnLevels[static_cast<size_t>(i)] = next;
            changed = true;
        }
    }
    if (changed && fdnVisualizer != nullptr)
        fdnVisualizer->repaint();
}

void YoinReverbEditor::resized()
{
    // Panel I: The Registration Notch (x=92..355, y=89..493)
    preDelayKnob->setBounds(118, 200, 82, 82);
    earlyLevelKnob->setBounds(118, 305, 82, 82);
    edgeSoftSlider->setBounds(152, 424, 134, 24);

    // Panel II: Bokashi in Code (x=370..632, y=89..493)
    // Labels sit above each knob; numeric values sit below each knob.
    washKnob->setBounds(398, 186, 68, 68);
    decayKnob->setBounds(398, 294, 68, 68);
    sizeKnob->setBounds(398, 402, 68, 68);
    fdnVisualizer->setBounds(480, 212, 140, 240);

    // Panel III: Absorbency of Paper (x=647..902, y=89..493)
    dampHighSlider->setBounds(712, 200, 174, 24);
    dampMidSlider->setBounds(712, 234, 174, 24);
    dampLowSlider->setBounds(712, 268, 174, 24);

    harmonicsKnob->setBounds(668, 332, 58, 58);
    modDepthKnob->setBounds(762, 334, 36, 36);
    modRateKnob->setBounds(832, 334, 36, 36);

    dryKnob->setBounds(698, 422, 52, 52);
    wetKnob->setBounds(796, 422, 52, 52);

    // Bottom Strip: The Twelve Cards (x=81..919, y=508..614)
    cardMorphSlider->setBounds(108, 583, 98, 20);
    cardStrip->setBounds(230, 513, 682, 95);
}

void YoinReverbEditor::paint(juce::Graphics& g)
{
    g.setOpacity(1.0f);
    if (backgroundImage.isValid())
        g.drawImage(backgroundImage, getLocalBounds().toFloat());
    else
        g.fillAll(kParchmentMid);

    const auto titleFont = juce::Font(juce::FontOptions().withHeight(17.5f).withStyle("Bold"));
    const auto subFont   = juce::Font(juce::FontOptions().withHeight(10.5f).withStyle("Bold"));
    const auto labelFont = juce::Font(juce::FontOptions().withHeight(11.5f).withStyle("Bold"));
    const auto valueFont = juce::Font(juce::FontOptions().withHeight(10.0f));

    // Top-left wooden header badge ("YOIN")
    g.setColour(kInkDark);
    g.setFont(juce::Font(juce::FontOptions().withHeight(19.0f).withStyle("Bold")));
    g.drawText("YOIN", kTopBadgeRect, juce::Justification::centred, false);

    // Right side subtitle on cedar header beam
    g.setColour(kParchmentLite.withAlpha(0.78f));
    g.setFont(juce::Font(juce::FontOptions().withHeight(11.5f)));
    g.drawText("HANAFUDA SIXTEEN-BLOCK REVERB", 680, 12, 294, 24, juce::Justification::centredRight, false);

    // --- Panel I header & labels ---
    g.setColour(kInkDark);
    g.setFont(titleFont);
    g.drawFittedText("I. THE REGISTRATION NOTCH", kPanel1Rect.getX() + 10, 106, kPanel1Rect.getWidth() - 20, 24,
                     juce::Justification::centred, 1);
    g.setColour(kInkMuted);
    g.setFont(subFont);
    g.drawFittedText(juce::CharPointer_UTF8("\xe2\x80\xa2 PRE-DELAY & EARLY REFLECTIONS"),
                     kPanel1Rect.getX() + 8, 131, kPanel1Rect.getWidth() - 16, 16, juce::Justification::centred, 1);
    drawHandRuledLine(g, 110.0f, 154.0f, 338.0f, 154.0f, kInkDark.withAlpha(0.32f));

    g.setColour(kInkDark);
    g.setFont(labelFont);
    g.drawText("PRE-DELAY", 206, 224, 132, 18, juce::Justification::centredLeft, false);
    g.setColour(kInkMuted);
    g.setFont(valueFont);
    g.drawText(preDelayKnob->getReadout(), 206, 244, 132, 14, juce::Justification::centredLeft, false);

    g.setColour(kInkDark);
    g.setFont(labelFont);
    g.drawText("EARLY LEVEL", 206, 328, 132, 18, juce::Justification::centredLeft, false);
    g.setColour(kInkMuted);
    g.setFont(valueFont);
    g.drawText(earlyLevelKnob->getReadout(), 206, 348, 132, 14, juce::Justification::centredLeft, false);

    g.setColour(kInkDark);
    g.setFont(subFont);
    g.drawText("EDGE:", 104, 427, 46, 18, juce::Justification::centredRight, false);
    g.drawText("SOFT", 290, 427, 50, 18, juce::Justification::centredLeft, false);
    g.setColour(kInkMuted);
    g.setFont(valueFont);
    g.drawText(proc.getEarlyEdgeParam()->getCurrentValueAsText(), 152, 449, 134, 14, juce::Justification::centred, false);

    // --- Panel II header & labels (ABOVE each knob) + value readouts (BELOW each knob) ---
    g.setColour(kInkDark);
    g.setFont(titleFont);
    g.drawFittedText(juce::CharPointer_UTF8("II. BOKASHI IN CODE \xe2\x80\xa2"),
                     kPanel2Rect.getX() + 10, 106, kPanel2Rect.getWidth() - 20, 24, juce::Justification::centred, 1);
    g.setColour(kInkMuted);
    g.setFont(subFont);
    g.drawFittedText("DIFFUSER & SIXTEEN-BLOCK FDN",
                     kPanel2Rect.getX() + 8, 131, kPanel2Rect.getWidth() - 16, 16, juce::Justification::centred, 1);
    drawHandRuledLine(g, 388.0f, 154.0f, 614.0f, 154.0f, kInkDark.withAlpha(0.32f));

    g.setColour(kInkDark);
    g.setFont(labelFont);
    g.drawText("WASH",  394, 170, 76, 15, juce::Justification::centred, false);
    g.drawText("DECAY", 394, 278, 76, 15, juce::Justification::centred, false);
    g.drawText("SIZE",  394, 386, 76, 15, juce::Justification::centred, false);

    g.setColour(kInkMuted);
    g.setFont(valueFont);
    g.drawText(washKnob->getReadout(),  394, 255, 76, 14, juce::Justification::centred, false);
    g.drawText(decayKnob->getReadout(), 394, 363, 76, 14, juce::Justification::centred, false);
    g.drawText(sizeKnob->getReadout(),  394, 471, 76, 14, juce::Justification::centred, false);

    g.setColour(kInkDark);
    g.setFont(subFont);
    g.drawText("SCATTER TOPOLOGY", 480, 194, 140, 14, juce::Justification::centred, false);

    // --- Panel III header & labels ---
    g.setColour(kInkDark);
    g.setFont(titleFont);
    g.drawFittedText(juce::CharPointer_UTF8("III. ABSORBENCY OF PAPER \xe2\x80\xa2"),
                     kPanel3Rect.getX() + 8, 106, kPanel3Rect.getWidth() - 16, 24, juce::Justification::centred, 1);
    g.setColour(kInkMuted);
    g.setFont(subFont);
    g.drawFittedText("DAMPING & TEXTURE",
                     kPanel3Rect.getX() + 8, 131, kPanel3Rect.getWidth() - 16, 16, juce::Justification::centred, 1);
    drawHandRuledLine(g, 664.0f, 154.0f, 886.0f, 154.0f, kInkDark.withAlpha(0.32f));

    g.setColour(kInkDark);
    g.setFont(labelFont);
    g.drawText("DAMPING", 664, 174, 222, 18, juce::Justification::centred, false);

    g.setFont(subFont);
    g.drawText("HIGH", 660, 203, 46, 18, juce::Justification::centredRight, false);
    g.drawText("MID",  660, 237, 46, 18, juce::Justification::centredRight, false);
    g.drawText("LOW",  660, 271, 46, 18, juce::Justification::centredRight, false);

    // Harmonics label
    g.setFont(labelFont);
    g.drawText("harmonics", 654, 314, 86, 16, juce::Justification::centred, false);
    g.setColour(kInkMuted);
    g.setFont(valueFont);
    g.drawText(harmonicsKnob->getReadout(), 654, 392, 86, 14, juce::Justification::centred, false);

    // Modulation box (with explicit DEPTH & RATE numeric values)
    const juce::Rectangle<float> modBox(746.0f, 314.0f, 140.0f, 97.0f);
    g.setColour(kInkDark.withAlpha(0.05f));
    g.fillRoundedRectangle(modBox, 4.0f);
    g.setColour(kInkDark.withAlpha(0.35f));
    g.drawRoundedRectangle(modBox, 4.0f, 1.0f);
    drawHandRuledLine(g, modBox.getCentreX(), modBox.getY() + 22.0f, modBox.getCentreX(), modBox.getBottom() - 6.0f,
                      kInkDark.withAlpha(0.28f));

    g.setColour(kInkDark);
    g.setFont(subFont);
    g.drawText("MODULATION", 748, 317, 136, 15, juce::Justification::centred, false);
    g.setFont(valueFont);
    g.drawText("DEPTH", 748, 373, 64, 13, juce::Justification::centred, false);
    g.drawText("RATE",  818, 373, 64, 13, juce::Justification::centred, false);
    g.setColour(kInkMuted);
    g.drawText(modDepthKnob->getReadout(), 748, 387, 64, 14, juce::Justification::centred, false);
    g.drawText(modRateKnob->getReadout(),  818, 387, 64, 14, juce::Justification::centred, false);

    // Mix Dry/Wet labels
    g.setColour(kInkDark);
    g.setFont(labelFont);
    g.drawText("MIX", 752, 439, 42, 18, juce::Justification::centred, false);
    g.setFont(subFont);
    g.drawText("DRY", 654, 440, 38, 16, juce::Justification::centredRight, false);
    g.drawText("WET", 854, 440, 40, 16, juce::Justification::centredLeft, false);
    g.setColour(kInkMuted);
    g.setFont(valueFont);
    g.drawText(dryKnob->getReadout(), 696, 476, 56, 13, juce::Justification::centred, false);
    g.drawText(wetKnob->getReadout(), 794, 476, 56, 13, juce::Justification::centred, false);

    // --- Bottom Card Strip Title ---
    g.setColour(kInkDark);
    g.setFont(juce::Font(juce::FontOptions().withHeight(12.5f).withStyle("Bold")));
    g.drawText("THE TWELVE CARDS", 94, 520, 130, 16, juce::Justification::centredLeft, false);
    g.setFont(juce::Font(juce::FontOptions().withHeight(10.5f).withStyle("Bold")));
    g.setColour(kInkMuted);
    g.drawText("MACRO-TOPOLOGY", 94, 537, 130, 14, juce::Justification::centredLeft, false);
    g.drawText("MORPHING",       94, 551, 130, 14, juce::Justification::centredLeft, false);
    g.setFont(valueFont);
    g.drawText("A / B  " + proc.getCardMorphParam()->getCurrentValueAsText(),
               94, 568, 130, 14, juce::Justification::centredLeft, false);
    g.setColour(kVermilion);
    g.setFont(subFont);
    g.drawText("A", 92, 584, 15, 18, juce::Justification::centred, false);
    g.setColour(kGoldSeal);
    g.drawText("B", 207, 584, 15, 18, juce::Justification::centred, false);

    // --- Bottom Thin Parchment Readout Bar (2 crisp lines: active card/readout + artist-voice card effect) ---
    const int idxA = proc.getCardAParam()->getIndex();
    const int idxB = proc.getCardBParam()->getIndex();
    const float morphPct = proc.getCardMorphParam()->get();

    juce::String topLeft;
    juce::String poeticLine;
    if (hoveredCardIndex >= 0 && hoveredCardIndex < PluginProcessor::kNumCards)
    {
        topLeft = "Card " + juce::String(hoveredCardIndex + 1) + ": "
                + PluginProcessor::getCardDisplayName(hoveredCardIndex);
        poeticLine = PluginProcessor::getCardDescription(hoveredCardIndex);
    }
    else if (morphPct <= 0.5f || idxA == idxB)
    {
        topLeft = "A: " + PluginProcessor::getCardDisplayName(idxA)
                + "   |   Morph: " + proc.getCardMorphParam()->getCurrentValueAsText()
                + "   |   B (standby): " + PluginProcessor::getCardDisplayName(idxB);
        poeticLine = PluginProcessor::getCardDescription(idxA);
    }
    else if (morphPct >= 99.5f)
    {
        topLeft = "A: " + PluginProcessor::getCardDisplayName(idxA)
                + "   |   Morph: " + proc.getCardMorphParam()->getCurrentValueAsText()
                + "   |   B: " + PluginProcessor::getCardDisplayName(idxB);
        poeticLine = PluginProcessor::getCardDescription(idxB);
    }
    else
    {
        const auto nameA = PluginProcessor::getCardDisplayName(idxA);
        const auto nameB = PluginProcessor::getCardDisplayName(idxB);
        topLeft = "A: " + nameA
                + "   |   Morph: " + proc.getCardMorphParam()->getCurrentValueAsText()
                + "   |   B: " + nameB;
        poeticLine = "Collage: blending the courtyard breath of " + nameA
                   + " (" + juce::String(static_cast<int>(std::round(100.0f - morphPct))) + "%) into the lingering shadow of "
                   + nameB + " (" + juce::String(static_cast<int>(std::round(morphPct))) + "%).";
    }

    g.setColour(kInkDark);
    g.setFont(juce::Font(juce::FontOptions().withHeight(10.5f).withStyle("Bold")));
    g.drawFittedText(topLeft, kBottomBarRect.getX() + 14, kBottomBarRect.getY() + 1, 596, 13,
                     juce::Justification::centredLeft, 1);

    g.setColour(kInkMuted);
    g.setFont(juce::Font(juce::FontOptions().withHeight(10.0f)));
    const auto rightText = hoverStatus.isNotEmpty()
        ? hoverStatus
        : juce::String("Right-click any control for DAW menu  |  Double-click to reset");
    g.drawFittedText(rightText, 614, kBottomBarRect.getY() + 1, 360, 13,
                     juce::Justification::centredRight, 1);

    g.setColour(kInkMuted.darker(0.15f));
    g.setFont(juce::Font(juce::FontOptions().withHeight(10.0f).withStyle("Italic")));
    g.drawFittedText(poeticLine, kBottomBarRect.getX() + 14, kBottomBarRect.getY() + 14,
                     kBottomBarRect.getWidth() - 28, 13,
                     juce::Justification::centredLeft, 1);
}
