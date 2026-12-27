#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>

namespace
{
using Group = juce::AudioProcessorParameterGroup;

juce::AudioParameterFloatAttributes makePercentAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("%")
        .withStringFromValueFunction([](float value, int)
        {
            return juce::String(juce::roundToInt(value * 100.0f)) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            auto trimmed = text.trim();
            if (trimmed.endsWithChar('%'))
                return trimmed.dropLastCharacters(1).trim().getFloatValue() / 100.0f;
            return trimmed.getFloatValue();
        });
}

juce::AudioParameterFloatAttributes makeFrequencyAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("Hz")
        .withStringFromValueFunction([](float value, int)
        {
            if (value >= 1000.0f)
                return juce::String(value / 1000.0f, 2) + " kHz";
            if (value < 1.0f)
                return juce::String(value, 2) + " Hz";
            return juce::String(value, value < 10.0f ? 2 : 0) + " Hz";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            return trimmed.getFloatValue() * (trimmed.containsIgnoreCase("kHz") ? 1000.0f : 1.0f);
        });
}

juce::AudioParameterFloatAttributes makeDbAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("dB")
        .withStringFromValueFunction([](float value, int)
        {
            return (value > 0.05f ? "+" : "") + juce::String(value, 1) + " dB";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      shaper { &PluginProcessor::softClip }
{
    lfos[0].initialise([](double phase) { return std::sin(phase); });
    lfos[1].initialise([](double phase) { return std::cos(phase); });

    const auto percentAttributes = makePercentAttributes();
    const auto frequencyAttributes = makeFrequencyAttributes();
    const auto dbAttributes = makeDbAttributes();

    auto crossoverRange = juce::NormalisableRange<float>(100.0f, 10000.0f);
    crossoverRange.setSkewForCentre(1000.0f);
    auto rateRange = juce::NormalisableRange<float>(0.05f, 8.0f);
    rateRange.setSkewForCentre(0.5f);

    auto motion = std::make_unique<Group>("motion", "Motion", "|");
    auto add = [&](Param index, const char* id, const char* name,
                   juce::NormalisableRange<float> range, float initial,
                   const juce::AudioParameterFloatAttributes& attributes,
                   Group& group)
    {
        auto parameter = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(id, 1), name, std::move(range), initial, attributes);
        parameters[index] = parameter.get();
        group.addChild(std::move(parameter));
    };

    add(crossoverParam, "crossover", "Crossover", std::move(crossoverRange),
        1000.0f, frequencyAttributes, *motion);
    add(rateParam, "rate", "Rate", std::move(rateRange),
        0.35f, frequencyAttributes, *motion);
    add(rotationParam, "rotation", "Rotation", { 0.0f, 1.0f },
        0.65f, percentAttributes, *motion);
    addParameterGroup(std::move(motion));

    auto colour = std::make_unique<Group>("colour", "Colour", "|");
    add(driveParam, "drive", "Drive", { 0.0f, 1.0f },
        0.0f, percentAttributes, *colour);
    addParameterGroup(std::move(colour));

    auto output = std::make_unique<Group>("output", "Output", "|");
    add(mixParam, "mix", "Mix", { 0.0f, 1.0f },
        0.35f, percentAttributes, *output);
    add(outputParam, "output", "Output", { -24.0f, 0.0f, 0.1f },
        0.0f, dbAttributes, *output);
    addParameterGroup(std::move(output));
}

PluginProcessor::~PluginProcessor() = default;

bool PluginProcessor::isSane(double x) noexcept
{
    return (std::bit_cast<std::uint64_t>(x) & 0x7ff0000000000000ULL)
           != 0x7ff0000000000000ULL;
}

double PluginProcessor::sanitiseInput(double x) noexcept
{
    if (!isSane(x))
        return 0.0;
    if (x > 1.0)
        return 1.0;
    if (x < -1.0)
        return -1.0;
    return x;
}

double PluginProcessor::safetyGuard(double x) noexcept
{
    if (!isSane(x))
        return 0.0;
    if (x > 2.0)
        return 2.0;
    if (x < -2.0)
        return -2.0;
    return x;
}

double PluginProcessor::readParameter(const juce::AudioParameterFloat* parameter) noexcept
{
    if (parameter == nullptr)
        return 0.0;

    const double value = static_cast<double>(parameter->get());
    if (!isSane(value))
        return static_cast<double>(parameter->getNormalisableRange().start);

    const auto& range = parameter->getNormalisableRange();
    return juce::jlimit(static_cast<double>(range.start), static_cast<double>(range.end), value);
}

PluginProcessor::Targets PluginProcessor::readTargets() const noexcept
{
    Targets targets;
    targets.crossover = readParameter(parameters[crossoverParam]);
    targets.rate = readParameter(parameters[rateParam]);
    targets.rotation = readParameter(parameters[rotationParam]);
    targets.drive = readParameter(parameters[driveParam]);
    targets.mix = readParameter(parameters[mixParam]);

    const double outputDb = readParameter(parameters[outputParam]);
    targets.outputGain = outputDb == 0.0 ? 1.0 : juce::Decibels::decibelsToGain(outputDb);
    return targets;
}

PluginProcessor::Targets PluginProcessor::updateTargets()
{
    auto targets = readTargets();
    const double maximumCutoff = juce::jmax(0.001, currentSampleRate * 0.45);
    const double minimumCutoff = juce::jmin(100.0, maximumCutoff);
    targets.crossover = juce::jlimit(minimumCutoff, maximumCutoff, targets.crossover);
    targets.outputGain = juce::jlimit(0.0, 1.0, targets.outputGain);

    const auto setTarget = [this, &targets](juce::SmoothedValue<double>& smoother, double value)
    {
        if (snapToTargets)
            smoother.setCurrentAndTargetValue(value);
        else
            smoother.setTargetValue(value);
    };

    setTarget(crossoverSmooth, targets.crossover);
    setTarget(rateSmooth, targets.rate);
    setTarget(rotationSmooth, targets.rotation);
    setTarget(driveSmooth, targets.drive);
    setTarget(mixSmooth, targets.mix);
    setTarget(outputSmooth, targets.outputGain);
    snapToTargets = false;
    return targets;
}

double PluginProcessor::nextSmooth(juce::SmoothedValue<double>& smoother, double target,
                                   double minimum, double maximum) noexcept
{
    double value = smoother.getNextValue();
    if (!isSane(value))
    {
        smoother.setCurrentAndTargetValue(target);
        value = target;
    }
    return juce::jlimit(minimum, maximum, value);
}

void PluginProcessor::balancedPan(double pan, double& left, double& right) noexcept
{
    if (!isSane(pan))
        pan = 0.0;
    pan = juce::jlimit(-1.0, 1.0, pan);

    if (pan <= -1.0)
    {
        left = 1.0;
        right = 0.0;
        return;
    }
    if (pan >= 1.0)
    {
        left = 0.0;
        right = 1.0;
        return;
    }

    const double normalisedPan = 0.5 * (pan + 1.0);
    left = 2.0 * juce::jmin(0.5, 1.0 - normalisedPan);
    right = 2.0 * juce::jmin(0.5, normalisedPan);
}

double PluginProcessor::softClip(double x) noexcept
{
    if (!isSane(x) || x < -2.0 || x > 2.0)
        return 0.0;
    return x / std::sqrt(1.0 + x * x);
}

double PluginProcessor::shapeBand(double x, double amount) noexcept
{
    if (amount <= 0.0)
        return x;
    if (amount >= 1.0)
        return 2.0 * shaper.processSample(x);

    const double shaped = (1.0 + amount) * shaper.processSample(x);
    const double result = (1.0 - amount) * x + amount * shaped;
    return isSane(result) ? result : 0.0;
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    const double requestedRate = isSane(sampleRate) ? sampleRate : 44100.0;
    currentSampleRate = requestedRate >= 1.0 && requestedRate <= 192000.0
                        && isSane(requestedRate * 0.45) ? requestedRate : 44100.0;
    const auto spec = juce::dsp::ProcessSpec {
        currentSampleRate,
        static_cast<juce::uint32>(juce::jlimit(1, maxPreparedBlockSize, samplesPerBlock)),
        1
    };

    for (auto& crossover : crossovers)
    {
        crossover.setType(juce::dsp::LinkwitzRileyFilterType::lowpass);
        crossover.prepare(spec);
    }
    for (auto& lfo : lfos)
        lfo.prepare(spec);
    shaper.prepare(spec);

    for (auto* smoother : { &crossoverSmooth, &rateSmooth, &rotationSmooth,
                            &driveSmooth, &mixSmooth, &outputSmooth })
        smoother->reset(currentSampleRate, 0.02);

    prepared = true;
    reset();
}

void PluginProcessor::releaseResources()
{
    prepared = false;
    reset();
}

void PluginProcessor::reset()
{
    for (auto& crossover : crossovers)
        crossover.reset();
    for (auto& lfo : lfos)
        lfo.reset();
    controlCountdown = 0;
    snapToTargets = true;
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto& input = layouts.getMainInputChannelSet();
    const auto& output = layouts.getMainOutputChannelSet();
    return input == output && (output == juce::AudioChannelSet::mono()
                               || output == juce::AudioChannelSet::stereo());
}

template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const int totalInputChannels = getTotalNumInputChannels();
    const int totalOutputChannels = getTotalNumOutputChannels();
    const int numSamples = buffer.getNumSamples();

    auto* inputBus = getBus(true, 0);
    auto* outputBus = getBus(false, 0);
    if (!prepared || inputBus == nullptr || outputBus == nullptr
        || !inputBus->isEnabled() || !outputBus->isEnabled()
        || buffer.getNumChannels() < juce::jmax(totalInputChannels, totalOutputChannels))
    {
        buffer.clear();
        return;
    }

    for (int channel = totalInputChannels; channel < totalOutputChannels; ++channel)
        buffer.clear(channel, 0, numSamples);

    if (numSamples <= 0)
        return;

    auto input = getBusBuffer(buffer, true, 0);
    auto output = getBusBuffer(buffer, false, 0);
    const int channels = juce::jmin(maxChannels,
                                    juce::jmin(input.getNumChannels(), output.getNumChannels()));
    if (channels <= 0)
        return;

    const auto targets = updateTargets();
    const double maximumCutoff = juce::jmax(0.001, currentSampleRate * 0.45);
    const double minimumCutoff = juce::jmin(100.0, maximumCutoff);

    std::array<const T*, maxChannels> inputPointers {};
    std::array<T*, maxChannels> outputPointers {};
    for (int channel = 0; channel < channels; ++channel)
    {
        inputPointers[static_cast<size_t>(channel)] = input.getReadPointer(channel);
        outputPointers[static_cast<size_t>(channel)] = output.getWritePointer(channel);
    }

    for (int sample = 0; sample < numSamples; ++sample)
    {
        const double cutoff = nextSmooth(crossoverSmooth, targets.crossover,
                                         minimumCutoff, maximumCutoff);
        const double rate = nextSmooth(rateSmooth, targets.rate, 0.05, 8.0);
        const double rotation = nextSmooth(rotationSmooth, targets.rotation, 0.0, 1.0);
        const double drive = nextSmooth(driveSmooth, targets.drive, 0.0, 1.0);
        const double mix = nextSmooth(mixSmooth, targets.mix, 0.0, 1.0);
        const double outputGain = nextSmooth(outputSmooth, targets.outputGain, 0.0, 1.0);

        if (controlCountdown <= 0)
        {
            for (int channel = 0; channel < channels; ++channel)
                crossovers[static_cast<size_t>(channel)].setCutoffFrequency(cutoff);
            for (auto& lfo : lfos)
                lfo.setFrequency(rate, true);
            controlCountdown = controlInterval - 1;
        }
        else
        {
            --controlCountdown;
        }

        const double sine = lfos[0].processSample(0.0);
        const double cosine = lfos[1].processSample(0.0);

        double lowLeft = 0.0, lowRight = 0.0, highLeft = 0.0, highRight = 0.0;
        balancedPan(rotation * sine, lowLeft, lowRight);
        balancedPan(rotation * cosine, highLeft, highRight);

        for (int channel = 0; channel < channels; ++channel)
        {
            const size_t index = static_cast<size_t>(channel);
            const double dry = sanitiseInput(static_cast<double>(inputPointers[index][sample]));
            double low = 0.0, high = 0.0;
            crossovers[index].processSample(0, dry, low, high);

            if (!isSane(low) || !isSane(high)
                || low < -2.0 || low > 2.0 || high < -2.0 || high > 2.0)
            {
                crossovers[index].reset();
                low = 0.0;
                high = 0.0;
            }

            const double shapedLow = shapeBand(low, drive);
            const double shapedHigh = shapeBand(high, drive);
            double wet = 0.0;
            if (channels == 1)
            {
                wet = 0.5 * (shapedLow * (lowLeft + lowRight)
                             + shapedHigh * (highLeft + highRight));
            }
            else if (channel == 0)
            {
                wet = shapedLow * lowLeft + shapedHigh * highLeft;
            }
            else
            {
                wet = shapedLow * lowRight + shapedHigh * highRight;
            }

            double result = 0.0;
            if (mix <= 0.0)
                result = dry;
            else if (mix >= 1.0)
                result = wet;
            else
                result = dry * (1.0 - mix) + wet * mix;

            outputPointers[index][sample] = static_cast<T>(safetyGuard(result * outputGain));
        }
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    render(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    render(buffer);
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new BasePluginEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("prism");
    for (auto* parameter : parameters)
        xml.setAttribute(parameter->paramID,
                         static_cast<double>(static_cast<juce::AudioProcessorParameter*>(parameter)->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;

    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || !xmlState->hasTagName("prism"))
        return;

    for (auto* parameter : parameters)
    {
        int attributeIndex = -1;
        for (int index = 0; index < xmlState->getNumAttributes(); ++index)
            if (xmlState->getAttributeName(index) == parameter->paramID)
            {
                attributeIndex = index;
                break;
            }
        if (attributeIndex < 0)
            continue;

        const auto text = xmlState->getAttributeValue(attributeIndex).trim();
        auto pointer = text.getCharPointer();
        const auto* begin = pointer.getAddress();
        const double value = juce::CharacterFunctions::readDoubleValue(pointer);
        const bool valid = pointer.getAddress() != begin && pointer.isEmpty() && isSane(value);
        parameter->setValueNotifyingHost(valid
            ? static_cast<float>(juce::jlimit(0.0, 1.0, value))
            : static_cast<juce::AudioProcessorParameter*>(parameter)->getDefaultValue());
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
