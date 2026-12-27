#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

namespace
{
using Group = juce::AudioProcessorParameterGroup;

constexpr double kPi = 3.14159265358979323846;
constexpr double kInvSqrt8 = 0.35355339059327376220; // 1/sqrt(numStrings)
constexpr double kInvSqrt2 = 0.70710678118654752440;
constexpr double kLog1000 = 6.90775527898213705205; // for the T60 feedback gain
constexpr double kLoopCeiling = 0.5;                // soft-clipper ceiling inside every loop
constexpr double kMaxFeedback = 0.999;
constexpr double kLowestFreqHz = 65.40639132514966064; // MIDI 36, the lowest fundamental
constexpr std::array<int, 3> kRegisterBases { 36, 48, 60 };
constexpr std::array<std::array<int, 8>, 5> kScaleIntervals {{
    { 0, 2, 4, 5, 7, 9, 11, 12 }, // Major
    { 0, 2, 3, 5, 7, 8, 10, 12 }, // Minor
    { 0, 2, 4, 7, 9, 12, 14, 16 }, // Pentatonic Major
    { 0, 3, 5, 7, 10, 12, 15, 17 }, // Pentatonic Minor
    { 0, 1, 2, 3, 4, 5, 6, 7 } // Chromatic
}};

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

// Explicit magnitude clamp: comparisons are false for NaN, so this also
// catches non-finite state under /fp:fast where isnan() cannot be trusted.
double boundedState(double v) noexcept
{
    return (v >= -100.0 && v <= 100.0) ? v : 0.0;
}

double softClipLoop(double x) noexcept
{
    return kLoopCeiling * std::tanh(x / kLoopCeiling);
}

double safetyClamp(double x) noexcept
{
    if (x > 2.0) return 2.0;
    if (x < -2.0) return -2.0;
    return (x >= -2.0 && x <= 2.0) ? x : 0.0;
}
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    const auto percentAttrs = juce::AudioParameterFloatAttributes()
                                  .withStringFromValueFunction([](float v, int)
                                  {
                                      return juce::String(juce::roundToInt(v)) + "%";
                                  })
                                  .withValueFromStringFunction([](const juce::String& text)
                                  {
                                      const auto trimmed = text.trim();
                                      return trimmed.getFloatValue();
                                  });
    const auto decayAttrs = juce::AudioParameterFloatAttributes()
                                .withStringFromValueFunction([](float v, int)
                                {
                                    if (v >= 1000.0f)
                                        return juce::String(static_cast<double>(v) / 1000.0, 2) + " s";
                                    return juce::String(juce::roundToInt(v)) + " ms";
                                })
                                .withValueFromStringFunction([](const juce::String& text)
                                {
                                    const auto trimmed = text.trim();
                                    if (trimmed.endsWithIgnoreCase("ms"))
                                        return trimmed.dropLastCharacters(2).getFloatValue();
                                    if (trimmed.endsWithIgnoreCase("s"))
                                        return trimmed.dropLastCharacters(1).getFloatValue() * 1000.0f;
                                    return trimmed.getFloatValue();
                                });
    const auto dbAttrs = juce::AudioParameterFloatAttributes()
                             .withStringFromValueFunction([](float v, int)
                             {
                                 return (v > 0.05f ? "+" : "") + juce::String(v, 1) + " dB";
                             })
                             .withValueFromStringFunction([](const juce::String& text)
                             {
                                 return text.trim().getFloatValue();
                             });

    auto tuneGroup = std::make_unique<Group>("tune", "Tune", "|");
    {
        auto rootParam = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("root", 1), "Root",
            juce::StringArray { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }, 0);
        root = rootParam.get();
        tuneGroup->addChild(std::move(rootParam));

        auto scaleParam = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("scale", 1), "Scale",
            juce::StringArray { "Major", "Minor", "Pentatonic Major", "Pentatonic Minor", "Chromatic" }, 2);
        scale = scaleParam.get();
        tuneGroup->addChild(std::move(scaleParam));

        auto registerParam = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("register", 1), "Register",
            juce::StringArray { "Low", "Mid", "High" }, 1);
        registerChoice = registerParam.get();
        tuneGroup->addChild(std::move(registerParam));
    }
    addParameterGroup(std::move(tuneGroup));

    auto ringGroup = std::make_unique<Group>("ring", "Ring", "|");
    {
        juce::NormalisableRange<float> decayRange(100.0f, 8000.0f, 1.0f);
        decayRange.setSkewForCentre(1500.0f);
        auto decayParam = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("decay", 1), "Decay", decayRange, 2000.0f, decayAttrs);
        decay = decayParam.get();
        ringGroup->addChild(std::move(decayParam));

        auto brightParam = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("bright", 1), "Bright",
            juce::NormalisableRange<float>(0.0f, 100.0f), 70.0f, percentAttrs);
        bright = brightParam.get();
        ringGroup->addChild(std::move(brightParam));
    }
    addParameterGroup(std::move(ringGroup));

    auto outGroup = std::make_unique<Group>("output", "Output", "|");
    {
        auto spreadParam = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("spread", 1), "Spread",
            juce::NormalisableRange<float>(0.0f, 200.0f), 100.0f, percentAttrs);
        spread = spreadParam.get();
        outGroup->addChild(std::move(spreadParam));

        auto mixParam = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("mix", 1), "Mix",
            juce::NormalisableRange<float>(0.0f, 100.0f), 50.0f, percentAttrs);
        mix = mixParam.get();
        outGroup->addChild(std::move(mixParam));

        auto levelParam = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("level", 1), "Level",
            juce::NormalisableRange<float>(-24.0f, 24.0f, 0.01f), 0.0f, dbAttrs);
        level = levelParam.get();
        outGroup->addChild(std::move(levelParam));
    }
    addParameterGroup(std::move(outGroup));
}

void PluginProcessor::updateTargets() noexcept
{
    const int rootIndex = juce::jlimit(0, 11, root->getIndex());
    const int scaleIndex = juce::jlimit(0, 4, scale->getIndex());
    const int registerIndex = juce::jlimit(0, 2, registerChoice->getIndex());
    const int baseMidi = kRegisterBases[static_cast<size_t>(registerIndex)] + rootIndex;
    const auto& intervals = kScaleIntervals[static_cast<size_t>(scaleIndex)];
    const double maxFreq = currentSampleRate * 0.25;
    for (size_t i = 0; i < numStrings; ++i)
    {
        const double midi = static_cast<double>(baseMidi + intervals[i]);
        double freq = 440.0 * std::exp2((midi - 69.0) / 12.0);
        freq = juce::jlimit(30.0, maxFreq > 30.0 ? maxFreq : 30.0, freq);
        targetFreqs[i] = freq;
        const double delay = currentSampleRate / freq;
        targetDelays[i] = maxDelaySamples > 2.0
                              ? juce::jlimit(1.0, maxDelaySamples - 1.0, delay)
                              : 1.0;
    }
}

void PluginProcessor::snapSmoothedToParameters() noexcept
{
    smoothedDecaySec = readValue(*decay) / 1000.0;
    smoothedBrightPct = readValue(*bright);
    smoothedSpread = readValue(*spread) / 100.0;
    smoothedMix = readValue(*mix) / 100.0;
    smoothedLevelGain = std::pow(10.0, readValue(*level) / 20.0);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = finiteValue(sampleRate) && sampleRate > 0.0 ? sampleRate : 44100.0;
    delayGlideCoef = 1.0 - std::exp(-2.0 * kPi * 20.0 / currentSampleRate);
    dcCoef = 1.0 - std::exp(-2.0 * kPi * 15.0 / currentSampleRate);
    maxDelaySamples = std::ceil(currentSampleRate / kLowestFreqHz) + 16.0;

    strings.setMaximumDelayInSamples(static_cast<int>(maxDelaySamples));
    const juce::dsp::ProcessSpec spec { currentSampleRate,
                                        static_cast<juce::uint32>(juce::jmax(1, samplesPerBlock)),
                                        static_cast<juce::uint32>(numStrings * maxChannels) };
    strings.prepare(spec);
    reset();
}

void PluginProcessor::reset()
{
    strings.reset();
    for (auto& row : dcState) row.fill(0.0);
    for (auto& row : dampState) row.fill(0.0);
    updateTargets();
    currentDelays = targetDelays;
    snapSmoothedToParameters();
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == layouts.getMainInputChannelSet()
        && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
}

template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const auto* inBus = getBus(true, 0);
    const auto* outBus = getBus(false, 0);
    if (inBus == nullptr || outBus == nullptr || !inBus->isEnabled() || !outBus->isEnabled())
    {
        buffer.clear();
        return;
    }

    const int numSamples = buffer.getNumSamples();
    if (numSamples == 0)
        return;

    const int numChannels = std::min({ buffer.getNumChannels(),
                                       inBus->getNumberOfChannels(),
                                       outBus->getNumberOfChannels(),
                                       static_cast<int>(maxChannels) });
    for (int ch = numChannels; ch < buffer.getNumChannels(); ++ch)
        buffer.clear(ch, 0, numSamples);
    if (numChannels == 0)
        return;

    T* channelPtrs[maxChannels] = {};
    for (int ch = 0; ch < numChannels; ++ch)
        channelPtrs[ch] = buffer.getWritePointer(ch);

    if (maxDelaySamples <= 2.0)
    {
        for (int ch = 0; ch < numChannels; ++ch)
            for (int n = 0; n < numSamples; ++n)
                channelPtrs[ch][n] = static_cast<T>(safetyClamp(static_cast<double>(channelPtrs[ch][n])));
        return;
    }

    updateTargets();

    const double targetDecaySec = juce::jlimit(0.1, 8.0, readValue(*decay) / 1000.0);
    const double targetBrightPct = readValue(*bright);
    const double targetSpread = readValue(*spread) / 100.0;
    const double targetMix = readValue(*mix) / 100.0;
    const double targetLevelGain = std::pow(10.0, readValue(*level) / 20.0);
    const double invSamples = 1.0 / static_cast<double>(numSamples);
    const double incDecay = (targetDecaySec - smoothedDecaySec) * invSamples;
    const double incBright = (targetBrightPct - smoothedBrightPct) * invSamples;
    const double incSpread = (targetSpread - smoothedSpread) * invSamples;
    const double incMix = (targetMix - smoothedMix) * invSamples;
    const double incLevel = (targetLevelGain - smoothedLevelGain) * invSamples;

    std::array<double, numStrings> feedback {};
    for (size_t i = 0; i < numStrings; ++i)
    {
        const double freq = targetFreqs[i];
        feedback[i] = freq > 0.0
                          ? juce::jlimit(0.0, kMaxFeedback,
                                         std::exp(-kLog1000 / (freq * smoothedDecaySec)))
                          : 0.0;
    }

    double panGains[maxChannels][numStrings] = {};
    for (size_t i = 0; i < numStrings; ++i)
    {
        if (numChannels == 1)
        {
            panGains[0][i] = kInvSqrt2;
        }
        else
        {
            const double frac = numStrings > 1 ? static_cast<double>(i) / static_cast<double>(numStrings - 1) : 0.5;
            const double pan = juce::jlimit(-1.0, 1.0, smoothedSpread * (2.0 * frac - 1.0));
            const double angle = (pan + 1.0) * kPi * 0.25;
            panGains[0][i] = std::cos(angle);
            panGains[1][i] = std::sin(angle);
        }
    }

    for (int n = 0; n < numSamples; ++n)
    {
        smoothedDecaySec += incDecay;
        smoothedBrightPct += incBright;
        smoothedSpread += incSpread;
        smoothedMix += incMix;
        smoothedLevelGain += incLevel;

        for (size_t i = 0; i < numStrings; ++i)
        {
            const double diff = targetDelays[i] - currentDelays[i];
            currentDelays[i] = std::abs(diff) < 1.0e-4 ? targetDelays[i]
                                                       : currentDelays[i] + diff * delayGlideCoef;
        }

        const double brightFrac = juce::jlimit(0.0, 1.0, smoothedBrightPct / 100.0);
        const double brightCoef = 0.02 + 0.98 * brightFrac * brightFrac;
        const double dryGain = 1.0 - smoothedMix;
        const double wetGain = smoothedMix * smoothedLevelGain * kInvSqrt8;

        for (int ch = 0; ch < numChannels; ++ch)
        {
            double x = static_cast<double>(channelPtrs[ch][n]);
            if (!finiteValue(x))
            {
                dcState[static_cast<size_t>(ch)].fill(0.0);
                dampState[static_cast<size_t>(ch)].fill(0.0);
                x = 0.0;
            }
            else
            {
                x = juce::jlimit(-4.0, 4.0, x);
            }

            double wet = 0.0;
            for (size_t i = 0; i < numStrings; ++i)
            {
                const int line = static_cast<int>(static_cast<size_t>(ch) * numStrings + i);
                double delayed = strings.popSample(line, currentDelays[i]);
                if (!(delayed >= -100.0 && delayed <= 100.0))
                {
                    delayed = 0.0;
                    dcState[static_cast<size_t>(ch)][i] = 0.0;
                    dampState[static_cast<size_t>(ch)][i] = 0.0;
                }

                double& dc = dcState[static_cast<size_t>(ch)][i];
                dc = boundedState(dc + dcCoef * (delayed - dc));
                const double blocked = delayed - dc;

                double& damp = dampState[static_cast<size_t>(ch)][i];
                damp = boundedState(damp + brightCoef * (blocked - damp));

                const double looped = softClipLoop(damp * feedback[i]);
                strings.pushSample(line, x + looped);
                wet += damp * panGains[ch][i];
            }

            const double out = x * dryGain + wet * wetGain;
            channelPtrs[ch][n] = static_cast<T>(safetyClamp(out));
        }
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    render(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer&)
{
    render(buffer);
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new BasePluginEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("ghostharp");
    for (auto* param : getParameters())
        if (auto* p = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml.setAttribute(p->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (!xml || !xml->hasTagName("ghostharp"))
        return;
    for (auto* param : getParameters())
    {
        auto* p = dynamic_cast<juce::AudioProcessorParameterWithID*>(param);
        if (p == nullptr || !xml->hasAttribute(p->paramID))
            continue;
        const double value = xml->getDoubleAttribute(p->paramID);
        if (finiteValue(value))
            p->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
