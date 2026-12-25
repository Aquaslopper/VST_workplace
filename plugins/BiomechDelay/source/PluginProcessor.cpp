#include "PluginProcessor.h"
#include "BiomechDelayEditor.h"
#include <cmath>
#include <algorithm>

namespace
{
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kTwoPi = 2.0 * kPi;
    constexpr double kDcCutoffHz = 15.0;
    constexpr double kDelaySmoothHz = 20.0;
    constexpr double kRingModBaseHz = 4.0;
    constexpr double kRingModRangeHz = 92.0;

    static juce::NormalisableRange<float> makeSkewRange (float start, float end, float step, float centre)
    {
        juce::NormalisableRange<float> range (start, end, step);
        range.setSkewForCentre (centre);
        return range;
    }

    static juce::String formatTimeMs (float value, int)
    {
        if (value >= 1000.0f)
            return juce::String (value / 1000.0f, 2) + " s";
        return juce::String (value, 1) + " ms";
    }

    static juce::String formatFreqHz (float value, int)
    {
        if (value >= 1000.0f)
            return juce::String (value / 1000.0f, 2) + " kHz";
        return juce::String (value, 0) + " Hz";
    }

    static juce::String formatRateHz (float value, int)
    {
        return juce::String (value, 2) + " Hz";
    }

    static juce::String formatPercent (float value, int)
    {
        return juce::String (value, 0) + " %";
    }

    static juce::String formatDb (float value, int)
    {
        return juce::String (value, 1) + " dB";
    }
}

BiomechDelayAudioProcessor::BiomechDelayAudioProcessor()
    : AudioProcessor (BusesProperties()
        .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
        .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    auto coreGroup = std::make_unique<juce::AudioProcessorParameterGroup> ("core", "Delay Core", "|");
    coreGroup->addChild (std::unique_ptr<juce::AudioParameterFloat> (timeParam = new juce::AudioParameterFloat (
        juce::ParameterID ("time", 1), "Time",
        makeSkewRange (1.0f, 2000.0f, 0.1f, 250.0f), 375.0f,
        juce::AudioParameterFloatAttributes().withLabel ("ms").withStringFromValueFunction (formatTimeMs))));

    coreGroup->addChild (std::unique_ptr<juce::AudioParameterFloat> (feedbackParam = new juce::AudioParameterFloat (
        juce::ParameterID ("feedback", 1), "Feedback",
        juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 45.0f,
        juce::AudioParameterFloatAttributes().withLabel ("%").withStringFromValueFunction (formatPercent))));

    coreGroup->addChild (std::unique_ptr<juce::AudioParameterFloat> (spreadParam = new juce::AudioParameterFloat (
        juce::ParameterID ("spread", 1), "Spread",
        juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 25.0f,
        juce::AudioParameterFloatAttributes().withLabel ("%").withStringFromValueFunction (formatPercent))));

    auto mutGroup = std::make_unique<juce::AudioProcessorParameterGroup> ("mutation", "Mutation", "|");
    mutGroup->addChild (std::unique_ptr<juce::AudioParameterFloat> (lpfParam = new juce::AudioParameterFloat (
        juce::ParameterID ("lpf", 1), "LPF",
        makeSkewRange (200.0f, 20000.0f, 1.0f, 2000.0f), 5500.0f,
        juce::AudioParameterFloatAttributes().withLabel ("Hz").withStringFromValueFunction (formatFreqHz))));

    mutGroup->addChild (std::unique_ptr<juce::AudioParameterFloat> (mutateParam = new juce::AudioParameterFloat (
        juce::ParameterID ("mutate", 1), "Mutate",
        juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 30.0f,
        juce::AudioParameterFloatAttributes().withLabel ("%").withStringFromValueFunction (formatPercent))));

    mutGroup->addChild (std::unique_ptr<juce::AudioParameterFloat> (modRateParam = new juce::AudioParameterFloat (
        juce::ParameterID ("mod_rate", 1), "Mod Rate",
        makeSkewRange (0.05f, 8.0f, 0.01f, 0.8f), 0.45f,
        juce::AudioParameterFloatAttributes().withLabel ("Hz").withStringFromValueFunction (formatRateHz))));

    mutGroup->addChild (std::unique_ptr<juce::AudioParameterFloat> (modDepthParam = new juce::AudioParameterFloat (
        juce::ParameterID ("mod_depth", 1), "Mod Depth",
        juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 20.0f,
        juce::AudioParameterFloatAttributes().withLabel ("%").withStringFromValueFunction (formatPercent))));

    auto outGroup = std::make_unique<juce::AudioProcessorParameterGroup> ("output", "Output", "|");
    outGroup->addChild (std::unique_ptr<juce::AudioParameterFloat> (driveParam = new juce::AudioParameterFloat (
        juce::ParameterID ("drive", 1), "Drive",
        juce::NormalisableRange<float> (0.0f, 24.0f, 0.1f), 3.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dB").withStringFromValueFunction (formatDb))));

    outGroup->addChild (std::unique_ptr<juce::AudioParameterFloat> (mixParam = new juce::AudioParameterFloat (
        juce::ParameterID ("mix", 1), "Mix",
        juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 35.0f,
        juce::AudioParameterFloatAttributes().withLabel ("%").withStringFromValueFunction (formatPercent))));

    outGroup->addChild (std::unique_ptr<juce::AudioParameterFloat> (outputParam = new juce::AudioParameterFloat (
        juce::ParameterID ("output", 1), "Output",
        juce::NormalisableRange<float> (-12.0f, 12.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dB").withStringFromValueFunction (formatDb))));

    addParameterGroup (std::move (coreGroup));
    addParameterGroup (std::move (mutGroup));
    addParameterGroup (std::move (outGroup));

    resetDspState();
}

BiomechDelayAudioProcessor::~BiomechDelayAudioProcessor() = default;

void BiomechDelayAudioProcessor::resetDspState()
{
    for (int ch = 0; ch < kMaxChannels; ++ch)
    {
        std::fill (delayBuffer[ch].begin(), delayBuffer[ch].end(), 0.0f);
        dcPrevX[ch] = 0.0;
        dcPrevY[ch] = 0.0;
        lpfState[ch] = 0.0;
        apStateX[ch] = 0.0;
        apStateY[ch] = 0.0;
    }
    writePos = 0;
    lfoPhase = 0.0;
    ringModPhase = 0.0;
    uiMeterLevel.store (0.0f, std::memory_order_relaxed);
    uiLfoPhase.store (0.0f, std::memory_order_relaxed);
}

void BiomechDelayAudioProcessor::prepareToPlay (double sampleRate, int /*samplesPerBlock*/)
{
    currentSampleRate = (sampleRate > 0.0) ? sampleRate : 44100.0;
    // Extra margin for modulation & stereo spread
    const double maxSamples = (kMaxDelayMs * 1.35 * 0.001) * currentSampleRate + 64.0;
    delayBufferLength = std::max (256, static_cast<int> (std::ceil (maxSamples)));

    for (int ch = 0; ch < kMaxChannels; ++ch)
        delayBuffer[ch].assign (static_cast<size_t> (delayBufferLength), 0.0f);

    const double baseSamples = std::clamp (timeParam->get() * 0.001 * currentSampleRate,
                                           1.0, static_cast<double> (delayBufferLength - 4));
    for (int ch = 0; ch < kMaxChannels; ++ch)
        smoothedDelaySamples[ch] = baseSamples;

    const double smoothSec = 0.025;
    feedbackSmooth.reset (currentSampleRate, smoothSec);
    mutateSmooth.reset (currentSampleRate, smoothSec);
    driveGainSmooth.reset (currentSampleRate, smoothSec);
    mixSmooth.reset (currentSampleRate, smoothSec);
    outputGainSmooth.reset (currentSampleRate, smoothSec);

    feedbackSmooth.setCurrentAndTargetValue (static_cast<double> (feedbackParam->get()) * 0.01);
    mutateSmooth.setCurrentAndTargetValue (static_cast<double> (mutateParam->get()) * 0.01);
    driveGainSmooth.setCurrentAndTargetValue (std::pow (10.0, static_cast<double> (driveParam->get()) / 20.0));
    mixSmooth.setCurrentAndTargetValue (static_cast<double> (mixParam->get()) * 0.01);
    outputGainSmooth.setCurrentAndTargetValue (std::pow (10.0, static_cast<double> (outputParam->get()) / 20.0));

    resetDspState();
}

void BiomechDelayAudioProcessor::releaseResources()
{
    resetDspState();
}

bool BiomechDelayAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto outSet = layouts.getMainOutputChannelSet();
    if (outSet != juce::AudioChannelSet::mono() && outSet != juce::AudioChannelSet::stereo())
        return false;
    return layouts.getMainInputChannelSet() == outSet;
}

template <typename SampleType>
void BiomechDelayAudioProcessor::processInternal (juce::AudioBuffer<SampleType>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    auto* outBus = getBus (false, 0);
    auto* inBus = getBus (true, 0);
    if (outBus == nullptr || inBus == nullptr || ! outBus->isEnabled() || ! inBus->isEnabled())
        return;

    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0 || delayBufferLength < 4)
        return;

    const int totalIn = getTotalNumInputChannels();
    const int totalOut = getTotalNumOutputChannels();
    const int numChannels = std::min ({ totalIn, totalOut, buffer.getNumChannels(), kMaxChannels });

    for (int ch = numChannels; ch < buffer.getNumChannels(); ++ch)
        buffer.clear (ch, 0, numSamples);

    if (numChannels <= 0)
        return;

    // Hoist per-block parameters & coefficients
    const double sr = currentSampleRate;
    const double maxCutoff = sr * 0.45;
    const double delayMs = std::clamp (static_cast<double> (timeParam->get()), 1.0, kMaxDelayMs);
    const double spreadFrac = std::clamp (static_cast<double> (spreadParam->get()) * 0.01, 0.0, 1.0);
    const double lpfHz = std::clamp (static_cast<double> (lpfParam->get()), 20.0, maxCutoff);
    const double modRateHz = std::clamp (static_cast<double> (modRateParam->get()), 0.05, 8.0);
    const double modDepthFrac = std::clamp (static_cast<double> (modDepthParam->get()) * 0.01, 0.0, 1.0);

    feedbackSmooth.setTargetValue (std::clamp (static_cast<double> (feedbackParam->get()) * 0.01, 0.0, 1.0));
    mutateSmooth.setTargetValue (std::clamp (static_cast<double> (mutateParam->get()) * 0.01, 0.0, 1.0));
    driveGainSmooth.setTargetValue (std::pow (10.0, std::clamp (static_cast<double> (driveParam->get()), 0.0, 24.0) / 20.0));
    mixSmooth.setTargetValue (std::clamp (static_cast<double> (mixParam->get()) * 0.01, 0.0, 1.0));
    outputGainSmooth.setTargetValue (std::pow (10.0, std::clamp (static_cast<double> (outputParam->get()), -12.0, 12.0) / 20.0));

    // 1st-order DC blocker coefficient (10-20 Hz)
    const double dcCoeff = std::exp (-kTwoPi * kDcCutoffHz / sr);
    // 1-pole loop damping LPF coefficient
    const double lpfAlpha = 1.0 - std::exp (-kTwoPi * lpfHz / sr);
    // Delay time smoother (~20 Hz 1st-order LPF per DSP_RULES.md §5)
    const double delaySmoothAlpha = 1.0 - std::exp (-kTwoPi * kDelaySmoothHz / sr);

    const double lfoInc = modRateHz / sr;
    const double baseDelaySamples = delayMs * 0.001 * sr;
    const double maxReadDelay = static_cast<double> (delayBufferLength - 3);
    const double modMaxSamples = std::min (baseDelaySamples * 0.25, 0.012 * sr); // up to 12 ms organic drift

    float blockPeak = 0.0f;

    for (int i = 0; i < numSamples; ++i)
    {
        const double fb = feedbackSmooth.getNextValue();
        const double mut = mutateSmooth.getNextValue();
        const double driveGain = driveGainSmooth.getNextValue();
        const double wet = mixSmooth.getNextValue();
        const double dry = 1.0 - wet;
        const double outGain = outputGainSmooth.getNextValue();

        // Advance bio-pulse LFO once per sample
        lfoPhase += lfoInc;
        if (lfoPhase >= 1.0)
            lfoPhase -= 1.0;

        // Advance alien ring-mod carrier once per sample
        const double ringHz = kRingModBaseHz + mut * kRingModRangeHz;
        ringModPhase += ringHz / sr;
        if (ringModPhase >= 1.0)
            ringModPhase -= 1.0;
        const double ringCarrier = std::sin (kTwoPi * ringModPhase);

        // Allpass dispersion coefficient bounded strictly < 1.0
        const double apCoeff = 0.15 + 0.50 * mut; // [0.15, 0.65]

        for (int ch = 0; ch < numChannels; ++ch)
        {
            const SampleType inSample = buffer.getSample (ch, i);
            const double input = sanitize (static_cast<double> (inSample));

            // Stereo spread offsets R channel time safely within buffer
            const double chOffsetFactor = (ch == 1) ? (1.0 + 0.28 * spreadFrac) : 1.0;
            const double lfoVal = std::sin (kTwoPi * (lfoPhase + (ch == 1 ? 0.25 : 0.0)));
            const double targetDelay = std::clamp (baseDelaySamples * chOffsetFactor + lfoVal * modDepthFrac * modMaxSamples,
                                                   1.0, maxReadDelay);

            smoothedDelaySamples[ch] = std::clamp (
                sanitize (smoothedDelaySamples[ch] + delaySmoothAlpha * (targetDelay - smoothedDelaySamples[ch])),
                1.0, maxReadDelay);

            // 1. Read from ring buffer (linear interpolation — never boosts amplitude)
            double readPos = static_cast<double> (writePos) - smoothedDelaySamples[ch];
            if (readPos < 0.0)
                readPos += static_cast<double> (delayBufferLength);
            else if (readPos >= static_cast<double> (delayBufferLength))
                readPos -= static_cast<double> (delayBufferLength);

            const int idx0 = static_cast<int> (readPos);
            const int idx1 = (idx0 + 1 >= delayBufferLength) ? 0 : idx0 + 1;
            const double frac = readPos - static_cast<double> (idx0);
            const auto& ring = delayBuffer[ch];
            double delayed = static_cast<double> (ring[static_cast<size_t> (idx0)]) * (1.0 - frac)
                           + static_cast<double> (ring[static_cast<size_t> (idx1)]) * frac;
            delayed = sanitize (delayed);

            // 2. Highpass DC blocker inside the loop (15 Hz)
            const double dcOut = sanitize (delayed - dcPrevX[ch] + dcCoeff * dcPrevY[ch]);
            dcPrevX[ch] = delayed;
            dcPrevY[ch] = dcOut;

            // 3. Band-limiting LPF inside the loop
            lpfState[ch] = sanitize (lpfState[ch] + lpfAlpha * (dcOut - lpfState[ch]));
            double loopSig = lpfState[ch];

            // Weird biomechanical mutation: allpass phase smear + subtle xenomorph ring-mod
            if (mut > 0.0001)
            {
                const double apOut = sanitize (apCoeff * loopSig + apStateX[ch] - apCoeff * apStateY[ch]);
                apStateX[ch] = loopSig;
                apStateY[ch] = apOut;

                const double ringBlend = loopSig * (1.0 - 0.35 * mut) + (loopSig * ringCarrier) * (0.35 * mut);
                loopSig = sanitize (ringBlend * (1.0 - 0.55 * mut) + apOut * (0.55 * mut));
            }
            else
            {
                apStateX[ch] = 0.0;
                apStateY[ch] = 0.0;
            }

            // 4. Soft-clip the feedback PRODUCT (delayed * feedback) with static ceiling
            const double fbProduct = loopSig * fb;
            const double fbClipped = kFeedbackCeiling * std::tanh ((fbProduct * driveGain) / kFeedbackCeiling);

            // 5. Sum with input, clamp to safety bound, and write back to ring buffer
            const double writeSample = std::clamp (sanitize (input + fbClipped), -kSafetyClamp, kSafetyClamp);
            delayBuffer[ch][static_cast<size_t> (writePos)] = static_cast<float> (writeSample);

            // Dry / Wet mix + Output gain (NO hidden tanh limiter on master output)
            double out = (input * dry + loopSig * wet) * outGain;
            out = sanitize (out);

            // Mandatory final hard safety clamp at [-2.0, 2.0] (+6 dBFS)
            if (out > kSafetyClamp) out = kSafetyClamp;
            else if (out < -kSafetyClamp) out = -kSafetyClamp;

            const float absOut = static_cast<float> (std::abs (out));
            if (absOut > blockPeak)
                blockPeak = absOut;

            buffer.setSample (ch, i, static_cast<SampleType> (out));
        }

        if (++writePos >= delayBufferLength)
            writePos = 0;
    }

    uiMeterLevel.store (blockPeak, std::memory_order_relaxed);
    uiLfoPhase.store (static_cast<float> (lfoPhase), std::memory_order_relaxed);
}

void BiomechDelayAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    processInternal (buffer);
}

void BiomechDelayAudioProcessor::processBlock (juce::AudioBuffer<double>& buffer, juce::MidiBuffer&)
{
    processInternal (buffer);
}

juce::AudioProcessorEditor* BiomechDelayAudioProcessor::createEditor()
{
    return new BiomechDelayEditor (*this);
}

void BiomechDelayAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    juce::XmlElement xml ("BiomechDelayState");
    for (auto* param : getParameters())
    {
        if (auto* p = dynamic_cast<juce::AudioParameterFloat*> (param))
            xml.setAttribute (p->paramID, static_cast<double> (p->get()));
    }
    copyXmlToBinary (xml, destData);
}

void BiomechDelayAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));
    if (xml == nullptr || ! xml->hasTagName ("BiomechDelayState"))
        return;

    for (auto* param : getParameters())
    {
        if (auto* p = dynamic_cast<juce::AudioParameterFloat*> (param))
        {
            if (xml->hasAttribute (p->paramID))
            {
                const float raw = static_cast<float> (xml->getDoubleAttribute (p->paramID, p->get()));
                p->setValueNotifyingHost (p->convertTo0to1 (raw));
            }
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new BiomechDelayAudioProcessor();
}
