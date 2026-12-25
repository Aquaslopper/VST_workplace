#include "PluginProcessor.h"
#include "GigerDelayEditor.h"
#include <cstring>
#include <memory>

namespace
{
// Display text lives with the parameter definition (parameter-rules §2.5):
// hosts show and parse exactly these strings.
juce::String formatMilliseconds(float value, int)
{
    if (value >= 1000.0f)
        return juce::String(value / 1000.0f, 2) + " s";
    return juce::String(value, 0) + " ms";
}

float parseMilliseconds(const juce::String& text)
{
    const auto trimmed = text.trim();
    if (trimmed.endsWithIgnoreCase("ms"))
        return static_cast<float>(trimmed.getDoubleValue());
    if (trimmed.endsWithIgnoreCase("s"))
        return static_cast<float>(trimmed.getDoubleValue() * 1000.0);
    return static_cast<float>(trimmed.getDoubleValue());
}

juce::String formatHertz(float value, int)
{
    if (value >= 1000.0f)
        return juce::String(value / 1000.0f, 1) + " kHz";
    return juce::String(value, 0) + " Hz";
}

float parseHertz(const juce::String& text)
{
    const auto trimmed = text.trim();
    if (trimmed.endsWithIgnoreCase("kHz"))
        return static_cast<float>(trimmed.getDoubleValue() * 1000.0);
    return static_cast<float>(trimmed.getDoubleValue());
}

juce::String formatPercent(float value, int)
{
    return juce::String(value, 0) + " %";
}

float parsePercent(const juce::String& text)
{
    return static_cast<float>(text.trim().getDoubleValue());
}

juce::String formatTaps(int value, int)
{
    return juce::String(value);
}

int parseTaps(const juce::String& text)
{
    return static_cast<int>(std::round(text.trim().getDoubleValue()));
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "gigerdelay", createParameterLayout())
{
    timeParameter = parameters.getRawParameterValue("time");
    feedbackParameter = parameters.getRawParameterValue("feedback");
    dampingParameter = parameters.getRawParameterValue("damping");
    wobbleParameter = parameters.getRawParameterValue("wobble");
    grindParameter = parameters.getRawParameterValue("grind");
    sliceParameter = parameters.getRawParameterValue("slice");
    tapsParameter = parameters.getRawParameterValue("taps");
    mixParameter = parameters.getRawParameterValue("mix");
    jassert(timeParameter != nullptr && feedbackParameter != nullptr && dampingParameter != nullptr
            && wobbleParameter != nullptr && grindParameter != nullptr && sliceParameter != nullptr
            && tapsParameter != nullptr && mixParameter != nullptr);
}

juce::AudioProcessorValueTreeState::ParameterLayout PluginProcessor::createParameterLayout()
{
    using namespace gigerdelay;

    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    auto timeRange = juce::NormalisableRange<float> { static_cast<float>(kTimeMinMs),
                                                      static_cast<float>(kTimeMaxMs), 0.01f };
    timeRange.setSkewForCentre(static_cast<float>(kTimeSkewCentreMs));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "time", 1 }, "Time", timeRange,
        static_cast<float>(kTimeDefaultMs),
        juce::AudioParameterFloatAttributes()
            .withLabel("ms")
            .withStringFromValueFunction(formatMilliseconds)
            .withValueFromStringFunction(parseMilliseconds)));

    const auto percentRange = juce::NormalisableRange<float> { static_cast<float>(kPercentMin),
                                                               static_cast<float>(kPercentMax), 0.1f };

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "feedback", 1 }, "Feedback", percentRange,
        static_cast<float>(kFeedbackDefaultPercent),
        juce::AudioParameterFloatAttributes()
            .withLabel("%")
            .withStringFromValueFunction(formatPercent)
            .withValueFromStringFunction(parsePercent)));

    auto dampingRange = juce::NormalisableRange<float> { static_cast<float>(kDampingMinHz),
                                                         static_cast<float>(kDampingMaxHz), 1.0f };
    dampingRange.setSkewForCentre(static_cast<float>(kDampingSkewCentreHz));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "damping", 1 }, "Damping", dampingRange,
        static_cast<float>(kDampingDefaultHz),
        juce::AudioParameterFloatAttributes()
            .withLabel("Hz")
            .withStringFromValueFunction(formatHertz)
            .withValueFromStringFunction(parseHertz)));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "wobble", 1 }, "Wobble", percentRange,
        static_cast<float>(kWobbleDefaultPercent),
        juce::AudioParameterFloatAttributes()
            .withLabel("%")
            .withStringFromValueFunction(formatPercent)
            .withValueFromStringFunction(parsePercent)));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "grind", 1 }, "Grind", percentRange,
        static_cast<float>(kGrindDefaultPercent),
        juce::AudioParameterFloatAttributes()
            .withLabel("%")
            .withStringFromValueFunction(formatPercent)
            .withValueFromStringFunction(parsePercent)));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "slice", 1 }, "Slice", percentRange,
        static_cast<float>(kSliceDefaultPercent),
        juce::AudioParameterFloatAttributes()
            .withLabel("%")
            .withStringFromValueFunction(formatPercent)
            .withValueFromStringFunction(parsePercent)));

    layout.add(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID { "taps", 1 }, "Taps", kTapsMin, kTapsMax, kTapsDefault,
        juce::AudioParameterIntAttributes()
            .withLabel("taps")
            .withStringFromValueFunction(formatTaps)
            .withValueFromStringFunction(parseTaps)));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "mix", 1 }, "Mix", percentRange,
        static_cast<float>(kMixDefaultPercent),
        juce::AudioParameterFloatAttributes()
            .withLabel("%")
            .withStringFromValueFunction(formatPercent)
            .withValueFromStringFunction(parsePercent)));

    return layout;
}

gigerdelay::Controls PluginProcessor::readControls() const
{
    gigerdelay::Controls controls;
    controls.timeMs = timeParameter->load(std::memory_order_relaxed);
    controls.feedbackPercent = feedbackParameter->load(std::memory_order_relaxed);
    controls.dampingHz = dampingParameter->load(std::memory_order_relaxed);
    controls.wobblePercent = wobbleParameter->load(std::memory_order_relaxed);
    controls.grindPercent = grindParameter->load(std::memory_order_relaxed);
    controls.slicePercent = sliceParameter->load(std::memory_order_relaxed);
    controls.taps = static_cast<int>(std::round(tapsParameter->load(std::memory_order_relaxed)));
    controls.mixPercent = mixParameter->load(std::memory_order_relaxed);
    return controls;
}

PluginProcessor::~PluginProcessor() = default;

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
    return 4.0;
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
    const auto controls = readControls();
    const int channels = juce::jlimit(1, 2, getTotalNumOutputChannels());
    engineFloat.prepare(sampleRate, channels, controls);
    engineDouble.prepare(sampleRate, channels, controls);
}

void PluginProcessor::releaseResources()
{
    engineFloat.reset();
    engineDouble.reset();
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
void PluginProcessor::processAudio(juce::AudioBuffer<Sample>& buffer, gigerdelay::Engine<Sample>& engine)
{
    const auto inputs = getTotalNumInputChannels();
    const auto outputs = getTotalNumOutputChannels();
    for (auto channel = inputs; channel < outputs; ++channel)
        buffer.clear(channel, 0, buffer.getNumSamples());

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const auto numChannels = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels());
    const auto numSamples = buffer.getNumSamples();

    for (int channel = 0; channel < numChannels; ++channel)
    {
        auto* out = mainOutput.getWritePointer(channel);
        const auto* in = mainInput.getReadPointer(channel);
        if (out != in)
            std::memcpy(out, in, static_cast<size_t>(numSamples) * sizeof(Sample));
    }

    if (numSamples <= 0 || numChannels <= 0)
        return;

    // Parameters are read once per block into a plain snapshot (no ValueTree
    // access or string lookup on the audio thread).
    const auto controls = readControls();

    Sample* pointers[2] = { nullptr, nullptr };
    for (int channel = 0; channel < numChannels && channel < 2; ++channel)
        pointers[channel] = mainOutput.getWritePointer(channel);

    engine.process(pointers, numChannels, numSamples, controls);

    float blockPeak = 0.0f;
    for (int channel = 0; channel < numChannels && channel < 2; ++channel)
    {
        const auto* data = mainOutput.getReadPointer(channel);
        for (int sample = 0; sample < numSamples; ++sample)
            blockPeak = std::max(blockPeak, std::abs(static_cast<float>(data[sample])));
    }
    outputPeak.store(blockPeak, std::memory_order_relaxed);
}

// §7: the engine bounds every loop physically (soft-clipped feedback product,
// in-loop DC blocker, sanitised states) and ends with the [-2.0, 2.0] safety
// clamp; there is no output limiter.
void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    juce::ignoreUnused(midiMessages);
    processAudio(buffer, engineFloat);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    juce::ignoreUnused(midiMessages);
    processAudio(buffer, engineDouble);
}

bool PluginProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new GigerDelayEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    if (auto xml = parameters.copyState().createXml())
        copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("gigerdelay"))
    {
        parameters.replaceState(juce::ValueTree::fromXml(*xmlState));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
