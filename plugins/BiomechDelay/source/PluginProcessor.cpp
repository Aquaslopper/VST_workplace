#include "PluginProcessor.h"
#include "BiomechDelayEditor.h"
#include <algorithm>
#include <memory>

BiomechDelayProcessor::BiomechDelayProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "biomechdelay", createParameterLayout())
{
    timeParam_      = parameters.getRawParameterValue("time");
    feedbackParam_  = parameters.getRawParameterValue("feedback");
    dampingParam_   = parameters.getRawParameterValue("damping");
    warpRateParam_  = parameters.getRawParameterValue("warpRate");
    warpDepthParam_ = parameters.getRawParameterValue("warpDepth");
    ghostMixParam_  = parameters.getRawParameterValue("ghostMix");
    ghostFreqParam_ = parameters.getRawParameterValue("ghostFreq");
    gritParam_      = parameters.getRawParameterValue("grit");
    spreadParam_    = parameters.getRawParameterValue("spread");
    mixParam_       = parameters.getRawParameterValue("mix");

    jassert(timeParam_ != nullptr && feedbackParam_ != nullptr && dampingParam_ != nullptr
            && warpRateParam_ != nullptr && warpDepthParam_ != nullptr
            && ghostMixParam_ != nullptr && ghostFreqParam_ != nullptr
            && gritParam_ != nullptr && spreadParam_ != nullptr && mixParam_ != nullptr);
}

juce::AudioProcessorValueTreeState::ParameterLayout BiomechDelayProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    auto timeRange = juce::NormalisableRange<float>(1.0f, 2000.0f, 0.1f);
    timeRange.setSkewForCentre(250.0f);
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "time", 1 }, "Time", timeRange, 380.0f,
        juce::AudioParameterFloatAttributes().withLabel("ms")));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "feedback", 1 }, "Feedback",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 45.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    auto dampingRange = juce::NormalisableRange<float>(400.0f, 18000.0f, 1.0f);
    dampingRange.setSkewForCentre(2800.0f);
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "damping", 1 }, "Damping", dampingRange, 4500.0f,
        juce::AudioParameterFloatAttributes().withLabel("Hz")));

    auto warpRateRange = juce::NormalisableRange<float>(0.05f, 8.0f, 0.01f);
    warpRateRange.setSkewForCentre(1.0f);
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "warpRate", 1 }, "Warp Rate", warpRateRange, 0.45f,
        juce::AudioParameterFloatAttributes().withLabel("Hz")));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "warpDepth", 1 }, "Warp Depth",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 22.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "ghostMix", 1 }, "Ghost",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    auto ghostFreqRange = juce::NormalisableRange<float>(20.0f, 2000.0f, 0.1f);
    ghostFreqRange.setSkewForCentre(220.0f);
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "ghostFreq", 1 }, "Ghost Freq", ghostFreqRange, 180.0f,
        juce::AudioParameterFloatAttributes().withLabel("Hz")));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "grit", 1 }, "Grit",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 18.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "spread", 1 }, "Spread",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "mix", 1 }, "Mix",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 35.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    return layout;
}

BiomechDelayProcessor::~BiomechDelayProcessor() = default;

const juce::String BiomechDelayProcessor::getName() const
{
    return JucePlugin_Name;
}

bool BiomechDelayProcessor::acceptsMidi() const { return false; }
bool BiomechDelayProcessor::producesMidi() const { return false; }
bool BiomechDelayProcessor::isMidiEffect() const { return false; }
double BiomechDelayProcessor::getTailLengthSeconds() const { return 2.5; }

int BiomechDelayProcessor::getNumPrograms() { return 1; }
int BiomechDelayProcessor::getCurrentProgram() { return 0; }
void BiomechDelayProcessor::setCurrentProgram(int index) { juce::ignoreUnused(index); }

const juce::String BiomechDelayProcessor::getProgramName(int index)
{
    juce::ignoreUnused(index);
    return "Default";
}

void BiomechDelayProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

void BiomechDelayProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    const int numChannels = juce::jlimit(1, 2, getTotalNumOutputChannels());
    const auto blockSize = static_cast<std::size_t>(std::max(1, samplesPerBlock));

    dsp_.prepare(sampleRate, samplesPerBlock, numChannels);

    scratchInL_.assign(blockSize, 0.0);
    scratchInR_.assign(blockSize, 0.0);
    scratchOutL_.assign(blockSize, 0.0);
    scratchOutR_.assign(blockSize, 0.0);
}

void BiomechDelayProcessor::releaseResources()
{
    dsp_.reset();
}

bool BiomechDelayProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
        && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    return layouts.getMainOutputChannelSet() == layouts.getMainInputChannelSet();
}

bool BiomechDelayProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

biomech::Params BiomechDelayProcessor::readParams() const noexcept
{
    biomech::Params p;
    p.timeMs           = static_cast<double>(timeParam_->load(std::memory_order_relaxed));
    p.feedbackPercent  = static_cast<double>(feedbackParam_->load(std::memory_order_relaxed));
    p.dampingHz        = static_cast<double>(dampingParam_->load(std::memory_order_relaxed));
    p.warpRateHz       = static_cast<double>(warpRateParam_->load(std::memory_order_relaxed));
    p.warpDepthPercent = static_cast<double>(warpDepthParam_->load(std::memory_order_relaxed));
    p.ghostMixPercent  = static_cast<double>(ghostMixParam_->load(std::memory_order_relaxed));
    p.ghostFreqHz      = static_cast<double>(ghostFreqParam_->load(std::memory_order_relaxed));
    p.gritPercent      = static_cast<double>(gritParam_->load(std::memory_order_relaxed));
    p.spreadPercent    = static_cast<double>(spreadParam_->load(std::memory_order_relaxed));
    p.mixPercent       = static_cast<double>(mixParam_->load(std::memory_order_relaxed));
    return p;
}

template <typename Sample>
void BiomechDelayProcessor::processAudio(juce::AudioBuffer<Sample>& buffer)
{
    const auto inputs = getTotalNumInputChannels();
    const auto outputs = getTotalNumOutputChannels();
    for (auto channel = inputs; channel < outputs; ++channel)
        buffer.clear(channel, 0, buffer.getNumSamples());

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const auto numChannels = static_cast<std::size_t>(
        juce::jlimit(0, 2, juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels())));
    const auto totalSamples = static_cast<std::size_t>(buffer.getNumSamples());
    if (numChannels == 0 || totalSamples == 0 || scratchInL_.empty())
        return;

    const auto params = readParams();
    const auto chunkCap = scratchInL_.size();

    for (std::size_t offset = 0; offset < totalSamples; offset += chunkCap)
    {
        const auto chunk = std::min(chunkCap, totalSamples - offset);

        for (std::size_t i = 0; i < chunk; ++i)
        {
            scratchInL_[i] = static_cast<double>(mainInput.getSample(0, static_cast<int>(offset + i)));
            if (numChannels > 1)
                scratchInR_[i] = static_cast<double>(mainInput.getSample(1, static_cast<int>(offset + i)));
        }

        const double* inPtrs[2]  = { scratchInL_.data(), scratchInR_.data() };
        double*       outPtrs[2] = { scratchOutL_.data(), scratchOutR_.data() };

        dsp_.process(outPtrs, inPtrs, numChannels, chunk, params);

        for (std::size_t i = 0; i < chunk; ++i)
        {
            const auto l = std::clamp(scratchOutL_[i], -biomech::kOutputSafetyClamp, biomech::kOutputSafetyClamp);
            mainOutput.setSample(0, static_cast<int>(offset + i), static_cast<Sample>(l));
            if (numChannels > 1)
            {
                const auto r = std::clamp(scratchOutR_[i], -biomech::kOutputSafetyClamp, biomech::kOutputSafetyClamp);
                mainOutput.setSample(1, static_cast<int>(offset + i), static_cast<Sample>(r));
            }
        }
    }
}

void BiomechDelayProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    juce::ignoreUnused(midiMessages);
    processAudio(buffer);
}

void BiomechDelayProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    juce::ignoreUnused(midiMessages);
    processAudio(buffer);
}

bool BiomechDelayProcessor::hasEditor() const { return true; }

juce::AudioProcessorEditor* BiomechDelayProcessor::createEditor()
{
    return new BiomechDelayEditor(*this);
}

void BiomechDelayProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    if (auto xml = parameters.copyState().createXml())
        copyXmlToBinary(*xml, destData);
}

void BiomechDelayProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("biomechdelay"))
        parameters.replaceState(juce::ValueTree::fromXml(*xmlState));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new BiomechDelayProcessor();
}
