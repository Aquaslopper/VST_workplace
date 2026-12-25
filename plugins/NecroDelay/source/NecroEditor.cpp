#include "NecroEditor.h"
#include <cmath>

namespace
{
constexpr int kEditorWidth = 640;
constexpr int kEditorHeight = 430;
constexpr int kHeaderBottom = 42;

const juce::Colour kBoneLight { 0xFFEDE6D2 };
const juce::Colour kBone      { 0xFFC9BFA5 };
const juce::Colour kBoneDark  { 0xFF4A463C };
const juce::Colour kInk       { 0xFF050504 };
const juce::Colour kAcid      { 0xFF9CD06A };

juce::Point<float> pointOnCircle(juce::Point<float> centre, float radius, float angle)
{
    // JUCE rotary convention: 0 rad points up, angles run clockwise.
    return { centre.x + radius * std::sin(angle), centre.y - radius * std::cos(angle) };
}
} // namespace

void NecroLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                        float sliderPosProportional, float rotaryStartAngle,
                                        float rotaryEndAngle, juce::Slider& slider)
{
    juce::ignoreUnused(slider);

    const auto area = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                             static_cast<float>(width), static_cast<float>(height));
    const auto centre = area.getCentre();
    const float radius = juce::jmin(area.getWidth(), area.getHeight()) * 0.5f - 9.0f;
    const float angle = rotaryStartAngle + sliderPosProportional * (rotaryEndAngle - rotaryStartAngle);

    // Vertebra-like tick teeth around the rim.
    for (int tooth = 0; tooth <= 10; ++tooth)
    {
        const float toothAngle = rotaryStartAngle + static_cast<float>(tooth) * (rotaryEndAngle - rotaryStartAngle) / 10.0f;
        const auto inner = pointOnCircle(centre, radius + 3.0f, toothAngle);
        const auto outer = pointOnCircle(centre, radius + 7.0f, toothAngle);
        g.setColour(kBone.withAlpha(0.45f));
        g.drawLine(juce::Line<float>(inner, outer), 1.2f);
    }

    // Chrome bezel: light from the upper left.
    juce::ColourGradient chrome(kBoneLight, centre.x - radius * 0.6f, centre.y - radius * 0.7f,
                                kBoneDark, centre.x + radius, centre.y + radius, false);
    chrome.addColour(0.5, kBone);
    g.setGradientFill(chrome);
    g.fillEllipse(juce::Rectangle<float>(radius * 2.0f, radius * 2.0f).withCentre(centre));

    g.setColour(kInk);
    g.fillEllipse(juce::Rectangle<float>(radius * 1.64f, radius * 1.64f).withCentre(centre));
    g.setColour(kBoneDark);
    g.drawEllipse(juce::Rectangle<float>(radius * 1.4f, radius * 1.4f).withCentre(centre), 1.0f);

    // Sinew track and value arc.
    const float arcRadius = radius * 0.9f;
    juce::Path track;
    track.addCentredArc(centre.x, centre.y, arcRadius, arcRadius, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
    g.setColour(juce::Colour(0xFF23261F));
    g.strokePath(track, juce::PathStrokeType(2.5f));

    juce::Path valueArc;
    valueArc.addCentredArc(centre.x, centre.y, arcRadius, arcRadius, 0.0f, rotaryStartAngle, angle, true);
    g.setColour(kAcid);
    g.strokePath(valueArc, juce::PathStrokeType(2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Needle: a tapered spur growing out of the hub.
    const auto base = pointOnCircle(centre, radius * 0.1f, angle);
    const auto tip = pointOnCircle(centre, radius * 0.72f, angle);
    const float normalX = std::cos(angle);
    const float normalY = std::sin(angle);
    const float halfWidth = 3.2f;
    juce::Path needle;
    needle.startNewSubPath(base.x - normalX * halfWidth, base.y - normalY * halfWidth);
    needle.lineTo(tip);
    needle.lineTo(base.x + normalX * halfWidth, base.y + normalY * halfWidth);
    needle.closeSubPath();
    g.setColour(kBoneLight);
    g.fillPath(needle);

    const float hubRadius = radius * 0.16f;
    g.setColour(kBoneDark);
    g.fillEllipse(juce::Rectangle<float>(hubRadius * 2.0f, hubRadius * 2.0f).withCentre(centre));
    g.setColour(kInk);
    g.fillEllipse(juce::Rectangle<float>(hubRadius * 1.2f, hubRadius * 1.2f).withCentre(centre));
}

NecroEditor::NecroEditor(PluginProcessor& owner)
    : BasePluginEditor(owner, CustomPanel {})
{
    setLookAndFeel(&necroLook);

    // Row 1: Time, Feedback, Bite, Warp. Row 2: Spine, Pulse, Mix.
    auto place = [this, &owner](const juce::String& id, const juce::String& label, juce::Rectangle<int> bounds)
    {
        if (auto* param = owner.parameters.getParameter(id))
            placeControl(*param, label, bounds);
    };

    place("time", "Time", { 20, 60, 150, 150 });
    place("feedback", "Feedback", { 170, 60, 150, 150 });
    place("bite", "Bite", { 320, 60, 150, 150 });
    place("warp", "Warp", { 470, 60, 150, 150 });

    place("spine", "Spine", { 95, 232, 150, 150 });
    place("pulse", "Pulse", { 245, 232, 150, 150 });
    place("mix", "Mix", { 395, 232, 150, 150 });

    setSize(kEditorWidth, kEditorHeight);
}

NecroEditor::~NecroEditor()
{
    setLookAndFeel(nullptr);
}

void NecroEditor::paintArtwork(juce::Graphics& g, int width, int height)
{
    const float w = static_cast<float>(width);
    const float h = static_cast<float>(height);
    const float spineX = w * 0.5f;

    // Airbrushed ground: a faint sickly core falling off to black.
    juce::ColourGradient ground(juce::Colour(0xFF2A2C24), spineX, h * 0.45f,
                                kInk, spineX + w * 0.8f, h * 0.45f, true);
    g.setGradientFill(ground);
    g.fillAll();

    juce::ColourGradient glow(juce::Colour(0x307FA84A), spineX, h * 0.92f,
                              juce::Colour(0x00000000), spineX, h * 0.2f, false);
    g.setGradientFill(glow);
    g.fillRect(juce::Rectangle<float>(0.0f, 0.0f, w, h));

    // Ribs curve out from the spine, mirrored on each side.
    juce::Path ribs;
    for (int rib = 0; rib < 9; ++rib)
    {
        const float y = 74.0f + static_cast<float>(rib) * 38.0f;
        for (const float side : { -1.0f, 1.0f })
        {
            ribs.startNewSubPath(spineX, y);
            ribs.cubicTo(spineX + side * 70.0f, y - 16.0f,
                         spineX + side * 220.0f, y + 8.0f,
                         spineX + side * 300.0f, y + 66.0f);
        }
    }
    g.setColour(kBone.withAlpha(0.05f));
    g.strokePath(ribs, juce::PathStrokeType(6.0f));
    g.setColour(kBone.withAlpha(0.14f));
    g.strokePath(ribs, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Spinal column with vertebrae and a canal line.
    g.setColour(kBone.withAlpha(0.10f));
    g.fillRect(juce::Rectangle<float>(spineX - 1.5f, 52.0f, 3.0f, h - 90.0f));
    for (int vertebra = 0; vertebra < 10; ++vertebra)
    {
        const float y = 62.0f + static_cast<float>(vertebra) * 38.0f;
        juce::ColourGradient bone(kBoneLight.withAlpha(0.32f), spineX, y - 8.0f,
                                  kBoneDark.withAlpha(0.10f), spineX, y + 8.0f, false);
        g.setGradientFill(bone);
        g.fillRoundedRectangle(juce::Rectangle<float>(22.0f, 14.0f).withCentre({ spineX, y }), 6.0f);

        g.setColour(kBoneDark.withAlpha(0.35f));
        g.fillEllipse(juce::Rectangle<float>(6.0f, 6.0f).withCentre({ spineX, y }));
    }

    // Biomechanical pipes along the base, with a bone highlight.
    juce::Path pipe;
    pipe.startNewSubPath(-10.0f, h - 46.0f);
    pipe.cubicTo(w * 0.22f, h - 6.0f, w * 0.34f, h - 98.0f, w * 0.5f, h - 40.0f);
    pipe.cubicTo(w * 0.66f, h + 4.0f, w * 0.8f, h - 70.0f, w + 10.0f, h - 34.0f);
    g.setColour(juce::Colour(0xFF0C0C0B));
    g.strokePath(pipe, juce::PathStrokeType(16.0f));
    g.setColour(kBone.withAlpha(0.22f));
    g.strokePath(pipe, juce::PathStrokeType(2.5f), juce::AffineTransform::translation(0.0f, -4.0f));

    // Frame.
    g.setColour(kBoneDark.withAlpha(0.8f));
    g.drawRoundedRectangle(juce::Rectangle<float>(w, h).reduced(1.0f), 4.0f, 2.0f);
}

void NecroEditor::resized()
{
    BasePluginEditor::resized();

    artwork = juce::Image(juce::Image::ARGB, getWidth(), getHeight(), true);
    juce::Graphics artworkGraphics(artwork);
    paintArtwork(artworkGraphics, getWidth(), getHeight());
}

void NecroEditor::paint(juce::Graphics& g)
{
    g.drawImageAt(artwork, 0, 0);

    const auto header = getLocalBounds().withHeight(kHeaderBottom);
    juce::ColourGradient rule(kBone.withAlpha(0.0f), 0.0f, static_cast<float>(kHeaderBottom),
                              kBone.withAlpha(0.45f), static_cast<float>(getWidth()) * 0.5f, static_cast<float>(kHeaderBottom), false);
    rule.addColour(1.0, kBone.withAlpha(0.0f));
    g.setGradientFill(rule);
    g.fillRect(juce::Rectangle<int>(0, kHeaderBottom, getWidth(), 1));

    // Same spaced title as the shared header, so the preset bar placement matches.
    juce::String spacedTitle;
    const auto upper = processor.getName().toUpperCase();
    for (int i = 0; i < upper.length(); ++i)
    {
        if (i > 0) spacedTitle << ' ';
        spacedTitle << upper[i];
    }
    g.setColour(kBoneLight);
    g.setFont(hardware().makeMediumFont(16.0f));
    g.drawText(spacedTitle, header.withTrimmedLeft(18), juce::Justification::centredLeft, false);
}
