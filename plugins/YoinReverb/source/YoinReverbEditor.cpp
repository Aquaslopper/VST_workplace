#include "YoinReverbEditor.h"
#include "PluginProcessor.h"
#include "YoinReverbAssets.h"

#include <cmath>

namespace
{

const juce::Colour kInk { 0xFF21384F };
const juce::Colour kInkSoft { 0xFF54677C };
const juce::Colour kPanelEdge { 0xFF6E5F49 };
const juce::Colour kCreamText { 0xFFEFE6CF };
const juce::Colour kAccentRed { 0xFFA63A2C };
const juce::Colour kIndigo { 0xFF2C4A6B };

juce::Image loadEmbeddedImage(const void* data, int size)
{
    if (data == nullptr || size <= 0)
        return {};
    return juce::ImageCache::getFromMemory(data, size);
}

const char* sizeRoomName(float percent) noexcept
{
    if (percent < 18.0f)
        return "SMALL ROOM";
    if (percent < 38.0f)
        return "CHAMBER";
    if (percent < 68.0f)
        return "MEDIUM HALL";
    if (percent < 88.0f)
        return "LARGE HALL";
    return "CATHEDRAL";
}

void drawCentredText(juce::Graphics& g, const juce::String& text, juce::Rectangle<float> area)
{
    g.drawText(text, area, juce::Justification::centred, true);
}

void drawBlossom(juce::Graphics& g, juce::Point<float> centre, float radius, int petals,
                 juce::Colour petalColour, juce::Colour centreColour)
{
    for (int i = 0; i < petals; ++i)
    {
        const float angle = juce::MathConstants<float>::twoPi * static_cast<float>(i)
                            / static_cast<float>(petals);
        juce::Graphics::ScopedSaveState saved(g);
        g.addTransform(juce::AffineTransform::translation(centre.x, centre.y).rotated(angle));
        g.setColour(petalColour);
        g.fillEllipse(juce::Rectangle<float>(-radius * 0.34f, -radius * 1.05f,
                                             radius * 0.68f, radius * 1.45f));
    }
    g.setColour(centreColour);
    g.fillEllipse(juce::Rectangle<float>(centre.x - radius * 0.30f, centre.y - radius * 0.30f,
                                         radius * 0.60f, radius * 0.60f));
}

void drawStroke(juce::Graphics& g, const std::vector<juce::Point<float>>& points,
                juce::Colour colour, float width)
{
    if (points.size() < 2)
        return;
    juce::Path path;
    path.startNewSubPath(points.front());
    for (size_t i = 1; i < points.size(); ++i)
        path.lineTo(points[i]);
    g.setColour(colour);
    g.strokePath(path, juce::PathStrokeType(width, juce::PathStrokeType::curved,
                                            juce::PathStrokeType::rounded));
}

void drawNeedleCluster(juce::Graphics& g, juce::Point<float> centre, float spread,
                       float baseAngle, juce::Colour colour)
{
    g.setColour(colour);
    for (int i = -2; i <= 2; ++i)
    {
        const float angle = baseAngle + static_cast<float>(i) * 0.42f;
        const juce::Point<float> tip(centre.x + spread * std::sin(angle),
                                     centre.y - spread * std::cos(angle));
        g.drawLine(centre.x, centre.y, tip.x, tip.y, 1.1f);
    }
}

// One botanical motif per Hanafuda month, drawn inside a card face.
void drawCardMotif(juce::Graphics& g, int month, juce::Rectangle<float> card)
{
    const auto area = card.reduced(4.0f);
    const float cx = area.getCentreX();
    const float top = area.getY();
    const float bottom = area.getBottom();
    const float midY = area.getCentreY();

    switch (month)
    {
        case 0: // Jan: pine needles on a diagonal branch
        {
            const juce::Colour pine { 0xFF2E4B3A };
            drawStroke(g, { { area.getX(), bottom - 6 }, { cx - 4, midY + 4 },
                            { area.getRight() - 4, top + 8 } }, pine, 2.0f);
            drawNeedleCluster(g, { area.getX() + 10, bottom - 14 }, 15.0f, -0.6f, pine);
            drawNeedleCluster(g, { cx, midY + 2 }, 17.0f, 0.15f, pine);
            drawNeedleCluster(g, { area.getRight() - 12, top + 12 }, 14.0f, 0.85f, pine);
            break;
        }
        case 1: // Feb: plum (ume) branch with small blossom
        {
            const juce::Colour bark { 0xFF4A3628 };
            drawStroke(g, { { area.getX() + 2, bottom - 8 }, { cx - 6, bottom - 20 },
                            { cx + 4, midY - 2 }, { area.getRight() - 4, top + 10 } }, bark, 2.2f);
            drawBlossom(g, { cx + 2, midY - 4 }, 7.0f, 5, juce::Colour(0xFFE8A7B8), kAccentRed);
            drawBlossom(g, { area.getRight() - 12, top + 14 }, 5.0f, 5,
                        juce::Colour(0xFFF0C4CE), kAccentRed);
            g.setColour(kAccentRed);
            g.fillEllipse({ area.getX() + 12, bottom - 20, 5.0f, 5.0f });
            break;
        }
        case 2: // Mar: cherry (sakura) blossom
        {
            const juce::Colour bark { 0xFF4A3628 };
            drawStroke(g, { { area.getX() + 2, bottom - 6 }, { cx, midY + 8 },
                            { area.getRight() - 6, top + 16 } }, bark, 2.0f);
            drawBlossom(g, { cx - 4, midY - 8 }, 10.0f, 5, juce::Colour(0xFFF3C6D3), kAccentRed);
            drawBlossom(g, { area.getRight() - 14, top + 18 }, 7.0f, 5,
                        juce::Colour(0xFFF7D3DC), kAccentRed);
            drawBlossom(g, { area.getX() + 13, top + 12 }, 6.0f, 5,
                        juce::Colour(0xFFF7D3DC), kAccentRed);
            break;
        }
        case 3: // Apr: wisteria strands
        {
            const juce::Colour vine { 0xFF5B4A6E };
            drawStroke(g, { { area.getX() + 3, top + 8 }, { cx, top + 4 },
                            { area.getRight() - 3, top + 9 } }, vine, 2.0f);
            for (int s = 0; s < 5; ++s)
            {
                const float x = area.getX() + 9.0f + static_cast<float>(s) * 11.0f;
                const float len = 26.0f + static_cast<float>((s * 7) % 3) * 12.0f;
                for (float y = top + 10.0f; y < top + 10.0f + len; y += 6.0f)
                {
                    g.setColour(juce::Colour(0xFF8A7BB5));
                    g.fillEllipse({ x - 2.5f, y, 5.0f, 6.0f });
                }
                drawStroke(g, { { x, top + 8 }, { x + 2, top + 10 + len } }, vine, 0.9f);
            }
            break;
        }
        case 4: // May: iris blades and flower
        {
            const juce::Colour leaf { 0xFF3E6B4F };
            for (int blade = -1; blade <= 1; ++blade)
            {
                const float bx = cx + static_cast<float>(blade) * 11.0f;
                drawStroke(g, { { bx, bottom - 3 },
                                { bx + static_cast<float>(blade) * 6.0f, midY + 10 },
                                { bx + static_cast<float>(blade) * 13.0f, top + 8 } }, leaf, 2.4f);
            }
            drawBlossom(g, { cx, midY - 10 }, 9.0f, 3, juce::Colour(0xFF7A6BC0),
                        juce::Colour(0xFFE8B93C));
            break;
        }
        case 5: // Jun: layered peony
        {
            drawBlossom(g, { cx, midY }, 13.0f, 6, juce::Colour(0xFFE58AA5), kAccentRed);
            drawBlossom(g, { cx, midY }, 8.0f, 5, juce::Colour(0xFFF2B8C6), kAccentRed);
            g.setColour(juce::Colour(0xFF3E6B4F));
            g.fillEllipse({ cx - 16, bottom - 12, 10.0f, 6.0f });
            g.fillEllipse({ cx + 7, bottom - 12, 10.0f, 6.0f });
            break;
        }
        case 6: // Jul: lespedeza stems with round leaflets
        {
            const juce::Colour stem { 0xFF5A6E46 };
            for (int s = 0; s < 3; ++s)
            {
                const float bx = cx + static_cast<float>(s - 1) * 13.0f;
                drawStroke(g, { { bx, bottom - 3 }, { bx + 3, midY + 6 },
                                { bx - 2, top + 12 } }, stem, 1.4f);
                for (int n = 0; n < 4; ++n)
                {
                    const float y = bottom - 16.0f - static_cast<float>(n) * 13.0f;
                    g.setColour(n % 2 == 0 ? juce::Colour(0xFFE8A7B8) : juce::Colour(0xFF8FAE7A));
                    g.fillEllipse({ bx - 6.0f + static_cast<float>((n % 2) * 9), y, 6.0f, 5.0f });
                }
            }
            break;
        }
        case 7: // Aug: susuki pampas grass
        {
            const juce::Colour plume { 0xFFC9B18C };
            const juce::Colour blade { 0xFF7A8464 };
            for (int s = -2; s <= 2; ++s)
            {
                const float bx = cx + static_cast<float>(s) * 10.0f;
                drawStroke(g, { { bx, bottom - 3 },
                                { bx + static_cast<float>(s) * 3.0f, midY + 8 },
                                { bx + static_cast<float>(s) * 9.0f, top + 14 } }, blade, 1.5f);
                g.setColour(plume.withAlpha(0.85f));
                g.fillEllipse({ bx + static_cast<float>(s) * 9.0f - 3.0f, top + 8, 6.0f, 20.0f });
            }
            drawStroke(g, { { area.getX() + 4, bottom - 6 }, { area.getRight() - 4, bottom - 6 } },
                       blade, 2.0f);
            break;
        }
        case 8: // Sep: chrysanthemum, radial petals
        {
            drawBlossom(g, { cx, midY }, 13.0f, 12, juce::Colour(0xFFE8973C),
                        juce::Colour(0xFFE8B93C));
            const juce::Colour leaf { 0xFF3E6B4F };
            drawStroke(g, { { cx, bottom - 4 }, { cx + 2, midY + 14 } }, leaf, 2.0f);
            g.setColour(leaf);
            g.fillEllipse({ cx - 14, bottom - 14, 11.0f, 6.0f });
            break;
        }
        case 9: // Oct: maple leaf
        {
            const juce::Colour maple { 0xFFC8542C };
            juce::Path leafPath;
            const float rOut = 17.0f;
            const float rIn = 7.0f;
            for (int i = 0; i < 14; ++i)
            {
                const float angle = -juce::MathConstants<float>::pi * 0.5f
                    + static_cast<float>(i) * juce::MathConstants<float>::pi / 7.0f;
                const float r = (i % 2 == 0) ? rOut : rIn;
                const juce::Point<float> p(cx + r * std::cos(angle), midY + r * std::sin(angle));
                if (i == 0)
                    leafPath.startNewSubPath(p);
                else
                    leafPath.lineTo(p);
            }
            leafPath.closeSubPath();
            g.setColour(maple);
            g.fillPath(leafPath);
            drawStroke(g, { { cx, midY + 12 }, { cx + 3, bottom - 4 } }, maple, 1.8f);
            break;
        }
        case 10: // Nov: willow in rain
        {
            const juce::Colour willow { 0xFF5F7D5A };
            drawStroke(g, { { area.getRight() - 16, top + 2 }, { cx + 12, midY - 6 },
                            { area.getX() + 10, bottom - 10 } }, willow, 2.0f);
            for (int s = 0; s < 7; ++s)
            {
                const float x = area.getX() + 7.0f + static_cast<float>(s) * 8.0f;
                const float len = 34.0f + static_cast<float>((s * 11) % 4) * 10.0f;
                drawStroke(g, { { x, top + 3 }, { x + 3, top + 3 + len * 0.55f },
                                { x - 1, top + 3 + len } }, willow.withAlpha(0.8f), 1.3f);
            }
            g.setColour(juce::Colour(0xFF8FB4CC).withAlpha(0.55f));
            for (int drop = 0; drop < 6; ++drop)
            {
                const float x = area.getX() + 8.0f + static_cast<float>((drop * 17) % 44);
                const float y = top + 12.0f + static_cast<float>((drop * 23) % 40);
                g.drawLine(x, y, x - 2.0f, y + 9.0f, 1.0f);
            }
            break;
        }
        default: // Dec: paulownia trunk, palmate leaves, bell blossom
        {
            const juce::Colour bark { 0xFF4A3628 };
            drawStroke(g, { { cx, bottom - 3 }, { cx - 2, midY + 10 }, { cx + 1, top + 12 } },
                       bark, 3.0f);
            const juce::Colour leaf { 0xFF4E7A52 };
            for (int lobe = 0; lobe < 5; ++lobe)
            {
                const float angle = static_cast<float>(lobe) * juce::MathConstants<float>::pi * 0.4f;
                const juce::Point<float> c(cx + 12.0f * std::cos(angle) - 2.0f,
                                           top + 16.0f + 9.0f * std::sin(angle));
                g.setColour(leaf.withAlpha(0.9f));
                g.fillEllipse({ c.x - 6.0f, c.y - 6.0f, 12.0f, 12.0f });
            }
            drawBlossom(g, { cx + 12, midY + 8 }, 6.0f, 5, juce::Colour(0xFFB39DD6), kAccentRed);
            drawBlossom(g, { cx - 13, midY + 4 }, 5.0f, 5, juce::Colour(0xFFB39DD6), kAccentRed);
            break;
        }
    }
}

class YoinSlider final : public juce::Slider
{
public:
    std::function<void()> onPopup;

    YoinSlider()
        : juce::Slider(juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox)
    {
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (onPopup)
                onPopup();
            return;
        }
        juce::Slider::mouseDown(e);
    }
};

// Rotary knob or horizontal fader bound directly to one raw parameter
// (no APVTS). Right-clicks route to the inherited host context menu so
// DAW automation / reset behaviour matches the shared editor controls.
template <typename T, typename... Args>
std::unique_ptr<juce::Component> makeComponent(Args&&... args)
{
    return std::unique_ptr<juce::Component>(
        new T(std::forward<Args>(args)...));
}

class YoinParamControl final : public juce::Component,
                               private juce::AudioProcessorParameter::Listener
{
public:
    enum class Placement { KnobAbove, KnobRight, Fader };

    YoinParamControl(juce::AudioProcessorParameter& parameterToControl, const juce::String& displayName,
                     Placement placementToUse, HardwareLookAndFeel::Knob knobStyle,
                     const juce::Font& nameFontToUse, const juce::Font& valueFontToUse,
                     const juce::String& valueSuffix = {})
        : param(parameterToControl), placement(placementToUse), suffix(valueSuffix),
          nameFont(nameFontToUse), valueFont(valueFontToUse)
    {
        slider.setSliderStyle(placement == Placement::Fader
                                  ? juce::Slider::LinearHorizontal
                                  : juce::Slider::RotaryHorizontalVerticalDrag);
        slider.setSliderSnapsToMousePosition(false);
        slider.setRange(0.0, 1.0, 0.0);
        slider.setMouseDragSensitivity(130);
        slider.setScrollWheelEnabled(true);
        slider.setDoubleClickReturnValue(true, static_cast<double>(param.getDefaultValue()));
        if (placement != Placement::Fader)
            HardwareLookAndFeel::setKnobStyle(slider, knobStyle);

        slider.onDragStart = [this]
        {
            isDragging = true;
            param.beginChangeGesture();
        };
        slider.onDragEnd = [this]
        {
            isDragging = false;
            param.endChangeGesture();
        };
        slider.onValueChange = [this]
        {
            const float newValue = static_cast<float>(slider.getValue());
            if (!juce::approximatelyEqual(param.getValue(), newValue))
            {
                if (!isDragging)
                    param.beginChangeGesture();
                param.setValueNotifyingHost(newValue);
                if (!isDragging)
                    param.endChangeGesture();
            }
            refreshValueText();
        };
        slider.onPopup = [this]
        {
            if (popupCallback)
                popupCallback();
        };
        addAndMakeVisible(slider);

        nameLabel.setText(displayName, juce::dontSendNotification);
        nameLabel.setFont(nameFont);
        valueLabel.setFont(valueFont);
        nameLabel.setInterceptsMouseClicks(false, false);
        nameLabel.setColour(juce::Label::textColourId, kInk);
        valueLabel.setInterceptsMouseClicks(false, false);
        valueLabel.setColour(juce::Label::textColourId, kInkSoft);
        addAndMakeVisible(nameLabel);
        addAndMakeVisible(valueLabel);

        param.addListener(this);
        syncFromParam();
    }

    ~YoinParamControl() override
    {
        param.removeListener(this);
    }

    void setPopupCallback(std::function<void()> callback)
    {
        popupCallback = std::move(callback);
    }

    juce::Slider& sliderComponent() noexcept { return slider; }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire) && !isDragging)
            syncFromParam();
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() && popupCallback)
            popupCallback();
    }

    void resized() override
    {
        auto area = getLocalBounds();
        if (placement == Placement::KnobAbove)
        {
            nameLabel.setJustificationType(juce::Justification::centred);
            valueLabel.setJustificationType(juce::Justification::centred);
            nameLabel.setBounds(area.removeFromTop(18));
            auto bottom = area.removeFromBottom(18);
            const int side = juce::jmin(area.getWidth(), area.getHeight());
            slider.setBounds(area.withSizeKeepingCentre(side, side));
            valueLabel.setBounds(bottom);
        }
        else if (placement == Placement::KnobRight)
        {
            nameLabel.setJustificationType(juce::Justification::centredLeft);
            valueLabel.setJustificationType(juce::Justification::centredLeft);
            const int side = juce::jmin(92, area.getHeight() - 4);
            slider.setBounds(0, (area.getHeight() - side) / 2, side, side);
            auto labels = area.withTrimmedLeft(side + 12);
            const int cy = area.getCentreY();
            nameLabel.setBounds(labels.getX(), cy - 20, labels.getWidth(), 18);
            valueLabel.setBounds(labels.getX(), cy + 2, labels.getWidth(), 18);
        }
        else
        {
            nameLabel.setJustificationType(juce::Justification::centredLeft);
            valueLabel.setJustificationType(juce::Justification::centred);
            nameLabel.setBounds(0, 0, 72, area.getHeight());
            slider.setBounds(78, 2, area.getWidth() - 82, area.getHeight() - 22);
            valueLabel.setBounds(78, area.getHeight() - 19, area.getWidth() - 82, 17);
        }
    }

private:
    void parameterValueChanged(int, float) override
    {
        dirty.store(true, std::memory_order_release);
    }

    void parameterGestureChanged(int, bool) override {}

    void syncFromParam()
    {
        slider.setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
        refreshValueText();
    }

    void refreshValueText()
    {
        valueLabel.setText(param.getCurrentValueAsText() + suffix, juce::dontSendNotification);
    }

    juce::AudioProcessorParameter& param;
    Placement placement;
    juce::String suffix;
    juce::Font nameFont;
    juce::Font valueFont;
    YoinSlider slider;
    juce::Label nameLabel;
    juce::Label valueLabel;
    std::function<void()> popupCallback;
    std::atomic<bool> dirty { false };
    bool isDragging = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(YoinParamControl)
};

// The Twelve Cards surface: tap a card to morph to it, drag to sweep
// between cards, Shift+drag for fine control, wheel and double-click
// (reset) supported. Right-click shows the host context menu for the
// card parameter, matching every other control.
class YoinCardsComponent final : public juce::Component,
                                 private juce::AudioProcessorParameter::Listener
{
public:
    YoinCardsComponent(juce::AudioParameterFloat& parameterToControl,
                       std::function<void()> popupCallbackToUse,
                       const juce::Font& monthFontToUse, const juce::Font& nameFontToUse)
        : param(parameterToControl), popupCallback(std::move(popupCallbackToUse)),
          monthFont(monthFontToUse), nameFont(nameFontToUse)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        param.addListener(this);
    }

    ~YoinCardsComponent() override
    {
        param.removeListener(this);
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire) && !isDragging)
            repaint();
    }

    void paint(juce::Graphics& g) override
    {
        const float w = static_cast<float>(getWidth());
        const float gap = 6.0f;
        const float cardH = static_cast<float>(getHeight()) - 42.0f;
        const float cardW = (w - gap * 11.0f) / 12.0f;
        const float morph = juce::jlimit(0.0f, 11.0f, param.get());

        for (int i = 0; i < 12; ++i)
        {
            const juce::Rectangle<float> card(static_cast<float>(i) * (cardW + gap), 0.0f, cardW, cardH);
            const float distance = std::abs(morph - static_cast<float>(i));
            const float glow = distance >= 1.0f ? 0.0f : 1.0f - distance;

            g.setColour(juce::Colour(0xFFF3ECD9));
            g.fillRoundedRectangle(card, 4.0f);
            if (glow > 0.0f)
            {
                g.setColour(kIndigo.withAlpha(0.16f * glow));
                g.fillRoundedRectangle(card, 4.0f);
            }
            drawCardMotif(g, i, card);
            g.setColour(glow > 0.0f ? kIndigo : juce::Colour(0xFF4A3A2A));
            g.drawRoundedRectangle(card, 4.0f, glow > 0.0f ? 1.0f + 1.6f * glow : 1.2f);

            const juce::String fullName(PluginProcessor::kCardNames[i]);
            const int dash = fullName.indexOfChar('-');
            const juce::String month = fullName.substring(0, dash).trim().toUpperCase();
            const juce::String name = fullName.substring(dash + 1).trim();

            g.setFont(monthFont);
            g.setColour(kInk);
            drawCentredText(g, "- " + month + " -",
                            { card.getX(), cardH + 3.0f, cardW, 14.0f });
            g.setFont(nameFont);
            g.setColour(kInkSoft);
            g.drawFittedText(name, card.getX(), cardH + 17.0f, cardW, 20.0f,
                             juce::Justification::centredTop, 2, 0.85f);
        }

        // Morph position gradient under the cards.
        const juce::Rectangle<float> bar(0.0f, static_cast<float>(getHeight()) - 5.0f, w, 5.0f);
        juce::ColourGradient gradient(kIndigo, bar.getX(), bar.getY(),
                                      juce::Colour(0xFF7A9B8E), bar.getCentreX(), bar.getY(), false);
        gradient.addColour(0.65, juce::Colour(0xFFD9A05A));
        gradient.addColour(1.0, juce::Colour(0xFFB85A6E));
        g.setGradientFill(gradient);
        g.fillRoundedRectangle(bar, 2.0f);
        const float markerX = (morph / 11.0f) * w;
        g.setColour(juce::Colours::white.withAlpha(0.9f));
        g.fillRect(juce::Rectangle<float> { markerX - 1.5f, bar.getY() - 2.0f, 3.0f, 9.0f });
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (popupCallback)
                popupCallback();
            return;
        }
        isDragging = true;
        hasMoved = false;
        downX = e.x;
        downValue = static_cast<double>(param.get());
        param.beginChangeGesture();
        setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (!isDragging)
            return;
        if (std::abs(e.x - downX) > 3)
            hasMoved = true;
        const double scale = e.mods.isShiftDown() ? 0.08 : 1.0;
        const double span = static_cast<double>(getWidth()) > 1.0
            ? static_cast<double>(e.x - downX) / static_cast<double>(getWidth()) * 11.0 * scale
            : 0.0;
        setCardValue(downValue + span);
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (!isDragging)
            return;
        isDragging = false;
        if (!hasMoved)
            setCardValue(static_cast<double>(nearestCard(e.x)));
        param.endChangeGesture();
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        repaint();
    }

    void mouseDoubleClick(const juce::MouseEvent&) override
    {
        param.beginChangeGesture();
        setCardValue(10.0); // card default (November) per DESIGN.md
        param.endChangeGesture();
    }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        juce::ignoreUnused(e);
        const double step = static_cast<double>(wheel.deltaY) * (e.mods.isShiftDown() ? 0.05 : 0.5);
        if (step == 0.0)
            return;
        param.beginChangeGesture();
        setCardValue(static_cast<double>(param.get()) + step);
        param.endChangeGesture();
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        if (!isDragging)
            setMouseCursor(juce::MouseCursor::NormalCursor);
    }

    void mouseEnter(const juce::MouseEvent&) override
    {
        if (!isDragging)
            setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

private:
    int nearestCard(int x) const
    {
        const float w = static_cast<float>(getWidth());
        const float gap = 6.0f;
        const float cardW = (w - gap * 11.0f) / 12.0f;
        int best = 0;
        float bestDistance = w;
        for (int i = 0; i < 12; ++i)
        {
            const float centre = static_cast<float>(i) * (cardW + gap) + cardW * 0.5f;
            const float distance = std::abs(static_cast<float>(x) - centre);
            if (distance < bestDistance)
            {
                bestDistance = distance;
                best = i;
            }
        }
        return best;
    }

    void setCardValue(double rawValue)
    {
        const float clamped = juce::jlimit(0.0f, 11.0f, static_cast<float>(rawValue));
        // `param` is an AudioParameterFloat in raw card-index units.
        param.setValueNotifyingHost(param.convertTo0to1(clamped));
        dirty.store(true, std::memory_order_release);
        repaint();
    }

    void parameterValueChanged(int, float) override
    {
        dirty.store(true, std::memory_order_release);
    }

    void parameterGestureChanged(int, bool) override {}

    juce::AudioParameterFloat& param;
    std::function<void()> popupCallback;
    juce::Font monthFont;
    juce::Font nameFont;
    std::atomic<bool> dirty { false };
    bool isDragging = false;
    bool hasMoved = false;
    int downX = 0;
    double downValue = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(YoinCardsComponent)
};

void drawPanel(juce::Graphics& g, juce::Rectangle<float> panel, const juce::Image& paperImage)
{
    g.setColour(juce::Colours::black.withAlpha(0.28f));
    g.fillRoundedRectangle(panel.translated(3.0f, 4.0f), 6.0f);
    g.setColour(juce::Colour(0xFFEDE4CC));
    g.fillRoundedRectangle(panel, 6.0f);
    if (paperImage.isValid())
    {
        g.setTiledImageFill(paperImage, static_cast<int>(panel.getX()),
                            static_cast<int>(panel.getY()), 0.5f);
        g.fillRoundedRectangle(panel, 6.0f);
    }
    g.setColour(kPanelEdge.withAlpha(0.85f));
    g.drawRoundedRectangle(panel, 6.0f, 1.2f);
    g.setColour(juce::Colours::white.withAlpha(0.35f));
    g.drawRoundedRectangle(panel.reduced(1.5f), 5.0f, 0.8f);
}

void drawPanelTitle(juce::Graphics& g, juce::Rectangle<float> panel, const juce::String& title,
                    const juce::String& subtitle, const juce::Font& titleFont,
                    const juce::Font& subtitleFont, float titleX)
{
    g.setFont(titleFont);
    g.setColour(kInk);
    g.drawText(title, titleX, panel.getY() + 12.0f, panel.getRight() - titleX - 14.0f, 24.0f,
               juce::Justification::centredLeft, true);
    g.setFont(subtitleFont);
    g.setColour(kInkSoft);
    g.drawText(subtitle, titleX, panel.getY() + 38.0f, panel.getRight() - titleX - 14.0f, 18.0f,
               juce::Justification::centredLeft, true);
}

void drawWoodBlockIcon(juce::Graphics& g, juce::Rectangle<float> area)
{
    const juce::Colour wood(0xFF8A5A38);
    const juce::Colour woodDark(0xFF6B4126);
    g.setColour(woodDark.withAlpha(0.9f));
    juce::Path top;
    top.startNewSubPath(area.getX() + 6, area.getY() + 2);
    top.lineTo(area.getRight() - 2, area.getY() + 8);
    top.lineTo(area.getRight() - 7, area.getY() + 16);
    top.lineTo(area.getX() + 1, area.getY() + 10);
    top.closeSubPath();
    g.fillPath(top);
    g.setColour(wood);
    g.fillRect(juce::Rectangle<float> { area.getX() + 1, area.getY() + 10, area.getWidth() - 8, area.getHeight() - 12 });
    g.setColour(woodDark.withAlpha(0.7f));
    for (float y = area.getY() + 15.0f; y < area.getBottom() - 3.0f; y += 5.0f)
        g.drawLine(area.getX() + 3, y, area.getRight() - 9, y - 1.5f, 1.0f);
    // Registration notch: small dark cut at the block's lower corner.
    g.setColour(kInk);
    juce::Path notch;
    notch.startNewSubPath(area.getX() + 1, area.getBottom() - 2);
    notch.lineTo(area.getX() + 9, area.getBottom() - 2);
    notch.lineTo(area.getX() + 1, area.getBottom() - 9);
    notch.closeSubPath();
    g.fillPath(notch);
}

void drawHexGrid(juce::Graphics& g, juce::Rectangle<float> area)
{
    const float r = 27.0f;
    const float dx = 1.5f * r;
    const float dy = 1.732f * r;
    const float gridW = dx * 3.0f + 2.0f * r;
    const float gridH = dy * 4.0f;
    const float originX = area.getCentreX() - gridW * 0.5f + r;
    const float originY = area.getCentreY() - gridH * 0.5f + dy * 0.5f;

    g.setColour(kInkSoft.withAlpha(0.55f));
    g.drawRect({ area.getCentreX() - gridW * 0.5f - 4.0f, area.getCentreY() - gridH * 0.5f - 4.0f,
                 gridW + 8.0f, gridH + 8.0f }, 1.0f);

    for (int col = 0; col < 4; ++col)
    {
        for (int row = 0; row < 4; ++row)
        {
            const float cx = originX + static_cast<float>(col) * dx;
            const float cy = originY + static_cast<float>(row) * dy
                             + (col % 2 != 0 ? dy * 0.5f : 0.0f);
            juce::Path hex;
            for (int vertex = 0; vertex < 6; ++vertex)
            {
                const float angle = juce::MathConstants<float>::pi / 3.0f
                                    * static_cast<float>(vertex);
                const juce::Point<float> p(cx + r * std::cos(angle), cy + r * std::sin(angle));
                if (vertex == 0)
                    hex.startNewSubPath(p);
                else
                    hex.lineTo(p);
            }
            hex.closeSubPath();
            g.setColour(kInk.withAlpha(0.75f));
            g.strokePath(hex, juce::PathStrokeType(1.1f));
            g.fillEllipse({ cx - 2.0f, cy - 2.0f, 4.0f, 4.0f });
        }
    }
}

void drawDroplet(juce::Graphics& g, juce::Point<float> centre, float radius, juce::Colour colour)
{
    juce::Path drop;
    drop.startNewSubPath(centre.x, centre.y - radius * 1.5f);
    drop.quadraticTo(centre.x + radius, centre.y - radius * 0.2f,
                     centre.x + radius * 0.8f, centre.y + radius * 0.7f);
    drop.quadraticTo(centre.x + radius * 0.5f, centre.y + radius * 1.25f,
                     centre.x, centre.y + radius * 1.25f);
    drop.quadraticTo(centre.x - radius * 0.5f, centre.y + radius * 1.25f,
                     centre.x - radius * 0.8f, centre.y + radius * 0.7f);
    drop.quadraticTo(centre.x - radius, centre.y - radius * 0.2f,
                     centre.x, centre.y - radius * 1.5f);
    drop.closeSubPath();
    g.setColour(colour);
    g.fillPath(drop);
}

void drawMeterStrip(juce::Graphics& g, juce::Rectangle<float> area, float level01)
{
    juce::ColourGradient gradient(juce::Colour(0xFF22364C), area.getX(), area.getY(),
                                  juce::Colour(0xFF35536E), area.getX(), area.getBottom(), false);
    g.setGradientFill(gradient);
    g.fillRoundedRectangle(area, 3.0f);
    g.setColour(kPanelEdge.withAlpha(0.9f));
    g.drawRoundedRectangle(area, 3.0f, 1.0f);

    const float cy = area.getCentreY();
    const int steps = 64;
    juce::Path silhouette;
    for (int i = 0; i <= steps; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const float x = area.getX() + 26.0f + t * (area.getWidth() - 52.0f);
        const float shape = 0.25f + 0.75f * std::abs(std::sin(t * 21.0f) * 0.6f
                                                      + std::sin(t * 47.0f + 1.7f) * 0.4f);
        const float h = shape * level01 * (area.getHeight() * 0.42f);
        if (i == 0)
            silhouette.startNewSubPath(x, cy - h);
        else
            silhouette.lineTo(x, cy - h);
    }
    for (int i = steps; i >= 0; --i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const float x = area.getX() + 26.0f + t * (area.getWidth() - 52.0f);
        const float shape = 0.25f + 0.75f * std::abs(std::sin(t * 21.0f) * 0.6f
                                                      + std::sin(t * 47.0f + 1.7f) * 0.4f);
        const float h = shape * level01 * (area.getHeight() * 0.42f);
        silhouette.lineTo(x, cy + h);
    }
    silhouette.closeSubPath();
    g.setColour(juce::Colour(0xFFB9CBD8).withAlpha(0.75f));
    g.fillPath(silhouette);
    g.setColour(juce::Colour(0xFFD9E4EC).withAlpha(0.85f));
    g.drawHorizontalLine(static_cast<int>(cy), area.getX() + 26.0f, area.getRight() - 26.0f);
    g.setFont(juce::FontOptions(9.0f));
    g.setColour(kCreamText.withAlpha(0.9f));
    g.drawText("L", area.getX() + 6.0f, area.getY(), 14.0f, area.getHeight(),
               juce::Justification::centredLeft, true);
    g.drawText("R", area.getRight() - 20.0f, area.getY(), 14.0f, area.getHeight(),
               juce::Justification::centredRight, true);
}

} // namespace

YoinReverbEditor::YoinReverbEditor(PluginProcessor& processor)
    : BasePluginEditor(processor, CustomPanel {}),
      processorRef(processor),
      paperImage(loadEmbeddedImage(YoinReverbAssets::washi_paper_jpg,
                                   YoinReverbAssets::washi_paper_jpgSize)),
      woodImage(loadEmbeddedImage(YoinReverbAssets::walnut_wood_jpg,
                                  YoinReverbAssets::walnut_wood_jpgSize))
{
    using PlacementKind = YoinParamControl::Placement;

    using KnobKind = HardwareLookAndFeel::Knob;

    const auto addParamControl = [this](juce::AudioParameterFloat& parameter, const juce::String& label,
                                        PlacementKind placement, KnobKind knob,
                                        juce::Rectangle<int> bounds, const juce::String& suffix = {})
    {
        const float nameHeight = placement == PlacementKind::KnobRight ? 12.5f
                             : placement == PlacementKind::Fader ? 10.5f
                             : (label.length() > 12 ? 9.5f : 11.5f);
        const float valueHeight = placement == PlacementKind::KnobAbove ? 12.5f : 11.5f;
        auto control = std::make_unique<YoinParamControl>(
            parameter, label, placement, knob,
            this->hardware().makeBoldFont(nameHeight),
            this->hardware().makeRegularFont(valueHeight), suffix);
        auto* raw = control.get();
        raw->setPopupCallback([this, &parameter, raw]
        {
            showContextMenuForParameter(parameter, raw->sliderComponent());
        });
        addAndMakeVisible(raw);
        paramControls.push_back(std::move(control));
        placements.push_back({ raw, bounds });
    };

    // Panel I: Registration Notch.
    addParamControl(*processorRef.preDelayParam, "PRE-DELAY", PlacementKind::KnobRight,
                    KnobKind::PointerBlack, { 24, 126, 272, 92 });
    addParamControl(*processorRef.earlyLevelParam, "EARLY LEVEL", PlacementKind::KnobRight,
                    KnobKind::PointerBlack, { 24, 224, 272, 92 });
    addParamControl(*processorRef.edgeParam, "EDGE:", PlacementKind::Fader,
                    KnobKind::PointerBlack, { 24, 434, 336, 48 });

    // Panel II: Bokashi in Code.
    addParamControl(*processorRef.washParam, "WASH", PlacementKind::KnobAbove,
                    KnobKind::PointerBlack, { 402, 118, 150, 148 });
    addParamControl(*processorRef.decayParam, "DECAY", PlacementKind::KnobAbove,
                    KnobKind::PointerBlack, { 402, 272, 126, 100 });
    addParamControl(*processorRef.sizeParam, "SIZE", PlacementKind::KnobAbove,
                    KnobKind::PointerBlack, { 402, 378, 126, 90 });

    // Panel III: Absorbency of Paper.
    addParamControl(*processorRef.dampHighParam, "DAMPING", PlacementKind::Fader,
                    KnobKind::PointerBlack, { 776, 116, 382, 48 }, " @ 8k");
    addParamControl(*processorRef.dampMidParam, "MID", PlacementKind::Fader,
                    KnobKind::PointerBlack, { 776, 168, 382, 48 }, " @ 1k");
    addParamControl(*processorRef.dampLowParam, "LOW", PlacementKind::Fader,
                    KnobKind::PointerBlack, { 776, 220, 382, 48 }, " @ 120Hz");
    addParamControl(*processorRef.mineralParam, "MINERAL PIGMENT", PlacementKind::KnobAbove,
                    KnobKind::PointerBlack, { 776, 274, 112, 102 });
    addParamControl(*processorRef.modDepthParam, "DEPTH", PlacementKind::KnobAbove,
                    KnobKind::PointerBlack, { 894, 286, 80, 94 });
    addParamControl(*processorRef.modRateParam, "RATE", PlacementKind::KnobAbove,
                    KnobKind::PointerBlack, { 986, 286, 80, 94 });
    addParamControl(*processorRef.mixParam, "MIX", PlacementKind::Fader,
                    KnobKind::PointerBlack, { 776, 402, 382, 48 });

    cardsComponent.reset(new ::YoinCardsComponent(
        *processorRef.cardParam,
        [this]
        {
            if (cardsComponent != nullptr)
                showContextMenuForParameter(*processorRef.cardParam, *cardsComponent);
        },
        this->hardware().makeBoldFont(10.0f), this->hardware().makeRegularFont(8.5f)));
    addAndMakeVisible(cardsComponent.get());
    placements.push_back({ cardsComponent.get(), { 322, 506, 834, 130 } });

    setSize(1180, 716);
}

YoinReverbEditor::~YoinReverbEditor() = default;

void YoinReverbEditor::resized()
{
    BasePluginEditor::resized();
    for (const auto& placement : placements)
    {
        if (placement.component != nullptr)
            placement.component->setBounds(placement.bounds);
    }
}

void YoinReverbEditor::refreshMeters()
{
    for (auto& control : paramControls)
        static_cast<::YoinParamControl*>(control.get())->syncIfDirty();
    if (cardsComponent != nullptr)
        static_cast<::YoinCardsComponent*>(cardsComponent.get())->syncIfDirty(); // downcast of known concrete type

    const float peak = processorRef.getDisplayPeak();
    const float level01 = juce::jlimit(0.0f, 1.0f, peak * 0.5f); // full bar at +6 dBFS
    displayLevel = juce::jmax(level01, displayLevel * 0.82f);

    if (std::abs(displayLevel - lastPaintedLevel) > 0.002f)
    {
        lastPaintedLevel = displayLevel;
        repaint(meterBounds.expanded(2.0f).toNearestInt());
    }

    const float sizeNow = processorRef.sizeParam->get();
    if (std::abs(sizeNow - lastSizeShown) > 0.05f)
    {
        lastSizeShown = sizeNow;
        repaint({ 402, 468, 140, 16 });
    }
}

void YoinReverbEditor::paint(juce::Graphics& g)
{
    BasePluginEditor::paint(g);

    const auto bounds = getLocalBounds().toFloat();

    // Mottled indigo outer field behind the washi panels (mockup ground).
    juce::ColourGradient ground(juce::Colour(0xFF43505D), 0.0f, 0.0f,
                                juce::Colour(0xFF2C3844), 0.0f, bounds.getBottom(), false);
    g.setGradientFill(ground);
    g.fillRect(bounds);
    g.setColour(kIndigo.withAlpha(0.20f));
    g.fillEllipse({ -80.0f, 520.0f, 420.0f, 220.0f });
    g.fillEllipse({ 880.0f, -60.0f, 380.0f, 200.0f });
    g.setColour(juce::Colour(0xFF7A93A8).withAlpha(0.12f));
    g.fillEllipse({ 420.0f, 620.0f, 520.0f, 160.0f });

    // Walnut header.
    const juce::Rectangle<float> header(0.0f, 0.0f, bounds.getWidth(), 58.0f);
    if (woodImage.isValid())
    {
        g.setTiledImageFill(woodImage, 0, 0, 0.95f);
        g.fillRect(header);
    }
    else
    {
        g.setColour(juce::Colour(0xFF4A3220));
        g.fillRect(header);
    }
    g.setColour(juce::Colour(0xFF3A2818).withAlpha(0.35f));
    g.fillRect(header);
    g.setColour(juce::Colour(0xFFC9A86A).withAlpha(0.8f));
    g.drawHorizontalLine(57, 0.0f, bounds.getRight());

    // Logo panel (cream) at the left of the header.
    drawPanel(g, juce::Rectangle<float> { 0.0f, 0.0f, 150.0f, 58.0f }, paperImage);
    g.setFont(hardware().makeBoldFont(29.0f));
    g.setColour(kInk);
    g.drawText("YOIN", juce::Rectangle<float> { 6.0f, 1.0f, 138.0f, 30.0f }, juce::Justification::centred, true);
    const juce::Font cjkFont(juce::FontOptions(16.0f));
    g.setFont(cjkFont);
    g.drawText("- 余韻 -", juce::Rectangle<float> { 6.0f, 31.0f, 138.0f, 22.0f },
               juce::Justification::centred, true);

    // Pale cherry branch on the wood beside the logo panel.
    {
        const juce::Colour branch(0xFFE8DCC2);
        drawStroke(g, { { 158, 46 }, { 178, 34 }, { 196, 24 }, { 214, 16 } },
                   branch.withAlpha(0.8f), 1.6f);
        drawBlossom(g, { 200, 20 }, 6.0f, 5, branch.withAlpha(0.95f), kAccentRed);
        drawBlossom(g, { 220, 12 }, 4.5f, 5, branch.withAlpha(0.8f), kAccentRed);
    }

    // Centred model title, clear of the shared preset bar (which the
    // base class lays out centred at y 8..34, x ~450..730 at this size).
    g.setFont(hardware().makeMediumFont(19.0f));
    g.setColour(kCreamText);
    g.drawText("YOIN — REVERB", juce::Rectangle<float> { 228.0f, 8.0f, 210.0f, 42.0f },
               juce::Justification::centred, true);

    // Format line under the preset bar, right aligned.
    g.setFont(hardware().makeRegularFont(10.5f));
    g.setColour(kCreamText.withAlpha(0.85f));
    const juce::String formatLine = "VST3 | " + juce::String(static_cast<int>(processorRef.getSampleRateHz()))
                                    + "Hz | v1.0";
    g.drawText(formatLine, juce::Rectangle<float> { 880.0f, 37.0f, 290.0f, 16.0f },
               juce::Justification::centredRight, true);

    const juce::Rectangle<float> panel1(10.0f, 66.0f, 368.0f, 420.0f);
    const juce::Rectangle<float> panel2(386.0f, 66.0f, 368.0f, 420.0f);
    const juce::Rectangle<float> panel3(762.0f, 66.0f, 408.0f, 420.0f);
    const juce::Rectangle<float> panelCards(10.0f, 494.0f, 1160.0f, 154.0f);
    drawPanel(g, panel1, paperImage);
    drawPanel(g, panel2, paperImage);
    drawPanel(g, panel3, paperImage);
    drawPanel(g, panelCards, paperImage);

    const juce::Font titleFont = hardware().makeBoldFont(16.5f);
    const juce::Font subtitleFont = hardware().makeBoldFont(11.5f);

    // --- Panel I ---
    drawWoodBlockIcon(g, { 24.0f, 78.0f, 34.0f, 34.0f });
    drawPanelTitle(g, panel1, "I. THE REGISTRATION NOTCH",
                   "PRE-DELAY & EARLY REFLECTIONS", titleFont, subtitleFont, 68.0f);

    // Indigo wash blobs behind the Panel II knobs (mockup watercolour).
    g.setColour(kIndigo.withAlpha(0.16f));
    g.fillEllipse({ 382.0f, 104.0f, 190.0f, 180.0f });
    g.fillEllipse({ 388.0f, 258.0f, 150.0f, 130.0f });
    g.fillEllipse({ 388.0f, 366.0f, 150.0f, 120.0f });
    g.setColour(kIndigo.withAlpha(0.10f));
    g.fillEllipse({ 756.0f, 260.0f, 150.0f, 140.0f });

    drawPanelTitle(g, panel2, "II. BOKASHI IN CODE",
                   "DIFFUSER & SIXTEEN-BLOCK FDN", titleFont, subtitleFont, panel2.getX() + 16.0f);

    // Hexagon FDN diagram (right of the Panel II knobs).
    g.setFont(hardware().makeRegularFont(10.0f));
    g.setColour(kInkSoft);
    drawCentredText(g, "cross-feed - orthogonal scattering", { 560.0f, 126.0f, 180.0f, 16.0f });
    drawHexGrid(g, { 560.0f, 146.0f, 180.0f, 246.0f });
    g.setFont(hardware().makeBoldFont(12.0f));
    g.setColour(kInk);
    drawCentredText(g, "FDN x16", { 560.0f, 396.0f, 180.0f, 18.0f });
    g.setFont(hardware().makeRegularFont(10.0f));
    g.setColour(kInkSoft);
    drawCentredText(g, "16-CHANNEL FDN - PRIME DELAYS - HADAMARD MATRIX",
                    { 386.0f, 458.0f, 368.0f, 16.0f });

    // Size room name under the Size knob (display only).
    g.setFont(hardware().makeMediumFont(10.5f));
    g.setColour(kInk);
    drawCentredText(g, sizeRoomName(processorRef.sizeParam->get()),
                    { 402.0f, 468.0f, 126.0f, 15.0f });

    // --- Panel I early-reflections diagram, drawn from the DSP tap table ---
    {
        const juce::Rectangle<float> diagram(24.0f, 330.0f, 336.0f, 84.0f);
        const float baseline = diagram.getBottom() - 20.0f;
        g.setColour(kInkSoft.withAlpha(0.7f));
        g.drawHorizontalLine(static_cast<int>(baseline), diagram.getX(), diagram.getRight());
        g.setColour(kInk);
        for (const auto& tap : PluginProcessor::kEarlyTaps)
        {
            const float x = diagram.getX() + 12.0f
                + (tap.timeMs / 140.0f) * (diagram.getWidth() - 24.0f);
            const float h = tap.rawGain * (diagram.getHeight() - 34.0f);
            const float tipY = tap.pan < 0.0f ? baseline - h : baseline + h * 0.55f;
            g.drawLine(x, baseline, x, tipY, 1.2f);
        }
        g.setFont(hardware().makeMediumFont(11.0f));
        g.setColour(kInk);
        g.drawText("L", juce::Rectangle<float> { diagram.getX(), diagram.getBottom() - 17.0f, 16.0f, 14.0f },
                   juce::Justification::centredLeft, true);
        g.setColour(kInkSoft);
        for (int dot = 0; dot < 10; ++dot)
        {
            const float x = diagram.getX() + 38.0f + static_cast<float>(dot) * 28.0f;
            g.fillEllipse({ x, diagram.getBottom() - 9.0f, 3.0f, 3.0f });
        }
        g.setColour(kInk);
        g.setFont(hardware().makeMediumFont(11.0f));
        g.drawText("R", juce::Rectangle<float> { diagram.getRight() - 16.0f, diagram.getBottom() - 17.0f, 16.0f, 14.0f },
                   juce::Justification::centredRight, true);

        g.setFont(hardware().makeRegularFont(10.5f));
        g.setColour(kInkSoft);
        drawCentredText(g, "cedar - shoji - stone lantern - ITD spread",
                        { 18.0f, 416.0f, 348.0f, 16.0f });
        g.setFont(hardware().makeMediumFont(9.0f));
        g.drawText("SOFT", juce::Rectangle<float> { 306.0f, 465.0f, 50.0f, 13.0f },
                   juce::Justification::centredRight, true);
    }

    // --- Panel III ---
    drawPanelTitle(g, panel3, "III. ABSORBENCY OF PAPER",
                   "DAMPING & TEXTURE", titleFont, subtitleFont, panel3.getX() + 16.0f);
    g.setColour(kInkSoft.withAlpha(0.6f));
    g.drawHorizontalLine(112, panel3.getX() + 16.0f, panel3.getRight() - 16.0f);

    g.setFont(hardware().makeBoldFont(11.0f));
    g.setColour(kInk);
    g.drawText("HIGH", juce::Rectangle<float> { 1072.0f, 102.0f, 64.0f, 14.0f },
               juce::Justification::centredRight, true);
    drawDroplet(g, { 1156.0f, 133.0f }, 5.0f, kIndigo.withAlpha(0.85f));
    drawDroplet(g, { 1156.0f, 185.0f }, 5.0f, kIndigo.withAlpha(0.85f));

    g.setFont(hardware().makeRegularFont(9.0f));
    g.setColour(kInkSoft);
    drawCentredText(g, "soft-clip / even harmonics", { 770.0f, 378.0f, 124.0f, 13.0f });

    g.setFont(hardware().makeBoldFont(12.0f));
    g.setColour(kInk);
    drawCentredText(g, "MODULATION", { 894.0f, 268.0f, 172.0f, 18.0f });
    g.setFont(hardware().makeRegularFont(9.0f));
    g.setColour(kInkSoft);
    drawCentredText(g, "asynchronous - willow drift - cubic interpolation",
                    { 884.0f, 382.0f, 284.0f, 14.0f });

    g.setFont(hardware().makeMediumFont(9.5f));
    g.setColour(kInkSoft);
    g.drawText("DRY", juce::Rectangle<float> { 854.0f, 433.0f, 40.0f, 13.0f },
               juce::Justification::centredLeft, true);
    g.drawText("WET", juce::Rectangle<float> { 1114.0f, 433.0f, 40.0f, 13.0f },
               juce::Justification::centredRight, true);

    drawMeterStrip(g, meterBounds, displayLevel);

    // --- Panel V ---
    g.setFont(hardware().makeBoldFont(17.0f));
    g.setColour(kInk);
    g.drawText("V. THE TWELVE CARDS\nMACRO-TOPOLOGY\nMORPHING",
               juce::Rectangle<float> { 26.0f, 524.0f, 285.0f, 78.0f }, juce::Justification::topLeft, true);
    g.setFont(hardware().makeRegularFont(10.0f));
    g.setColour(kInkSoft);
    g.drawText("deep diffusion - dark tail - rain drift",
               juce::Rectangle<float> { 26.0f, 608.0f, 285.0f, 14.0f }, juce::Justification::centredLeft, true);

    // Hanko stamp accent beside the card title.
    const juce::Rectangle<float> stamp(282.0f, 532.0f, 22.0f, 22.0f);
    g.setColour(kAccentRed.withAlpha(0.9f));
    g.fillRoundedRectangle(stamp, 3.0f);
    g.setFont(cjkFont.withHeight(11.0f));
    g.setColour(juce::Colour(0xFFF3ECD9));
    g.drawText("余韻", stamp, juce::Justification::centred, true);

    // --- Footer ---
    g.setColour(kCreamText.withAlpha(0.35f));
    g.drawHorizontalLine(656, 10.0f, bounds.getRight() - 10.0f);
    g.setFont(hardware().makeRegularFont(10.0f));
    g.setColour(kCreamText.withAlpha(0.9f));
    g.drawText("INPUT -> DIFFUSER -> FDN16 -> DAMPING -> MOD -> OUTPUT",
               juce::Rectangle<float> { 10.0f, 664.0f, 430.0f, 16.0f }, juce::Justification::centredLeft, true);
    g.setFont(hardware().makeRegularFont(12.5f));
    g.drawText("- when the bell stops, the paper drinks the sound -",
               juce::Rectangle<float> { 380.0f, 660.0f, 420.0f, 20.0f }, juce::Justification::centred, true);
    g.setFont(hardware().makeRegularFont(10.0f));
    g.drawText("TAP THE CARD TO MORPH - HOLD SHIFT FOR FINE",
               juce::Rectangle<float> { 820.0f, 664.0f, 350.0f, 16.0f }, juce::Justification::centredRight, true);
}
