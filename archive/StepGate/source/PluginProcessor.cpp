#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace
{
using Group = juce::AudioProcessorParameterGroup;

constexpr double kMaxDelayFeedback = 0.65;
constexpr double kMaxZeroCrossSeconds = 0.025;

const juce::StringArray kDelayTacts {
    "1/2D", "1/2", "1/2T",
    "1/4D", "1/4", "1/4T",
    "1/8D", "1/8", "1/8T",
    "1/16D", "1/16", "1/16T",
    "1/32D", "1/32", "1/32T",
    "1/64D", "1/64", "1/64T"
};

constexpr std::array<double, 18> kDelayBeats {
    3.0, 2.0, 4.0 / 3.0,
    1.5, 1.0, 2.0 / 3.0,
    0.75, 0.5, 1.0 / 3.0,
    0.375, 0.25, 1.0 / 6.0,
    0.1875, 0.125, 1.0 / 12.0,
    0.09375, 0.0625, 1.0 / 24.0
};

bool finiteValue(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

bool crossedZero(double previous, double current) noexcept
{
    return current == 0.0 || previous == 0.0 || ((previous < 0.0) != (current < 0.0));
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
    delay = addKnob("delay", "Delay", 100, 0, false);
    auto dlyTact = std::make_unique<juce::AudioParameterChoice>(juce::ParameterID("delay_tact", 1), "Delay Tact",
        kDelayTacts, 7);
    delayTact = dlyTact.get();
    global->addChild(std::move(dlyTact));
    auto division = std::make_unique<juce::AudioParameterChoice>(juce::ParameterID("rate", 1), "Rate",
        juce::StringArray { "1/2", "1/4", "1/8", "1/16", "1/32", "1/64" }, 3);
    rate = division.get();
    global->addChild(std::move(division));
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
    const double overallscale = finiteValue(sampleRate) && sampleRate > 0.0 ? sampleRate / 44100.0 : 1.0;
    currentSampleRate = 44100.0 * overallscale;
    dt = 1.0 / currentSampleRate;
    maxZeroCrossWait = std::max(1, static_cast<int>(kMaxZeroCrossSeconds * currentSampleRate));
    delaySmoothCoef = 1.0 - std::exp(-1.0 / (0.025 * currentSampleRate));
    delaySize = std::max(4, static_cast<int>(std::ceil(maxDelaySeconds * currentSampleRate)) + 4);
    delayBuffer.setSize(2, delaySize, false, true, false);
    reset();
}

void PluginProcessor::reset()
{
    runningStep.store(-1, std::memory_order_relaxed);
    gate.fill(0.0);
    pole.fill(0.0);
    low.fill(0.0);
    latchedTarget.fill(0.0);
    latchedPole.fill(0.0);
    prevFiltered.fill(0.0);
    prevDiff.fill(0.0);
    gateWait.fill(0);
    poleWait.fill(0);
    delayBuffer.clear();
    delayWrite = 0;
    currentDelaySamples = 1.0;
    delayInitialized = false;
    delayAmount = readValue(*delay) * 0.01;
    attackSpeed = speed(dt, readValue(*attack));
    releaseSpeed = speed(dt, readValue(*release));
    depth = readValue(*intensity) * 0.01;
}

template <typename T>
T PluginProcessor::processChannel(T input, size_t ch, double targetGate, double targetPole,
                                  double atk, double rel, double dep, int maxWait, uint32_t& seed,
                                  double* dlyBuf, int i0, int i1, double frac, double wet, double fb) noexcept
{
    const double x = static_cast<double>(input);
    if (!finiteValue(x))
    {
        low[ch] = prevFiltered[ch] = prevDiff[ch] = 0.0;
        gateWait[ch] = poleWait[ch] = 0;
        if (dlyBuf != nullptr) dlyBuf[delayWrite] = 0.0;
        return T{};
    }

    // Switch filter pole when input crosses the filter state so LP changes stay click-free.
    const double diff = x - low[ch];
    if (targetPole != latchedPole[ch])
    {
        if (crossedZero(prevDiff[ch], diff) || poleWait[ch] >= maxWait)
        {
            latchedPole[ch] = targetPole;
            poleWait[ch] = 0;
        }
        else
        {
            ++poleWait[ch];
        }
    }
    else
    {
        poleWait[ch] = 0;
    }
    pole[ch] += (latchedPole[ch] - pole[ch]) * (latchedPole[ch] > pole[ch] ? atk : rel);
    if (std::abs(latchedPole[ch] - pole[ch]) < 1.0e-7) pole[ch] = latchedPole[ch];

    // Unity DC gain, no resonant boost. Pole zero is a fully open filter.
    const double filtered = (1.0 - pole[ch]) * x + pole[ch] * low[ch];

    // Switch gate at the post-filter zero crossing without adding transition fade time.
    if (targetGate != latchedTarget[ch])
    {
        if (crossedZero(prevFiltered[ch], filtered) || gateWait[ch] >= maxWait)
        {
            latchedTarget[ch] = targetGate;
            gateWait[ch] = 0;
        }
        else
        {
            ++gateWait[ch];
        }
    }
    else
    {
        gateWait[ch] = 0;
    }
    gate[ch] += (latchedTarget[ch] - gate[ch]) * (latchedTarget[ch] > gate[ch] ? atk : rel);
    if (std::abs(latchedTarget[ch] - gate[ch]) < 1.0e-7) gate[ch] = latchedTarget[ch];

    low[ch] = filtered;
    prevFiltered[ch] = filtered;
    prevDiff[ch] = diff;

    const double gain = juce::jlimit(0.0, 1.0, 1.0 - gate[ch] * dep);
    const bool bypassGate = (gain == 1.0 && pole[ch] == 0.0);
    double dry = x;
    if (!bypassGate)
    {
        const double y = filtered * gain;
        if (std::abs(y) < 1.0e-24)
        {
            dry = 0.0;
        }
        else
        {
            int exponent = 0;
            std::frexp(y, &exponent);
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            const double noise = (static_cast<double>(seed) - 2147483648.0) * (sizeof(T) == 4 ? 5.5e-36 : 1.1e-44);
            dry = y + std::ldexp(noise, exponent + 62);
        }
    }

    if (dlyBuf == nullptr)
        return bypassGate ? input : static_cast<T>(dry);

    double delayed = dlyBuf[i0] + frac * (dlyBuf[i1] - dlyBuf[i0]);
    if (!finiteValue(delayed) || std::abs(delayed) < 1.0e-24)
        delayed = 0.0;
    dlyBuf[delayWrite] = dry + delayed * fb;
    if (wet == 0.0)
        return bypassGate ? input : static_cast<T>(dry);
    const double out = dry + delayed * wet;
    return finiteValue(out) ? static_cast<T>(out) : T{};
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
    double delayBpm = 120.0;
    if (auto* host = getPlayHead())
    {
        if (const auto position = host->getPosition())
        {
            const auto bpm = position->getBpm();
            if (bpm && finiteValue(*bpm) && *bpm > 0.0 && *bpm < 100000.0)
            {
                delayBpm = juce::jlimit(24.0, 999.0, *bpm);
                if (position->getIsPlaying())
                {
                    if (const auto ppq = position->getPpqPosition(); ppq && finiteValue(*ppq))
                    {
                        const double perBeat = 0.5 * (1 << juce::jlimit(0, 5, rate->getIndex()));
                        start = std::fmod(*ppq, steps / perBeat) * perBeat;
                        if (start < 0.0) start += steps;
                        advance = perBeat * *bpm * dt / 60.0;
                    }
                }
            }
        }
    }

    const bool hasDelay = delaySize >= 4;
    const double maxDelaySamples = hasDelay ? static_cast<double>(delaySize - 2) : 1.0;
    const double sizeD = static_cast<double>(delaySize);
    double targetDelaySamples = 1.0;
    if (hasDelay)
    {
        const int tactIdx = juce::jlimit(0, static_cast<int>(kDelayBeats.size()) - 1, delayTact->getIndex());
        targetDelaySamples = juce::jlimit(1.0, maxDelaySamples,
                                          kDelayBeats[static_cast<size_t>(tactIdx)] * (60.0 / delayBpm) * currentSampleRate);
        if (!delayInitialized)
        {
            currentDelaySamples = targetDelaySamples;
            delayInitialized = true;
        }
    }
    double* dlyL = hasDelay ? delayBuffer.getWritePointer(0) : nullptr;
    double* dlyR = hasDelay && right != nullptr ? delayBuffer.getWritePointer(1) : nullptr;

    const bool inverted = invert->get();
    const double nextAttack = speed(dt, readValue(*attack));
    const double nextRelease = speed(dt, readValue(*release));
    const double nextDepth = readValue(*intensity) * 0.01;
    const double nextDelay = readValue(*delay) * 0.01;
    const double da = (nextAttack - attackSpeed) / samples;
    const double dr = (nextRelease - releaseSpeed) / samples;
    const double dd = (nextDepth - depth) / samples;
    const double dly = (nextDelay - delayAmount) / samples;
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
            targetPole = hz >= 20000.0 ? 0.0
                : std::exp(-juce::MathConstants<double>::twoPi * hz * dt);
        }
        attackSpeed += da;
        releaseSpeed += dr;
        depth += dd;
        delayAmount += dly;

        int i0 = 0, i1 = 0;
        double frac = 0.0;
        if (hasDelay)
        {
            const double diffDelay = targetDelaySamples - currentDelaySamples;
            currentDelaySamples = std::abs(diffDelay) < 0.001
                ? targetDelaySamples : currentDelaySamples + diffDelay * delaySmoothCoef;
            currentDelaySamples = juce::jlimit(1.0, maxDelaySamples, currentDelaySamples);
            double readPos = static_cast<double>(delayWrite) - currentDelaySamples;
            if (readPos < 0.0) readPos += sizeD;
            if (readPos >= sizeD) readPos -= sizeD;
            i0 = juce::jlimit(0, delaySize - 1, static_cast<int>(readPos));
            i1 = (i0 + 1 == delaySize) ? 0 : (i0 + 1);
            frac = juce::jlimit(0.0, 1.0, readPos - static_cast<double>(i0));
        }
        const double wet = juce::jlimit(0.0, 1.0, delayAmount);
        const double fb = wet * kMaxDelayFeedback;

        left[n] = processChannel(left[n], 0, target, targetPole, attackSpeed, releaseSpeed, depth,
                                 maxZeroCrossWait, fpdL, dlyL, i0, i1, frac, wet, fb);
        if (right)
            right[n] = processChannel(right[n], 1, target, targetPole, attackSpeed, releaseSpeed, depth,
                                      maxZeroCrossWait, fpdR, dlyR, i0, i1, frac, wet, fb);

        if (hasDelay && ++delayWrite >= delaySize)
            delayWrite = 0;
    }
    runningStep.store(last, std::memory_order_relaxed);
    attackSpeed = nextAttack;
    releaseSpeed = nextRelease;
    depth = nextDepth;
    delayAmount = nextDelay;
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
