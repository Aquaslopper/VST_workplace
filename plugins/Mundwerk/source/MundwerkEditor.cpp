#include "MundwerkEditor.h"
#include "PluginProcessor.h"
#include <algorithm>
#include <cmath>

namespace
{
const juce::Colour kAmber { 0xFFE3A145 };
// U+00E6 (æ): juce::String has no single-char constructor in JUCE 8.
const juce::String kAE = juce::String::charToString(0x00E6);
const juce::Colour kLabel { 0xFFD9D4C8 };
const juce::Colour kDimLabel { 0xFFA29D90 };
const juce::Colour kRecess { 0xFF171512 };
const juce::Colour kRecessEdge { 0xFF37322B };

constexpr int kEditorWidth = 820;
constexpr int kEditorHeight = 480;
constexpr int kPadX = 18;
constexpr int kPadY = 64;
constexpr int kPadW = 352;
constexpr int kPadH = 296;
constexpr int kCurveX = 398;
constexpr int kCurveY = 332;
constexpr int kCurveW = 412;
constexpr int kCurveH = 128;

const juce::Rectangle<int> kInMeterBounds { 606, 212, 204, 44 };
const juce::Rectangle<int> kOutMeterBounds { 606, 264, 204, 44 };

double clamp01(double x) noexcept
{
    return x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);
}

// Same weights as the DSP bank (PluginProcessor.cpp): the curve shows
// what the pad position does to the spectrum, at the current Shift/Q.
constexpr std::array<double, 3> kDisplayWeights { 1.0, -0.75, 0.50 };
} // namespace

MundwerkEditor::VowelPad::VowelPad(PluginProcessor& proc, HardwareLookAndFeel& look,
                                   juce::AudioParameterFloat* front, juce::AudioParameterFloat* open)
    : processor(proc), lookAndFeel(look), frontParam(front), openParam(open)
{
    setInterceptsMouseClicks(true, false);
    setMouseCursor(juce::MouseCursor::CrosshairCursor);
}

juce::Rectangle<float> MundwerkEditor::VowelPad::plotBounds() const noexcept
{
    const auto bounds = getLocalBounds().toFloat();
    return { bounds.getX() + 34.0f, bounds.getY() + 24.0f,
             bounds.getWidth() - 68.0f, bounds.getHeight() - 78.0f };
}

void MundwerkEditor::VowelPad::setFromPosition(juce::Point<float> position)
{
    if (frontParam == nullptr || openParam == nullptr)
        return;

    const auto plot = plotBounds();
    const double backness = clamp01((position.x - plot.getX()) / plot.getWidth());
    const double openness = clamp01((position.y - plot.getY()) / plot.getHeight());

    // front/open are linear 0..1 parameters, so the normalised host
    // value equals the raw value here.
    frontParam->setValueNotifyingHost(static_cast<float>(1.0 - backness));
    openParam->setValueNotifyingHost(static_cast<float>(openness));
}

void MundwerkEditor::VowelPad::mouseDown(const juce::MouseEvent& event)
{
    dragging = true;
    if (frontParam != nullptr) frontParam->beginChangeGesture();
    if (openParam != nullptr) openParam->beginChangeGesture();
    setFromPosition(event.getPosition().toFloat());
    repaint();
}

void MundwerkEditor::VowelPad::mouseDrag(const juce::MouseEvent& event)
{
    if (dragging)
    {
        setFromPosition(event.getPosition().toFloat());
        repaint();
    }
}

void MundwerkEditor::VowelPad::mouseUp(const juce::MouseEvent& event)
{
    juce::ignoreUnused(event);
    dragging = false;
    if (frontParam != nullptr) frontParam->endChangeGesture();
    if (openParam != nullptr) openParam->endChangeGesture();
    repaint();
}

void MundwerkEditor::VowelPad::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    const auto plot = plotBounds();

    g.setColour(kRecess);
    g.fillRoundedRectangle(bounds, 6.0f);
    g.setColour(kRecessEdge);
    g.drawRoundedRectangle(bounds, 6.0f, 1.0f);

    // Quadrilateral grid: centre cross plus mid-quadrant guides.
    g.setColour(kLabel.withAlpha(0.16f));
    const float midX = plot.getCentreX();
    const float midY = plot.getCentreY();
    g.drawLine(midX, plot.getY(), midX, plot.getBottom(), 1.0f);
    g.drawLine(plot.getX(), midY, plot.getRight(), midY, 1.0f);
    g.setColour(kLabel.withAlpha(0.08f));
    g.drawLine(plot.getX(), plot.getY() + plot.getHeight() * 0.25f, plot.getRight(), plot.getY() + plot.getHeight() * 0.25f, 1.0f);
    g.drawLine(plot.getX(), plot.getY() + plot.getHeight() * 0.75f, plot.getRight(), plot.getY() + plot.getHeight() * 0.75f, 1.0f);
    g.drawLine(plot.getX() + plot.getWidth() * 0.25f, plot.getY(), plot.getX() + plot.getWidth() * 0.25f, plot.getBottom(), 1.0f);
    g.drawLine(plot.getX() + plot.getWidth() * 0.75f, plot.getY(), plot.getX() + plot.getWidth() * 0.75f, plot.getBottom(), 1.0f);

    g.setColour(kRecessEdge);
    g.drawRoundedRectangle(plot, 3.0f, 1.0f);

    const double front = frontParam != nullptr ? clamp01(frontParam->get()) : 0.65;
    const double open = openParam != nullptr ? clamp01(openParam->get()) : 0.60;
    const double backness = 1.0 - front;

    const juce::Point<float> handle { plot.getX() + static_cast<float>(backness) * plot.getWidth(),
                                      plot.getY() + static_cast<float>(open) * plot.getHeight() };

    g.setColour(kAmber.withAlpha(0.25f));
    g.drawLine(plot.getX(), handle.y, handle.x, handle.y, 1.0f);
    g.drawLine(handle.x, plot.getY(), handle.x, handle.y, 1.0f);
    g.drawLine(handle.x, handle.y, plot.getRight(), handle.y, 1.0f);
    g.drawLine(handle.x, handle.y, handle.x, plot.getBottom(), 1.0f);

    // Corner vowels: /i/ close-front, /u/ close-back, /æ/ open-front, /a/ open-back.
    g.setFont(lookAndFeel.makeBoldFont(16.0f));
    g.setColour(kAmber);
    g.drawText("i", static_cast<int>(plot.getX() - 26.0f), static_cast<int>(plot.getY() - 4.0f), 22, 22,
               juce::Justification::centred, false);
    g.drawText("u", static_cast<int>(plot.getRight() + 4.0f), static_cast<int>(plot.getY() - 4.0f), 22, 22,
               juce::Justification::centred, false);
    g.drawText(kAE, static_cast<int>(plot.getX() - 26.0f), static_cast<int>(plot.getBottom() - 18.0f), 22, 22,
               juce::Justification::centred, false);
    g.drawText("a", static_cast<int>(plot.getRight() + 4.0f), static_cast<int>(plot.getBottom() - 18.0f), 22, 22,
               juce::Justification::centred, false);

    g.setFont(lookAndFeel.makeMediumFont(10.5f));
    g.setColour(kDimLabel);
    g.drawText("CLOSE", static_cast<int>(plot.getX()), static_cast<int>(plot.getY() - 20.0f),
               static_cast<int>(plot.getWidth()), 14, juce::Justification::centred, false);
    g.drawText("FRONT", static_cast<int>(plot.getX() - 30.0f), static_cast<int>(plot.getCentreY() - 7.0f),
               26, 14, juce::Justification::centred, false);
    g.drawText("BACK", static_cast<int>(plot.getRight() + 4.0f), static_cast<int>(plot.getCentreY() - 7.0f),
               26, 14, juce::Justification::centred, false);

    // Handle glow.
    g.setColour(kAmber.withAlpha(0.20f));
    g.fillEllipse(handle.x - 17.0f, handle.y - 17.0f, 34.0f, 34.0f);
    g.setColour(kAmber.withAlpha(0.45f));
    g.fillEllipse(handle.x - 11.0f, handle.y - 11.0f, 22.0f, 22.0f);
    g.setColour(kAmber);
    g.fillEllipse(handle.x - 7.0f, handle.y - 7.0f, 14.0f, 14.0f);
    g.setColour(juce::Colour(0xFFFFF6E0));
    g.fillEllipse(handle.x - 2.5f, handle.y - 2.5f, 5.0f, 5.0f);

    // Readout: nearest corner vowel and the shared formant definition.
    const auto formants = PluginProcessor::formantFrequencies(front, open);
    const std::array<std::array<double, 2>, 4> corners {{ { 0.0, 0.0 }, { 0.0, 1.0 }, { 1.0, 1.0 }, { 1.0, 0.0 } }};
    const std::array<juce::String, 4> cornerNames { { "i", kAE, "a", "u" } };

    int nearest = 0;
    double nearestDist = 1e9;
    for (size_t i = 0; i < corners.size(); ++i)
    {
        const double dx = backness - corners[i][0];
        const double dy = open - corners[i][1];
        const double dist = dx * dx + dy * dy;
        if (dist < nearestDist)
        {
            nearestDist = dist;
            nearest = static_cast<int>(i);
        }
    }

    const juce::String vowelText = cornerNames[static_cast<size_t>(nearest)];
    const juce::String readout = "VOWEL " + vowelText
        + "   F1 " + juce::String(juce::roundToInt(formants[0])) + " Hz"
        + "  F2 " + juce::String(juce::roundToInt(formants[1])) + " Hz"
        + "  F3 " + juce::String(juce::roundToInt(formants[2])) + " Hz";

    g.setFont(lookAndFeel.makeMediumFont(12.5f));
    g.setColour(kLabel);
    g.drawText(readout, static_cast<int>(bounds.getX()) + 8,
               static_cast<int>(plot.getBottom()) + 12,
               static_cast<int>(bounds.getWidth()) - 16, 18,
               juce::Justification::centred, false);

    juce::ignoreUnused(processor);
}

MundwerkEditor::MundwerkEditor(juce::AudioProcessor& processorArg)
    : BasePluginEditor(processorArg, CustomPanel{}),
      mundwerkProcessor(static_cast<PluginProcessor&>(processorArg))
{
    frontParam = findFloatParam("front");
    openParam = findFloatParam("open");
    shiftParam = findFloatParam("shift");
    resonanceParam = findFloatParam("resonance");
    auto* envParam = findFloatParam("env");
    auto* spreadParam = findFloatParam("spread");
    auto* mixParam = findFloatParam("mix");
    auto* levelParam = findFloatParam("level");

    vowelPad = std::make_unique<VowelPad>(mundwerkProcessor, hardware(), frontParam, openParam);
    addAndMakeVisible(*vowelPad);
    vowelPad->setBounds(kPadX, kPadY, kPadW, kPadH);

    if (resonanceParam != nullptr) placeControl(*resonanceParam, "Resonance", { 398, 64, 100, 118 });
    if (shiftParam != nullptr) placeControl(*shiftParam, "Shift", { 502, 64, 100, 118 });
    if (envParam != nullptr) placeControl(*envParam, "Env", { 606, 64, 100, 118 });
    if (spreadParam != nullptr) placeControl(*spreadParam, "Spread", { 710, 64, 100, 118 });
    if (mixParam != nullptr) placeControl(*mixParam, "Mix", { 398, 194, 100, 118 });
    if (levelParam != nullptr) placeControl(*levelParam, "Level", { 502, 194, 100, 118 });
    if (frontParam != nullptr) placeControl(*frontParam, "Front", { 18, 366, 104, 104 });
    if (openParam != nullptr) placeControl(*openParam, "Open", { 132, 366, 104, 104 });

    setSize(kEditorWidth, kEditorHeight);
}

MundwerkEditor::~MundwerkEditor() = default;

juce::AudioParameterFloat* MundwerkEditor::findFloatParam(const juce::String& id)
{
    for (auto* param : getAudioProcessor()->getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
        {
            if (withId->paramID == id)
                return dynamic_cast<juce::AudioParameterFloat*>(param);
        }
    }

    return nullptr;
}

void MundwerkEditor::paint(juce::Graphics& g)
{
    BasePluginEditor::paint(g);

    hardware().drawSectionTitle(g, "VOWEL SPACE", kPadX, 44, kPadW, 16);
    hardware().drawSectionTitle(g, "VOICE", 398, 44, kCurveW, 16);
    hardware().drawSectionTitle(g, "OUTPUT", 398, 174, 204, 16);

    hardware().drawLevelCell(g, kInMeterBounds.toFloat(), inDisplay, "IN");
    hardware().drawLevelCell(g, kOutMeterBounds.toFloat(), outDisplay, "OUT");

    g.setFont(hardware().makeRegularFont(10.5f));
    g.setColour(kDimLabel);
    const juce::String about = "Parallel formant bank\n"
                               "Peterson & Barney vowels\n"
                               "drag the pad - the\n"
                               "sound starts talking";
    g.drawText(about, 246, 374, 124, 96, juce::Justification::centred, true);

    drawFormantResponse(g);
}

void MundwerkEditor::resized()
{
    BasePluginEditor::resized();
    if (vowelPad != nullptr)
        vowelPad->setBounds(kPadX, kPadY, kPadW, kPadH);
}

void MundwerkEditor::refreshMeters()
{
    const float inPeak = mundwerkProcessor.inputPeak.load(std::memory_order_relaxed);
    const float outPeak = mundwerkProcessor.outputPeak.load(std::memory_order_relaxed);
    inDisplay = juce::jmax(inPeak, inDisplay * 0.92f);
    outDisplay = juce::jmax(outPeak, outDisplay * 0.92f);

    repaint(kInMeterBounds);
    repaint(kOutMeterBounds);

    if (vowelPad != nullptr)
        vowelPad->repaint();

    if (curveParamsChanged())
        repaint(kCurveX, kCurveY, kCurveW, kCurveH);
}

bool MundwerkEditor::curveParamsChanged() noexcept
{
    if (frontParam == nullptr || openParam == nullptr || shiftParam == nullptr || resonanceParam == nullptr)
        return false;

    const double front = frontParam->get();
    const double open = openParam->get();
    const double shift = shiftParam->get();
    const double q = resonanceParam->get();

    const bool changed = std::abs(front - curveFront) > 0.0005
                      || std::abs(open - curveOpen) > 0.0005
                      || std::abs(shift - curveShift) > 0.005
                      || std::abs(q - curveQ) > 0.005;

    if (changed)
    {
        curveFront = front;
        curveOpen = open;
        curveShift = shift;
        curveQ = q;
    }

    return changed;
}

void MundwerkEditor::drawFormantResponse(juce::Graphics& g)
{
    const juce::Rectangle<float> bounds { static_cast<float>(kCurveX), static_cast<float>(kCurveY),
                                          static_cast<float>(kCurveW), static_cast<float>(kCurveH) };

    g.setColour(kRecess);
    g.fillRoundedRectangle(bounds, 6.0f);
    g.setColour(kRecessEdge);
    g.drawRoundedRectangle(bounds, 6.0f, 1.0f);

    g.setFont(hardware().makeMediumFont(11.0f));
    g.setColour(kLabel);
    g.drawText("FORMANT RESPONSE", static_cast<int>(bounds.getX()) + 12,
               static_cast<int>(bounds.getY()) + 8, 220, 16, juce::Justification::left, false);

    if (frontParam == nullptr || openParam == nullptr || shiftParam == nullptr || resonanceParam == nullptr)
        return;

    const double front = clamp01(frontParam->get());
    const double open = clamp01(openParam->get());
    const double shiftSemis = shiftParam->get();
    const double q = juce::jmax(0.05, static_cast<double>(resonanceParam->get()));

    const auto table = PluginProcessor::formantFrequencies(front, open);
    const double shiftMult = std::exp2(shiftSemis / 12.0);
    std::array<double, 3> formants {};
    for (size_t i = 0; i < formants.size(); ++i)
        formants[i] = table[i] * shiftMult;

    const double minFreq = 80.0;
    const double maxFreq = 8000.0;
    const double logRange = std::log2(maxFreq / minFreq);
    const float plotX = bounds.getX() + 14.0f;
    const float plotW = bounds.getWidth() - 28.0f;
    const float plotTop = bounds.getY() + 34.0f;
    const float plotBottom = bounds.getBottom() - 26.0f;
    const float plotH = plotBottom - plotTop;
    const double minDb = -30.0;
    const double maxDb = 9.0;

    const auto xForFreq = [&](double freq)
    {
        return plotX + static_cast<float>(std::log2(freq / minFreq) / logRange) * plotW;
    };

    // Analogue-prototype bandpass magnitudes (JUCE TPT warps this only
    // slightly below the top octave); display approximation of the bank.
    juce::Path curve;
    bool first = true;
    for (float x = plotX; x <= plotX + plotW; x += 2.0f)
    {
        const double frac = (x - plotX) / plotW;
        const double freq = minFreq * std::exp2(frac * logRange);
        const double w = 2.0 * juce::MathConstants<double>::pi * freq;

        double reSum = 0.0;
        double imSum = 0.0;
        for (size_t k = 0; k < formants.size(); ++k)
        {
            const double wk = 2.0 * juce::MathConstants<double>::pi * formants[k];
            const double bw = wk / q;
            const double u = wk * wk - w * w;
            const double v = w * bw;
            const double denom = u * u + v * v;
            const double a = w * bw;

            reSum += kDisplayWeights[k] * (a * v / denom);
            imSum += kDisplayWeights[k] * (a * u / denom);
        }

        const double magDb = 20.0 * std::log10(std::sqrt(reSum * reSum + imSum * imSum) + 1e-9);
        const double clampedDb = juce::jlimit(minDb, maxDb, magDb);
        const float y = plotBottom - static_cast<float>((clampedDb - minDb) / (maxDb - minDb)) * plotH;

        if (first)
        {
            curve.startNewSubPath(x, y);
            first = false;
        }
        else
        {
            curve.lineTo(x, y);
        }
    }

    juce::Path fill = curve;
    fill.lineTo(plotX + plotW, plotBottom);
    fill.lineTo(plotX, plotBottom);
    fill.closeSubPath();

    g.setColour(kAmber.withAlpha(0.14f));
    g.fillPath(fill);
    g.setColour(kAmber.withAlpha(0.9f));
    g.strokePath(curve, juce::PathStrokeType(1.8f));

    // Formant markers with labels.
    g.setFont(hardware().makeMediumFont(10.5f));
    for (size_t k = 0; k < formants.size(); ++k)
    {
        if (formants[k] < minFreq || formants[k] > maxFreq)
            continue;

        const float x = xForFreq(formants[k]);
        g.setColour(kLabel.withAlpha(0.45f));
        g.drawLine(x, plotTop, x, plotBottom, 1.0f);
        g.setColour(kDimLabel);
        g.drawText("F" + juce::String(static_cast<int>(k) + 1), static_cast<int>(x) - 10,
                   static_cast<int>(plotBottom) + 4, 20, 14, juce::Justification::centred, false);
    }
}
