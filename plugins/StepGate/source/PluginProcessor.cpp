#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <bit>
#include <cmath>

namespace
{
using Group = juce::AudioProcessorParameterGroup;

bool finiteValue(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

double readValue(const juce::AudioParameterFloat& p) noexcept
{
    const double value = p.get();
    const auto& range = p.getNormalisableRange();
    return finiteValue(value) ? juce::jlimit<double>(range.start, range.end, value) : range.start;
}

// Reach 99.9% of a transition in the displayed number of milliseconds.
double speed(double dt, double ms) noexcept
{
    return 1.0 - std::exp(-6907.755279 * dt / ms);
}

template <typename T>
T processSample(T input, double& memory, double pole, double gain, uint32_t& seed) noexcept
{
    const double x = static_cast<double>(input);
    if (!finiteValue(x))
    {
        memory = 0.0;
        return T{};
    }
    // Unity DC gain, no resonant boost. Pole zero is a fully open filter.
    memory = (1.0 - pole) * x + pole * memory;
    if (gain == 1.0 && pole == 0.0) return input;
    const double y = memory * gain;
    if (std::abs(y) < 1.0e-24) return T{};
    int exponent = 0;
    std::frexp(y, &exponent);
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    const double noise = (static_cast<double>(seed) - 2147483648.0) * (sizeof(T) == 4 ? 5.5e-36 : 1.1e-44);
    return static_cast<T>(y + std::ldexp(noise, exponent + 62));
}
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                     .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto sequence = std::make_unique<Group>("sequence", "Step", "|");
    auto buttons = std::make_unique<Group>("buttons", "Gate", "|");
    auto filters = std::make_unique<Group>("filters", "Low-pass", "|");
    const auto hz = juce::AudioParameterFloatAttributes().withStringFromValueFunction([](float f, int)
    {
        if (f >= 20000.0f) return juce::String("Open");
        return f >= 1000.0f ? juce::String(f / 1000.0f, 2) + "k" : juce::String(f, 0) + " Hz";
    }).withValueFromStringFunction([](const juce::String& text)
    {
        if (text.trim().equalsIgnoreCase("Open")) return 20000.0f;
        return text.getFloatValue() * (text.containsIgnoreCase("k") ? 1000.0f : 1.0f);
    });
    juce::NormalisableRange<float> frequency(30.0f, 20000.0f);
    frequency.setSkewForCentre(850.0f);
    for (size_t i = 0; i < steps; ++i)
    {
        const auto number = juce::String(static_cast<int>(i + 1)).paddedLeft('0', 2);
        auto button = std::make_unique<juce::AudioParameterBool>(juce::ParameterID("gate_" + number, 1),
                                                                "Step " + number, false);
        enabled[i] = button.get();
        buttons->addChild(std::move(button));
        auto filter = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID("cutoff_" + number, 1),
                                                                 "LP " + number, frequency, 20000.0f, hz);
        cutoff[i] = filter.get();
        filters->addChild(std::move(filter));
    }
    sequence->addChild(std::move(buttons));
    sequence->addChild(std::move(filters));

    auto global = std::make_unique<Group>("global", "Controls", "|");
    auto division = std::make_unique<juce::AudioParameterChoice>(juce::ParameterID("rate", 1), "Rate",
        juce::StringArray { "1/2", "1/4", "1/8", "1/16", "1/32", "1/64" }, 3);
    rate = division.get();
    global->addChild(std::move(division));
    const auto addKnob = [&](const char* id, const char* label, float maximum, float initial, bool time)
    {
        const auto text = juce::AudioParameterFloatAttributes().withStringFromValueFunction([time](float v, int)
        {
            return juce::String(v, time && v < 10.0f ? 1 : 0) + (time ? " ms" : "%");
        });
        auto knob = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), label,
            juce::NormalisableRange<float>(time ? 0.1f : 0.0f, maximum, 0.0f, time ? 0.3f : 1.0f), initial, text);
        auto* parameter = knob.get();
        global->addChild(std::move(knob));
        return parameter;
    };
    attack = addKnob("attack", "Attack", 500, 12, true);
    release = addKnob("release", "Release", 1000, 85, true);
    intensity = addKnob("intensity", "Intensity", 100, 75, false);
    const auto modeText = juce::AudioParameterBoolAttributes().withStringFromValueFunction([](bool on, int)
    {
        return juce::String(on ? "Invert" : "Normal");
    }).withValueFromStringFunction([](const juce::String& s) { return s.equalsIgnoreCase("Invert") || s == "1"; });
    auto mode = std::make_unique<juce::AudioParameterBool>(juce::ParameterID("invert", 1), "Mode", false, modeText);
    invert = mode.get();
    global->addChild(std::move(mode));
    sequence->addChild(std::move(global));
    addParameterGroup(std::move(sequence));
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    using Finish = BasePluginEditor::Finish;
    using Type = BasePluginEditor::Type;
    constexpr Finish colours[] { Finish::Ivory, Finish::Ochre, Finish::Ivory, Finish::Brick };
    juce::StringArray faders;
    std::vector<BasePluginEditor::SwitchSpec> switches;
    for (size_t i = 0; i < steps; ++i)
    {
        faders.add(cutoff[i]->paramID);
        switches.push_back({ enabled[i]->paramID, Type::Latch, colours[i / 4] });
    }
    switches.push_back({ invert->paramID, Type::Toggle });
    return new BasePluginEditor(*this, faders, switches, &runningStep);
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layout) const
{
    const auto out = layout.getMainOutputChannelSet();
    return out == layout.getMainInputChannelSet()
        && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
}

void PluginProcessor::prepareToPlay(double sampleRate, int)
{
    const double overallscale = finiteValue(sampleRate) && sampleRate > 0 ? sampleRate / 44100.0 : 1.0;
    dt = 1.0 / (44100.0 * overallscale);
    reset();
}

void PluginProcessor::reset()
{
    runningStep.store(-1, std::memory_order_relaxed);
    gate = pole = 0.0;
    low.fill(0.0);
    attackSpeed = speed(dt, readValue(*attack));
    releaseSpeed = speed(dt, readValue(*release));
    depth = readValue(*intensity) * 0.01;
}

template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& audio)
{
    juce::ScopedNoDenormals noDenormals;
    const auto* in = getBus(true, 0);
    const auto* out = getBus(false, 0);
    if (!in || !out || !in->isEnabled() || !out->isEnabled() || audio.getNumChannels() == 0)
    {
        audio.clear();
        runningStep.store(-1, std::memory_order_relaxed);
        return;
    }
    const int samples = audio.getNumSamples();
    if (samples == 0) return;
    auto* left = audio.getWritePointer(0);
    auto* right = audio.getNumChannels() > 1 ? audio.getWritePointer(1) : nullptr;

    // Re-anchor each block so seeks, negative preroll and host loop jumps need no counter reset.
    double start = 0.0, advance = 0.0;
    if (auto* host = getPlayHead())
    {
        if (const auto position = host->getPosition(); position && position->getIsPlaying())
        {
            const auto ppq = position->getPpqPosition();
            const auto bpm = position->getBpm();
            if (ppq && bpm && finiteValue(*ppq) && finiteValue(*bpm) && *bpm > 0.0 && *bpm < 100000.0)
            {
                const double perBeat = 0.5 * (1 << juce::jlimit(0, 5, rate->getIndex()));
                start = std::fmod(*ppq, steps / perBeat) * perBeat;
                if (start < 0.0) start += steps;
                advance = perBeat * *bpm * dt / 60.0;
            }
        }
    }
    const bool inverted = invert->get();
    const double nextAttack = speed(dt, readValue(*attack));
    const double nextRelease = speed(dt, readValue(*release));
    const double nextDepth = readValue(*intensity) * 0.01;
    const double da = (nextAttack - attackSpeed) / samples;
    const double dr = (nextRelease - releaseSpeed) / samples;
    const double dd = (nextDepth - depth) / samples;
    int last = -1;
    double target = 0.0, targetPole = 0.0;
    for (int n = 0; n < samples; ++n)
    {
        const int step = advance > 0.0 ? (static_cast<int>(start + n * advance) & 15) : -1;
        if (step >= 0 && step != last)
        {
            last = step;
            const auto index = static_cast<size_t>(step);
            target = enabled[index]->get() != inverted ? 1.0 : 0.0;
            const double hz = readValue(*cutoff[index]);
            targetPole = target == 0.0 || hz >= 20000.0 ? 0.0
                : std::exp(-juce::MathConstants<double>::twoPi * hz * dt);
        }
        attackSpeed += da;
        releaseSpeed += dr;
        depth += dd;
        // Consecutive gated steps may change cutoff without reopening the volume gate.
        gate += (target - gate) * (target > gate ? attackSpeed : releaseSpeed);
        pole += (targetPole - pole) * (targetPole > pole ? attackSpeed : releaseSpeed);
        if (std::abs(target - gate) < 1.0e-7) gate = target;
        if (std::abs(targetPole - pole) < 1.0e-7) pole = targetPole;
        const double gain = juce::jlimit(0.0, 1.0, 1.0 - gate * depth);
        left[n] = processSample(left[n], low[0], pole, gain, fpdL);
        if (right) right[n] = processSample(right[n], low[1], pole, gain, fpdR);
    }
    runningStep.store(last, std::memory_order_relaxed);
    attackSpeed = nextAttack;
    releaseSpeed = nextRelease;
    depth = nextDepth;
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&) { render(audio); }
void PluginProcessor::processBlock(juce::AudioBuffer<double>& audio, juce::MidiBuffer&) { render(audio); }

void PluginProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    juce::XmlElement xml("stepgate");
    xml.setAttribute("rateChoices", 6);
    for (auto* param : getParameters())
        if (auto* p = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml.setAttribute(p->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(xml, destination);
}

void PluginProcessor::setStateInformation(const void* data, int bytes)
{
    const auto xml = getXmlFromBinary(data, bytes);
    if (!xml || !xml->hasTagName("stepgate")) return;
    for (auto* param : getParameters())
    {
        auto* p = dynamic_cast<juce::AudioProcessorParameterWithID*>(param);
        if (!p || !xml->hasAttribute(p->paramID)) continue;
        double value = xml->getDoubleAttribute(p->paramID);
        // Earlier states normalised the same four indices over 0..3 instead of 0..5.
        if (p == rate && xml->getIntAttribute("rateChoices", 4) == 4)
            value *= 3.0 / 5.0;
        if (finiteValue(value)) p->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new PluginProcessor(); }
