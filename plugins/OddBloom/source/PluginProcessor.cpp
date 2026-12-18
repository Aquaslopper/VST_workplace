#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <cmath>
#include <limits>
#include <memory>

namespace
{
constexpr std::array<double, 4> delayTimesSeconds { 0.031, 0.047, 0.071, 0.097 };
constexpr double maximumOrbitSeconds = 0.012;
constexpr double orbitRateHz = 0.13;

uint32_t nextRandom(uint32_t& state) noexcept
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    addParameters();
}

void PluginProcessor::addParameters()
{
    auto space = std::make_unique<juce::AudioProcessorParameterGroup>("space", "SPACE", " | ");
    auto decay = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { "decay", 1 }, "Decay",
        juce::NormalisableRange<float> { 0.5f, 8.0f, 0.01f, 0.45f }, 3.0f, " s");
    auto mix = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { "mix", 1 }, "Mix",
        juce::NormalisableRange<float> { 0.0f, 100.0f, 0.1f }, 100.0f, "%");
    decayParameter = decay.get();
    mixParameter = mix.get();
    space->addChild(std::move(decay));
    space->addChild(std::move(mix));

    auto oddity = std::make_unique<juce::AudioProcessorParameterGroup>("oddity", "ODDITY", " | ");
    auto orbit = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { "orbit", 1 }, "Orbit",
        juce::NormalisableRange<float> { 0.0f, 100.0f, 0.1f }, 35.0f, "%");
    auto width = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { "width", 1 }, "Width",
        juce::NormalisableRange<float> { 0.0f, 150.0f, 0.1f }, 100.0f, "%");
    orbitParameter = orbit.get();
    widthParameter = width.get();
    oddity->addChild(std::move(orbit));
    oddity->addChild(std::move(width));

    addParameterGroup(std::move(space));
    addParameterGroup(std::move(oddity));
}

const juce::String PluginProcessor::getName() const { return JucePlugin_Name; }
bool PluginProcessor::acceptsMidi() const { return false; }
bool PluginProcessor::producesMidi() const { return false; }
bool PluginProcessor::isMidiEffect() const { return false; }
double PluginProcessor::getTailLengthSeconds() const { return 8.0; }
int PluginProcessor::getNumPrograms() { return 1; }
int PluginProcessor::getCurrentProgram() { return 0; }
void PluginProcessor::setCurrentProgram(int index) { juce::ignoreUnused(index); }
const juce::String PluginProcessor::getProgramName(int index) { juce::ignoreUnused(index); return "Default"; }
void PluginProcessor::changeProgramName(int index, const juce::String& newName) { juce::ignoreUnused(index, newName); }

void PluginProcessor::prepareToPlay(double newSampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
    const auto requiredSize = static_cast<size_t>(std::ceil(sampleRate * 0.14)) + 8;
    for (auto& line : delayLines)
        line.assign(requiredSize, 0.0);

    writePosition = 0;
    lfoPhases = { 0.0, 0.25, 0.5, 0.75 };
    fpdL = 0xA341316Cu;
    fpdR = 0xC8013EA4u;
    currentDecay = decayParameter->get();
    currentOrbit = orbitParameter->get() * 0.01;
    currentWidth = widthParameter->get() * 0.01;
    currentMix = mixParameter->get() * 0.01;
}

void PluginProcessor::releaseResources()
{
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto output = layouts.getMainOutputChannelSet();
    if (output != juce::AudioChannelSet::mono() && output != juce::AudioChannelSet::stereo())
        return false;
    return output == layouts.getMainInputChannelSet();
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const { return true; }

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    process(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    process(buffer);
}

template <typename Sample>
void PluginProcessor::process(juce::AudioBuffer<Sample>& buffer)
{
    juce::ScopedNoDenormals noDenormals;
    const auto inputChannels = getTotalNumInputChannels();
    const auto outputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (int channel = inputChannels; channel < outputChannels; ++channel)
        buffer.clear(channel, 0, numSamples);

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    if (numSamples == 0 || delayLines[0].empty())
        return;

    auto output = getBusBuffer(buffer, false, 0);
    auto input = getBusBuffer(buffer, true, 0);
    const int channels = juce::jmin(input.getNumChannels(), output.getNumChannels());
    const double decayTarget = decayParameter->get();
    const double orbitTarget = orbitParameter->get() * 0.01;
    const double widthTarget = widthParameter->get() * 0.01;
    const double mixTarget = mixParameter->get() * 0.01;
    const auto bufferSize = static_cast<int>(delayLines[0].size());
    const auto* inputLeft = channels > 0 ? input.getReadPointer(0) : nullptr;
    const auto* inputRight = channels > 1 ? input.getReadPointer(1) : inputLeft;
    auto* outputLeft = channels > 0 ? output.getWritePointer(0) : nullptr;
    auto* outputRight = channels > 1 ? output.getWritePointer(1) : outputLeft;
    const double averageLoopTime = delayTimesSeconds[0] + delayTimesSeconds[1]
        + delayTimesSeconds[2] + delayTimesSeconds[3];
    const double feedbackStart = std::pow(0.001, averageLoopTime / juce::jmax(0.5, currentDecay));
    const double feedbackEnd = std::pow(0.001, averageLoopTime / juce::jmax(0.5, decayTarget));

    for (int sample = 0; sample < numSamples; ++sample)
    {
        const double t = static_cast<double>(sample + 1) / static_cast<double>(numSamples);
        const double orbit = currentOrbit + (orbitTarget - currentOrbit) * t;
        const double width = currentWidth + (widthTarget - currentWidth) * t;
        const double mix = currentMix + (mixTarget - currentMix) * t;
        const double feedback = feedbackStart + (feedbackEnd - feedbackStart) * t;
        // Four independently drifting taps feed a compact Hadamard-matrix reverb.
        std::array<double, 4> taps {};

        for (size_t line = 0; line < taps.size(); ++line)
        {
            const double phase = lfoPhases[line];
            const double triangle = 1.0 - 4.0 * std::abs(phase - 0.5);
            const double delaySamples = (delayTimesSeconds[line] + triangle * maximumOrbitSeconds * orbit)
                * sampleRate;
            double readPosition = static_cast<double>(writePosition) - delaySamples;
            if (readPosition < 0.0)
                readPosition += bufferSize;
            const int indexA = static_cast<int>(readPosition);
            const int indexB = (indexA + 1) % bufferSize;
            const double fraction = readPosition - indexA;
            taps[line] = delayLines[line][static_cast<size_t>(indexA)] * (1.0 - fraction)
                + delayLines[line][static_cast<size_t>(indexB)] * fraction;
        }

        const double h0 = 0.5 * (taps[0] + taps[1] + taps[2] + taps[3]);
        const double h1 = 0.5 * (taps[0] - taps[1] + taps[2] - taps[3]);
        const double h2 = 0.5 * (taps[0] + taps[1] - taps[2] - taps[3]);
        const double h3 = 0.5 * (taps[0] - taps[1] - taps[2] + taps[3]);

        double leftInput = 0.0;
        double rightInput = 0.0;
        if (channels > 0)
        {
            leftInput = static_cast<double>(inputLeft[sample]);
            if (!(leftInput >= -100.0 && leftInput <= 100.0))
                leftInput = 0.0;
        }
        if (channels > 1)
        {
            rightInput = static_cast<double>(inputRight[sample]);
            if (!(rightInput >= -100.0 && rightInput <= 100.0))
                rightInput = 0.0;
        }
        else
        {
            rightInput = leftInput;
        }

        const std::array<double, 4> injected {
            0.5 * (leftInput + rightInput),
            0.5 * (leftInput - rightInput),
            0.5 * (leftInput + rightInput),
            0.5 * (rightInput - leftInput)
        };
        const std::array<double, 4> feedbackValues { h0, h1, h2, h3 };
        for (size_t line = 0; line < delayLines.size(); ++line)
        {
            const double loopSignal = feedbackValues[line] * feedback;
            const double state = injected[line] + loopSignal / (1.0 + 0.2 * std::abs(loopSignal));
            delayLines[line][static_cast<size_t>(writePosition)] =
                (state >= -100.0 && state <= 100.0) ? state : 0.0;
            lfoPhases[line] += orbitRateHz / sampleRate;
            if (lfoPhases[line] >= 1.0)
                lfoPhases[line] -= 1.0;
        }

        const double wetLeft = 0.5 * (taps[0] + taps[1] - taps[2] + taps[3]);
        const double wetRight = 0.5 * (taps[0] - taps[1] + taps[2] + taps[3]);
        const double mid = 0.5 * (wetLeft + wetRight);
        const double side = 0.5 * (wetLeft - wetRight) * width;
        const double wideLeft = mid + side;
        const double wideRight = mid - side;
        const double dryGain = 1.0 - mix;

        for (int channel = 0; channel < channels; ++channel)
        {
            const double dry = channel == 0 ? leftInput : rightInput;
            const double wet = channels == 1 ? 0.5 * (wideLeft + wideRight)
                                             : (channel == 0 ? wideLeft : wideRight);
            double value = dry * dryGain + wet * mix;
            auto& randomState = channel == 0 ? fpdL : fpdR;
            const double dither = (static_cast<double>(nextRandom(randomState)) / 2147483648.0 - 1.0)
                * static_cast<double>(std::numeric_limits<Sample>::epsilon()) * 0.5;
            value += dither;
            if (!(value >= -2.0 && value <= 2.0))
                value = value >= 0.0 ? 2.0 : (value <= 0.0 ? -2.0 : 0.0);
            if (channel == 0)
                outputLeft[sample] = static_cast<Sample>(value);
            else
                outputRight[sample] = static_cast<Sample>(value);
        }

        if (++writePosition >= bufferSize)
            writePosition = 0;
    }

    currentDecay = decayTarget;
    currentOrbit = orbitTarget;
    currentWidth = widthTarget;
    currentMix = mixTarget;
}

bool PluginProcessor::hasEditor() const { return true; }
juce::AudioProcessorEditor* PluginProcessor::createEditor() { return new BasePluginEditor(*this); }

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement state("OddBloomState");
    state.setAttribute("decay", static_cast<double>(decayParameter->get()));
    state.setAttribute("mix", static_cast<double>(mixParameter->get()));
    state.setAttribute("orbit", static_cast<double>(orbitParameter->get()));
    state.setAttribute("width", static_cast<double>(widthParameter->get()));
    copyXmlToBinary(state, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> state(getXmlFromBinary(data, sizeInBytes));
    if (state == nullptr || !state->hasTagName("OddBloomState"))
        return;

    *decayParameter = static_cast<float>(state->getDoubleAttribute("decay", decayParameter->get()));
    *mixParameter = static_cast<float>(state->getDoubleAttribute("mix", mixParameter->get()));
    *orbitParameter = static_cast<float>(state->getDoubleAttribute("orbit", orbitParameter->get()));
    *widthParameter = static_cast<float>(state->getDoubleAttribute("width", widthParameter->get()));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
