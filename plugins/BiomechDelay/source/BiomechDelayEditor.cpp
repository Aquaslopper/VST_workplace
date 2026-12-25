#include "BiomechDelayEditor.h"
#include "PluginProcessor.h"
#include <cmath>

namespace
{
const juce::Colour kVoidBg      { 0xff090808 };
const juce::Colour kCavernDark  { 0xff141210 };
const juce::Colour kChitinMid   { 0xff2b2824 };
const juce::Colour kChitinEdge  { 0xff4c4842 };
const juce::Colour kBoneMid     { 0xff8a8478 };
const juce::Colour kBoneLight   { 0xffcbc3b2 };
const juce::Colour kIrisGlow    { 0xffded5be };

struct KnobSpec
{
    const char* paramId;
    const char* title;
    const char* suffix;
};

constexpr std::array<KnobSpec, 10> kKnobSpecs {{
    { "time",      "TIME",       " ms" },
    { "feedback",  "FEEDBACK",   " %"  },
    { "damping",   "DAMPING",    " Hz" },
    { "spread",    "SPREAD",     " %"  },
    { "mix",       "MIX",        " %"  },
    { "warpRate",  "WARP RATE",  " Hz" },
    { "warpDepth", "WARP DEPTH", " %"  },
    { "ghostMix",  "GHOST",      " %"  },
    { "ghostFreq", "GHOST FREQ", " Hz" },
    { "grit",      "GRIT",       " %"  }
}};
} // namespace

GigerLookAndFeel::GigerLookAndFeel()
{
    setColour(juce::Slider::textBoxTextColourId, kBoneLight);
    setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour(0x990c0b0a));
}

void GigerLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                        float sliderPos, float rotaryStartAngle, float rotaryEndAngle,
                                        juce::Slider&)
{
    const auto bounds = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                               static_cast<float>(width), static_cast<float>(height)).reduced(6.0f);
    const auto radius = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const auto cx = bounds.getCentreX();
    const auto cy = bounds.getCentreY();
    const auto angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);

    // Outer recessed biomechanical socket
    juce::ColourGradient socketGrad(kVoidBg, cx, cy - radius, kChitinMid, cx, cy + radius, false);
    g.setGradientFill(socketGrad);
    g.fillEllipse(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);

    // Ribbed notched bone tick marks around the dial
    constexpr int numTicks = 17;
    for (int i = 0; i < numTicks; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(numTicks - 1);
        const float a = rotaryStartAngle + t * (rotaryEndAngle - rotaryStartAngle);
        const bool active = t <= sliderPos + 0.001f;
        const float innerR = radius * 0.80f;
        const float outerR = radius * (i % 4 == 0 ? 1.01f : 0.94f);
        g.setColour(active ? kBoneLight : kChitinEdge.withAlpha(0.75f));
        g.drawLine(cx + std::sin(a) * innerR, cy - std::cos(a) * innerR,
                   cx + std::sin(a) * outerR, cy - std::cos(a) * outerR,
                   i % 4 == 0 ? 2.0f : 1.1f);
    }

    // Main sculpted metallic-bone valve cap
    const float capR = radius * 0.68f;
    juce::ColourGradient capGrad(kBoneMid.darker(0.35f), cx - capR * 0.35f, cy - capR * 0.5f,
                                 kVoidBg.brighter(0.08f), cx + capR * 0.5f, cy + capR * 0.6f, true);
    g.setGradientFill(capGrad);
    g.fillEllipse(cx - capR, cy - capR, capR * 2.0f, capR * 2.0f);

    g.setColour(kChitinEdge);
    g.drawEllipse(cx - capR, cy - capR, capR * 2.0f, capR * 2.0f, 1.4f);

    // Inner iris ring
    const float irisR = capR * 0.62f;
    g.setColour(kVoidBg);
    g.fillEllipse(cx - irisR, cy - irisR, irisR * 2.0f, irisR * 2.0f);
    g.setColour(kBoneMid.withAlpha(0.45f));
    g.drawEllipse(cx - irisR, cy - irisR, irisR * 2.0f, irisR * 2.0f, 1.0f);

    // Subtle concentric skeletal arc showing value
    juce::Path arc;
    arc.addCentredArc(cx, cy, radius * 0.74f, radius * 0.74f, 0.0f, rotaryStartAngle, angle, true);
    g.setColour(kIrisGlow.withAlpha(0.85f));
    g.strokePath(arc, juce::PathStrokeType(2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Pointer needle (bone spine)
    const float ptrLen = capR * 0.90f;
    const float px = cx + std::sin(angle) * ptrLen;
    const float py = cy - std::cos(angle) * ptrLen;
    g.setColour(kIrisGlow);
    g.drawLine(cx, cy, px, py, 2.4f);

    // Center ocular dot
    g.setColour(kBoneLight);
    g.fillEllipse(cx - 2.6f, cy - 2.6f, 5.2f, 5.2f);
}

void GigerLookAndFeel::drawLabel(juce::Graphics& g, juce::Label& label)
{
    g.fillAll(label.findColour(juce::Label::backgroundColourId));
    g.setColour(label.findColour(juce::Label::textColourId));
    g.setFont(label.getFont());
    g.drawFittedText(label.getText(), label.getLocalBounds().reduced(2, 0),
                     label.getJustificationType(), 1);
}

BiomechDelayEditor::BiomechDelayEditor(BiomechDelayProcessor& processor)
    : AudioProcessorEditor(&processor), processor_(processor)
{
    setLookAndFeel(&lookAndFeel_);

    for (std::size_t i = 0; i < kNumKnobs; ++i)
    {
        auto& knob = knobs_[i];
        const auto& spec = kKnobSpecs[i];

        knob.slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        knob.slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 78, 18);
        knob.slider.setTextValueSuffix(spec.suffix);
        knob.slider.setLookAndFeel(&lookAndFeel_);
        addAndMakeVisible(knob.slider);

        knob.titleLabel.setText(spec.title, juce::dontSendNotification);
        knob.titleLabel.setJustificationType(juce::Justification::centred);
        knob.titleLabel.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        knob.titleLabel.setColour(juce::Label::textColourId, kBoneLight);
        knob.titleLabel.setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
        addAndMakeVisible(knob.titleLabel);

        knob.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            processor_.parameters, spec.paramId, knob.slider);
    }

    setSize(760, 420);
}

BiomechDelayEditor::~BiomechDelayEditor()
{
    for (auto& knob : knobs_)
        knob.slider.setLookAndFeel(nullptr);
    setLookAndFeel(nullptr);
}

void BiomechDelayEditor::drawRibCage(juce::Graphics& g, juce::Rectangle<float> bounds) const
{
    const float w = bounds.getWidth();
    const float h = bounds.getHeight();
    const int numRibs = 9;

    for (int i = 0; i < numRibs; ++i)
    {
        const float y = bounds.getY() + 42.0f + static_cast<float>(i) * ((h - 84.0f) / static_cast<float>(numRibs - 1));
        const float curve = 28.0f + std::sin(static_cast<float>(i) * 0.45f) * 14.0f;

        // Left skeletal rib
        juce::Path leftRib;
        leftRib.startNewSubPath(bounds.getX() - 4.0f, y - 8.0f);
        leftRib.cubicTo(bounds.getX() + 26.0f, y - curve, bounds.getX() + 54.0f, y + curve * 0.6f, bounds.getX() + 92.0f, y + 6.0f);
        g.setColour(kChitinMid.withAlpha(0.70f));
        g.strokePath(leftRib, juce::PathStrokeType(7.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour(kBoneMid.withAlpha(0.28f));
        g.strokePath(leftRib, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // Right skeletal rib (mirrored)
        juce::Path rightRib;
        rightRib.startNewSubPath(bounds.getRight() + 4.0f, y - 8.0f);
        rightRib.cubicTo(bounds.getRight() - 26.0f, y - curve, bounds.getRight() - 54.0f, y + curve * 0.6f, bounds.getRight() - 92.0f, y + 6.0f);
        g.setColour(kChitinMid.withAlpha(0.70f));
        g.strokePath(rightRib, juce::PathStrokeType(7.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour(kBoneMid.withAlpha(0.28f));
        g.strokePath(rightRib, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Subtle upper cathedral arch
    juce::Path arch;
    arch.startNewSubPath(w * 0.08f, h * 0.22f);
    arch.quadraticTo(w * 0.5f, -h * 0.06f, w * 0.92f, h * 0.22f);
    g.setColour(kChitinEdge.withAlpha(0.35f));
    g.strokePath(arch, juce::PathStrokeType(2.2f));
}

void BiomechDelayEditor::drawSpineConduit(juce::Graphics& g, float x, float topY, float bottomY) const
{
    g.setColour(kChitinMid.withAlpha(0.85f));
    g.drawLine(x, topY, x, bottomY, 4.0f);

    const float step = 16.0f;
    for (float y = topY; y < bottomY; y += step)
    {
        g.setColour(kChitinEdge.withAlpha(0.65f));
        g.fillRoundedRectangle(x - 6.0f, y, 12.0f, 6.0f, 2.5f);
        g.setColour(kBoneMid.withAlpha(0.35f));
        g.drawLine(x - 4.0f, y + 2.0f, x + 4.0f, y + 2.0f, 1.0f);
    }
}

void BiomechDelayEditor::drawPanelFrame(juce::Graphics& g, juce::Rectangle<float> area, const juce::String& heading) const
{
    g.setColour(juce::Colour(0xc8141210));
    g.fillRoundedRectangle(area, 12.0f);

    g.setColour(kChitinEdge.withAlpha(0.8f));
    g.drawRoundedRectangle(area, 12.0f, 1.5f);

    g.setColour(kBoneMid.withAlpha(0.35f));
    g.drawRoundedRectangle(area.reduced(3.0f), 9.0f, 0.8f);

    g.setColour(kBoneLight.withAlpha(0.75f));
    g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
    g.drawText(heading, area.withHeight(22.0f).reduced(14.0f, 2.0f), juce::Justification::centredLeft);
}

void BiomechDelayEditor::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();

    // Dark obsidian radial cavern background
    juce::ColourGradient bgGrad(kCavernDark.brighter(0.08f), bounds.getCentreX(), bounds.getY() + 60.0f,
                                kVoidBg, bounds.getCentreX(), bounds.getBottom(), true);
    g.setGradientFill(bgGrad);
    g.fillRect(bounds);

    drawRibCage(g, bounds);
    drawSpineConduit(g, 24.0f, 54.0f, bounds.getBottom() - 28.0f);
    drawSpineConduit(g, bounds.getRight() - 24.0f, 54.0f, bounds.getBottom() - 28.0f);

    // Header
    g.setColour(kBoneLight);
    g.setFont(juce::Font(juce::FontOptions(26.0f, juce::Font::bold)));
    g.drawText("BIOMECH DELAY", 0, 14, getWidth(), 32, juce::Justification::centred);

    g.setColour(kBoneMid);
    g.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::plain)));
    g.drawText("XENO-MEMBRANE FEEDBACK MATRIX", 0, 44, getWidth(), 16, juce::Justification::centred);

    // Two sculpted biomechanical chamber panels
    drawPanelFrame(g, juce::Rectangle<float>(48.0f, 70.0f, bounds.getWidth() - 96.0f, 160.0f), "CORE DELAY CHAMBER");
    drawPanelFrame(g, juce::Rectangle<float>(48.0f, 244.0f, bounds.getWidth() - 96.0f, 160.0f), "MUTATION & EXOSKELETON");
}

void BiomechDelayEditor::resized()
{
    const int marginX = 64;
    const int usableW = getWidth() - marginX * 2;
    const int colW = usableW / 5;

    for (std::size_t i = 0; i < 5; ++i)
    {
        const int x = marginX + static_cast<int>(i) * colW;
        // Row 1: Core Delay Chamber
        knobs_[i].titleLabel.setBounds(x, 96, colW, 18);
        knobs_[i].slider.setBounds(x + 6, 114, colW - 12, 108);

        // Row 2: Mutation & Exoskeleton
        const auto j = i + 5;
        knobs_[j].titleLabel.setBounds(x, 270, colW, 18);
        knobs_[j].slider.setBounds(x + 6, 288, colW - 12, 108);
    }
}
