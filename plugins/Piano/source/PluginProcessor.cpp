#include "PluginProcessor.h"
#include "BasePluginEditor.h"

#include <cmath>

namespace
{
constexpr float percentToUnit(float v) noexcept { return v * 0.01f; }
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "piano", createParameterLayout())
{
    volumeValue = apvts.getRawParameterValue("volume");
    tuningValue = apvts.getRawParameterValue("tuning");
    brightnessValue = apvts.getRawParameterValue("brightness");
    hammerValue = apvts.getRawParameterValue("hammer");
    sustainValue = apvts.getRawParameterValue("sustain");
    releaseValue = apvts.getRawParameterValue("release");
    reverbMixValue = apvts.getRawParameterValue("reverb_mix");
    reverbSizeValue = apvts.getRawParameterValue("reverb_size");
    jassert(volumeValue != nullptr && tuningValue != nullptr && brightnessValue != nullptr
            && hammerValue != nullptr && sustainValue != nullptr && releaseValue != nullptr
            && reverbMixValue != nullptr && reverbSizeValue != nullptr);
}

juce::AudioProcessorValueTreeState::ParameterLayout PluginProcessor::createParameterLayout()
{
    using FloatParam = juce::AudioParameterFloat;
    using Attributes = juce::AudioParameterFloatAttributes;
    using Range = juce::NormalisableRange<float>;

    const auto stripUnit = [](const juce::String& text, const juce::String& unit)
    {
        const auto trimmed = text.trim();
        return trimmed.endsWithIgnoreCase(unit)
                   ? trimmed.dropLastCharacters(static_cast<int>(unit.length())).trim()
                   : trimmed;
    };

    auto percentAttributes = Attributes()
        .withStringFromValueFunction(
            [](float v, int) -> juce::String { return juce::String(juce::roundToInt(v)) + "%"; })
        .withValueFromStringFunction(
            [stripUnit](const juce::String& t) { return stripUnit(t, "%").getFloatValue(); });

    auto volumeAttributes = Attributes().withLabel("dB")
        .withStringFromValueFunction(
            [](float v, int) -> juce::String { return juce::String(v, 1) + " dB"; })
        .withValueFromStringFunction(
            [stripUnit](const juce::String& t) { return stripUnit(t, "dB").getFloatValue(); });

    auto tuningAttributes = Attributes().withLabel("cents")
        .withStringFromValueFunction(
            [](float v, int) -> juce::String { return juce::String(v, 1) + " cents"; })
        .withValueFromStringFunction(
            [stripUnit](const juce::String& t) { return stripUnit(t, "cents").getFloatValue(); });

    auto sustainAttributes = Attributes().withLabel("s")
        .withStringFromValueFunction(
            [](float v, int) -> juce::String { return juce::String(v, 1) + " s"; })
        .withValueFromStringFunction(
            [stripUnit](const juce::String& t) { return stripUnit(t, "s").getFloatValue(); });

    auto releaseAttributes = Attributes().withLabel("s")
        .withStringFromValueFunction(
            [](float v, int) -> juce::String { return juce::String(v, 2) + " s"; })
        .withValueFromStringFunction(
            [stripUnit](const juce::String& t) { return stripUnit(t, "s").getFloatValue(); });

    Range sustainRange(0.5f, 10.0f, 0.01f);
    sustainRange.setSkewForCentre(4.0f);
    Range releaseRange(0.05f, 2.0f, 0.01f);
    releaseRange.setSkewForCentre(0.4f);

    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    auto master = std::make_unique<juce::AudioProcessorParameterGroup>("Master", "Master", "|");
    master->addChild(std::make_unique<FloatParam>(
        juce::ParameterID { "volume", 1 }, "Volume",
        Range(-24.0f, 24.0f, 0.01f), 0.0f, volumeAttributes));
    master->addChild(std::make_unique<FloatParam>(
        juce::ParameterID { "tuning", 1 }, "Tuning",
        Range(-50.0f, 50.0f, 0.1f), 0.0f, tuningAttributes));
    layout.add(std::move(master));

    auto pianoGroup = std::make_unique<juce::AudioProcessorParameterGroup>("Piano", "Piano", "|");
    pianoGroup->addChild(std::make_unique<FloatParam>(
        juce::ParameterID { "brightness", 1 }, "Brightness",
        Range(0.0f, 100.0f, 1.0f), 50.0f, percentAttributes));
    pianoGroup->addChild(std::make_unique<FloatParam>(
        juce::ParameterID { "hammer", 1 }, "Hammer",
        Range(0.0f, 100.0f, 1.0f), 50.0f, percentAttributes));
    pianoGroup->addChild(std::make_unique<FloatParam>(
        juce::ParameterID { "sustain", 1 }, "Sustain",
        sustainRange, 4.0f, sustainAttributes));
    pianoGroup->addChild(std::make_unique<FloatParam>(
        juce::ParameterID { "release", 1 }, "Release",
        releaseRange, 0.4f, releaseAttributes));
    layout.add(std::move(pianoGroup));

    auto reverb = std::make_unique<juce::AudioProcessorParameterGroup>("Reverb", "Reverb", "|");
    reverb->addChild(std::make_unique<FloatParam>(
        juce::ParameterID { "reverb_mix", 1 }, "Reverb Mix",
        Range(0.0f, 100.0f, 1.0f), 25.0f, percentAttributes));
    reverb->addChild(std::make_unique<FloatParam>(
        juce::ParameterID { "reverb_size", 1 }, "Reverb Size",
        Range(0.0f, 100.0f, 1.0f), 50.0f, percentAttributes));
    layout.add(std::move(reverb));

    return layout;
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
    return engine.tailLengthSeconds(readParams());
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
    engine.prepare(sampleRate, samplesPerBlock, readParams());
}

void PluginProcessor::releaseResources()
{
    engine.reset(readParams());
}

void PluginProcessor::reset()
{
    engine.reset(readParams());
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto& in = layouts.getMainInputChannelSet();
    const auto& out = layouts.getMainOutputChannelSet();
    if (!in.isDisabled())
        return false;
    return out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo();
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

piano::Params PluginProcessor::readParams() const noexcept
{
    piano::Params p;
    p.volumeDb = volumeValue->load(std::memory_order_relaxed);
    p.tuningCents = tuningValue->load(std::memory_order_relaxed);
    p.brightness = percentToUnit(brightnessValue->load(std::memory_order_relaxed));
    p.hammer = percentToUnit(hammerValue->load(std::memory_order_relaxed));
    p.sustainSec = sustainValue->load(std::memory_order_relaxed);
    p.releaseSec = releaseValue->load(std::memory_order_relaxed);
    p.reverbMix = percentToUnit(reverbMixValue->load(std::memory_order_relaxed));
    p.reverbSize = percentToUnit(reverbSizeValue->load(std::memory_order_relaxed));
    return p;
}

template <typename Sample>
void PluginProcessor::processInternal(juce::AudioBuffer<Sample>& buffer, juce::MidiBuffer& midiMessages)
{
    const int numSamples = buffer.getNumSamples();
    const auto params = readParams();

    // Parse raw bytes (MidiMessageMetadata) instead of constructing
    // MidiMessage objects: no allocation on the audio thread.
    for (const auto& meta : midiMessages)
    {
        const auto* d = meta.data;
        const int n = meta.numBytes;
        if (d == nullptr || n < 3)
            continue;
        const int status = d[0] & 0xF0;
        if (status == 0x90)
        {
            const int note = d[1] & 0x7F;
            const int velocity = d[2] & 0x7F;
            if (velocity > 0)
                engine.noteOn(note, static_cast<float>(velocity) / 127.0f, params);
            else
                engine.noteOff(note, params);
        }
        else if (status == 0x80)
        {
            engine.noteOff(d[1] & 0x7F, params);
        }
        else if (status == 0xB0)
        {
            const int cc = d[1] & 0x7F;
            const int value = d[2] & 0x7F;
            if (cc == 64)
                engine.setPedal(value >= 64, params);
            else if (cc == 120 || cc == 123)
                engine.allNotesOff(params);
        }
    }

    // Check bus enablement before touching any bus buffer (AGENTS.md §3).
    const auto* outputBus = getBus(false, 0);
    if (outputBus == nullptr || ! outputBus->isEnabled())
    {
        buffer.clear();
        return;
    }

    auto mainOutput = getBusBuffer(buffer, false, 0);
    const int numChannels = mainOutput.getNumChannels();
    if (numChannels <= 0)
        return;
    if (numSamples <= 0)
        return; // MIDI above was applied; nothing to render

    auto* outL = mainOutput.getWritePointer(0);
    auto* outR = numChannels > 1 ? mainOutput.getWritePointer(1) : nullptr;
    engine.process<Sample>(params, outL, outR, numSamples);

    // AGENTS.md §7: per-sample safety guard at the very end of the block.
    // magnitude comparison, never isnan/isinf (/fp:fast in Release).
    for (int ch = 0; ch < numChannels; ++ch)
    {
        auto* data = mainOutput.getWritePointer(ch);
        for (int i = 0; i < numSamples; ++i)
        {
            const Sample v = data[i];
            data[i] = (v >= Sample(-2) && v <= Sample(2)) ? v : Sample(0);
        }
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    processInternal(buffer, midiMessages);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    processInternal(buffer, midiMessages);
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
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 8)
        return;
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("piano"))
    {
        apvts.replaceState(juce::ValueTree::fromXml(*xmlState));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
