#include "PluginProcessor.h"
#include "NecroEditor.h"
#include <array>
#include <cstring>
#include <memory>

namespace
{
const juce::ParameterID kTimeId { "time", 1 };
const juce::ParameterID kFeedbackId { "feedback", 1 };
const juce::ParameterID kBiteId { "bite", 1 };
const juce::ParameterID kWarpId { "warp", 1 };
const juce::ParameterID kSpineId { "spine", 1 };
const juce::ParameterID kPulseId { "pulse", 1 };
const juce::ParameterID kMixId { "mix", 1 };

// Display text is shared with the editor through the parameter, never duplicated there.
juce::String formatMilliseconds(float value, int)
{
    if (value >= 1000.0f)
        return juce::String(value / 1000.0f, 2) + " s";
    return juce::String(value, 0) + " ms";
}

juce::String formatHertz(float value, int)
{
    if (value >= 1000.0f)
        return juce::String(value / 1000.0f, 1) + " kHz";
    return juce::String(value, 0) + " Hz";
}

juce::String formatPercent(float value, int)
{
    return juce::String(value, 0) + " %";
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "necronomicon", createParameterLayout())
{
    timeParameter = parameters.getRawParameterValue("time");
    feedbackParameter = parameters.getRawParameterValue("feedback");
    biteParameter = parameters.getRawParameterValue("bite");
    warpParameter = parameters.getRawParameterValue("warp");
    spineParameter = parameters.getRawParameterValue("spine");
    pulseParameter = parameters.getRawParameterValue("pulse");
    mixParameter = parameters.getRawParameterValue("mix");
    jassert(timeParameter != nullptr && feedbackParameter != nullptr && biteParameter != nullptr
            && warpParameter != nullptr && spineParameter != nullptr && pulseParameter != nullptr
            && mixParameter != nullptr);
}

juce::AudioProcessorValueTreeState::ParameterLayout PluginProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    // Skew centres are DESIGN decisions recorded in DESIGN.md (parameter record).
    juce::NormalisableRange<float> timeRange { 1.0f, 2000.0f, 0.01f };
    timeRange.setSkewForCentre(300.0f);
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        kTimeId, "Time", timeRange, 350.0f,
        juce::AudioParameterFloatAttributes()
            .withLabel("ms")
            .withStringFromValueFunction(formatMilliseconds)));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        kFeedbackId, "Feedback", juce::NormalisableRange<float> { 0.0f, 100.0f, 0.1f }, 45.0f,
        juce::AudioParameterFloatAttributes()
            .withLabel("%")
            .withStringFromValueFunction(formatPercent)));

    juce::NormalisableRange<float> biteRange { 400.0f, 18000.0f, 1.0f };
    biteRange.setSkewForCentre(4000.0f);
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        kBiteId, "Bite", biteRange, 6000.0f,
        juce::AudioParameterFloatAttributes()
            .withLabel("Hz")
            .withStringFromValueFunction(formatHertz)));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        kWarpId, "Warp", juce::NormalisableRange<float> { 0.0f, 100.0f, 0.1f }, 0.0f,
        juce::AudioParameterFloatAttributes()
            .withLabel("%")
            .withStringFromValueFunction(formatPercent)));

    layout.add(std::make_unique<juce::AudioParameterInt>(
        kSpineId, "Spine", 0, 8, 3,
        juce::AudioParameterIntAttributes().withLabel("taps")));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        kPulseId, "Pulse", juce::NormalisableRange<float> { 0.0f, 100.0f, 0.1f }, 0.0f,
        juce::AudioParameterFloatAttributes()
            .withLabel("%")
            .withStringFromValueFunction(formatPercent)));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        kMixId, "Mix", juce::NormalisableRange<float> { 0.0f, 100.0f, 0.1f }, 100.0f,
        juce::AudioParameterFloatAttributes()
            .withLabel("%")
            .withStringFromValueFunction(formatPercent)));

    return layout;
}

necro::Controls PluginProcessor::readControls() const
{
    necro::Controls controls;
    controls.timeMs = static_cast<double>(timeParameter->load(std::memory_order_relaxed));
    controls.feedbackPercent = static_cast<double>(feedbackParameter->load(std::memory_order_relaxed));
    controls.biteHz = static_cast<double>(biteParameter->load(std::memory_order_relaxed));
    controls.warpPercent = static_cast<double>(warpParameter->load(std::memory_order_relaxed));
    controls.spineCount = static_cast<int>(std::lround(spineParameter->load(std::memory_order_relaxed)));
    controls.pulsePercent = static_cast<double>(pulseParameter->load(std::memory_order_relaxed));
    controls.mixPercent = static_cast<double>(mixParameter->load(std::memory_order_relaxed));
    return controls;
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
    return 0.0;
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

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    const auto controls = readControls();
    floatEngine.prepare(sampleRate, samplesPerBlock, controls);
    doubleEngine.prepare(sampleRate, samplesPerBlock, controls);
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

template <typename Sample>
void PluginProcessor::processAudio(juce::AudioBuffer<Sample>& buffer, necro::Engine<Sample>& engine)
{
    const auto inputs = getTotalNumInputChannels();
    const auto outputs = getTotalNumOutputChannels();
    for (auto channel = inputs; channel < outputs; ++channel)
        buffer.clear(channel, 0, buffer.getNumSamples());

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const auto numChannels = juce::jmin(juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels()), necro::kMaxChannels);
    for (int channel = 0; channel < numChannels; ++channel)
    {
        auto* out = mainOutput.getWritePointer(channel);
        const auto* in = mainInput.getReadPointer(channel);
        if (out != in)
            std::memcpy(out, in, static_cast<size_t>(buffer.getNumSamples()) * sizeof(Sample));
    }

    std::array<Sample*, necro::kMaxChannels> channelData {};
    for (int channel = 0; channel < numChannels; ++channel)
        channelData[static_cast<size_t>(channel)] = mainOutput.getWritePointer(channel);

    engine.setControls(readControls());
    engine.process(channelData.data(), numChannels, mainOutput.getNumSamples());
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    juce::ignoreUnused(midiMessages);
    processAudio(buffer, floatEngine);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    juce::ignoreUnused(midiMessages);
    processAudio(buffer, doubleEngine);
}

bool PluginProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new NecroEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    if (auto xml = parameters.copyState().createXml())
        copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("necronomicon"))
    {
        parameters.replaceState(juce::ValueTree::fromXml(*xmlState));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
