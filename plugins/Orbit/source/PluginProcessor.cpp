#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <bit>
#include <cstdint>
#include <cmath>

namespace
{
template <typename T> bool finite(T value) noexcept
{
    if constexpr (sizeof(T) == sizeof(uint32_t))
        return (std::bit_cast<uint32_t>(value) & 0x7f800000u) != 0x7f800000u;
    else
        return (std::bit_cast<uint64_t>(value) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

template <typename T> T safeOutput(T value) noexcept
{
    return finite(value) ? juce::jlimit(T(-2), T(2), value) : T(0);
}

float parameterValue(const juce::AudioParameterFloat& parameter, float fallback,
                     float minimum, float maximum) noexcept
{
    const float value = parameter.get();
    return finite(value) ? juce::jlimit(minimum, maximum, value) : fallback;
}
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                     .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      oscillator([](double phase) { return std::sin(phase); })
{
    juce::NormalisableRange<float> rateRange(0.05f, 5.0f, 0.01f);
    rateRange.setSkewForCentre(0.5f);
    auto add = [this](const char* id, const char* name, juce::NormalisableRange<float> range,
                      float initial, const char* unit)
    {
        auto* parameter = new juce::AudioParameterFloat(juce::ParameterID(id, 1), name, range, initial,
                                                        juce::AudioParameterFloatAttributes().withLabel(unit));
        addParameter(parameter);
        return parameter;
    };
    rate = add("rate", "Rate", rateRange, 0.5f, "Hz");
    depth = add("depth", "Depth", { 0.0f, 100.0f, 0.1f }, 50.0f, "%");
    spread = add("spread", "Spread", { 0.0f, 100.0f, 0.1f }, 100.0f, "%");
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layout) const
{
    const auto output = layout.getMainOutputChannelSet();
    return output == layout.getMainInputChannelSet()
        && (output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo());
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    const double sr = finite(sampleRate) && sampleRate > 0.0 ? sampleRate : 44100.0;
    oscillator.prepare({ sr, static_cast<juce::uint32>(juce::jmax(1, samplesPerBlock)), 1 });
    oscillator.setFrequency(parameterValue(*rate, 0.5f, 0.05f, 5.0f), true);
    depthSmooth.reset(sr, 0.02);
    spreadSmooth.reset(sr, 0.02);
    depthSmooth.setCurrentAndTargetValue(parameterValue(*depth, 50.0f, 0.0f, 100.0f) * 0.01);
    spreadSmooth.setCurrentAndTargetValue(parameterValue(*spread, 100.0f, 0.0f, 100.0f) * 0.01);
}

template <typename Sample> void PluginProcessor::render(juce::AudioBuffer<Sample>& buffer)
{
    juce::ScopedNoDenormals noDenormals;
    for (int channel = getTotalNumInputChannels(); channel < getTotalNumOutputChannels(); ++channel)
        if (channel < buffer.getNumChannels()) buffer.clear(channel, 0, buffer.getNumSamples());
    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled())) return;
    const int channels = juce::jmin(buffer.getNumChannels(), getTotalNumInputChannels(), getTotalNumOutputChannels());
    if (channels == 0) return;

    oscillator.setFrequency(parameterValue(*rate, 0.5f, 0.05f, 5.0f));
    depthSmooth.setTargetValue(parameterValue(*depth, 50.0f, 0.0f, 100.0f) * 0.01);
    spreadSmooth.setTargetValue(parameterValue(*spread, 100.0f, 0.0f, 100.0f) * 0.01);
    auto* left = buffer.getWritePointer(0);
    auto* right = channels > 1 ? buffer.getWritePointer(1) : nullptr;
    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        const double lfo = oscillator.processSample(0.0);
        const double d = depthSmooth.getNextValue();
        const double s = spreadSmooth.getNextValue();
        const double leftGain = 1.0 - d * (1.0 + lfo) * 0.5;
        const double rightGain = 1.0 - d * (1.0 + lfo * (1.0 - 2.0 * s)) * 0.5;
        left[i] = safeOutput(static_cast<Sample>(left[i] * leftGain));
        if (right != nullptr) right[i] = safeOutput(static_cast<Sample>(right[i] * rightGain));
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) { render(buffer); }
void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer&) { render(buffer); }
juce::AudioProcessorEditor* PluginProcessor::createEditor() { return new BasePluginEditor(*this); }

void PluginProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    juce::XmlElement xml("orbit");
    for (auto* parameter : getParameters())
        if (auto* p = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
            xml.setAttribute(p->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(xml, destination);
}

void PluginProcessor::setStateInformation(const void* data, int size)
{
    const auto xml = getXmlFromBinary(data, size);
    if (xml == nullptr || !xml->hasTagName("orbit")) return;
    for (auto* parameter : getParameters())
        if (auto* p = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
            if (xml->hasAttribute(p->paramID))
            {
                const auto value = xml->getDoubleAttribute(p->paramID);
                if (finite(value)) p->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
            }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new PluginProcessor(); }
