#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kKneeDb = 6.0;
constexpr double kMinDetector = 1.0e-12;
constexpr double kMaxState = 100.0;

} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withInput("Sidechain", juce::AudioChannelSet::stereo(), false)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto compression = std::make_unique<juce::AudioProcessorParameterGroup>("compression", "Compression", " | ");
    auto sidechain = std::make_unique<juce::AudioProcessorParameterGroup>("sidechain", "Sidechain", " | ");

    const auto dbAttributes = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float value, int) { return juce::String(value, 1) + " dB"; });
    const auto ratioAttributes = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float value, int) { return juce::String(value, 1) + ":1"; });
    const auto msAttributes = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float value, int) { return juce::String(value, value < 10.0f ? 1 : 0) + " ms"; });
    const auto percentAttributes = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float value, int) { return juce::String(juce::roundToInt(value)) + "%"; });

    auto threshold = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("threshold", 1), "Threshold", juce::NormalisableRange<float>(-60.0f, 0.0f), -18.0f, dbAttributes);
    thresholdParam = threshold.get();
    compression->addChild(std::move(threshold));

    juce::NormalisableRange<float> ratioRange(1.0f, 20.0f);
    ratioRange.setSkewForCentre(4.0f);
    auto ratio = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("ratio", 1), "Ratio", ratioRange, 4.0f, ratioAttributes);
    ratioParam = ratio.get();
    compression->addChild(std::move(ratio));

    juce::NormalisableRange<float> attackRange(0.1f, 100.0f);
    attackRange.setSkewForCentre(10.0f);
    auto attack = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("attack", 1), "Attack", attackRange, 10.0f, msAttributes);
    attackParam = attack.get();
    compression->addChild(std::move(attack));

    juce::NormalisableRange<float> releaseRange(10.0f, 1000.0f);
    releaseRange.setSkewForCentre(120.0f);
    auto release = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("release", 1), "Release", releaseRange, 120.0f, msAttributes);
    releaseParam = release.get();
    compression->addChild(std::move(release));

    auto makeup = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("makeup", 1), "Makeup", juce::NormalisableRange<float>(-12.0f, 24.0f), 0.0f, dbAttributes);
    makeupParam = makeup.get();
    compression->addChild(std::move(makeup));

    auto hpf = std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("sc_hpf", 1), "SC HPF",
        juce::StringArray { "Off", "60 Hz", "90 Hz", "120 Hz", "180 Hz", "250 Hz" }, 2);
    hpfParam = hpf.get();
    sidechain->addChild(std::move(hpf));

    auto blend = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("sc_blend", 1), "SC Blend", juce::NormalisableRange<float>(0.0f, 100.0f), 0.0f,
        percentAttributes);
    blendParam = blend.get();
    sidechain->addChild(std::move(blend));

    addParameterGroup(std::move(compression));
    addParameterGroup(std::move(sidechain));
}

const juce::String PluginProcessor::getName() const { return JucePlugin_Name; }
bool PluginProcessor::acceptsMidi() const { return false; }
bool PluginProcessor::producesMidi() const { return false; }
bool PluginProcessor::isMidiEffect() const { return false; }
double PluginProcessor::getTailLengthSeconds() const { return 0.0; }
int PluginProcessor::getNumPrograms() { return 1; }
int PluginProcessor::getCurrentProgram() { return 0; }
void PluginProcessor::setCurrentProgram(int index) { juce::ignoreUnused(index); }
const juce::String PluginProcessor::getProgramName(int index) { juce::ignoreUnused(index); return "Default"; }
void PluginProcessor::changeProgramName(int index, const juce::String& newName) { juce::ignoreUnused(index, newName); }

void PluginProcessor::prepareToPlay(double newSampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
    internalState1.fill(0.0);
    internalState2.fill(0.0);
    externalState1.fill(0.0);
    externalState2.fill(0.0);
    gainReductionDb = 0.0;
    smoothThreshold = parameter(thresholdParam);
    smoothRatio = parameter(ratioParam);
    smoothAttackMs = parameter(attackParam);
    smoothReleaseMs = parameter(releaseParam);
    smoothMakeupDb = parameter(makeupParam);
    smoothSidechainBlend = parameter(blendParam);
    previousHpfChoice = -1;
}

void PluginProcessor::releaseResources()
{
    internalState1.fill(0.0);
    internalState2.fill(0.0);
    externalState1.fill(0.0);
    externalState2.fill(0.0);
    gainReductionDb = 0.0;
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto mainInput = layouts.getMainInputChannelSet();
    const auto mainOutput = layouts.getMainOutputChannelSet();
    if ((mainInput != juce::AudioChannelSet::mono() && mainInput != juce::AudioChannelSet::stereo())
        || mainOutput != mainInput)
        return false;

    const auto sidechain = layouts.getChannelSet(true, 1);
    return sidechain.isDisabled() || sidechain == juce::AudioChannelSet::mono()
        || sidechain == juce::AudioChannelSet::stereo();
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const { return true; }

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    processAudio(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    processAudio(buffer);
}

float PluginProcessor::parameter(const juce::AudioParameterFloat* value) noexcept
{
    return value != nullptr ? value->get() : 0.0f;
}

float PluginProcessor::xorshiftNoise(std::uint32_t& state) noexcept
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return (static_cast<float>(state & 0x00ffffffu) / 16777215.0f - 0.5f) * 1.0e-24f;
}

template <typename SampleType>
void PluginProcessor::processAudio(juce::AudioBuffer<SampleType>& buffer)
{
    juce::ScopedNoDenormals noDenormals;
    const int numSamples = buffer.getNumSamples();
    const int totalInputChannels = getTotalNumInputChannels();
    const int totalOutputChannels = getTotalNumOutputChannels();
    for (int channel = totalInputChannels; channel < totalOutputChannels; ++channel)
        buffer.clear(channel, 0, numSamples);

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainInput = getBusBuffer(buffer, true, 0);
    auto mainOutput = getBusBuffer(buffer, false, 0);
    const int mainChannels = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels(), 2);
    const bool externalEnabled = getBus(true, 1)->isEnabled();
    auto externalInput = getBusBuffer(buffer, true, 1);
    const int externalChannels = externalEnabled ? juce::jmin(externalInput.getNumChannels(), 2) : 0;

    const float targetThreshold = parameter(thresholdParam);
    const float targetRatio = parameter(ratioParam);
    const float targetAttack = parameter(attackParam);
    const float targetRelease = parameter(releaseParam);
    const float targetMakeup = parameter(makeupParam);
    const float targetBlend = externalEnabled ? parameter(blendParam) * 0.01f : 0.0f;
    const int hpfChoice = hpfParam != nullptr ? hpfParam->getIndex() : 0;

    const double blockSmooth = numSamples > 0
        ? std::exp(-static_cast<double>(numSamples) / (sampleRate * 0.01)) : 0.0;
    const float endThreshold = targetThreshold + (smoothThreshold - targetThreshold) * static_cast<float>(blockSmooth);
    const float endRatio = targetRatio + (smoothRatio - targetRatio) * static_cast<float>(blockSmooth);
    const float endAttack = targetAttack + (smoothAttackMs - targetAttack) * static_cast<float>(blockSmooth);
    const float endRelease = targetRelease + (smoothReleaseMs - targetRelease) * static_cast<float>(blockSmooth);
    const float endMakeup = targetMakeup + (smoothMakeupDb - targetMakeup) * static_cast<float>(blockSmooth);
    const float endBlend = targetBlend + (smoothSidechainBlend - targetBlend) * static_cast<float>(blockSmooth);

    const float thresholdStep = numSamples > 0 ? (endThreshold - smoothThreshold) / static_cast<float>(numSamples) : 0.0f;
    const float ratioStep = numSamples > 0 ? (endRatio - smoothRatio) / static_cast<float>(numSamples) : 0.0f;
    const float makeupStep = numSamples > 0 ? (endMakeup - smoothMakeupDb) / static_cast<float>(numSamples) : 0.0f;
    const float blendStep = numSamples > 0 ? (endBlend - smoothSidechainBlend) / static_cast<float>(numSamples) : 0.0f;

    smoothThreshold = endThreshold;
    smoothRatio = endRatio;
    smoothAttackMs = endAttack;
    smoothReleaseMs = endRelease;
    smoothMakeupDb = endMakeup;
    smoothSidechainBlend = endBlend;

    constexpr std::array<double, 6> hpfFrequencies { 0.0, 60.0, 90.0, 120.0, 180.0, 250.0 };
    const int safeHpfChoice = juce::jlimit(0, static_cast<int>(hpfFrequencies.size()) - 1, hpfChoice);
    const double cutoff = hpfFrequencies[static_cast<size_t>(safeHpfChoice)];
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    if (cutoff > 0.0)
    {
        const double omega = 2.0 * kPi * std::min(cutoff, sampleRate * 0.45) / sampleRate;
        const double cosine = std::cos(omega);
        const double alpha = std::sin(omega) * 0.7071067811865476;
        const double inverseA0 = 1.0 / (1.0 + alpha);
        b0 = 0.5 * (1.0 + cosine) * inverseA0;
        b1 = -(1.0 + cosine) * inverseA0;
        b2 = b0;
        a1 = -2.0 * cosine * inverseA0;
        a2 = (1.0 - alpha) * inverseA0;
    }
    if (safeHpfChoice != previousHpfChoice)
    {
        internalState1.fill(0.0);
        internalState2.fill(0.0);
        externalState1.fill(0.0);
        externalState2.fill(0.0);
        previousHpfChoice = safeHpfChoice;
    }

    const double attackCoefficient = std::exp(-1.0 / (std::max(0.1, static_cast<double>(endAttack) * 0.001) * sampleRate));
    const double releaseCoefficient = std::exp(-1.0 / (std::max(10.0, static_cast<double>(endRelease)) * 0.001 * sampleRate));
    float threshold = smoothThreshold - thresholdStep * static_cast<float>(numSamples);
    float ratio = smoothRatio - ratioStep * static_cast<float>(numSamples);
    float makeup = smoothMakeupDb - makeupStep * static_cast<float>(numSamples);
    float blend = smoothSidechainBlend - blendStep * static_cast<float>(numSamples);

    auto highPass = [b0, b1, b2, a1, a2, cutoff](double input, double& state1, double& state2) noexcept
    {
        if (!(input >= -kMaxState && input <= kMaxState))
            input = 0.0;
        if (cutoff == 0.0)
            return input;

        const double output = b0 * input + state1;
        state1 = b1 * input - a1 * output + state2;
        state2 = b2 * input - a2 * output;
        if (!(output >= -kMaxState && output <= kMaxState)
            || !(state1 >= -kMaxState && state1 <= kMaxState)
            || !(state2 >= -kMaxState && state2 <= kMaxState))
        {
            state1 = 0.0;
            state2 = 0.0;
            return 0.0;
        }
        return output;
    };

    for (int sample = 0; sample < numSamples; ++sample)
    {
        double internalPeak = 0.0;
        double externalPeak = 0.0;
        for (int channel = 0; channel < mainChannels; ++channel)
        {
            const double input = static_cast<double>(mainInput.getSample(channel, sample));
            const double filtered = highPass(input, internalState1[static_cast<size_t>(channel)],
                                              internalState2[static_cast<size_t>(channel)]);
            internalPeak = std::max(internalPeak, std::abs(filtered));
        }
        for (int channel = 0; channel < externalChannels; ++channel)
        {
            const double input = static_cast<double>(externalInput.getSample(channel, sample));
            const double filtered = highPass(input, externalState1[static_cast<size_t>(channel)],
                                              externalState2[static_cast<size_t>(channel)]);
            externalPeak = std::max(externalPeak, std::abs(filtered));
        }

        double detector = internalPeak * (1.0 - static_cast<double>(blend))
                        + externalPeak * static_cast<double>(blend);
        detector += 0.5 * static_cast<double>(xorshiftNoise(fpd[0]) + xorshiftNoise(fpd[1]));
        if (!(detector >= 0.0 && detector <= kMaxState))
            detector = 0.0;

        const double detectorDb = 20.0 * std::log10(std::max(detector, kMinDetector));
        const double overThreshold = detectorDb - static_cast<double>(threshold);
        const double slope = 1.0 - 1.0 / std::max(1.0, static_cast<double>(ratio));
        double targetReduction = 0.0;
        if (overThreshold > -0.5 * kKneeDb)
        {
            if (overThreshold >= 0.5 * kKneeDb)
                targetReduction = slope * overThreshold;
            else
            {
                const double kneePosition = overThreshold + 0.5 * kKneeDb;
                targetReduction = slope * kneePosition * kneePosition / (2.0 * kKneeDb);
            }
        }

        const double coefficient = targetReduction > gainReductionDb ? attackCoefficient : releaseCoefficient;
        gainReductionDb = coefficient * gainReductionDb + (1.0 - coefficient) * targetReduction;
        if (!(gainReductionDb >= 0.0 && gainReductionDb <= 100.0))
            gainReductionDb = 0.0;
        if (gainReductionDb < 1.0e-12)
            gainReductionDb = 0.0;

        const double gain = std::pow(10.0, (static_cast<double>(makeup) - gainReductionDb) / 20.0);
        for (int channel = 0; channel < mainChannels; ++channel)
        {
            double output = static_cast<double>(mainInput.getSample(channel, sample)) * gain;
            if (!(output >= -2.0 && output <= 2.0))
                output = output > 2.0 ? 2.0 : (output < -2.0 ? -2.0 : 0.0);
            mainOutput.setSample(channel, sample, static_cast<SampleType>(output));
        }

        threshold += thresholdStep;
        ratio += ratioStep;
        makeup += makeupStep;
        blend += blendStep;
    }
}

bool PluginProcessor::hasEditor() const { return true; }
juce::AudioProcessorEditor* PluginProcessor::createEditor() { return new BasePluginEditor(*this); }

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("GoodComp");
    for (auto* parameter : getParameters())
        if (auto* identified = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
            xml.setAttribute(identified->paramID, static_cast<double>(parameter->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));
    if (xml == nullptr || !xml->hasTagName("GoodComp"))
        return;

    for (auto* parameter : getParameters())
        if (auto* identified = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
            if (xml->hasAttribute(identified->paramID))
                parameter->setValueNotifyingHost(static_cast<float>(xml->getDoubleAttribute(
                    identified->paramID, parameter->getValue())));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
