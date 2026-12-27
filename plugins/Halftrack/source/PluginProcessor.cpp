#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>

namespace
{
constexpr double stateCeiling = 100.0;
constexpr double rampSeconds = 0.02;
constexpr double maximumDelaySeconds = 0.1;
constexpr double fixedWowRate = 0.8;
constexpr double fixedFlutterRate = 12.0;
constexpr double dcCutoff = 15.0;
constexpr double shelfCutoff = 80.0;
constexpr double butterworthQ = 0.7071067811865476;

bool finiteDouble(double value) noexcept
{
    return (std::bit_cast<std::uint64_t>(value) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

double bounded(double value) noexcept
{
    return value >= -stateCeiling && value <= stateCeiling ? value : 0.0;
}

double safeCutoff(double frequency, double sampleRate) noexcept
{
    if (!finiteDouble(frequency) || !(frequency > 0.0))
        return 1.0;

    return juce::jlimit(1.0, sampleRate * 0.45, frequency);
}

juce::NormalisableRange<float> logarithmicRange(float minimum, float maximum)
{
    return { minimum, maximum,
        [] (float start, float end, float proportion)
        {
            if (!(proportion > 0.0f))
                return start;
            if (proportion >= 1.0f)
                return end;
            return start * std::pow(end / start, proportion);
        },
        [] (float start, float end, float value)
        {
            if (!(value > start))
                return 0.0f;
            if (!(value < end))
                return 1.0f;
            return std::log(value / start) / std::log(end / start);
        } };
}

double lfo(double phase, double offset, int harmonic, double harmonicWeight) noexcept
{
    const auto angle = juce::MathConstants<double>::twoPi * (phase + offset);
    return (1.0 - harmonicWeight) * std::sin(angle)
         + harmonicWeight * std::sin(static_cast<double>(harmonic) * angle);
}

template <typename T>
T safetyGuard(double value) noexcept
{
    if (!finiteDouble(value))
        return T {};
    if (value > 2.0)
        return T(2);
    if (value < -2.0)
        return T(-2);
    return static_cast<T>(value);
}
}

struct PluginProcessor::Engine
{
    using Filter = juce::dsp::StateVariableTPTFilter<double>;

    struct Channel
    {
        juce::dsp::DelayLine<double> delay;
        Filter lowcut;
        Filter shelf;
        Filter tone;
        Filter dc;
        double sampleRate = 44100.0;
        int maximumDelay = 16;

        void prepare(double rate, int maximumDelaySamples)
        {
            sampleRate = rate;
            maximumDelay = juce::jmax(16, maximumDelaySamples);
            delay.setMaximumDelayInSamples(maximumDelay);
            const juce::dsp::ProcessSpec spec { rate, 1, 1 };
            delay.prepare(spec);

            const auto prepareFilter = [&] (Filter& filter, juce::dsp::StateVariableTPTFilterType type,
                                            double cutoff)
            {
                filter.setType(type);
                filter.setResonance(butterworthQ);
                filter.prepare(spec);
                filter.setCutoffFrequency(safeCutoff(cutoff, rate));
                filter.reset();
            };
            prepareFilter(lowcut, juce::dsp::StateVariableTPTFilterType::highpass, 30.0);
            prepareFilter(shelf, juce::dsp::StateVariableTPTFilterType::lowpass, shelfCutoff);
            prepareFilter(tone, juce::dsp::StateVariableTPTFilterType::lowpass, 8000.0);
            prepareFilter(dc, juce::dsp::StateVariableTPTFilterType::highpass, dcCutoff);
        }

        void reset() noexcept
        {
            delay.reset();
            lowcut.reset();
            shelf.reset();
            tone.reset();
            dc.reset();
        }

        double process(Filter& filter, double input) noexcept
        {
            const auto output = filter.processSample(0, bounded(input));
            if (!(output >= -stateCeiling && output <= stateCeiling))
            {
                filter.reset();
                return 0.0;
            }
            return output;
        }

        double processAt(Filter& filter, double input, double cutoff) noexcept
        {
            filter.setCutoffFrequency(safeCutoff(cutoff, sampleRate));
            return process(filter, input);
        }

        double render(double input, double delaySamples, const Values& values) noexcept
        {
            delay.pushSample(0, bounded(input));
            if (!finiteDouble(delaySamples))
                delaySamples = 1.0;
            const auto safeDelay = juce::jlimit(1.0, static_cast<double>(maximumDelay - 1), delaySamples);
            auto sample = bounded(delay.popSample(0, safeDelay));

            sample = processAt(lowcut, sample, values[PluginProcessor::lowcut]);
            const auto low = process(shelf, sample);
            const auto warmthAmount = juce::jlimit(0.0, 1.0, values[PluginProcessor::warmth] / 100.0);
            if (warmthAmount > 0.0)
            {
                const auto shelfGain = juce::Decibels::decibelsToGain(6.0 * warmthAmount);
                sample = bounded(sample + (shelfGain - 1.0) * low);
            }

            const auto drive = juce::jlimit(0.0, 1.0, values[PluginProcessor::saturation] / 100.0);
            if (drive > 0.0)
                sample = std::tanh((1.0 + 4.0 * drive) * bounded(sample));

            sample = processAt(tone, sample, values[PluginProcessor::tone]);
            return bounded(process(dc, sample));
        }
    } channels[2];

    std::array<juce::SmoothedValue<double>, count> smoothers {};
    double sampleRate = 44100.0;
    double samplesPerMs = 44.1;
    double humanPhase = 0.0;
    double wowPhase = 0.0;
    double flutterPhase = 0.0;

    void prepare(double rate)
    {
        sampleRate = rate;
        samplesPerMs = rate * 0.001;
        const auto maximumSamples = juce::jmax(16, static_cast<int>(std::ceil(rate * maximumDelaySeconds)) + 4);
        for (auto& channel : channels)
            channel.prepare(rate, maximumSamples);
        for (auto& smoother : smoothers)
            smoother.reset(rate, rampSeconds);
    }

    void reset(const Values& values) noexcept
    {
        for (auto& channel : channels)
            channel.reset();
        humanPhase = wowPhase = flutterPhase = 0.0;
        for (size_t i = 0; i < count; ++i)
            smoothers[i].setCurrentAndTargetValue(values[i]);
    }

    void setTargets(const Values& values) noexcept
    {
        for (size_t i = 0; i < count; ++i)
            smoothers[i].setTargetValue(values[i]);
    }

    void advance(Values& values) noexcept
    {
        for (size_t i = 0; i < count; ++i)
            values[i] = smoothers[i].getNextValue();
    }

    static void advancePhase(double& phase, double rate, double rateHz) noexcept
    {
        phase += rateHz / rate;
        phase -= std::floor(phase);
        if (!(phase >= 0.0 && phase < 1.0))
            phase = 0.0;
    }

    void process(double dryLeft, double dryRight, int numChannels, const Values& values,
                 double& outLeft, double& outRight) noexcept
    {
        const auto humanLeft = lfo(humanPhase, 0.0, 2, 0.25);
        const auto wowLeft = lfo(wowPhase, 0.0, 2, 0.30);
        const auto flutterLeft = lfo(flutterPhase, 0.0, 3, 0.35);
        double humanRight = humanLeft, wowRight = wowLeft, flutterRight = flutterLeft;
        if (numChannels > 1)
        {
            humanRight = lfo(humanPhase, 0.25, 2, 0.25);
            wowRight = lfo(wowPhase, 0.37, 2, 0.30);
            flutterRight = lfo(flutterPhase, 0.11, 3, 0.35);
        }

        advancePhase(humanPhase, sampleRate, values[PluginProcessor::rate]);
        advancePhase(wowPhase, sampleRate, fixedWowRate);
        advancePhase(flutterPhase, sampleRate, fixedFlutterRate);

        const auto humanAmount = juce::jlimit(0.0, 1.0, values[PluginProcessor::depth] / 100.0);
        const auto wowAmount = juce::jlimit(0.0, 1.0, values[PluginProcessor::wow] / 100.0);
        const auto flutterAmount = juce::jlimit(0.0, 1.0, values[PluginProcessor::flutter] / 100.0);
        const auto modulationLeft = humanAmount * 2.0 * humanLeft
                                  + wowAmount * 0.8 * wowLeft
                                  + flutterAmount * 0.2 * flutterLeft;
        const auto modulationRight = humanAmount * 2.0 * humanRight
                                   + wowAmount * 0.8 * wowRight
                                   + flutterAmount * 0.2 * flutterRight;
        auto wetLeft = channels[0].render(dryLeft, (values[PluginProcessor::time] + modulationLeft) * samplesPerMs, values);
        auto wetRight = wetLeft;
        if (numChannels > 1)
            wetRight = channels[1].render(dryRight, (values[PluginProcessor::time] + modulationRight) * samplesPerMs, values);

        if (numChannels > 1)
        {
            const auto mono = 0.5 * (wetLeft + wetRight);
            const auto widthAmount = juce::jlimit(0.0, 2.0, values[PluginProcessor::width] / 100.0);
            if (widthAmount <= 0.0)
            {
                wetLeft = wetRight = mono;
            }
            else if (widthAmount != 1.0)
            {
                const auto side = 0.5 * (wetLeft - wetRight);
                wetLeft = mono + side * widthAmount;
                wetRight = mono - side * widthAmount;
            }
        }

        const auto mixAmount = juce::jlimit(0.0, 1.0, values[PluginProcessor::mix] / 100.0);
        const auto outputDb = values[PluginProcessor::output];
        if (mixAmount <= 0.0 && outputDb == 0.0)
        {
            outLeft = dryLeft;
            outRight = dryRight;
            return;
        }

        if (mixAmount <= 0.0)
        {
            outLeft = dryLeft;
            outRight = dryRight;
        }
        else if (mixAmount >= 1.0)
        {
            outLeft = wetLeft;
            outRight = wetRight;
        }
        else
        {
            outLeft = dryLeft * (1.0 - mixAmount) + wetLeft * mixAmount;
            outRight = dryRight * (1.0 - mixAmount) + wetRight * mixAmount;
        }

        const auto outputGain = juce::Decibels::decibelsToGain(outputDb);
        outLeft *= outputGain;
        outRight *= outputGain;
    }
};

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using Group = juce::AudioProcessorParameterGroup;
    auto group = std::make_unique<Group>("double", "Double", "|");
    auto add = [&] (Param index, const char* id, const char* name,
                    juce::NormalisableRange<float> range, float initial,
                    const char* unit, int digits)
    {
        const auto attributes = juce::AudioParameterFloatAttributes()
            .withLabel(unit)
            .withStringFromValueFunction([unit, digits] (float value, int)
            {
                return juce::String(value, digits) + " " + unit;
            })
            .withValueFromStringFunction([] (const juce::String& text)
            {
                return text.getFloatValue();
            });
        auto parameter = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name,
                                                                     std::move(range), initial, attributes);
        params[index] = parameter.get();
        group->addChild(std::move(parameter));
    };

    add(time, "lag", "Double Lag", { 5.0f, 40.0f, 0.1f }, 18.0f, "ms", 1);
    add(depth, "humanize", "Double Humanize", { 0.0f, 100.0f }, 35.0f, "%", 0);
    add(rate, "rate", "Double Rate", logarithmicRange(0.05f, 8.0f), 0.7f, "Hz", 2);
    add(width, "width", "Double Width", { 0.0f, 200.0f }, 100.0f, "%", 0);
    addParameterGroup(std::move(group));

    group = std::make_unique<Group>("wobble", "Wobble", "|");
    add(wow, "wow", "Wobble Wow", { 0.0f, 100.0f }, 20.0f, "%", 0);
    add(flutter, "flutter", "Wobble Flutter", { 0.0f, 100.0f }, 10.0f, "%", 0);
    add(saturation, "drive", "Wobble Drive", { 0.0f, 100.0f }, 0.0f, "%", 0);
    addParameterGroup(std::move(group));

    group = std::make_unique<Group>("tone", "Tone", "|");
    add(warmth, "warmth", "Tone Warmth", { 0.0f, 100.0f }, 0.0f, "%", 0);
    add(tone, "tone", "Tone LPF", logarithmicRange(500.0f, 16000.0f), 8000.0f, "Hz", 0);
    add(lowcut, "lowcut", "Tone HPF", logarithmicRange(20.0f, 200.0f), 30.0f, "Hz", 0);
    addParameterGroup(std::move(group));

    group = std::make_unique<Group>("master", "Master", "|");
    add(mix, "mix", "Mix", { 0.0f, 100.0f }, 50.0f, "%", 0);
    add(output, "output", "Output", { -24.0f, 6.0f, 0.01f }, 0.0f, "dB", 1);
    addParameterGroup(std::move(group));
}

PluginProcessor::~PluginProcessor() = default;

PluginProcessor::Values PluginProcessor::settings() const noexcept
{
    Values values {};
    for (size_t i = 0; i < count; ++i)
    {
        const auto& parameter = static_cast<const juce::AudioParameterFloat&>(*params[i]);
        const auto& range = parameter.getNormalisableRange();
        auto value = static_cast<double>(parameter.get());
        if (!finiteDouble(value))
            value = range.start;
        values[i] = juce::jlimit(static_cast<double>(range.start), static_cast<double>(range.end), value);
    }
    return values;
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    const auto validRate = finiteDouble(sampleRate) && sampleRate >= 8000.0 && sampleRate <= 384000.0;
    const auto rate = validRate ? sampleRate : 44100.0;
    engine = std::make_unique<Engine>();
    engine->prepare(rate);
    reset();
}

void PluginProcessor::reset()
{
    if (engine)
        engine->reset(settings());
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto input = layouts.getMainInputChannelSet();
    const auto output = layouts.getMainOutputChannelSet();
    return input == output && (input == juce::AudioChannelSet::mono()
                            || input == juce::AudioChannelSet::stereo());
}

double PluginProcessor::getTailLengthSeconds() const
{
    return tailSeconds;
}

template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& audio)
{
    juce::ScopedNoDenormals noDenormals;
    const auto frames = audio.getNumSamples();
    if (frames <= 0)
        return;

    const auto requiredChannels = juce::jmax(getChannelCountOfBus(true, 0), getChannelCountOfBus(false, 0));
    if (requiredChannels <= 0 || audio.getNumChannels() < requiredChannels)
    {
        audio.clear();
        return;
    }

    for (auto channel = getTotalNumInputChannels(); channel < getTotalNumOutputChannels(); ++channel)
        audio.clear(channel, 0, frames);

    const auto* inputBus = getBus(true, 0);
    const auto* outputBus = getBus(false, 0);
    if (!engine || inputBus == nullptr || outputBus == nullptr
        || !inputBus->isEnabled() || !outputBus->isEnabled())
    {
        audio.clear();
        return;
    }

    auto main = getBusBuffer(audio, false, 0);
    const auto numChannels = main.getNumChannels();
    if (numChannels <= 0 || numChannels > 2)
    {
        audio.clear();
        return;
    }

    auto& engineRef = *engine;
    engineRef.setTargets(settings());
    auto* left = main.getWritePointer(0);
    auto* right = numChannels > 1 ? main.getWritePointer(1) : nullptr;

    for (int sample = 0; sample < frames; ++sample)
    {
        Values values {};
        engineRef.advance(values);
        const auto dryLeft = bounded(static_cast<double>(left[sample]));
        const auto dryRight = right != nullptr ? bounded(static_cast<double>(right[sample])) : dryLeft;
        double outLeft = 0.0, outRight = 0.0;
        engineRef.process(dryLeft, dryRight, numChannels, values, outLeft, outRight);
        left[sample] = safetyGuard<T>(outLeft);
        if (right != nullptr)
            right[sample] = safetyGuard<T>(outRight);
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&)
{
    render(audio);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& audio, juce::MidiBuffer&)
{
    render(audio);
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new BasePluginEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    juce::XmlElement xml("halftrack");
    for (auto* parameter : params)
        xml.setAttribute(parameter->paramID, static_cast<double>(parameter->getValue()));
    copyXmlToBinary(xml, destination);
}

void PluginProcessor::setStateInformation(const void* data, int bytes)
{
    if (data == nullptr || bytes <= 0)
        return;

    const auto xml = getXmlFromBinary(data, bytes);
    if (!xml || !xml->hasTagName("halftrack"))
        return;

    for (auto* parameter : params)
    {
        if (!xml->hasAttribute(parameter->paramID))
            continue;
        const auto value = xml->getDoubleAttribute(parameter->paramID);
        if (!finiteDouble(value))
            continue;
        parameter->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
