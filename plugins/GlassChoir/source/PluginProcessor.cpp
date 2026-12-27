#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>

namespace
{
// Range-check sanitisation: reliable under /fp:fast, unlike isnan/isinf.
float sanitise(float x, float lo, float hi, float fallback) noexcept
{
    return (x >= lo && x <= hi) ? x : fallback;
}

bool finiteValue(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

juce::String formatPercent(float v)
{
    return (v == std::floor(v) ? juce::String(static_cast<int>(v)) : juce::String(v, 1)) + " %";
}

juce::String formatDb(float v)
{
    return juce::String(v, 1) + " dB";
}

// MIDI note number -> name, e.g. 48 -> "C3".
juce::String noteName(int midi)
{
    static const char* names[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const int clamped = juce::jlimit(0, 127, midi);
    return juce::String(names[clamped % 12]) + juce::String(clamped / 12 - 1);
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using Group = juce::AudioProcessorParameterGroup;

    const auto percentAttr = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return formatPercent(v); });
    const auto dbAttr = juce::AudioParameterFloatAttributes()
        .withLabel("dB")
        .withStringFromValueFunction([](float v, int) { return formatDb(v); });

    auto exciter = std::make_unique<Group>("exciter", "Exciter", "|");
    auto input = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("input", 1), "Input",
        juce::NormalisableRange<float>(-24.0f, 6.0f, 0.1f), 0.0f, dbAttr);
    inputParam = input.get();
    exciter->addChild(std::move(input));

    auto bow = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("bow", 1), "Bow",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 35.0f, percentAttr);
    bowParam = bow.get();
    exciter->addChild(std::move(bow));
    addParameterGroup(std::move(exciter));

    auto bowls = std::make_unique<Group>("bowls", "Bowls", "|");

    auto glowRange = juce::NormalisableRange<float>(0.1f, 8.0f, 0.01f);
    glowRange.setSkewForCentre(1.2f);
    const auto glowAttr = juce::AudioParameterFloatAttributes()
        .withLabel("s")
        .withStringFromValueFunction([](float v, int) { return juce::String(v, 2) + " s"; });
    auto glow = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("glow", 1), "Glow", std::move(glowRange), 2.5f, glowAttr);
    glowParam = glow.get();
    bowls->addChild(std::move(glow));

    const auto rootAttr = juce::AudioParameterIntAttributes().withStringFromValueFunction(
        [](int v, int) { return noteName(v); });
    auto root = std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID("root", 1), "Root", 36, 84, 48, rootAttr);
    rootParam = root.get();
    bowls->addChild(std::move(root));

    juce::StringArray tuningNames;
    for (const auto& tuning : glasschoir::kTunings)
        tuningNames.add(tuning.name);
    auto tuning = std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("tuning", 1), "Tuning", tuningNames, 3);
    tuningParam = tuning.get();
    bowls->addChild(std::move(tuning));

    auto spread = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("spread", 1), "Spread",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 35.0f, percentAttr);
    spreadParam = spread.get();
    bowls->addChild(std::move(spread));

    auto colour = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("colour", 1), "Colour",
        juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f, dbAttr);
    colourParam = colour.get();
    bowls->addChild(std::move(colour));
    addParameterGroup(std::move(bowls));

    auto master = std::make_unique<Group>("master", "Master", "|");
    auto mix = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("mix", 1), "Mix",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 60.0f, percentAttr);
    mixParam = mix.get();
    master->addChild(std::move(mix));

    auto output = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("output", 1), "Output",
        juce::NormalisableRange<float>(-24.0f, 6.0f, 0.1f), 0.0f, dbAttr);
    outputParam = output.get();
    master->addChild(std::move(output));
    addParameterGroup(std::move(master));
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
    // The audible tail is the Glow T60; report it so hosts keep the
    // plugin rendering while the bowls ring out (DESIGN.md §6).
    const float glow = (glowParam != nullptr)
        ? sanitise(glowParam->get(), 0.1f, 8.0f, 2.5f)
        : 2.5f;
    return static_cast<double>(glow);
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

glasschoir::Params PluginProcessor::currentParams() const noexcept
{
    glasschoir::Params p;
    const auto read = [](const juce::AudioParameterFloat* param, float lo, float hi, float fallback) noexcept
    {
        return param != nullptr ? sanitise(param->get(), lo, hi, fallback) : fallback;
    };

    p.inputGain = static_cast<double>(juce::Decibels::decibelsToGain(read(inputParam, -24.0f, 6.0f, 0.0f)));
    p.bow01 = static_cast<double>(read(bowParam, 0.0f, 100.0f, 35.0f)) / 100.0;
    p.glowSec = static_cast<double>(read(glowParam, 0.1f, 8.0f, 2.5f));
    p.rootMidi = juce::jlimit(36, 84, rootParam != nullptr ? rootParam->get() : 48);
    p.tuningIndex = juce::jlimit(0, glasschoir::kNumTunings - 1, tuningParam != nullptr ? tuningParam->getIndex() : 3);
    p.spread01 = static_cast<double>(read(spreadParam, 0.0f, 100.0f, 35.0f)) / 100.0;
    p.colourDb = static_cast<double>(read(colourParam, -12.0f, 12.0f, 0.0f));
    p.mix01 = static_cast<double>(read(mixParam, 0.0f, 100.0f, 60.0f)) / 100.0;
    p.outputGain = static_cast<double>(juce::Decibels::decibelsToGain(read(outputParam, -24.0f, 6.0f, 0.0f)));
    return p;
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    engine.prepare(sampleRate);
    engine.reset(currentParams());
}

void PluginProcessor::releaseResources()
{
    engine.reset(currentParams());
}

void PluginProcessor::reset()
{
    engine.reset(currentParams());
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

template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    const int needed = juce::jmax(getChannelCountOfBus(true, 0), getChannelCountOfBus(false, 0));
    if (buffer.getNumChannels() < needed)
    {
        buffer.clear();
        return;
    }

    const int numChannels = juce::jmin(getChannelCountOfBus(false, 0), glasschoir::kNumChannels);
    T* pointers[glasschoir::kNumChannels] = { nullptr, nullptr };
    for (int ch = 0; ch < numChannels; ++ch)
        pointers[ch] = buffer.getWritePointer(ch);

    engine.processBlock<T>(pointers, numChannels, numSamples, currentParams());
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
    auto xml = std::make_unique<juce::XmlElement>("glasschoir");
    for (auto* param : getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml->setAttribute(withId->paramID, static_cast<double>(withId->getValue()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;

    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || !xmlState->hasTagName("glasschoir"))
        return;

    for (auto* param : getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param);
        if (withId == nullptr || !xmlState->hasAttribute(withId->paramID))
            continue;

        const double value = xmlState->getDoubleAttribute(withId->paramID);
        if (finiteValue(value))
            withId->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
