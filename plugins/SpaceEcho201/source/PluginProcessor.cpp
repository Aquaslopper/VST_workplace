#include "PluginProcessor.h"

#include <cmath>
#include <cstring>
#include <memory>

// Implemented in SpaceEchoEditor.cpp. Declared here so this file never needs GUI headers.
juce::AudioProcessorEditor* createSpaceEchoEditor(PluginProcessor& processor);

namespace
{
constexpr double kTwoPi = 6.283185307179586;

// Tape motor inertia: Repeat Rate changes glide to the new delay over ~1-2 s.
constexpr double kBallisticSec = 0.5;
// Tape high-frequency loss in the repeat path (before Treble tilts it).
constexpr double kFeedbackHz = 4000.0;
constexpr double kPreBassHz = 150.0;
constexpr double kPreTrebleHz = 7000.0;
constexpr double kBassShelfHz = 150.0;
constexpr double kTrebleShelfHz = 3000.0;

// Spring tank (fixed, not user adjustable).
constexpr double kRT60 = 2.2;
constexpr double kDampHz = 3500.0;
constexpr double kAllpassGain = 0.5;
constexpr double kBoingMix = 0.08;
constexpr double kBoingHz = 2800.0;
constexpr double kBoingQ = 1.5;
constexpr std::array<double, 3> kAllpassMs { 1.9, 3.1, 4.7 };
constexpr std::array<double, 4> kSpringMs { 29.7, 37.1, 41.1, 53.3 };

struct ModeSpec
{
    bool head1;
    bool head2;
    bool head3;
    bool reverb;
};

// The 12 Mode Selector positions (index 0 = mode 1).
constexpr std::array<ModeSpec, 12> kModes { {
    { true,  false, false, false },  //  1 Repeat
    { false, true,  false, false },  //  2 Repeat
    { false, false, true,  false },  //  3 Repeat
    { false, true,  true,  false },  //  4 Repeat
    { true,  false, false, true  },  //  5 Echo+Reverb
    { false, true,  false, true  },  //  6 Echo+Reverb
    { false, false, true,  true  },  //  7 Echo+Reverb (default)
    { true,  true,  false, true  },  //  8 Echo+Reverb
    { false, true,  true,  true  },  //  9 Echo+Reverb
    { true,  false, true,  true  },  // 10 Echo+Reverb
    { true,  true,  true,  true  },  // 11 Echo+Reverb
    { false, false, false, true  },  // 12 Reverb Only
} };

constexpr int kDefaultModeIndex = 6;

double onePoleCoef(double sr, double hz) noexcept
{
    return 1.0 - std::exp(-kTwoPi * hz / sr);
}

double timeCoef(double sr, double seconds) noexcept
{
    return 1.0 - std::exp(-1.0 / (seconds * sr));
}

double limitHz(double hz, double sr) noexcept
{
    return juce::jmin(hz, 0.45 * sr);
}

juce::String percentText(float value)
{
    return juce::String(juce::roundToInt(value * 100.0f)) + "%";
}
} // namespace

// ---------------------------------------------------------------------------
// Biquad coefficients (RBJ cookbook)
// ---------------------------------------------------------------------------

void PluginProcessor::Biquad::setLowShelf(double sr, double frequency, double gainDb) noexcept
{
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w0 = kTwoPi * limitHz(frequency, sr) / sr;
    const double cs = std::cos(w0);
    const double alpha = std::sin(w0) * 0.5 * std::sqrt(2.0);
    const double sq = 2.0 * std::sqrt(A) * alpha;
    const double a0 = (A + 1.0) + (A - 1.0) * cs + sq;

    b0 = A * ((A + 1.0) - (A - 1.0) * cs + sq) / a0;
    b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cs) / a0;
    b2 = A * ((A + 1.0) - (A - 1.0) * cs - sq) / a0;
    a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cs) / a0;
    a2 = ((A + 1.0) + (A - 1.0) * cs - sq) / a0;
}

void PluginProcessor::Biquad::setHighShelf(double sr, double frequency, double gainDb) noexcept
{
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w0 = kTwoPi * limitHz(frequency, sr) / sr;
    const double cs = std::cos(w0);
    const double alpha = std::sin(w0) * 0.5 * std::sqrt(2.0);
    const double sq = 2.0 * std::sqrt(A) * alpha;
    const double a0 = (A + 1.0) - (A - 1.0) * cs + sq;

    b0 = A * ((A + 1.0) + (A - 1.0) * cs + sq) / a0;
    b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cs) / a0;
    b2 = A * ((A + 1.0) + (A - 1.0) * cs - sq) / a0;
    a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cs) / a0;
    a2 = ((A + 1.0) - (A - 1.0) * cs - sq) / a0;
}

void PluginProcessor::Biquad::setBandpass(double sr, double frequency, double q) noexcept
{
    const double w0 = kTwoPi * limitHz(frequency, sr) / sr;
    const double cs = std::cos(w0);
    const double alpha = std::sin(w0) / (2.0 * q);
    const double a0 = 1.0 + alpha;

    b0 = alpha / a0;
    b1 = 0.0;
    b2 = -alpha / a0;
    a1 = -2.0 * cs / a0;
    a2 = (1.0 - alpha) / a0;
}

// ---------------------------------------------------------------------------
// Parameters
// ---------------------------------------------------------------------------

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    // Mode is stepped (12 positions). Stored as a choice so hosts show discrete steps.
    juce::StringArray modeChoices;
    for (int i = 1; i <= 12; ++i)
        modeChoices.add(juce::String(i));

    addParameter(modeParam = new juce::AudioParameterChoice(
        juce::ParameterID("mode", 1), "Mode", modeChoices, kDefaultModeIndex));

    // Repeat Rate maps directly to the base (head 1) delay time, 50-1000 ms.
    // The squared taper gives finer control at short delays.
    const auto msAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(juce::roundToInt(v)) + " ms"; });
    addParameter(repeatParam = new juce::AudioParameterFloat(
        juce::ParameterID("repeat_rate", 1), "Repeat Rate",
        juce::NormalisableRange<float>(50.0f, 1000.0f, 0.0f, 2.0f), 300.0f, msAttrs));

    // Intensity: feedback 0-110%. Above 100% the loop self-oscillates; the tape
    // saturator and output clamp keep it bounded.
    const auto pctAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return percentText(v); });
    addParameter(intensityParam = new juce::AudioParameterFloat(
        juce::ParameterID("intensity", 1), "Intensity",
        juce::NormalisableRange<float>(0.0f, 1.1f), 0.4f, pctAttrs));

    addParameter(echoParam = new juce::AudioParameterFloat(
        juce::ParameterID("echo_volume", 1), "Echo Volume",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.5f, pctAttrs));

    addParameter(reverbParam = new juce::AudioParameterFloat(
        juce::ParameterID("reverb_volume", 1), "Reverb Volume",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.3f, pctAttrs));

    const auto dbAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return (v > 0.05f ? juce::String("+") : juce::String()) + juce::String(v, 1) + " dB"; });
    addParameter(bassParam = new juce::AudioParameterFloat(
        juce::ParameterID("bass", 1), "Bass",
        juce::NormalisableRange<float>(-12.0f, 12.0f), 0.0f, dbAttrs));

    addParameter(trebleParam = new juce::AudioParameterFloat(
        juce::ParameterID("treble", 1), "Treble",
        juce::NormalisableRange<float>(-12.0f, 12.0f), 0.0f, dbAttrs));
}

PluginProcessor::Targets PluginProcessor::readTargets() const
{
    Targets t;

    const int modeIndex = juce::jlimit(0, 11, modeParam->getIndex());
    const auto& mode = kModes[static_cast<size_t>(modeIndex)];
    const int numHeads = (mode.head1 ? 1 : 0) + (mode.head2 ? 1 : 0) + (mode.head3 ? 1 : 0);
    // Heads are averaged so the feedback loop gain stays near Intensity regardless of head count.
    const double share = numHeads > 0 ? 1.0 / numHeads : 0.0;
    t.head = { mode.head1 ? share : 0.0, mode.head2 ? share : 0.0, mode.head3 ? share : 0.0 };

    t.echo = echoParam->get();
    t.reverb = mode.reverb ? reverbParam->get() : 0.0;
    t.delaySamples = repeatParam->get() * 0.001 * sampleRate;
    t.intensity = intensityParam->get();
    t.bass = bassParam->get();
    t.treble = trebleParam->get();
    return t;
}

void PluginProcessor::updateTone(const Targets& t)
{
    // Treble also tilts the tape loss: +/-12 dB moves the repeat-path corner between ~2.8 and ~5.7 kHz.
    const double corner = limitHz(kFeedbackHz * std::pow(2.0, t.treble / 24.0), sampleRate);
    feedbackCoef = onePoleCoef(sampleRate, corner);

    for (auto& channel : channels)
    {
        channel.bassShelf.setLowShelf(sampleRate, kBassShelfHz, t.bass);
        channel.trebleShelf.setHighShelf(sampleRate, kTrebleShelfHz, t.treble);
    }

    lastBass = t.bass;
    lastTreble = t.treble;
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

void PluginProcessor::prepareToPlay(double newSampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);

    sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
    overallscale = sampleRate / 44100.0;

    // One loop long enough for head 3 at the longest repeat (3 x 1000 ms) plus wow/flutter margin.
    tapeLength = static_cast<int>(sampleRate * 3.05) + 64;

    for (size_t a = 0; a < 3; ++a)
        allpassLength[a] = juce::jmax(1, juce::roundToInt(kAllpassMs[a] * 0.001 * sampleRate));

    for (size_t l = 0; l < 4; ++l)
    {
        fdnLength[l] = juce::jmax(1, juce::roundToInt(kSpringMs[l] * 0.001 * sampleRate));
        // Per-pass gain for the requested decay time: -60 dB after kRT60 seconds.
        springGain[l] = std::pow(10.0, -3.0 * (kSpringMs[l] * 0.001) / kRT60);
    }

    for (int ch = 0; ch < kMaxChannels; ++ch)
    {
        auto& c = channels[static_cast<size_t>(ch)];
        c.tape.assign(static_cast<size_t>(tapeLength), 0.0);
        c.writeIndex = 0;
        c.preBassLP = 0.0;
        c.preTrebleLP = 0.0;
        c.feedbackLP = 0.0;
        c.bassShelf.reset();
        c.trebleShelf.reset();

        for (size_t a = 0; a < 3; ++a)
        {
            c.allpassBuf[a].assign(static_cast<size_t>(allpassLength[a]), 0.0);
            c.allpassIndex[a] = 0;
        }

        for (size_t l = 0; l < 4; ++l)
        {
            c.fdnBuf[l].assign(static_cast<size_t>(fdnLength[l]), 0.0);
            c.fdnIndex[l] = 0;
            c.fdnDamp[l] = 0.0;
            c.springBoing[l] = Biquad {};
            c.springBoing[l].setBandpass(sampleRate, kBoingHz, kBoingQ);
        }

        c.dither = 0x2545F491u + 0x9E3779B9u * static_cast<std::uint32_t>(ch + 1);
    }

    preBassCoef = onePoleCoef(sampleRate, kPreBassHz);
    preTrebleCoef = onePoleCoef(sampleRate, kPreTrebleHz);
    dampCoef = onePoleCoef(sampleRate, kDampHz);
    gainCoef = timeCoef(sampleRate, 0.02);
    headCoef = timeCoef(sampleRate, 0.01);
    ballisticCoef = timeCoef(sampleRate, kBallisticSec);

    // Tape motion: slow wow (~0.55 and ~1.4 Hz) plus flutter (~6.3 Hz), a few samples deep.
    wowInc1 = kTwoPi * 0.55 / sampleRate;
    wowInc2 = kTwoPi * 1.37 / sampleRate;
    flutterInc = kTwoPi * 6.3 / sampleRate;
    wowPhase1 = 0.0;
    wowPhase2 = 0.0;
    flutterPhase = 0.0;

    // Snap smoothers to the current parameters so a host restart never glides from defaults.
    const auto t = readTargets();
    delaySmooth = t.delaySamples;
    headGain = t.head;
    intensitySmooth = t.intensity;
    echoSmooth = t.echo;
    reverbSmooth = t.reverb;
    updateTone(t);
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
        && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    if (layouts.getMainOutputChannelSet() != layouts.getMainInputChannelSet())
        return false;

    return true;
}

// ---------------------------------------------------------------------------
// DSP
// ---------------------------------------------------------------------------

double PluginProcessor::readTap(const ChannelState& c, double delaySamples) const noexcept
{
    double pos = static_cast<double>(c.writeIndex) - delaySamples;
    if (pos < 0.0)
        pos += static_cast<double>(tapeLength);

    const int ip = static_cast<int>(pos);
    const double frac = pos - static_cast<double>(ip);

    const auto at = [this, &c](int idx)
    {
        if (idx < 0)
            idx += tapeLength;
        else if (idx >= tapeLength)
            idx -= tapeLength;
        return c.tape[static_cast<size_t>(idx)];
    };

    // 4-point Catmull-Rom interpolation: smooth fractional reads with little HF loss.
    const double xm1 = at(ip - 1);
    const double x0 = at(ip);
    const double x1 = at(ip + 1);
    const double x2 = at(ip + 2);
    const double c1 = 0.5 * (x1 - xm1);
    const double c2 = xm1 - 2.5 * x0 + 2.0 * x1 - 0.5 * x2;
    const double c3 = 0.5 * (x2 - xm1) + 1.5 * (x0 - x1);
    return ((c3 * frac + c2) * frac + c1) * frac + x0;
}

double PluginProcessor::processSpring(ChannelState& c, double input) noexcept
{
    // Input dispersion: three short allpasses give the spring's chirp.
    double s = 0.5 * input;
    for (size_t a = 0; a < 3; ++a)
    {
        auto& buf = c.allpassBuf[a];
        int& idx = c.allpassIndex[a];
        const double delayed = buf[static_cast<size_t>(idx)];
        const double y = delayed - kAllpassGain * s;
        buf[static_cast<size_t>(idx)] = s + kAllpassGain * y;
        if (++idx >= allpassLength[a])
            idx = 0;
        s = y;
    }

    // Feedback delay network: four lines, Hadamard mixing, damping and a boing peak.
    std::array<double, 4> z {};
    for (size_t l = 0; l < 4; ++l)
    {
        const double y = c.fdnBuf[l][static_cast<size_t>(c.fdnIndex[l])];
        const double sig = y + kBoingMix * c.springBoing[l].process(y);
        c.fdnDamp[l] += dampCoef * (sig - c.fdnDamp[l]);
        z[l] = c.fdnDamp[l];
    }

    const std::array<double, 4> mixed {
        0.5 * (z[0] + z[1] + z[2] + z[3]),
        0.5 * (z[0] - z[1] + z[2] - z[3]),
        0.5 * (z[0] + z[1] - z[2] - z[3]),
        0.5 * (z[0] - z[1] - z[2] + z[3]),
    };

    for (size_t l = 0; l < 4; ++l)
    {
        int& idx = c.fdnIndex[l];
        // tanh is the soft clipper inside the reverb feedback loop.
        c.fdnBuf[l][static_cast<size_t>(idx)] = std::tanh(s + springGain[l] * mixed[l]);
        if (++idx >= fdnLength[l])
            idx = 0;
    }

    return 0.5 * (z[0] - z[1] + z[2] - z[3]);
}

double PluginProcessor::processSample(ChannelState& c, double input, double base) noexcept
{
    // Transistor preamp (tape path only): bass lift, treble roll-off, gentle saturation.
    c.preBassLP += preBassCoef * (input - c.preBassLP);
    c.preTrebleLP += preTrebleCoef * ((input + 0.25 * c.preBassLP) - c.preTrebleLP);
    const double pre = std::tanh(0.7 * c.preTrebleLP) / 0.7;

    // Playback heads at 1x, 2x and 3x the tape delay (read before the record write).
    const double h1 = readTap(c, base);
    const double h2 = readTap(c, 2.0 * base);
    const double h3 = readTap(c, 3.0 * base);
    const double head = headGain[0] * h1 + headGain[1] * h2 + headGain[2] * h3;

    // Feedback: Intensity scales the head mix, then tape loss and tape saturation.
    c.feedbackLP += feedbackCoef * (head * intensitySmooth - c.feedbackLP);
    const double feedback = std::tanh(c.feedbackLP);

    // Record head, with a tiny xorshift dither so the loop never sits in denormal range.
    c.dither ^= c.dither << 13;
    c.dither ^= c.dither >> 17;
    c.dither ^= c.dither << 5;
    const double dither = (static_cast<double>(c.dither) * (1.0 / 4294967296.0) - 0.5) * 1.0e-18;
    c.tape[static_cast<size_t>(c.writeIndex)] = pre + feedback + dither;
    if (++c.writeIndex >= tapeLength)
        c.writeIndex = 0;

    // Wet echo only gets tone shaping.
    const double echo = c.trebleShelf.process(c.bassShelf.process(head));
    const double spring = processSpring(c, input);

    const double out = input + echoSmooth * echo + reverbSmooth * spring;

    // NaN / runaway guard written as a range check (safe under /fp:fast), then the mandatory clamp.
    if (!(out >= -100.0 && out <= 100.0))
        return 0.0;
    return juce::jlimit(-2.0, 2.0, out);
}

template <typename FloatType>
void PluginProcessor::processBlockImpl(juce::AudioBuffer<FloatType>& buffer)
{
    const auto numSamples = buffer.getNumSamples();

    for (auto i = getTotalNumInputChannels(); i < getTotalNumOutputChannels(); ++i)
        buffer.clear(i, 0, numSamples);

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    if (tapeLength <= 0)
    {
        buffer.clear();
        return;
    }

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const int numChannels = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels(), kMaxChannels);
    if (numChannels <= 0 || numSamples <= 0)
        return;

    const Targets t = readTargets();
    if (t.bass != lastBass || t.treble != lastTreble)
        updateTone(t);

    std::array<const FloatType*, kMaxChannels> inPtr {};
    std::array<FloatType*, kMaxChannels> outPtr {};
    for (int ch = 0; ch < numChannels; ++ch)
    {
        inPtr[static_cast<size_t>(ch)] = mainInput.getReadPointer(ch);
        outPtr[static_cast<size_t>(ch)] = mainOutput.getWritePointer(ch);
    }

    for (int i = 0; i < numSamples; ++i)
    {
        // Shared tape motion: every head moves together, so it is one LFO for the whole loop.
        wowPhase1 += wowInc1;
        if (wowPhase1 >= kTwoPi) wowPhase1 -= kTwoPi;
        wowPhase2 += wowInc2;
        if (wowPhase2 >= kTwoPi) wowPhase2 -= kTwoPi;
        flutterPhase += flutterInc;
        if (flutterPhase >= kTwoPi) flutterPhase -= kTwoPi;

        const double motion = overallscale * (6.0 * std::sin(wowPhase1)
                                              + 3.0 * std::sin(wowPhase2)
                                              + 1.5 * std::sin(flutterPhase));

        // Parameter smoothing. Repeat Rate glides like tape-motor inertia (no jump).
        delaySmooth += ballisticCoef * (t.delaySamples - delaySmooth);
        for (size_t k = 0; k < 3; ++k)
            headGain[k] += headCoef * (t.head[k] - headGain[k]);
        intensitySmooth += gainCoef * (t.intensity - intensitySmooth);
        echoSmooth += gainCoef * (t.echo - echoSmooth);
        reverbSmooth += gainCoef * (t.reverb - reverbSmooth);

        const double base = delaySmooth + motion;

        for (int ch = 0; ch < numChannels; ++ch)
        {
            const auto idx = static_cast<size_t>(ch);
            double x = static_cast<double>(inPtr[idx][i]);
            if (!(x >= -100.0 && x <= 100.0))
                x = 0.0; // NaN / Inf from the host must not poison the tape loop

            outPtr[idx][i] = static_cast<FloatType>(processSample(channels[idx], x, base));
        }
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;
    processBlockImpl(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;
    processBlockImpl(buffer);
}

// ---------------------------------------------------------------------------
// Editor and state
// ---------------------------------------------------------------------------

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return createSpaceEchoEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("spaceecho201");
    for (auto* param : getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml.setAttribute(juce::Identifier(withId->paramID), static_cast<double>(param->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));
    if (xml == nullptr || !xml->hasTagName("spaceecho201"))
        return;

    for (auto* param : getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
        {
            const juce::Identifier id(withId->paramID);
            if (xml->hasAttribute(id))
                param->setValueNotifyingHost(static_cast<float>(xml->getDoubleAttribute(id)));
        }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
