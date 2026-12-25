#include "PluginProcessor.h"
#include "BasePluginEditor.h"

#include <memory>

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "undertow", createParameterLayout())
{
    sizeParameter = parameters.getRawParameterValue("size");
    decayParameter = parameters.getRawParameterValue("decay");
    sinkParameter = parameters.getRawParameterValue("sink");
    dampParameter = parameters.getRawParameterValue("damp");
    mixParameter = parameters.getRawParameterValue("mix");
    jassert(sizeParameter != nullptr && decayParameter != nullptr && sinkParameter != nullptr
            && dampParameter != nullptr && mixParameter != nullptr);
}

PluginProcessor::~PluginProcessor() = default;

juce::AudioProcessorValueTreeState::ParameterLayout PluginProcessor::createParameterLayout()
{
    using FloatParam = juce::AudioParameterFloat;
    using Attributes = juce::AudioParameterFloatAttributes;
    using Range = juce::NormalisableRange<float>;

    const auto percentAttributes = Attributes()
        .withStringFromValueFunction([](float value, int) { return juce::String(juce::roundToInt(value)) + "%"; });
    const auto secondsAttributes = Attributes()
        .withStringFromValueFunction([](float value, int) { return juce::String(value, 2) + " s"; });
    const auto sinkAttributes = Attributes()
        .withStringFromValueFunction([](float value, int) { return juce::String(value, 1) + " st/s"; });
    const auto frequencyAttributes = Attributes()
        .withStringFromValueFunction([](float value, int)
        {
            return value >= 1000.0f ? juce::String(value / 1000.0f, 1) + " kHz" : juce::String(juce::roundToInt(value)) + " Hz";
        });

    // Decay is a time-to-60-dB, skewed so 2 s sits at the middle of the knob.
    Range decayRange(0.2f, 12.0f, 0.01f);
    decayRange.setSkewForCentre(2.0f);
    // Damp is the loop lowpass cutoff, skewed so 6 kHz sits at the middle of the knob.
    Range dampRange(1500.0f, 18000.0f, 1.0f);
    dampRange.setSkewForCentre(6000.0f);

    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    auto spaceGroup = std::make_unique<juce::AudioProcessorParameterGroup>("space", "Space", "|");
    spaceGroup->addChild(std::make_unique<FloatParam>(
        juce::ParameterID{"size", 1}, "Size", Range(0.0f, 100.0f, 0.1f), 50.0f, percentAttributes));
    spaceGroup->addChild(std::make_unique<FloatParam>(
        juce::ParameterID{"decay", 1}, "Decay", decayRange, 2.5f, secondsAttributes));
    layout.add(std::move(spaceGroup));

    auto sinkGroup = std::make_unique<juce::AudioProcessorParameterGroup>("sink", "Sink", "|");
    sinkGroup->addChild(std::make_unique<FloatParam>(
        juce::ParameterID{"sink", 1}, "Sink", Range(0.0f, 24.0f, 0.01f), 3.0f, sinkAttributes));
    sinkGroup->addChild(std::make_unique<FloatParam>(
        juce::ParameterID{"damp", 1}, "Damp", dampRange, 8000.0f, frequencyAttributes));
    layout.add(std::move(sinkGroup));

    auto outputGroup = std::make_unique<juce::AudioProcessorParameterGroup>("output", "Output", "|");
    outputGroup->addChild(std::make_unique<FloatParam>(
        juce::ParameterID{"mix", 1}, "Mix", Range(0.0f, 100.0f, 0.1f), 40.0f, percentAttributes));
    layout.add(std::move(outputGroup));

    return layout;
}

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
    return decayParameter->load(std::memory_order_relaxed);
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

void PluginProcessor::applyParameters()
{
    engine.setParameters(sizeParameter->load(std::memory_order_relaxed) * 0.01,
                         decayParameter->load(std::memory_order_relaxed),
                         sinkParameter->load(std::memory_order_relaxed),
                         dampParameter->load(std::memory_order_relaxed),
                         mixParameter->load(std::memory_order_relaxed) * 0.01);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    engine.prepare(sampleRate);
    applyParameters();
    engine.snapControls();
}

void PluginProcessor::releaseResources()
{
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (layouts.getMainInputChannelSet() != juce::AudioChannelSet::stereo()
        || layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    return true;
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

template <typename Sample>
void PluginProcessor::processAudio(juce::AudioBuffer<Sample>& buffer)
{
    const auto inputs = getTotalNumInputChannels();
    const auto outputs = getTotalNumOutputChannels();
    for (auto channel = inputs; channel < outputs; ++channel)
        buffer.clear(channel, 0, buffer.getNumSamples());

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    if (mainOutput.getNumChannels() < 2)
        return;

    applyParameters();

    auto* left = mainOutput.getWritePointer(0);
    auto* right = mainOutput.getWritePointer(1);
    const auto numSamples = mainOutput.getNumSamples();
    engine.process(left, right, numSamples);

    // Final output guard at +-2.0 (+6 dBFS), per AGENTS.md section 7.
    for (int channel = 0; channel < 2; ++channel)
    {
        auto* data = mainOutput.getWritePointer(channel);
        for (int sample = 0; sample < numSamples; ++sample)
            data[sample] = juce::jlimit(Sample(-2), Sample(2), data[sample]);
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    juce::ignoreUnused(midiMessages);
    processAudio(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    juce::ignoreUnused(midiMessages);
    processAudio(buffer);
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
    if (auto xml = parameters.copyState().createXml())
        copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("undertow"))
    {
        parameters.replaceState(juce::ValueTree::fromXml(*xmlState));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
