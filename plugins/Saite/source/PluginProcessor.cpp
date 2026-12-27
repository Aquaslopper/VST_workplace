#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
// Note names for the Root readout (index = midi % 12).
const juce::StringArray kNoteNames { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

juce::String midiToNoteName(int midi)
{
    const int clamped = juce::jlimit(sait::kMinRootMidi, sait::kMaxRootMidi, midi);
    return kNoteNames[clamped % 12] + juce::String(clamped / 12 - 1);
}

int noteNameToMidi(const juce::String& text)
{
    const auto trimmed = text.trim();
    for (int midi = sait::kMinRootMidi; midi <= sait::kMaxRootMidi; ++midi)
    {
        if (midiToNoteName(midi).equalsIgnoreCase(trimmed))
            return midi;
    }
    return 48; // C3 fallback for unparseable text
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    // Percent parameters are stored 0..1 internally and displayed as %
    // (the repo's DeepVerb pattern); Decay stores the loop gain itself.
    const auto pctAttrs = juce::AudioParameterFloatAttributes()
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

    const auto decayAttrs = juce::AudioParameterFloatAttributes()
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

    const auto dbAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v > 0.05f ? "+" : "") + juce::String(v, 1) + " dB";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto rootAttrs = juce::AudioParameterIntAttributes()
        .withStringFromValueFunction([](int v, int) { return midiToNoteName(v); })
        .withValueFromStringFunction([](const juce::String& text) { return noteNameToMidi(text); });

    const auto countAttrs = juce::AudioParameterIntAttributes()
        .withStringFromValueFunction([](int v, int) { return juce::String(v); })
        .withValueFromStringFunction([](const juce::String& text) { return text.getIntValue(); });

    juce::StringArray scaleChoices;
    for (const auto& scale : sait::kScales)
        scaleChoices.add(scale.name);

    // Column 1: Tune
    auto tuneGroup = std::make_unique<juce::AudioProcessorParameterGroup>("tune", "Tune", "|");
    {
        auto root = std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID("root", 1), "Root", sait::kMinRootMidi, sait::kMaxRootMidi, 48, rootAttrs);
        auto scale = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("scale", 1), "Scale", scaleChoices, 0);
        auto strings = std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID("strings", 1), "Strings", 1, sait::kMaxStrings, sait::kMaxStrings, countAttrs);

        rootParam = root.get();
        scaleParam = scale.get();
        stringsParam = strings.get();

        tuneGroup->addChild(std::move(root));
        tuneGroup->addChild(std::move(scale));
        tuneGroup->addChild(std::move(strings));
        addParameterGroup(std::move(tuneGroup));
    }

    // Column 2: String
    auto stringGroup = std::make_unique<juce::AudioProcessorParameterGroup>("string", "String", "|");
    {
        auto decay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("decay", 1), "Decay",
            juce::NormalisableRange<float>(0.0f, static_cast<float>(sait::kMaxDecay), 0.001f), 0.85f, decayAttrs);
        auto bright = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("bright", 1), "Bright",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.5f, pctAttrs);
        auto excite = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("excite", 1), "Excite",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.4f, pctAttrs);

        decayParam = decay.get();
        brightParam = bright.get();
        exciteParam = excite.get();

        stringGroup->addChild(std::move(decay));
        stringGroup->addChild(std::move(bright));
        stringGroup->addChild(std::move(excite));
        addParameterGroup(std::move(stringGroup));
    }

    // Column 3: Strum
    auto strumGroup = std::make_unique<juce::AudioProcessorParameterGroup>("strum", "Strum", "|");
    {
        auto strum = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("strum", 1), "Strum",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.3f, pctAttrs);
        auto spread = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("spread", 1), "Spread",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.7f, pctAttrs);

        strumParam = strum.get();
        spreadParam = spread.get();

        strumGroup->addChild(std::move(strum));
        strumGroup->addChild(std::move(spread));
        addParameterGroup(std::move(strumGroup));
    }

    // Column 4: Output
    auto outputGroup = std::make_unique<juce::AudioProcessorParameterGroup>("output", "Output", "|");
    {
        auto mix = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("mix", 1), "Mix",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.35f, pctAttrs);
        auto output = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("output", 1), "Output",
            juce::NormalisableRange<float>(-24.0f, 24.0f, 0.01f), 0.0f, dbAttrs);

        mixParam = mix.get();
        outputParam = output.get();

        outputGroup->addChild(std::move(mix));
        outputGroup->addChild(std::move(output));
        addParameterGroup(std::move(outputGroup));
    }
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
    // Worst case (DESIGN.md): lowest string 65.41 Hz at Decay 0.98 -> ~5.2 s to -60 dB.
    return 6.0;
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

sait::Params PluginProcessor::makeParams() const
{
    sait::Params p;
    p.rootMidi = rootParam->get();
    p.scale = scaleParam->getIndex();
    p.numStrings = stringsParam->get();
    p.decay = decayParam->get();
    p.bright = brightParam->get();
    // The one place % becomes physical units (DSP header owns the factors).
    p.exciteGain = exciteParam->get() * sait::kMaxExciteGain;
    p.strumSeconds = strumParam->get() * sait::kMaxStrumSeconds;
    p.spread = spreadParam->get();
    p.mix = mixParam->get();
    p.outputGain = sait::dbToGain(outputParam->get());
    return p;
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    engine.prepare(sampleRate);
    engine.setTargets(makeParams());
    engine.snapToTargets();
}

void PluginProcessor::releaseResources()
{
    engine.reset();
}

void PluginProcessor::reset()
{
    engine.reset();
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
void PluginProcessor::processAudio(juce::AudioBuffer<SampleType>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const auto numChannels = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels());

    engine.setTargets(makeParams());

    // Mono buses run the stereo frame with the single channel duplicated.
    SampleType* outCh0 = mainOutput.getWritePointer(0);
    SampleType* outCh1 = numChannels > 1 ? mainOutput.getWritePointer(1) : nullptr;
    const SampleType* inCh0 = mainInput.getReadPointer(0);
    const SampleType* inCh1 = numChannels > 1 ? mainInput.getReadPointer(1) : nullptr;

    for (int i = 0; i < numSamples; ++i)
    {
        const double inL = static_cast<double>(inCh0[i]);
        const double inR = inCh1 != nullptr ? static_cast<double>(inCh1[i]) : inL;
        double outL = 0.0;
        double outR = 0.0;
        engine.processSample(inL, inR, outL, outR);
        outCh0[i] = static_cast<SampleType>(outL);
        if (outCh1 != nullptr)
            outCh1[i] = static_cast<SampleType>(outR);
    }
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
    auto xml = std::make_unique<juce::XmlElement>("saite");
    for (auto* param : getParameters())
    {
        if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml->setAttribute(paramWithId->paramID, static_cast<double>(param->getValue()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;

    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("saite"))
    {
        for (auto* param : getParameters())
        {
            if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            {
                if (xmlState->hasAttribute(paramWithId->paramID))
                {
                    const float val = static_cast<float>(xmlState->getDoubleAttribute(paramWithId->paramID));
                    if (sait::isSane(static_cast<double>(val)))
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
