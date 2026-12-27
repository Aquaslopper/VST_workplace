#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <memory>
#include <type_traits>

namespace
{
using Group = juce::AudioProcessorParameterGroup;

enum class TextKind
{
    cents,
    percent,
    ratio,
    number,
    frequency,
    q,
    milliseconds,
    decibels
};

juce::String valueToString(float value, TextKind kind)
{
    switch (kind)
    {
        case TextKind::cents: return juce::String(value, 1) + " cents";
        case TextKind::percent: return juce::String(value, 1) + " %";
        case TextKind::ratio: return juce::String(value, 2) + ":1";
        case TextKind::number: return juce::String(value, 2);
        case TextKind::frequency:
            return value >= 1000.0f ? juce::String(value / 1000.0f, 2) + " kHz"
                                    : juce::String(value, 0) + " Hz";
        case TextKind::q: return juce::String(value, 2);
        case TextKind::milliseconds:
            return value >= 1000.0f ? juce::String(value / 1000.0f, 2) + " s"
                                    : juce::String(value, 1) + " ms";
        case TextKind::decibels: return juce::String(value, 1) + " dB";
    }
    return {};
}

float stringToValue(const juce::String& text, TextKind kind)
{
    auto value = text.trim().getFloatValue();
    const auto lower = text.trim().toLowerCase();
    if (kind == TextKind::frequency && lower.contains("k"))
        value *= 1000.0f;
    if (kind == TextKind::milliseconds && lower.endsWith("s") && !lower.endsWith("ms"))
        value *= 1000.0f;
    return value;
}

juce::AudioParameterFloatAttributes attributesFor(const char* unit, TextKind kind)
{
    return juce::AudioParameterFloatAttributes()
        .withLabel(unit)
        .withStringFromValueFunction([kind](float value, int)
        {
            return valueToString(value, kind);
        })
        .withValueFromStringFunction([kind](const juce::String& text)
        {
            return stringToValue(text, kind);
        });
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    const NereidSettings defaults;
    auto addFloat = [&](Group& group, Param index, const char* id, const char* name,
                        double minimum, double maximum, double step, double defaultValue,
                        TextKind kind, const char* unit, double skewCentre = 0.0, bool skewed = false)
    {
        juce::NormalisableRange<float> range(static_cast<float>(minimum), static_cast<float>(maximum),
                                             static_cast<float>(step));
        if (skewed)
            range.setSkewForCentre(static_cast<float>(skewCentre));
        auto parameter = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(id, 1), name, range, static_cast<float>(defaultValue),
            attributesFor(unit, kind));
        parameters[index] = parameter.get();
        group.addChild(std::move(parameter));
    };

    auto carrier = std::make_unique<Group>("carrier", "CARRIER", "|");
    addFloat(*carrier, fine, "fine", "Fine", -100.0, 100.0, 0.1, defaults.fineCents,
             TextKind::cents, "cents");
    addFloat(*carrier, level, "level", "Level", 0.0, 100.0, 0.1, defaults.levelPercent,
             TextKind::percent, "%");
    addParameterGroup(std::move(carrier));

    auto modulator = std::make_unique<Group>("modulator", "MODULATOR", "|");
    addFloat(*modulator, ratio, "ratio", "Ratio", 0.5, 8.0, 0.01, defaults.modRatio,
             TextKind::ratio, "");
    addFloat(*modulator, index, "index", "Index", 0.0, 8.0, 0.01, defaults.modIndex,
             TextKind::number, "");
    addParameterGroup(std::move(modulator));

    auto filter = std::make_unique<Group>("filter", "FILTER", "|");
    addFloat(*filter, cutoff, "cutoff", "Cutoff", 80.0, 16000.0, 0.1, defaults.cutoffHz,
             TextKind::frequency, "Hz", 1200.0, true);
    addFloat(*filter, q, "q", "Q", 0.71, 1.2, 0.01, defaults.q,
             TextKind::q, "Q");
    addParameterGroup(std::move(filter));

    auto envelope = std::make_unique<Group>("envelope", "ENVELOPE", "|");
    addFloat(*envelope, attack, "attack", "Attack", 1.0, 5000.0, 0.1, defaults.attackMs,
             TextKind::milliseconds, "ms", 100.0, true);
    addFloat(*envelope, decay, "decay", "Decay", 1.0, 5000.0, 0.1, defaults.decayMs,
             TextKind::milliseconds, "ms", 100.0, true);
    addFloat(*envelope, sustain, "sustain", "Sustain", 0.0, 100.0, 0.1, defaults.sustainPercent,
             TextKind::percent, "%");
    addFloat(*envelope, release, "release", "Release", 10.0, 8000.0, 0.1, defaults.releaseMs,
             TextKind::milliseconds, "ms", 500.0, true);
    addParameterGroup(std::move(envelope));

    auto tide = std::make_unique<Group>("tide", "TIDE", "|");
    addFloat(*tide, tideRate, "tide_rate", "Rate", 0.05, 8.0, 0.01, defaults.tideRateHz,
             TextKind::frequency, "Hz", 0.5, true);
    addFloat(*tide, tideDepth, "tide_depth", "Depth", 0.0, 100.0, 0.1, defaults.tideDepthPercent,
             TextKind::percent, "%");
    addParameterGroup(std::move(tide));

    auto output = std::make_unique<Group>("output", "OUTPUT", "|");
    addFloat(*output, master, "master", "Master", -48.0, 0.0, 0.1, defaults.masterDb,
             TextKind::decibels, "dB");
    addFloat(*output, width, "width", "Width", 0.0, 200.0, 0.1, defaults.widthPercent,
             TextKind::percent, "%");
    addParameterGroup(std::move(output));
}

NereidSettings PluginProcessor::snapshot() const noexcept
{
    NereidSettings settings;
    settings.fineCents = parameters[fine]->get();
    settings.levelPercent = parameters[level]->get();
    settings.modRatio = parameters[ratio]->get();
    settings.modIndex = parameters[index]->get();
    settings.cutoffHz = parameters[cutoff]->get();
    settings.q = parameters[q]->get();
    settings.attackMs = parameters[attack]->get();
    settings.decayMs = parameters[decay]->get();
    settings.sustainPercent = parameters[sustain]->get();
    settings.releaseMs = parameters[release]->get();
    settings.tideRateHz = parameters[tideRate]->get();
    settings.tideDepthPercent = parameters[tideDepth]->get();
    settings.masterDb = parameters[master]->get();
    settings.widthPercent = parameters[width]->get();
    return nereidSanitiseSettings(settings);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    const auto settings = snapshot();
    floatEngine.prepare(sampleRate, samplesPerBlock, settings);
    doubleEngine.prepare(sampleRate, samplesPerBlock, settings);
}

void PluginProcessor::releaseResources()
{
    floatEngine.release();
    doubleEngine.release();
}

void PluginProcessor::reset()
{
    const auto settings = snapshot();
    floatEngine.reset(settings);
    doubleEngine.reset(settings);
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto output = layouts.getMainOutputChannelSet();
    return output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo();
}

template <typename Sample>
void PluginProcessor::processInternal(juce::AudioBuffer<Sample>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    auto* outputBus = getBus(false, 0);
    if (outputBus == nullptr || !outputBus->isEnabled() || buffer.getNumChannels() == 0)
        return;

    if constexpr (std::is_same_v<Sample, float>)
        floatEngine.process(buffer, midi, snapshot());
    else
        doubleEngine.process(buffer, midi, snapshot());
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    processInternal(buffer, midi);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midi)
{
    processInternal(buffer, midi);
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new BasePluginEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    juce::XmlElement xml("nereid");
    for (auto* parameter : getParameters())
    {
        if (auto* withID = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
            xml.setAttribute(withID->paramID, static_cast<double>(parameter->getValue()));
    }
    copyXmlToBinary(xml, destination);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0 || sizeInBytes > 64 * 1024)
        return;

    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));
    if (xml == nullptr || !xml->hasTagName("nereid"))
        return;

    for (auto* parameter : getParameters())
    {
        auto* withID = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
        if (withID == nullptr || !xml->hasAttribute(withID->paramID))
            continue;
        const double value = xml->getDoubleAttribute(withID->paramID, parameter->getDefaultValue());
        if (!nereidFinite(value))
            continue;
        parameter->setValueNotifyingHost(static_cast<float>(std::clamp(value, 0.0, 1.0)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
