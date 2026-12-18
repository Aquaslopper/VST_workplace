#include "SpaceEchoEditor.h"

#include <cmath>

namespace
{
constexpr int kWidth = 640;
constexpr int kHeight = 470;
constexpr int kTitleHeight = 66;

const juce::Colour kChampagne { 0xFFE6E0CC };
const juce::Colour kSilver    { 0xFFB3B2AA };
const juce::Colour kGreen     { 0xFF1F7A4D };
const juce::Colour kGreenLite { 0xFF4BA876 };
const juce::Colour kInk       { 0xFF1D1F1C };
const juce::Colour kIvory     { 0xFFF8F5EC };

const float kStartAngle = juce::MathConstants<float>::pi * 1.25f;
const float kEndAngle = juce::MathConstants<float>::pi * 2.75f;

juce::String modeName(int modeIndex)
{
    if (modeIndex <= 3)
        return "REPEAT";
    if (modeIndex == 11)
        return "REVERB ONLY";
    return "ECHO + REVERB";
}

juce::RangedAudioParameter* findParameter(juce::AudioProcessor& processor, const char* paramId)
{
    for (auto* param : processor.getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            if (withId->paramID == paramId)
                return dynamic_cast<juce::RangedAudioParameter*>(param);
    return nullptr;
}
} // namespace

void SpaceEchoEditor::KnobLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                                        float sliderPosProportional, float rotaryStartAngle,
                                                        float rotaryEndAngle, juce::Slider&)
{
    const auto area = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                             static_cast<float>(width), static_cast<float>(height)).reduced(2.0f);
    const auto centre = area.getCentre();
    const float r = juce::jmin(area.getWidth(), area.getHeight()) * 0.5f;
    const float angle = rotaryStartAngle + sliderPosProportional * (rotaryEndAngle - rotaryStartAngle);

    // Drop shadow
    g.setColour(juce::Colours::black.withAlpha(0.28f));
    g.fillEllipse(area.translated(0.0f, 2.5f));

    // Silver bezel
    juce::ColourGradient bezel(juce::Colour(0xFFF7F4EA), centre.x - r * 0.6f, centre.y - r,
                               juce::Colour(0xFF77766F), centre.x + r * 0.6f, centre.y + r, false);
    bezel.addColour(0.5, juce::Colour(0xFFCDCBC2));
    g.setGradientFill(bezel);
    g.fillEllipse(area);

    // Green value arc on a faint track
    const float arcR = r * 0.86f;
    juce::Path track;
    track.addCentredArc(centre.x, centre.y, arcR, arcR, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
    g.setColour(kGreen.withAlpha(0.22f));
    g.strokePath(track, juce::PathStrokeType(4.0f));

    juce::Path value;
    value.addCentredArc(centre.x, centre.y, arcR, arcR, 0.0f, rotaryStartAngle, angle, true);
    g.setColour(kGreen);
    g.strokePath(value, juce::PathStrokeType(4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Dark knob cap
    const float capR = r * 0.70f;
    const auto cap = juce::Rectangle<float>(capR * 2.0f, capR * 2.0f).withCentre(centre);
    juce::ColourGradient capGrad(juce::Colour(0xFF4A4B47), centre.x - capR * 0.5f, centre.y - capR * 0.7f,
                                 juce::Colour(0xFF121311), centre.x + capR * 0.5f, centre.y + capR * 0.8f, false);
    g.setGradientFill(capGrad);
    g.fillEllipse(cap);
    g.setColour(juce::Colours::white.withAlpha(0.10f));
    g.drawEllipse(cap, 1.0f);

    // Ivory pointer
    juce::Path pointer;
    pointer.startNewSubPath(centre.x + std::sin(angle) * capR * 0.30f, centre.y - std::cos(angle) * capR * 0.30f);
    pointer.lineTo(centre.x + std::sin(angle) * capR * 0.88f, centre.y - std::cos(angle) * capR * 0.88f);
    g.setColour(kIvory);
    g.strokePath(pointer, juce::PathStrokeType(2.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

SpaceEchoEditor::SpaceEchoEditor(PluginProcessor& processor)
    : juce::AudioProcessorEditor(processor)
{
    setSize(kWidth, kHeight);

    // Centrepiece: the Mode Selector.
    addControl(processor, "mode", { 320, 190 }, 150, {}, true);

    // Row A: Repeat Rate (left) and Intensity (right).
    addControl(processor, "repeat_rate", { 125, 190 }, 108, "REPEAT RATE", false);
    addControl(processor, "intensity", { 515, 190 }, 108, "INTENSITY", false);

    // Row B: tone (wet echo only) and levels.
    addControl(processor, "bass", { 110, 375 }, 84, "BASS", false);
    addControl(processor, "treble", { 240, 375 }, 84, "TREBLE", false);
    addControl(processor, "echo_volume", { 400, 375 }, 84, "ECHO VOLUME", false);
    addControl(processor, "reverb_volume", { 530, 375 }, 84, "REVERB VOLUME", false);

    startTimerHz(20);
}

void SpaceEchoEditor::addControl(PluginProcessor& processor, const char* paramId, juce::Point<int> centre,
                                 int diameter, const juce::String& label, bool isMode)
{
    auto* param = findParameter(processor, paramId);
    if (param == nullptr)
        return;

    Control control;
    control.parameter = param;
    control.centre = centre;
    control.diameter = diameter;
    control.label = label;
    control.isMode = isMode;

    control.slider = std::make_unique<juce::Slider>(juce::Slider::RotaryHorizontalVerticalDrag,
                                                    juce::Slider::NoTextBox);
    juce::Slider* slider = control.slider.get();
    slider->setLookAndFeel(&knobLook);
    slider->setRotaryParameters(kStartAngle, kEndAngle, true);
    // The slider works in normalised units; the Mode switch steps in 1/11 increments (12 positions).
    slider->setRange(0.0, 1.0, isMode ? 1.0 / 11.0 : 0.0);
    slider->setBounds(centre.x - diameter / 2, centre.y - diameter / 2, diameter, diameter);
    addAndMakeVisible(slider);

    control.attachment = std::make_unique<juce::ParameterAttachment>(
        *param,
        [slider](float normalised) { slider->setValue(normalised, juce::dontSendNotification); },
        nullptr);

    juce::ParameterAttachment* attachment = control.attachment.get();
    slider->onDragStart = [attachment] { attachment->beginGesture(); };
    slider->onValueChange = [attachment, slider] { attachment->setValueAsPartOfGesture(static_cast<float>(slider->getValue())); };
    slider->onDragEnd = [attachment] { attachment->endGesture(); };
    attachment->sendInitialUpdate();

    controls.push_back(std::move(control));
}

void SpaceEchoEditor::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds();
    const int w = bounds.getWidth();
    const int h = bounds.getHeight();

    // Champagne-to-silver metal panel with fine horizontal grain
    juce::ColourGradient metal(kChampagne, 0.0f, 0.0f, kSilver, 0.0f, static_cast<float>(h), false);
    g.setGradientFill(metal);
    g.fillAll();

    g.setColour(juce::Colours::white.withAlpha(0.035f));
    for (int y = kTitleHeight + 4; y < h; y += 3)
        g.drawHorizontalLine(y, 0.0f, static_cast<float>(w));

    // Green title band with a white rule
    g.setColour(kGreen);
    g.fillRect(0, 0, w, kTitleHeight);
    g.setColour(kGreenLite);
    g.fillRect(0, kTitleHeight, w, 3);

    g.setColour(kIvory);
    g.setFont(hardware.makeBoldFont(28.0f));
    g.drawText("SPACE ECHO", juce::Rectangle<int>(0, 6, w, 36), juce::Justification::centred, false);
    g.setFont(hardware.makeMediumFont(11.0f));
    g.drawText("TAPE ECHO  /  SPRING REVERB", juce::Rectangle<int>(0, 40, w, 18),
               juce::Justification::centred, false);

    // Divider between the Mode/Repeat/Intensity row and the tone/level row
    g.setColour(kGreen.withAlpha(0.35f));
    g.drawHorizontalLine(302, 40.0f, static_cast<float>(w - 40));

    // Section captions
    g.setColour(kGreen);
    g.setFont(hardware.makeBoldFont(11.0f));
    g.drawText("TONE", juce::Rectangle<int>(115, 316, 120, 14), juce::Justification::centred, false);
    g.drawText("LEVEL", juce::Rectangle<int>(405, 316, 120, 14), juce::Justification::centred, false);

    // Screws
    hardware.drawScrew(g, 18.0f, 84.0f, 4.5f);
    hardware.drawScrew(g, static_cast<float>(w - 18), 84.0f, 4.5f);
    hardware.drawScrew(g, 18.0f, static_cast<float>(h - 18), 4.5f);
    hardware.drawScrew(g, static_cast<float>(w - 18), static_cast<float>(h - 18), 4.5f);

    // Mode numbers around the centre knob, with the active position highlighted
    int modeIndex = 6;
    for (const auto& control : controls)
        if (control.isMode)
            modeIndex = juce::jlimit(0, 11, juce::roundToInt(control.parameter->getValue() * 11.0f));

    for (const auto& control : controls)
    {
        if (!control.isMode)
            continue;

        const float cx = static_cast<float>(control.centre.x);
        const float cy = static_cast<float>(control.centre.y);
        const float ring = static_cast<float>(control.diameter) * 0.5f + 22.0f;
        g.setFont(hardware.makeBoldFont(13.0f));
        for (int i = 0; i < 12; ++i)
        {
            const float angle = kStartAngle + (static_cast<float>(i) / 11.0f) * (kEndAngle - kStartAngle);
            const float px = cx + std::sin(angle) * ring;
            const float py = cy - std::cos(angle) * ring;
            g.setColour(i == modeIndex ? kGreen : kInk);
            g.drawText(juce::String(i + 1), juce::Rectangle<int>(juce::roundToInt(px) - 10, juce::roundToInt(py) - 8, 20, 16),
                       juce::Justification::centred, false);
        }

        g.setColour(kGreen);
        g.setFont(hardware.makeBoldFont(11.5f));
        g.drawText("MODE " + juce::String(modeIndex + 1) + "  /  " + modeName(modeIndex),
                   juce::Rectangle<int>(control.centre.x - 130, control.centre.y + control.diameter / 2 + 16, 260, 16),
                   juce::Justification::centred, false);
    }

    // Labels and live values under each knob
    for (const auto& control : controls)
    {
        if (control.isMode)
            continue;

        const int labelY = control.centre.y + control.diameter / 2 + 6;
        g.setColour(kInk);
        g.setFont(hardware.makeBoldFont(11.0f));
        g.drawText(control.label, juce::Rectangle<int>(control.centre.x - 80, labelY, 160, 14),
                   juce::Justification::centred, false);

        g.setColour(kGreen);
        g.setFont(hardware.makeMediumFont(11.0f));
        g.drawText(control.parameter->getCurrentValueAsText(),
                   juce::Rectangle<int>(control.centre.x - 80, labelY + 14, 160, 14),
                   juce::Justification::centred, false);
    }

    // Panel outline
    g.setColour(kInk.withAlpha(0.55f));
    g.drawRect(bounds, 2);
}

juce::AudioProcessorEditor* createSpaceEchoEditor(PluginProcessor& processor)
{
    return new SpaceEchoEditor(processor);
}
