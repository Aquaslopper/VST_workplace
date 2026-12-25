#include "PluginProcessor.h"
#include "XenomorphDelayEditor.h"
#include <algorithm>
#include <cmath>
#include <memory>

XenomorphDelayProcessor::XenomorphDelayProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "xenomorphdelay", createParameterLayout())
{
    timeParam = parameters.getRawParameterValue("time");
    feedbackParam = parameters.getRawParameterValue("feedback");
    mixParam = parameters.getRawParameterValue("mix");
    bioWarpParam = parameters.getRawParameterValue("biowarp");
    exoParam = parameters.getRawParameterValue("exo");
    acidParam = parameters.getRawParameterValue("acid");
    dampingParam = parameters.getRawParameterValue("damping");
    spreadParam = parameters.getRawParameterValue("spread");

    jassert(timeParam != nullptr);
    jassert(feedbackParam != nullptr);
    jassert(mixParam != nullptr);
    jassert(bioWarpParam != nullptr);
    jassert(exoParam != nullptr);
    jassert(acidParam != nullptr);
    jassert(dampingParam != nullptr);
    jassert(spreadParam != nullptr);
}

XenomorphDelayProcessor::~XenomorphDelayProcessor() = default;

juce::AudioProcessorValueTreeState::ParameterLayout XenomorphDelayProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    auto timeRange = juce::NormalisableRange<float> { 1.0f, 2000.0f, 0.1f };
    timeRange.setSkewForCentre(250.0f);

    auto dampRange = juce::NormalisableRange<float> { 200.0f, 18000.0f, 1.0f };
    dampRange.setSkewForCentre(2000.0f);

    auto pctRange = juce::NormalisableRange<float> { 0.0f, 100.0f, 0.1f };

    auto timeGroup = std::make_unique<juce::AudioProcessorParameterGroup>("time_group", "TIME & LOOP", "|");
    timeGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "time", 1 }, "Time", timeRange, 350.0f,
        juce::AudioParameterFloatAttributes().withLabel("ms")));
    timeGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "feedback", 1 }, "Feedback", pctRange, 45.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));
    timeGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "damping", 1 }, "Damping", dampRange, 6000.0f,
        juce::AudioParameterFloatAttributes().withLabel("Hz")));

    auto bioGroup = std::make_unique<juce::AudioProcessorParameterGroup>("bio_group", "BIOMECH", "|");
    bioGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "biowarp", 1 }, "Bio-Warp", pctRange, 35.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));
    bioGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "exo", 1 }, "Exoskeleton", pctRange, 25.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));
    bioGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "acid", 1 }, "Acid", pctRange, 20.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    auto outGroup = std::make_unique<juce::AudioProcessorParameterGroup>("out_group", "TONE & OUT", "|");
    outGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "spread", 1 }, "Spread", pctRange, 50.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));
    outGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "mix", 1 }, "Mix", pctRange, 50.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    layout.add(std::move(timeGroup), std::move(bioGroup), std::move(outGroup));
    return layout;
}

const juce::String XenomorphDelayProcessor::getName() const
{
    return JucePlugin_Name;
}

bool XenomorphDelayProcessor::acceptsMidi() const
{
    return false;
}

bool XenomorphDelayProcessor::producesMidi() const
{
    return false;
}

bool XenomorphDelayProcessor::isMidiEffect() const
{
    return false;
}

double XenomorphDelayProcessor::getTailLengthSeconds() const
{
    return 4.0;
}

int XenomorphDelayProcessor::getNumPrograms()
{
    return 1;
}

int XenomorphDelayProcessor::getCurrentProgram()
{
    return 0;
}

void XenomorphDelayProcessor::setCurrentProgram(int index)
{
    juce::ignoreUnused(index);
}

const juce::String XenomorphDelayProcessor::getProgramName(int index)
{
    juce::ignoreUnused(index);
    return "Default";
}

void XenomorphDelayProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

void XenomorphDelayProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    const int numChannels = juce::jmax(1, getTotalNumOutputChannels());
    dspFloat.prepare(sampleRate, numChannels);
    dspDouble.prepare(sampleRate, numChannels);
    outputPeakLevel.store(0.0f, std::memory_order_relaxed);
}

void XenomorphDelayProcessor::releaseResources()
{
    dspFloat.reset();
    dspDouble.reset();
}

bool XenomorphDelayProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
        && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    if (layouts.getMainOutputChannelSet() != layouts.getMainInputChannelSet())
        return false;

    return true;
}

bool XenomorphDelayProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

template <typename Sample>
void XenomorphDelayProcessor::processAudio(juce::AudioBuffer<Sample>& buffer, XenomorphDelayDSP<Sample>& dsp)
{
    const auto inputs = getTotalNumInputChannels();
    const auto outputs = getTotalNumOutputChannels();
    for (auto channel = inputs; channel < outputs; ++channel)
        buffer.clear(channel, 0, buffer.getNumSamples());

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const int numChannels = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels());
    const int numSamples = buffer.getNumSamples();

    for (int channel = 0; channel < numChannels; ++channel)
    {
        auto* out = mainOutput.getWritePointer(channel);
        const auto* in = mainInput.getReadPointer(channel);
        if (out != in)
            mainOutput.copyFrom(channel, 0, mainInput, channel, 0, numSamples);
    }

    typename XenomorphDelayDSP<Sample>::Params p;
    p.timeMs = static_cast<double>(timeParam->load(std::memory_order_relaxed));
    p.feedback = static_cast<double>(feedbackParam->load(std::memory_order_relaxed)) * 0.01;
    p.mix = static_cast<double>(mixParam->load(std::memory_order_relaxed)) * 0.01;
    p.bioWarp = static_cast<double>(bioWarpParam->load(std::memory_order_relaxed)) * 0.01;
    p.exo = static_cast<double>(exoParam->load(std::memory_order_relaxed)) * 0.01;
    p.acid = static_cast<double>(acidParam->load(std::memory_order_relaxed)) * 0.01;
    p.dampingHz = static_cast<double>(dampingParam->load(std::memory_order_relaxed));
    p.spread = static_cast<double>(spreadParam->load(std::memory_order_relaxed)) * 0.01;

    Sample* ptrs[8] = {};
    const int clampedCh = juce::jmin(numChannels, 8);
    float blockPeak = 0.0f;

    for (int i = 0; i < numSamples; ++i)
    {
        for (int ch = 0; ch < clampedCh; ++ch)
            ptrs[ch] = mainOutput.getWritePointer(ch) + i;

        dsp.processFrame(ptrs, clampedCh, p);

        for (int ch = 0; ch < clampedCh; ++ch)
        {
            const float absVal = std::abs(static_cast<float>(ptrs[ch][0]));
            if (absVal > blockPeak)
                blockPeak = absVal;
        }
    }

    const float prev = outputPeakLevel.load(std::memory_order_relaxed);
    const float decayed = std::max(blockPeak, prev * 0.85f);
    outputPeakLevel.store(std::min(decayed, 2.0f), std::memory_order_relaxed);
}

void XenomorphDelayProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    juce::ignoreUnused(midiMessages);
    processAudio(buffer, dspFloat);
}

void XenomorphDelayProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    juce::ignoreUnused(midiMessages);
    processAudio(buffer, dspDouble);
}

bool XenomorphDelayProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* XenomorphDelayProcessor::createEditor()
{
    return new XenomorphDelayEditor(*this);
}

void XenomorphDelayProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    if (auto xml = parameters.copyState().createXml())
        copyXmlToBinary(*xml, destData);
}

void XenomorphDelayProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("xenomorphdelay"))
        parameters.replaceState(juce::ValueTree::fromXml(*xmlState));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new XenomorphDelayProcessor();
}
