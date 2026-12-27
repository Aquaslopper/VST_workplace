#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>

namespace
{
// Barber-pole sweep range at Depth = 100 %: how far the modulated shift
// travels around the Shift setting, in Hz. [DESIGN]
constexpr double kSweepRangeHz = 700.0;

// In-loop soft-clipper ceiling for the feedback product. [DESIGN]
constexpr double kFeedbackCeiling = 0.5;

// Hard ceiling for the final output guard, per AGENTS.md section 7. [REPO]
constexpr double kOutputLimit = 2.0;

// Magnitude bound for the recursive allpass/delay state. Anything larger means
// the state was poisoned (hostile input, corrupt automation) and is reset.
constexpr double kStateLimit = 16384.0;

// Hostile-input bound. Hosts never deliver more than full scale; this only
// stops pathological data from reaching the recursive state at all.
constexpr double kInputLimit = 16.0;

constexpr double kMinDelayMs = 10.0;
constexpr double kMaxDelayMs = 2000.0;
constexpr double kShiftLimitHz = 2000.0;
constexpr double kParamRampSeconds = 0.02;
constexpr double kDelayGlideHz = 20.0;
constexpr double kDcBlockHz = 20.0;
constexpr double kLoopBandLimitHz = 18000.0;
constexpr double kButterworthQ = 0.70710678;

// 90 degree phase-difference network, 4 second-order allpass sections per
// branch. Coefficients from Olli Niemitalo's optimised quadrature pair
// (yehar.com/blog/?p=368): the imaginary branch uses the wide pole spacing plus
// the one-sample delay, the real branch the narrow spacing.
constexpr std::array<double, 4> kImagCoefficients {
    0.6923878, 0.9360654322959, 0.9882295226860, 0.9987488452737
};
constexpr std::array<double, 4> kRealCoefficients {
    0.4021921162426, 0.8561710882420, 0.9722909545651, 0.9952884791278
};

double sanitise(double value, double limit) noexcept
{
    return (value >= -limit && value <= limit) ? value : 0.0;
}

double softClip(double value) noexcept
{
    return kFeedbackCeiling * std::tanh(value / kFeedbackCeiling);
}

bool finiteDouble(double value) noexcept
{
    return (std::bit_cast<std::uint64_t>(value) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

juce::String signedHertzText(float value, int)
{
    const auto rounded = juce::roundToInt(value);
    if (rounded == 0)
        return "0 Hz";
    return (rounded > 0 ? juce::String("+") : juce::String("-"))
         + juce::String(std::abs(rounded)) + " Hz";
}

juce::String hertzText(float value, int)
{
    return juce::String(value, value < 1.0f ? 3 : 2) + " Hz";
}

juce::String percentText(float value, int)
{
    return juce::String(value, 1) + " %";
}

juce::String timeText(float value, int)
{
    if (value >= 1000.0f)
        return juce::String(value / 1000.0f, 2) + " s";
    return juce::String(juce::roundToInt(value)) + " ms";
}

juce::String decibelText(float value, int)
{
    if (std::abs(value) < 0.05f)
        return "0.0 dB";
    return (value > 0.0f ? juce::String("+") : juce::String("-"))
         + juce::String(std::abs(value), 1) + " dB";
}
} // namespace

void PluginProcessor::AllpassSection::reset() noexcept
{
    x1 = x2 = y1 = y2 = 0.0;
}

void PluginProcessor::AllpassSection::setCoefficient(double a) noexcept
{
    coeff2 = a * a;
}

double PluginProcessor::AllpassSection::process(double input) noexcept
{
    const double output = coeff2 * (input + y2) - x2;

    if (!(output >= -kStateLimit && output <= kStateLimit))
    {
        reset();
        return 0.0;
    }

    x2 = x1;
    x1 = input;
    y2 = y1;
    y1 = output;
    return output;
}

void PluginProcessor::QuadraturePair::reset() noexcept
{
    for (auto& section : realChain) section.reset();
    for (auto& section : imagChain) section.reset();
    imagDelay = 0.0;
}

void PluginProcessor::QuadraturePair::process(double input, double& realOut, double& imagOut) noexcept
{
    double real = input;
    for (auto& section : realChain)
        real = section.process(real);

    double imaginary = input;
    for (auto& section : imagChain)
        imaginary = section.process(imaginary);

    realOut = real;
    // The imaginary branch must be delayed by one sample to keep the pole
    // orders interleaved (Niemitalo), which yields the 90 degree quadrature.
    imagOut = imagDelay;
    imagDelay = imaginary;
}

void PluginProcessor::SineTable::fill() noexcept
{
    for (int i = 0; i <= size; ++i)
        values[static_cast<size_t>(i)] = std::sin(juce::MathConstants<double>::twoPi * (double) i / (double) size);
}

double PluginProcessor::SineTable::at(double phase01) const noexcept
{
    double wrapped = phase01 - std::floor(phase01);

    // The phase can land on 1.0 through rounding, and NaN must not index the
    // table at all; both cases fall back to the start of the period.
    if (!(wrapped >= 0.0 && wrapped < 1.0))
        wrapped = 0.0;

    const double scaled = wrapped * (double) size;
    auto index = static_cast<size_t>(scaled);
    if (index >= (size_t) size)
        index = (size_t) size - 1;

    const double fraction = scaled - (double) index;
    return values[index] + fraction * (values[index + 1] - values[index]);
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    sineTable.fill();

    for (auto& pair : quadrature)
    {
        for (size_t i = 0; i < kRealCoefficients.size(); ++i)
        {
            pair.realChain[i].setCoefficient(kRealCoefficients[i]);
            pair.imagChain[i].setCoefficient(kImagCoefficients[i]);
        }
    }

    auto shifterGroup = std::make_unique<juce::AudioProcessorParameterGroup>("shifter", "Shifter", "|");
    auto echoGroup = std::make_unique<juce::AudioProcessorParameterGroup>("echo", "Echo", "|");

    const auto addFloat = [this](juce::AudioProcessorParameterGroup& group, ParamIndex index,
                                 const char* id, const char* name,
                                 juce::NormalisableRange<float> range, float defaultValue,
                                 std::function<juce::String(float, int)> text)
    {
        auto attributes = juce::AudioParameterFloatAttributes().withStringFromValueFunction(std::move(text));
        auto parameter = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name,
                                                                     range, defaultValue, attributes);
        params[static_cast<size_t>(index)] = parameter.get();
        group.addChild(std::move(parameter));
    };

    auto motionRange = juce::NormalisableRange<float>(0.02f, 5.0f, 0.001f);
    motionRange.setSkewForCentre(0.5f);

    auto delayRange = juce::NormalisableRange<float>((float) kMinDelayMs, (float) kMaxDelayMs, 1.0f);
    delayRange.setSkewForCentre(400.0f);

    addFloat(*shifterGroup, paramShift, "shift", "Shift",
             juce::NormalisableRange<float>((float) -kShiftLimitHz, (float) kShiftLimitHz, 1.0f), 120.0f,
             signedHertzText);
    addFloat(*shifterGroup, paramMotion, "motion", "Motion", motionRange, 0.18f, hertzText);
    addFloat(*shifterGroup, paramDepth, "depth", "Depth",
             juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 35.0f, percentText);
    addFloat(*shifterGroup, paramSpread, "spread", "Spread",
             juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 40.0f, percentText);

    addFloat(*echoGroup, paramDelay, "delay", "Delay", delayRange, 320.0f, timeText);
    addFloat(*echoGroup, paramFeedback, "feedback", "Feedback",
             juce::NormalisableRange<float>(0.0f, 95.0f, 0.1f), 45.0f, percentText);
    addFloat(*echoGroup, paramMix, "mix", "Mix",
             juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 40.0f, percentText);
    addFloat(*echoGroup, paramOutput, "output", "Output",
             juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f, decibelText);

    addParameterGroup(std::move(shifterGroup));
    addParameterGroup(std::move(echoGroup));

    resetDspState();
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
    // Two seconds of delay line plus audible repeat decay; the echo can ring
    // longer at 95 % feedback, which is the nature of a feedback delay.
    return 6.0;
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
    return "Default";
}

void PluginProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

void PluginProcessor::updateFilterCutoffs()
{
    loopHighpass.setType(juce::dsp::StateVariableTPTFilterType::highpass);
    loopHighpass.setResonance((float) kButterworthQ);
    loopHighpass.setCutoffFrequency((float) kDcBlockHz);

    loopLowpass.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
    loopLowpass.setResonance((float) kButterworthQ);
    loopLowpass.setCutoffFrequency((float) std::min(kLoopBandLimitHz, 0.45 * currentSampleRate));

    wetHighpass.setType(juce::dsp::StateVariableTPTFilterType::highpass);
    wetHighpass.setResonance((float) kButterworthQ);
    wetHighpass.setCutoffFrequency((float) kDcBlockHz);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    maxDelaySamples = (int) std::ceil(kMaxDelayMs * 0.001 * currentSampleRate) + 4;

    const juce::dsp::ProcessSpec spec { currentSampleRate,
                                        (juce::uint32) juce::jmax(1, samplesPerBlock),
                                        (juce::uint32) maxChannels };

    delayLine.setMaximumDelayInSamples(maxDelaySamples);
    delayLine.prepare(spec);

    for (auto* filter : { &loopHighpass, &loopLowpass, &wetHighpass })
        filter->prepare(spec);

    updateFilterCutoffs();

    const auto resetSmoother = [this](juce::SmoothedValue<double>& smoother, ParamIndex index)
    {
        smoother.reset(currentSampleRate, kParamRampSeconds);
        smoother.setCurrentAndTargetValue(params[static_cast<size_t>(index)]->get());
    };

    resetSmoother(shiftSmoother, paramShift);
    resetSmoother(motionSmoother, paramMotion);
    resetSmoother(depthSmoother, paramDepth);
    resetSmoother(spreadSmoother, paramSpread);
    resetSmoother(feedbackSmoother, paramFeedback);
    resetSmoother(mixSmoother, paramMix);
    resetSmoother(outputSmoother, paramOutput);

    resetDspState();
}

void PluginProcessor::releaseResources()
{
    resetDspState();
}

void PluginProcessor::reset()
{
    resetDspState();
}

void PluginProcessor::resetDspState()
{
    for (auto& pair : quadrature)
        pair.reset();

    for (auto& phase : oscillatorPhase)
        phase = 0.0;

    lfoPhase = 0.0;

    delayLine.reset();
    loopHighpass.reset();
    loopLowpass.reset();
    wetHighpass.reset();

    if (params[paramShift] == nullptr)
        return;

    const auto target = params[paramDelay]->get() * 0.001f * (float) currentSampleRate;
    delaySamples = (double) juce::jlimit(1.0f, (float) juce::jmax(1, maxDelaySamples - 2), (float) target);

    shiftSmoother.setCurrentAndTargetValue(params[paramShift]->get());
    motionSmoother.setCurrentAndTargetValue(params[paramMotion]->get());
    depthSmoother.setCurrentAndTargetValue(params[paramDepth]->get());
    spreadSmoother.setCurrentAndTargetValue(params[paramSpread]->get());
    feedbackSmoother.setCurrentAndTargetValue(params[paramFeedback]->get());
    mixSmoother.setCurrentAndTargetValue(params[paramMix]->get());
    outputSmoother.setCurrentAndTargetValue(params[paramOutput]->get());
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto input = layouts.getMainInputChannelSet();
    const auto output = layouts.getMainOutputChannelSet();

    if (input != output)
        return false;

    return output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo();
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

template <typename SampleType>
void PluginProcessor::renderBlock(juce::AudioBuffer<SampleType>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const auto numSamples = buffer.getNumSamples();
    const auto totalInputChannels = getTotalNumInputChannels();
    const auto totalOutputChannels = getTotalNumOutputChannels();

    for (int channel = totalInputChannels; channel < totalOutputChannels; ++channel)
        buffer.clear(channel, 0, numSamples);

    if (numSamples <= 0)
        return;

    auto* inputBus = getBus(false, 0);
    auto* outputBus = getBus(true, 0);

    if (inputBus == nullptr || outputBus == nullptr)
        return;

    if (!(inputBus->isEnabled() && outputBus->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);

    const int numChannels = juce::jmin(maxChannels, juce::jmin(mainInput.getNumChannels(),
                                                              mainOutput.getNumChannels()));
    if (numChannels <= 0)
        return;

    const auto* const* inputChannels = mainInput.getArrayOfReadPointers();
    auto* const* outputChannels = mainOutput.getArrayOfWritePointers();

    shiftSmoother.setTargetValue(params[paramShift]->get());
    motionSmoother.setTargetValue(params[paramMotion]->get());
    depthSmoother.setTargetValue(params[paramDepth]->get());
    spreadSmoother.setTargetValue(params[paramSpread]->get());
    feedbackSmoother.setTargetValue(params[paramFeedback]->get());
    mixSmoother.setTargetValue(params[paramMix]->get());
    outputSmoother.setTargetValue(params[paramOutput]->get());

    const double sampleRate = currentSampleRate;
    const double delayGlide = 1.0 - std::exp(-juce::MathConstants<double>::twoPi * kDelayGlideHz / sampleRate);
    const double delayTarget = juce::jlimit(1.0, (double) juce::jmax(1, maxDelaySamples - 2),
                                            (double) params[paramDelay]->get() * 0.001 * sampleRate);
    const double maxDelay = (double) juce::jmax(1, maxDelaySamples - 2);

    for (int sample = 0; sample < numSamples; ++sample)
    {
        const double shiftHz = shiftSmoother.getNextValue();
        const double motionHz = motionSmoother.getNextValue();
        const double depth = depthSmoother.getNextValue() * 0.01;
        const double spread = spreadSmoother.getNextValue() * 0.01;
        const double feedbackGain = feedbackSmoother.getNextValue() * 0.01;
        const double mix = mixSmoother.getNextValue() * 0.01;
        const double outputGain = juce::Decibels::decibelsToGain(outputSmoother.getNextValue());

        // The LFO clock is an absolute sample clock: it must not restart at a
        // host block boundary (block-size invariance).
        lfoPhase += motionHz / sampleRate;
        lfoPhase -= std::floor(lfoPhase);

        delaySamples += delayGlide * (delayTarget - delaySamples);
        const double delayTime = juce::jlimit(1.0, maxDelay, delaySamples);

        const double sweep = depth * kSweepRangeHz;
        const double lfoLeft = sineTable.at(lfoPhase);
        const double lfoRight = sineTable.at(lfoPhase + 0.25 * spread);

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const double dry = sanitise((double) inputChannels[channel][sample], kInputLimit);

            const double channelScale = channel == 0 ? 1.0 + 0.5 * spread : 1.0 - 0.5 * spread;
            const double channelLfo = channel == 0 ? lfoLeft : lfoRight;
            const double channelShift = juce::jlimit(-kShiftLimitHz, kShiftLimitHz,
                                                     shiftHz * channelScale + sweep * channelLfo);

            oscillatorPhase[(size_t) channel] += channelShift / sampleRate;
            oscillatorPhase[(size_t) channel] -= std::floor(oscillatorPhase[(size_t) channel]);

            // Canonical feedback loop: read, DC block, band limit, soft-clip the
            // product, sum with the input, write back.
            double circulating = delayLine.popSample(channel, delayTime, true);
            circulating = sanitise(circulating, kStateLimit);
            circulating = loopHighpass.processSample(channel, circulating);
            circulating = loopLowpass.processSample(channel, circulating);
            circulating = sanitise(circulating, kStateLimit);

            const double loopInput = dry + softClip(circulating * feedbackGain);

            double real = 0.0;
            double imaginary = 0.0;
            quadrature[(size_t) channel].process(loopInput, real, imaginary);

            const double phase = oscillatorPhase[(size_t) channel];
            const double sineValue = sineTable.at(phase);
            const double cosineValue = sineTable.at(phase + 0.25);
            const double shifted = real * cosineValue - imaginary * sineValue;

            delayLine.pushSample(channel, shifted);

            const double wet = wetHighpass.processSample(channel, sanitise(shifted, kStateLimit));

            const double mixed = mix <= 0.0 ? dry
                               : mix >= 1.0 ? wet
                               : dry + mix * (wet - dry);
            const double output = mixed * outputGain;

            outputChannels[channel][sample] = (SampleType) juce::jlimit(-kOutputLimit, kOutputLimit, output);
        }
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    renderBlock(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    renderBlock(buffer);
}

bool PluginProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new BasePluginEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("gyre");
    for (auto* parameter : params)
    {
        // getValue() is public on the AudioProcessorParameter base only; the
        // normalised value is what the host stores, so keep the same convention.
        const auto* base = static_cast<const juce::AudioProcessorParameter*>(parameter);
        xml.setAttribute(parameter->paramID, (double) base->getValue());
    }
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;

    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName("gyre"))
        return;

    for (auto* parameter : params)
    {
        if (!xml->hasAttribute(parameter->paramID))
            continue;

        const double stored = xml->getDoubleAttribute(parameter->paramID);
        if (finiteDouble(stored))
            parameter->setValueNotifyingHost((float) juce::jlimit(0.0, 1.0, stored));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
