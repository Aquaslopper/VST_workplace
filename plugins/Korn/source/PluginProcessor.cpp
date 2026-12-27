#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <type_traits>

namespace
{
juce::AudioParameterFloatAttributes percentAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v * 100.0f)) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithChar('%'))
                return trimmed.dropLastCharacters(1).trim().getFloatValue() / 100.0f;
            return trimmed.getFloatValue();
        });
}

juce::AudioParameterFloatAttributes millisecondsAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            if (v >= 1000.0f)
                return juce::String(v / 1000.0f, 2) + " s";
            return juce::String(juce::roundToInt(v)) + " ms";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithIgnoreCase("ms"))
                return trimmed.dropLastCharacters(2).trim().getFloatValue();
            if (trimmed.endsWithIgnoreCase("s"))
                return trimmed.dropLastCharacters(1).trim().getFloatValue() * 1000.0f;
            return trimmed.getFloatValue();
        });
}

juce::AudioParameterFloatAttributes semitoneAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return (v >= 0.0f ? juce::String("+") : juce::String())
                 + juce::String(v, 1) + " st";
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
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto grains = std::make_unique<juce::AudioProcessorParameterGroup>("grains", "Grains", "|");
    auto motion = std::make_unique<juce::AudioProcessorParameterGroup>("motion", "Motion", "|");
    auto output = std::make_unique<juce::AudioProcessorParameterGroup>("output", "Feedback", "|");

    auto size = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("size", 1), "Size",
        juce::NormalisableRange<float>(10.0f, 400.0f, 0.0f, 0.4f), 80.0f, millisecondsAttributes());
    auto density = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("density", 1), "Density",
        juce::NormalisableRange<float>(1.0f, 60.0f, 0.0f, 0.4f), 12.0f);
    auto time = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("time", 1), "Time",
        juce::NormalisableRange<float>(10.0f, 1500.0f, 0.0f, 0.3f), 150.0f, millisecondsAttributes());
    auto pitch = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("pitch", 1), "Pitch",
        juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f, semitoneAttributes());

    auto spray = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("spray", 1), "Spray",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.10f, percentAttributes());
    auto spread = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("spread", 1), "Spread",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.50f, percentAttributes());
    auto damp = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("damp", 1), "Damp",
        juce::NormalisableRange<float>(0.0f, 1.0f), 0.50f, percentAttributes());

    auto feedback = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("feedback", 1), "Feedback",
        juce::NormalisableRange<float>(0.0f, 0.95f), 0.20f, percentAttributes());
    auto mix = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("mix", 1), "Mix",
        juce::NormalisableRange<float>(0.0f, 1.0f), 1.0f, percentAttributes());
    auto freeze = std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("freeze", 1), "Freeze", false);

    grains->addChild(std::move(size));
    grains->addChild(std::move(density));
    grains->addChild(std::move(time));
    grains->addChild(std::move(pitch));
    motion->addChild(std::move(spray));
    motion->addChild(std::move(spread));
    motion->addChild(std::move(damp));
    output->addChild(std::move(feedback));
    output->addChild(std::move(mix));
    output->addChild(std::move(freeze));

    addParameterGroup(std::move(grains));
    addParameterGroup(std::move(motion));
    addParameterGroup(std::move(output));

    sizeRaw = getRawParameterValue("size");
    densityRaw = getRawParameterValue("density");
    timeRaw = getRawParameterValue("time");
    pitchRaw = getRawParameterValue("pitch");
    sprayRaw = getRawParameterValue("spray");
    spreadRaw = getRawParameterValue("spread");
    dampRaw = getRawParameterValue("damp");
    feedbackRaw = getRawParameterValue("feedback");
    mixRaw = getRawParameterValue("mix");
    freezeRaw = getRawParameterValue("freeze");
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
    return 10.0;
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
    juce::ignoreUnused(samplesPerBlock);
    engineFloat_.prepare(sampleRate);
    engineDouble_.prepare(sampleRate);
    syncParams();
    engineFloat_.reset();
    engineDouble_.reset();
}

void PluginProcessor::releaseResources()
{
    engineFloat_.reset();
    engineDouble_.reset();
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

template <typename SampleType>
void PluginProcessor::processAudio(juce::AudioBuffer<SampleType>& buffer)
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
    auto mainInput = getBusBuffer(buffer, true, 0);
    const int numChannels = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels());
    if (numChannels <= 0)
        return;

    syncParams();

    const SampleType* inL = mainInput.getReadPointer(0);
    const SampleType* inR = (numChannels > 1) ? mainInput.getReadPointer(1) : inL;
    SampleType* outL = mainOutput.getWritePointer(0);
    SampleType* outR = (numChannels > 1) ? mainOutput.getWritePointer(1) : outL;

    const SampleType* inPtrs[2] = { inL, inR };
    SampleType* outPtrs[2] = { outL, outR };

    if constexpr (std::is_same_v<SampleType, double>)
        engineDouble_.process(inPtrs, outPtrs, numChannels, numSamples);
    else
        engineFloat_.process(inPtrs, outPtrs, numChannels, numSamples);
}

void PluginProcessor::syncParams()
{
    Korn::Params p;
    p.sizeMs = sizeRaw != nullptr ? *sizeRaw : 80.0f;
    p.density = densityRaw != nullptr ? *densityRaw : 12.0f;
    p.timeMs = timeRaw != nullptr ? *timeRaw : 150.0f;
    p.pitchSemi = pitchRaw != nullptr ? *pitchRaw : 0.0f;
    p.spray = sprayRaw != nullptr ? *sprayRaw : 0.10f;
    p.spread = spreadRaw != nullptr ? *spreadRaw : 0.50f;
    p.damp = dampRaw != nullptr ? *dampRaw : 0.50f;
    p.feedback = feedbackRaw != nullptr ? *feedbackRaw : 0.20f;
    p.mix = mixRaw != nullptr ? *mixRaw : 1.0f;
    p.frozen = freezeRaw != nullptr && *freezeRaw >= 0.5f;

    engineFloat_.setParams(p);
    engineDouble_.setParams(p);
}

bool PluginProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    using Knob = BasePluginEditor::Knob;

    const std::vector<BasePluginEditor::KnobSpec> knobs {
        { "size", Knob::FlutedSilver },
        { "density", Knob::FlutedSilver },
        { "time", Knob::FlutedSilver },
        { "pitch", Knob::PointerBlue },
        { "spray", Knob::PointerBrown },
        { "spread", Knob::PointerBlack },
        { "damp", Knob::SilverRed },
        { "feedback", Knob::FlutedSilver },
        { "mix", Knob::PointerIvory },
    };

    const std::vector<BasePluginEditor::SwitchSpec> switches {
        { "freeze", BasePluginEditor::Type::Latch, HardwareLookAndFeel::Finish::Ochre },
    };

    return new BasePluginEditor(*this, {}, switches, nullptr, knobs);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = std::make_unique<juce::XmlElement>("korn");
    for (auto* param : getParameters())
    {
        if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml->setAttribute(paramWithId->paramID, static_cast<double>(param->getValue()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("korn"))
    {
        for (auto* param : getParameters())
        {
            if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            {
                if (xmlState->hasAttribute(paramWithId->paramID))
                {
                    const float val = static_cast<float>(xmlState->getDoubleAttribute(paramWithId->paramID));
                    param->setValueNotifyingHost(std::clamp(val, 0.0f, 1.0f));
                }
            }
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
