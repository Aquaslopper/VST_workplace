#include "PluginProcessor.h"
#include "OssuaryDelayEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <utility>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kDcBlockerHz = 15.0;
constexpr double kDelayGlideHz = 20.0;
constexpr double kRampSeconds = 0.02;

juce::NormalisableRange<float> skewedRange(float start, float end, float step, float centre)
{
    juce::NormalisableRange<float> range(start, end, step);
    range.setSkewForCentre(centre);
    return range;
}

juce::String formatMs(float value, int)
{
    if (value >= 1000.0f)
        return juce::String(static_cast<double>(value) / 1000.0, 2) + " s";
    return juce::String(static_cast<double>(value), 1) + " ms";
}

float parseMs(const juce::String& text)
{
    const auto trimmed = text.trim();
    if (trimmed.endsWith("ms"))
        return static_cast<float>(trimmed.dropLastCharacters(2).getDoubleValue());
    if (trimmed.endsWith("s"))
        return static_cast<float>(trimmed.dropLastCharacters(1).getDoubleValue() * 1000.0);
    return static_cast<float>(trimmed.getDoubleValue());
}

juce::String formatHz(float value, int)
{
    if (value >= 1000.0f)
        return juce::String(static_cast<double>(value) / 1000.0, 2) + " kHz";
    return juce::String(static_cast<double>(value), 0) + " Hz";
}

float parseHz(const juce::String& text)
{
    const auto trimmed = text.trim();
    if (trimmed.endsWith("kHz"))
        return static_cast<float>(trimmed.dropLastCharacters(3).getDoubleValue() * 1000.0);
    if (trimmed.endsWith("Hz"))
        return static_cast<float>(trimmed.dropLastCharacters(2).getDoubleValue());
    return static_cast<float>(trimmed.getDoubleValue());
}

juce::String formatRateHz(float value, int)
{
    return juce::String(static_cast<double>(value), 2) + " Hz";
}

juce::String formatPercent(float value, int)
{
    return juce::String(static_cast<double>(value), 0) + " %";
}

float parsePercent(const juce::String& text)
{
    return static_cast<float>(text.trim().trimCharactersAtEnd("%").getDoubleValue());
}

juce::String formatDb(float value, int)
{
    return juce::String(static_cast<double>(value), 1) + " dB";
}

float parseDb(const juce::String& text)
{
    return static_cast<float>(text.trim().trimCharactersAtEnd("dB").getDoubleValue());
}

juce::StringArray makeDivisionChoices()
{
    juce::StringArray choices;
    for (const char* base : { "1/2", "1/4", "1/8", "1/16", "1/32", "1/64", "1/128" })
    {
        choices.add(base);
        choices.add(juce::String(base) + "T");
        choices.add(juce::String(base) + ".");
    }
    return choices;
}

double divisionSeconds(int index, double bpm)
{
    // Whole note = 4 beats = 240/BPM seconds; triplet x2/3, dotted x3/2.
    double fraction = 0.5;
    for (int i = 0; i < index / 3; ++i)
        fraction *= 0.5;
    const double factor = index % 3 == 1 ? 2.0 / 3.0 : index % 3 == 2 ? 1.5 : 1.0;
    return fraction * factor * 240.0 / bpm;
}

juce::AudioParameterFloat* addFloatParam(juce::AudioProcessorParameterGroup& group,
                                         const char* id, const char* name,
                                         juce::NormalisableRange<float> range, float defaultValue,
                                         const char* label,
                                         juce::String (*format)(float, int),
                                         float (*parse)(const juce::String&))
{
    auto* param = new juce::AudioParameterFloat(
        juce::ParameterID(id, 1), name, std::move(range), defaultValue,
        juce::AudioParameterFloatAttributes()
            .withLabel(label)
            .withStringFromValueFunction(format)
            .withValueFromStringFunction(parse));
    group.addChild(std::unique_ptr<juce::AudioParameterFloat>(param));
    return param;
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto delayGroup = std::make_unique<juce::AudioProcessorParameterGroup>("delay", "Delay", "|");
    timeParam = addFloatParam(*delayGroup, "time", "Time",
                                     skewedRange(1.0f, 2000.0f, 0.1f, 300.0f), 375.0f,
                                     "ms", formatMs, parseMs);
    feedbackParam = addFloatParam(*delayGroup, "feedback", "Feedback",
                                         juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 35.0f,
                                         "%", formatPercent, parsePercent);
    mixParam = addFloatParam(*delayGroup, "mix", "Mix",
                                    juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 100.0f,
                                    "%", formatPercent, parsePercent);

    auto* sync = new juce::AudioParameterBool(juce::ParameterID("sync", 1), "Sync", false);
    delayGroup->addChild(std::unique_ptr<juce::AudioParameterBool>(sync));
    syncParam = sync;
    auto* division = new juce::AudioParameterChoice(juce::ParameterID("division", 1), "Division",
                                                     makeDivisionChoices(), 3);
    delayGroup->addChild(std::unique_ptr<juce::AudioParameterChoice>(division));
    divisionParam = division;

    auto mutationGroup = std::make_unique<juce::AudioProcessorParameterGroup>("mutation", "Mutation", "|");
    lpfParam = addFloatParam(*mutationGroup, "lpf", "LPF",
                                    skewedRange(200.0f, 18000.0f, 1.0f, 2000.0f), 6500.0f,
                                    "Hz", formatHz, parseHz);
    warpParam = addFloatParam(*mutationGroup, "warp", "Warp",
                                     juce::NormalisableRange<float>(0.0f, 25.0f, 0.1f), 0.0f,
                                     "ms", formatMs, parseMs);
    rateParam = addFloatParam(*mutationGroup, "rate", "Rate",
                                     skewedRange(0.05f, 8.0f, 0.01f, 0.8f), 0.45f,
                                     "Hz", formatRateHz, parseHz);
    grindParam = addFloatParam(*mutationGroup, "grind", "Grind",
                                      juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f,
                                      "%", formatPercent, parsePercent);
    sliceParam = addFloatParam(*mutationGroup, "slice", "Slice",
                                      juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f,
                                      "%", formatPercent, parsePercent);

    auto outputGroup = std::make_unique<juce::AudioProcessorParameterGroup>("output", "Output", "|");
    outputParam = addFloatParam(*outputGroup, "output", "Output",
                                       juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
                                       "dB", formatDb, parseDb);

    addParameterGroup(std::move(delayGroup));
    addParameterGroup(std::move(mutationGroup));
    addParameterGroup(std::move(outputGroup));
}

PluginProcessor::~PluginProcessor() = default;

const juce::String PluginProcessor::getName() const
{
    return JucePlugin_Name;
}

bool PluginProcessor::acceptsMidi() const
{
#if JucePlugin_WantsMidiInput
    return true;
#else
    return false;
#endif
}

bool PluginProcessor::producesMidi() const
{
#if JucePlugin_ProducesMidiOutput
    return true;
#else
    return false;
#endif
}

bool PluginProcessor::isMidiEffect() const
{
#if JucePlugin_IsMidiEffect
    return true;
#else
    return false;
#endif
}

double PluginProcessor::getTailLengthSeconds() const
{
    // The 2 s line plus decaying repeats at high feedback.
    return 4.0;
}

int PluginProcessor::getNumPrograms()
{
    return 1;
}

int PluginProcessor::getCurrentProgram()
{
    return 0;
}

void PluginProcessor::setCurrentProgram(int index)
{
    juce::ignoreUnused(index);
}

const juce::String PluginProcessor::getProgramName(int index)
{
    juce::ignoreUnused(index);
    // Steinberg's VST3 validator fails plugins whose single default program has no name
    return "Default";
}

void PluginProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

double PluginProcessor::coefficientForCutoffHz(double cutoffHz) const noexcept
{
    const double clampedHz = std::clamp(cutoffHz, 20.0, currentSampleRate * 0.45);
    return 1.0 - std::exp(-kTwoPi * clampedHz / currentSampleRate);
}

double PluginProcessor::effectiveTimeMilliseconds() const
{
    const double freeTimeMs = static_cast<double>(timeParam->get());
    if (! syncParam->get())
        return freeTimeMs;

    double bpm = 0.0;
    if (auto* playHead = getPlayHead())
    {
        if (auto position = playHead->getPosition())
        {
            if (auto tempo = position->getBpm())
                bpm = *tempo;
        }
    }

    // No usable tempo (no transport info): fall back to the free Time knob.
    if (!(bpm > 0.0 && bpm <= 1000.0))
        return freeTimeMs;

    const double syncedMs = divisionSeconds(divisionParam->getIndex(), bpm) * 1000.0;
    return std::clamp(syncedMs, 1.0, kMaxDelayMs);
}

void PluginProcessor::resetDspState()
{
    delayLine.reset();
    dcPrevX.fill(0.0);
    dcPrevY.fill(0.0);
    lpfState.fill(0.0);
    pulsePhase = 0.0;
    displayPeak.store(0.0f, std::memory_order_relaxed);
    displayPulsePhase.store(0.0f, std::memory_order_relaxed);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;

    // Buffer capacity covers the longest delay plus the full warp excursion.
    maxDelaySamples = std::ceil((kMaxDelayMs + kMaxWarpMs) * 0.001 * currentSampleRate) + 4.0;

    juce::dsp::ProcessSpec spec;
    spec.sampleRate = currentSampleRate;
    spec.maximumBlockSize = static_cast<juce::uint32>(juce::jmax(1, samplesPerBlock));
    spec.numChannels = static_cast<juce::uint32>(kMaxChannels);
    delayLine.prepare(spec);
    delayLine.setMaximumDelayInSamples(static_cast<int>(maxDelaySamples));

    dcAlpha = std::exp(-kTwoPi * kDcBlockerHz / currentSampleRate);
    delayGlideAlpha = 1.0 - std::exp(-kTwoPi * kDelayGlideHz / currentSampleRate);

    // JUCE only guarantees playhead position inside processBlock, so seed the
    // glide with the free Time value; the first audio block applies any
    // synced division.
    const double baseDelay = std::clamp(static_cast<double>(timeParam->get()) * 0.001 * currentSampleRate,
                                        1.0, maxDelaySamples);
    smoothedDelaySamples.fill(baseDelay);

    feedbackSmooth.reset(currentSampleRate, kRampSeconds);
    lpfCoeffSmooth.reset(currentSampleRate, kRampSeconds);
    warpMsSmooth.reset(currentSampleRate, kRampSeconds);
    rateSmooth.reset(currentSampleRate, kRampSeconds);
    grindSmooth.reset(currentSampleRate, kRampSeconds);
    sliceSmooth.reset(currentSampleRate, kRampSeconds);
    mixSmooth.reset(currentSampleRate, kRampSeconds);
    outputGainSmooth.reset(currentSampleRate, kRampSeconds);

    feedbackSmooth.setCurrentAndTargetValue(static_cast<double>(feedbackParam->get()) * 0.01);
    lpfCoeffSmooth.setCurrentAndTargetValue(coefficientForCutoffHz(static_cast<double>(lpfParam->get())));
    warpMsSmooth.setCurrentAndTargetValue(static_cast<double>(warpParam->get()));
    rateSmooth.setCurrentAndTargetValue(static_cast<double>(rateParam->get()));
    grindSmooth.setCurrentAndTargetValue(static_cast<double>(grindParam->get()) * 0.01);
    sliceSmooth.setCurrentAndTargetValue(static_cast<double>(sliceParam->get()) * 0.01);
    mixSmooth.setCurrentAndTargetValue(static_cast<double>(mixParam->get()) * 0.01);
    outputGainSmooth.setCurrentAndTargetValue(
        juce::Decibels::decibelsToGain(static_cast<double>(outputParam->get())));

    resetDspState();
    setLatencySamples(0);
}

void PluginProcessor::releaseResources()
{
    resetDspState();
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

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

template <typename SampleType>
void PluginProcessor::processInternal(juce::AudioBuffer<SampleType>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const auto numChannels = juce::jmin(juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels()),
                                        kMaxChannels);

    if (numSamples <= 0 || numChannels <= 0 || maxDelaySamples <= 0.0)
        return;

    // Read each parameter once per block and hand the values to the smoothers.
    const double baseDelaySamples = std::clamp(
        effectiveTimeMilliseconds() * 0.001 * currentSampleRate, 1.0, maxDelaySamples);
    feedbackSmooth.setTargetValue(std::clamp(static_cast<double>(feedbackParam->get()) * 0.01, 0.0, 1.0));
    lpfCoeffSmooth.setTargetValue(coefficientForCutoffHz(static_cast<double>(lpfParam->get())));
    warpMsSmooth.setTargetValue(std::clamp(static_cast<double>(warpParam->get()), 0.0, kMaxWarpMs));
    rateSmooth.setTargetValue(std::clamp(static_cast<double>(rateParam->get()), 0.05, 8.0));
    grindSmooth.setTargetValue(std::clamp(static_cast<double>(grindParam->get()) * 0.01, 0.0, 1.0));
    sliceSmooth.setTargetValue(std::clamp(static_cast<double>(sliceParam->get()) * 0.01, 0.0, 1.0));
    mixSmooth.setTargetValue(std::clamp(static_cast<double>(mixParam->get()) * 0.01, 0.0, 1.0));
    outputGainSmooth.setTargetValue(
        juce::Decibels::decibelsToGain(std::clamp(static_cast<double>(outputParam->get()), -12.0, 12.0)));

    double blockPeak = 0.0;

    SampleType* outChannels[kMaxChannels] = { nullptr, nullptr };
    const SampleType* inChannels[kMaxChannels] = { nullptr, nullptr };
    for (int channel = 0; channel < numChannels; ++channel)
    {
        outChannels[channel] = mainOutput.getWritePointer(channel);
        inChannels[channel] = mainInput.getReadPointer(channel);
    }

    for (int i = 0; i < numSamples; ++i)
    {
        // Shared controls advance once per sample, never once per channel.
        const double feedback = feedbackSmooth.getNextValue();
        const double lpfCoeff = lpfCoeffSmooth.getNextValue();
        const double warpMs = warpMsSmooth.getNextValue();
        const double rateHz = rateSmooth.getNextValue();
        const double grind = grindSmooth.getNextValue();
        const double slice = sliceSmooth.getNextValue();
        const double mix = mixSmooth.getNextValue();
        const double outputGain = outputGainSmooth.getNextValue();

        pulsePhase += rateHz / currentSampleRate;
        if (pulsePhase >= 1.0)
            pulsePhase -= 1.0;
        if (!(pulsePhase >= 0.0 && pulsePhase < 1.0))
            pulsePhase = 0.0;

        const double pulseAngle = kTwoPi * pulsePhase;
        const double warpSin = std::sin(pulseAngle);
        const double sliceGate = 0.5 - 0.5 * std::cos(pulseAngle);
        const double warpSamples = warpMs * 0.001 * currentSampleRate;
        const double grindDrive = 1.0 + 7.0 * grind;

        for (int channel = 0; channel < numChannels; ++channel)
        {
            auto* out = outChannels[channel];
            const double input = sanitize(static_cast<double>(inChannels[channel][i]));

            const double warpOffset = (channel == 1 ? -warpSin : warpSin) * warpSamples;
            const double targetDelay = std::clamp(baseDelaySamples + warpOffset, 1.0, maxDelaySamples);
            const double smoothed = std::clamp(
                smoothedDelaySamples[static_cast<size_t>(channel)]
                    + delayGlideAlpha * (targetDelay - smoothedDelaySamples[static_cast<size_t>(channel)]),
                1.0, maxDelaySamples);
            smoothedDelaySamples[static_cast<size_t>(channel)] = smoothed;

            // 1. Read (linear interpolation never boosts), 2. DC blocker, 3. damping.
            const double delayed = clampState(static_cast<double>(
                delayLine.popSample(channel, static_cast<float>(smoothed))));

            const double dcOut = clampState(dcAlpha * (dcPrevY[static_cast<size_t>(channel)] + delayed
                                                       - dcPrevX[static_cast<size_t>(channel)]));
            dcPrevX[static_cast<size_t>(channel)] = delayed;
            dcPrevY[static_cast<size_t>(channel)] = dcOut;

            const double damped = clampState(lpfState[static_cast<size_t>(channel)]
                                             + lpfCoeff * (dcOut - lpfState[static_cast<size_t>(channel)]));
            lpfState[static_cast<size_t>(channel)] = damped;

            double loopSignal = damped;

            // Grind is an odd-function blend: exactly the input at 0 %, and never louder.
            if (grind > 0.0)
            {
                const double saturated = std::tanh(grindDrive * loopSignal) / grindDrive;
                loopSignal = (1.0 - grind) * loopSignal + grind * saturated;
            }

            // Slice only ever turns the loop down.
            if (slice > 0.0)
                loopSignal *= 1.0 - slice * sliceGate;

            // 5. Soft-clip the feedback product, then 6. sum and write back.
            const double feedbackProduct = loopSignal * feedback;
            const double clippedFeedback = feedback == 0.0
                ? 0.0
                : kFeedbackClipCeiling * std::tanh(feedbackProduct / kFeedbackClipCeiling);
            const double writeSample = std::clamp(sanitize(input + clippedFeedback),
                                                   -kSafetyClamp, kSafetyClamp);
            delayLine.pushSample(channel, static_cast<float>(writeSample));

            const double dryPart = mix == 0.0 ? input : mix == 1.0 ? 0.0 : (1.0 - mix) * input;
            const double wetPart = mix == 0.0 ? 0.0 : mix * loopSignal;
            double output = sanitize((dryPart + wetPart) * outputGain);
            output = std::clamp(output, -kSafetyClamp, kSafetyClamp);

            const double magnitude = std::abs(output);
            if (magnitude > blockPeak)
                blockPeak = magnitude;

            out[i] = static_cast<SampleType>(output);
        }
    }

    displayPeak.store(static_cast<float>(blockPeak), std::memory_order_relaxed);
    displayPulsePhase.store(static_cast<float>(pulsePhase), std::memory_order_relaxed);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    processInternal(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    processInternal(buffer);
}

bool PluginProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new OssuaryDelayEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = std::make_unique<juce::XmlElement>("ossuarydelay");
    for (auto* parameter : getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
        if (withId == nullptr)
            continue;
        if (auto* floatParam = dynamic_cast<juce::AudioParameterFloat*>(parameter))
            xml->setAttribute(withId->paramID, static_cast<double>(floatParam->get()));
        else if (auto* boolParam = dynamic_cast<juce::AudioParameterBool*>(parameter))
            xml->setAttribute(withId->paramID, boolParam->get() ? 1.0 : 0.0);
        else if (auto* choiceParam = dynamic_cast<juce::AudioParameterChoice*>(parameter))
            xml->setAttribute(withId->paramID, static_cast<double>(choiceParam->getIndex()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || !xmlState->hasTagName("ossuarydelay"))
        return;

    for (auto* parameter : getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
        if (withId == nullptr || ! xmlState->hasAttribute(withId->paramID))
            continue;
        const double stored = xmlState->getDoubleAttribute(withId->paramID, 0.0);
        if (auto* floatParam = dynamic_cast<juce::AudioParameterFloat*>(parameter))
        {
            floatParam->setValueNotifyingHost(floatParam->convertTo0to1(static_cast<float>(stored)));
        }
        else if (auto* boolParam = dynamic_cast<juce::AudioParameterBool*>(parameter))
        {
            boolParam->setValueNotifyingHost(stored >= 0.5);
        }
        else if (auto* choiceParam = dynamic_cast<juce::AudioParameterChoice*>(parameter))
        {
            const int index = juce::jlimit(0, choiceParam->choices.size() - 1,
                                           juce::roundToInt(stored));
            choiceParam->setValueNotifyingHost(choiceParam->convertTo0to1(static_cast<float>(index)));
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
