#include "PluginProcessor.h"
#include "SpaceEchoEditor.h"
#include <algorithm>
#include <cmath>

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "SpaceEcho201State", createParameterLayout())
{
    modeParam = apvts.getRawParameterValue("mode");
    repeatRateParam = apvts.getRawParameterValue("repeat_rate");
    intensityParam = apvts.getRawParameterValue("intensity");
    echoVolParam = apvts.getRawParameterValue("echo_vol");
    reverbVolParam = apvts.getRawParameterValue("reverb_vol");
    bassParam = apvts.getRawParameterValue("bass");
    trebleParam = apvts.getRawParameterValue("treble");
    driveParam = apvts.getRawParameterValue("input_drive");
    ageParam = apvts.getRawParameterValue("tape_age");
    directDryParam = apvts.getRawParameterValue("direct_dry");
}

PluginProcessor::~PluginProcessor() = default;

juce::AudioProcessorValueTreeState::ParameterLayout PluginProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    const juce::StringArray modeChoices {
        "1: H1",
        "2: H2",
        "3: H3",
        "4: H2+3",
        "5: H1+R",
        "6: H2+R",
        "7: H3+R",
        "8: H1+2+R",
        "9: H2+3+R",
        "10: H1+3+R",
        "11: ALL+R",
        "12: REV"
    };

    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID { "mode", 1 }, "Mode", modeChoices, 7));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "repeat_rate", 1 }, "Repeat Rate",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.45f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int)
        {
            const int ms = juce::roundToInt(245.0f - v * 185.0f);
            return juce::String(ms) + " ms";
        })));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "intensity", 1 }, "Intensity",
        juce::NormalisableRange<float>(0.0f, 1.10f, 0.001f), 0.42f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v * 100.0f)) + "%";
        })));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "echo_vol", 1 }, "Echo Volume",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.65f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v * 100.0f)) + "%";
        })));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "reverb_vol", 1 }, "Reverb Volume",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.38f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v * 100.0f)) + "%";
        })));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "bass", 1 }, "Bass",
        juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int)
        {
            return (v > 0.05f ? "+" : "") + juce::String(v, 1) + " dB";
        })));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "treble", 1 }, "Treble",
        juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int)
        {
            return (v > 0.05f ? "+" : "") + juce::String(v, 1) + " dB";
        })));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "input_drive", 1 }, "Input Drive",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.35f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v * 100.0f)) + "%";
        })));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "tape_age", 1 }, "Tape Age",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.30f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v * 100.0f)) + "%";
        })));

    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID { "direct_dry", 1 }, "Direct Dry", true));

    return layout;
}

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
    return 2.5;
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

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    const int channels = juce::jmax(getTotalNumInputChannels(), getTotalNumOutputChannels());
    dspFloat.prepare(sampleRate, channels);
    dspDouble.prepare(sampleRate, channels);
}

void PluginProcessor::releaseResources()
{
    dspFloat.reset();
    dspDouble.reset();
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
void PluginProcessor::processInternal(juce::AudioBuffer<SampleType>& buffer, space_echo::SpaceEchoDSP<SampleType>& engine)
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (numSamples <= 0)
        return;

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    const int numChannels = mainOutput.getNumChannels();
    if (numChannels <= 0)
        return;

    typename space_echo::SpaceEchoDSP<SampleType>::Params params;
    params.modeIndex = juce::jlimit(0, 11, juce::roundToInt(modeParam->load(std::memory_order_relaxed)));
    params.repeatRate = static_cast<double>(repeatRateParam->load(std::memory_order_relaxed));
    params.intensity = static_cast<double>(intensityParam->load(std::memory_order_relaxed));
    params.echoVol = static_cast<double>(echoVolParam->load(std::memory_order_relaxed));
    params.reverbVol = static_cast<double>(reverbVolParam->load(std::memory_order_relaxed));
    params.bassDb = static_cast<double>(bassParam->load(std::memory_order_relaxed));
    params.trebleDb = static_cast<double>(trebleParam->load(std::memory_order_relaxed));
    params.inputDrive = static_cast<double>(driveParam->load(std::memory_order_relaxed));
    params.tapeAge = static_cast<double>(ageParam->load(std::memory_order_relaxed));
    params.directDry = directDryParam->load(std::memory_order_relaxed) >= 0.5f;

    engine.process(mainOutput.getArrayOfWritePointers(), numChannels, numSamples, params);

    vuLevelAtomic.store(engine.getVuNormalized(), std::memory_order_relaxed);
    peakAtomic.store(engine.isPeakOverload(), std::memory_order_relaxed);
    modeAtomic.store(params.modeIndex, std::memory_order_relaxed);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    processInternal(buffer, dspFloat);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    processInternal(buffer, dspDouble);
}

bool PluginProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new SpaceEchoEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    if (std::unique_ptr<juce::XmlElement> xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName(apvts.state.getType()))
        apvts.replaceState(juce::ValueTree::fromXml(*xmlState));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
