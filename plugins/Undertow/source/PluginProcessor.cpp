#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <cmath>
#include <memory>

namespace
{
constexpr double kCentreDelayMs = 7.0;
constexpr double kMaxSwingMs = 5.0;
constexpr double kDelayMarginSeconds = 0.02;
constexpr double kNyquistFraction = 0.45;
constexpr double kOutputLimit = 2.0;
constexpr double kInputLimit = 100.0;
constexpr double kButterworthQ = 0.70710678118654752440;
constexpr double kTwoPi = 6.2831853071795864769;
constexpr std::uint64_t kToneRefreshMask = 7;
constexpr int kMaxChannels = 2;

constexpr const char* kStateTag = "undertow";
constexpr const char* kRateId = "rate";
constexpr const char* kDepthId = "depth";
constexpr const char* kSpinId = "spin";
constexpr const char* kToneId = "tone";
constexpr const char* kMixId = "mix";
constexpr const char* kGainId = "gain";

// Non-finite or hostile input is replaced by silence before it can enter the delay line.
double sanitiseInput(double value) noexcept
{
    return (value >= -kInputLimit && value <= kInputLimit) ? value : 0.0;
}

// Last-resort numeric guard: finite values pass, overshoot clamps, NaN goes to silence.
double guardOutput(double value) noexcept
{
    if (value >= -kOutputLimit && value <= kOutputLimit)
        return value;
    if (value > 0.0)
        return kOutputLimit;
    if (value < 0.0)
        return -kOutputLimit;
    return 0.0;
}

juce::AudioParameterFloat* addFloatParameter(juce::AudioProcessorParameterGroup& group,
                                             const char* id,
                                             const juce::String& name,
                                             juce::NormalisableRange<float> range,
                                             float defaultValue,
                                             juce::AudioParameterFloatAttributes attributes)
{
    auto parameter = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { id, 1 }, name, range,
                                                                 defaultValue, attributes);
    auto* raw = parameter.get();
    group.addChild(std::move(parameter));
    return raw;
}

juce::String formatValue(float value, int decimals, const juce::String& unit)
{
    return juce::String(value, decimals) + " " + unit;
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto wobble = std::make_unique<juce::AudioProcessorParameterGroup>("wobble", "WOBBLE", "|");
    {
        juce::NormalisableRange<float> range(0.05f, 8.0f, 0.001f);
        range.setSkewForCentre(0.5f);
        rateParameter = addFloatParameter(*wobble, kRateId, "Rate", range, 0.5f,
            juce::AudioParameterFloatAttributes().withLabel("Hz")
                .withStringFromValueFunction([](float value, int) { return formatValue(value, 2, "Hz"); }));
    }
    depthParameter = addFloatParameter(*wobble, kDepthId, "Depth", { 0.0f, 100.0f, 0.1f }, 50.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")
            .withStringFromValueFunction([](float value, int) { return formatValue(value, 1, "%"); }));
    spinParameter = addFloatParameter(*wobble, kSpinId, "Spin", { 0.0f, 180.0f, 1.0f }, 90.0f,
        juce::AudioParameterFloatAttributes().withLabel("deg")
            .withStringFromValueFunction([](float value, int) { return formatValue(value, 0, "deg"); }));
    addParameterGroup(std::move(wobble));

    auto tone = std::make_unique<juce::AudioProcessorParameterGroup>("tone", "TONE", "|");
    {
        juce::NormalisableRange<float> range(800.0f, 20000.0f, 1.0f);
        range.setSkewForCentre(5000.0f);
        toneParameter = addFloatParameter(*tone, kToneId, "Tone", range, 12000.0f,
            juce::AudioParameterFloatAttributes().withLabel("Hz")
                .withStringFromValueFunction([](float value, int) {
                    return value >= 1000.0f ? formatValue(value / 1000.0f, 2, "kHz") : formatValue(value, 0, "Hz");
                }));
    }
    mixParameter = addFloatParameter(*tone, kMixId, "Mix", { 0.0f, 100.0f, 0.1f }, 50.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")
            .withStringFromValueFunction([](float value, int) { return formatValue(value, 1, "%"); }));
    addParameterGroup(std::move(tone));

    auto output = std::make_unique<juce::AudioProcessorParameterGroup>("output", "OUTPUT", "|");
    gainParameter = addFloatParameter(*output, kGainId, "Gain", { -24.0f, 6.0f, 0.01f }, 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")
            .withStringFromValueFunction([](float value, int) { return formatValue(value, 1, "dB"); }));
    addParameterGroup(std::move(output));
}

PluginProcessor::~PluginProcessor() = default;

const juce::String PluginProcessor::getName() const
{
    return JucePlugin_Name;
}

bool PluginProcessor::acceptsMidi() const
{
    return false;
}

bool PluginProcessor::producesMidi() const
{
    return false;
}

bool PluginProcessor::isMidiEffect() const
{
    return false;
}

double PluginProcessor::getTailLengthSeconds() const
{
    return kDelayMarginSeconds;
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

void PluginProcessor::updateSmoothedTargets()
{
    rateSmoothed.setTargetValue(rateParameter->get());
    depthSmoothed.setTargetValue(depthParameter->get() * 0.01);
    spinSmoothed.setTargetValue(spinParameter->get() / 360.0);
    toneSmoothed.setTargetValue(toneParameter->get());
    mixSmoothed.setTargetValue(mixParameter->get() * 0.01);
    gainSmoothed.setTargetValue(juce::Decibels::decibelsToGain(static_cast<double>(gainParameter->get())));
}

void PluginProcessor::prepareToPlay(double newSampleRate, int samplesPerBlock)
{
    sampleRate = newSampleRate;

    const juce::dsp::ProcessSpec spec { sampleRate,
                                        static_cast<juce::uint32>(juce::jmax(1, samplesPerBlock)),
                                        static_cast<juce::uint32>(kMaxChannels) };
    delayLine.prepare(spec);
    delayLine.setMaximumDelayInSamples(static_cast<int>(std::ceil(kDelayMarginSeconds * sampleRate)) + 4);
    delayLine.reset();

    toneFilter.prepare(spec);
    toneFilter.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
    toneFilter.setResonance(kButterworthQ);
    toneFilter.setCutoffFrequency(juce::jmin(static_cast<double>(toneParameter->get()), kNyquistFraction * sampleRate));
    toneFilter.reset();

    rateSmoothed.reset(sampleRate, 0.05);
    depthSmoothed.reset(sampleRate, 0.05);
    spinSmoothed.reset(sampleRate, 0.05);
    toneSmoothed.reset(sampleRate, 0.03);
    mixSmoothed.reset(sampleRate, 0.02);
    gainSmoothed.reset(sampleRate, 0.02);

    rateSmoothed.setCurrentAndTargetValue(rateParameter->get());
    depthSmoothed.setCurrentAndTargetValue(depthParameter->get() * 0.01);
    spinSmoothed.setCurrentAndTargetValue(spinParameter->get() / 360.0);
    toneSmoothed.setCurrentAndTargetValue(toneParameter->get());
    mixSmoothed.setCurrentAndTargetValue(mixParameter->get() * 0.01);
    gainSmoothed.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(static_cast<double>(gainParameter->get())));

    lfoPhase = 0.0;
    sampleCounter = 0;
}

void PluginProcessor::releaseResources()
{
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
void PluginProcessor::processBlockImpl(juce::AudioBuffer<SampleType>& buffer)
{
    const int numChannels = juce::jmin(buffer.getNumChannels(), kMaxChannels);
    const int numSamples = buffer.getNumSamples();

    SampleType* channelData[kMaxChannels] = { nullptr, nullptr };
    for (int channel = 0; channel < numChannels; ++channel)
        channelData[channel] = buffer.getWritePointer(channel);

    updateSmoothedTargets();

    for (int sampleIndex = 0; sampleIndex < numSamples; ++sampleIndex)
    {
        const double rate = rateSmoothed.getNextValue();
        const double depth = depthSmoothed.getNextValue();
        const double spin = spinSmoothed.getNextValue();
        const double tone = toneSmoothed.getNextValue();
        const double mix = mixSmoothed.getNextValue();
        const double gain = gainSmoothed.getNextValue();

        // Refreshing on absolute sample count keeps the cutoff independent of host block size.
        if ((sampleCounter & kToneRefreshMask) == 0)
            toneFilter.setCutoffFrequency(juce::jmin(tone, kNyquistFraction * sampleRate));

        lfoPhase += rate / sampleRate;
        if (lfoPhase >= 1.0)
            lfoPhase -= 1.0;

        for (int channel = 0; channel < numChannels; ++channel)
        {
            double channelPhase = lfoPhase + (channel == 1 ? spin : 0.0);
            if (channelPhase >= 1.0)
                channelPhase -= 1.0;

            const double swingSamples = depth * kMaxSwingMs * 0.001 * sampleRate;
            const double delaySamples = kCentreDelayMs * 0.001 * sampleRate
                                      + swingSamples * std::sin(kTwoPi * channelPhase);

            const double dry = sanitiseInput(static_cast<double>(channelData[channel][sampleIndex]));
            delayLine.pushSample(channel, dry);
            const double delayed = delayLine.popSample(channel, delaySamples);
            const double wet = toneFilter.processSample(channel, delayed);

            const double output = ((1.0 - mix) * dry + mix * wet) * gain;
            channelData[channel][sampleIndex] = static_cast<SampleType>(guardOutput(output));
        }

        ++sampleCounter;
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    processBlockImpl(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    processBlockImpl(buffer);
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
    // Normalised values: a restored state is clamped to each range by construction.
    juce::XmlElement xml(kStateTag);
    xml.setAttribute(kRateId, static_cast<double>(rateParameter->convertTo0to1(rateParameter->get())));
    xml.setAttribute(kDepthId, static_cast<double>(depthParameter->convertTo0to1(depthParameter->get())));
    xml.setAttribute(kSpinId, static_cast<double>(spinParameter->convertTo0to1(spinParameter->get())));
    xml.setAttribute(kToneId, static_cast<double>(toneParameter->convertTo0to1(toneParameter->get())));
    xml.setAttribute(kMixId, static_cast<double>(mixParameter->convertTo0to1(mixParameter->get())));
    xml.setAttribute(kGainId, static_cast<double>(gainParameter->convertTo0to1(gainParameter->get())));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || !xmlState->hasTagName(kStateTag))
        return;

    const std::pair<const char*, juce::AudioParameterFloat*> entries[] = {
        { kRateId, rateParameter }, { kDepthId, depthParameter }, { kSpinId, spinParameter },
        { kToneId, toneParameter }, { kMixId, mixParameter }, { kGainId, gainParameter }
    };

    for (const auto& [id, parameter] : entries)
    {
        if (!xmlState->hasAttribute(id))
            continue;

        // NaN fails both comparisons and keeps the current value; out-of-range values clamp to the range.
        const double normalised = xmlState->getDoubleAttribute(id, 0.0);
        if (normalised >= 0.0 && normalised <= 1.0)
            parameter->setValueNotifyingHost(static_cast<float>(normalised));
        else if (normalised > 1.0)
            parameter->setValueNotifyingHost(1.0f);
        else if (normalised < 0.0)
            parameter->setValueNotifyingHost(0.0f);
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
