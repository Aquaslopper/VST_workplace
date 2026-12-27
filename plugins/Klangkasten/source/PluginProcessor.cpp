#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>

namespace
{
using Group = juce::AudioProcessorParameterGroup;

constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kNeg60dB = 6.907755278982137052; // ln(1000): -60 dB in `ring` seconds
constexpr double kDcBlockHz = 15.0;
constexpr double kFeedbackSoftCeiling = 0.45;
constexpr double kOutputSoftCeiling = 0.5;
constexpr double kInjectionGain = 4.0;
constexpr double kWetDivisor = 4.0;
constexpr double kMaxLoopGain = 0.995;
constexpr double kStateLimit = 2.0;
constexpr double kFallbackSampleRate = 44100.0;

constexpr std::array<double, 8> kPanPositions { -0.8, -0.3, 0.35, 0.85, -0.55, 0.0, 0.6, -0.15 };
constexpr std::array<double, 8> kDetuneCents { -6.0, -2.0, 3.0, 7.0, -4.0, 0.0, 5.0, -3.0 };

const juce::StringArray kChordChoices { "Octaves", "Fifths", "Major", "Minor", "Harmonics", "Cluster" };

std::array<std::array<double, 8>, 6> makeChordRatios()
{
    std::array<std::array<double, 8>, 6> ratios {};
    const auto fromSemitones = [&ratios](size_t index, const std::array<int, 8>& semitones)
    {
        for (size_t i = 0; i < semitones.size(); ++i)
            ratios[index][i] = std::exp2(static_cast<double>(semitones[i]) / 12.0);
    };
    fromSemitones(0, { 0, 12, 12, 24, 24, 36, 36, 48 });   // Octaves
    fromSemitones(1, { 0, 7, 12, 19, 24, 31, 36, 43 });    // Fifths
    fromSemitones(2, { 0, 4, 7, 12, 16, 19, 24, 28 });     // Major
    fromSemitones(3, { 0, 3, 7, 12, 15, 19, 24, 27 });     // Minor
    for (size_t i = 0; i < 8; ++i)
        ratios[4][i] = static_cast<double>(i + 1);          // Harmonics: exact 1..8
    fromSemitones(5, { 0, 1, 2, 3, 4, 5, 6, 7 });          // Cluster
    return ratios;
}

const std::array<std::array<double, 8>, 6> kChordRatios = makeChordRatios();

bool finiteValue(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

double sanitizeClamp(double x, double limit) noexcept
{
    return finiteValue(x) ? juce::jlimit(-limit, limit, x) : 0.0;
}

double sanitizeValue(double x, double fallback) noexcept
{
    return finiteValue(x) ? x : fallback;
}

double readValue(const juce::AudioParameterFloat& param) noexcept
{
    const double value = static_cast<double>(param.get());
    const auto& range = param.getNormalisableRange();
    return finiteValue(value) ? juce::jlimit(static_cast<double>(range.start),
                                              static_cast<double>(range.end), value)
                              : static_cast<double>(range.start);
}

int readChoiceIndex(const juce::AudioParameterChoice& param, int count) noexcept
{
    return juce::jlimit(0, count - 1, param.getIndex());
}

double validSampleRate(double sr) noexcept
{
    return finiteValue(sr) && sr >= 1000.0 && sr <= 1000000.0 ? sr : kFallbackSampleRate;
}

juce::NormalisableRange<float> skewedRange(float start, float end, float centre)
{
    juce::NormalisableRange<float> range (start, end);
    range.setSkewForCentre(centre);
    return range;
}

juce::AudioParameterFloatAttributes hzAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("Hz")
        .withStringFromValueFunction([](float v, int)
        {
            return v >= 1000.0f ? juce::String(v / 1000.0f, 2) + " kHz"
                                : juce::String(juce::roundToInt(v)) + " Hz";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.getFloatValue() * (text.containsIgnoreCase("kHz") ? 1000.0f : 1.0f);
        });
}

juce::AudioParameterFloatAttributes secondsAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("s")
        .withStringFromValueFunction([](float v, int)
        {
            return v >= 1.0f ? juce::String(v, 2) + " s"
                             : juce::String(juce::roundToInt(v * 1000.0f)) + " ms";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.containsIgnoreCase("ms"))
                return trimmed.getFloatValue() / 1000.0f;
            return trimmed.getFloatValue();
        });
}

juce::AudioParameterFloatAttributes centsAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("cents")
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v > 0.0f ? "+" : "") + juce::String(v, 0) + " cents";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.getFloatValue();
        });
}

juce::AudioParameterFloatAttributes decibelAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("dB")
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v > 0.0f ? "+" : "") + juce::String(v, 1) + " dB";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.getFloatValue();
        });
}

juce::AudioParameterFloatAttributes percentAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("%")
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v)) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            return trimmed.endsWithChar('%') ? trimmed.dropLastCharacters(1).trim().getFloatValue()
                                              : trimmed.getFloatValue();
        });
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                     .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto tuning = std::make_unique<Group>("tuning", "Tuning", "|");
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("pitch", 1), "Pitch", skewedRange(40.0f, 1000.0f, 180.0f), 110.0f, hzAttributes());
        pitchParam = param.get();
        tuning->addChild(std::move(param));
    }
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("tune", 1), "Tune",
            juce::NormalisableRange<float>(-100.0f, 100.0f, 1.0f), 0.0f, centsAttributes());
        tuneParam = param.get();
        tuning->addChild(std::move(param));
    }
    {
        auto param = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("chord", 1), "Chord", kChordChoices, 2);
        chordParam = param.get();
        tuning->addChild(std::move(param));
    }
    addParameterGroup(std::move(tuning));

    auto strings = std::make_unique<Group>("strings", "Strings", "|");
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("ring", 1), "Ring", skewedRange(0.05f, 12.0f, 1.2f), 2.5f, secondsAttributes());
        ringParam = param.get();
        strings->addChild(std::move(param));
    }
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("damp", 1), "Damp", skewedRange(200.0f, 16000.0f, 2500.0f), 8000.0f, hzAttributes());
        dampParam = param.get();
        strings->addChild(std::move(param));
    }
    addParameterGroup(std::move(strings));

    auto excite = std::make_unique<Group>("excite", "Excite", "|");
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("input", 1), "Input",
            juce::NormalisableRange<float>(-24.0f, 12.0f, 0.1f), 6.0f, decibelAttributes());
        inputParam = param.get();
        excite->addChild(std::move(param));
    }
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("hp", 1), "HP", skewedRange(20.0f, 2000.0f, 160.0f), 80.0f, hzAttributes());
        hpParam = param.get();
        excite->addChild(std::move(param));
    }
    {
        const auto holdText = juce::AudioParameterBoolAttributes()
            .withStringFromValueFunction([](bool on, int) { return juce::String(on ? "On" : "Off"); })
            .withValueFromStringFunction([](const juce::String& text)
            {
                return text.equalsIgnoreCase("On") || text == "1";
            });
        auto param = std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("hold", 1), "Hold", false, holdText);
        holdParam = param.get();
        excite->addChild(std::move(param));
    }
    addParameterGroup(std::move(excite));

    auto output = std::make_unique<Group>("output", "Output", "|");
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("width", 1), "Width",
            juce::NormalisableRange<float>(0.0f, 200.0f, 1.0f), 100.0f, percentAttributes());
        widthParam = param.get();
        output->addChild(std::move(param));
    }
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("mix", 1), "Mix",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f, percentAttributes());
        mixParam = param.get();
        output->addChild(std::move(param));
    }
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("level", 1), "Level",
            juce::NormalisableRange<float>(-24.0f, 24.0f, 0.1f), 0.0f, decibelAttributes());
        levelParam = param.get();
        output->addChild(std::move(param));
    }
    addParameterGroup(std::move(output));

    for (size_t k = 0; k < detuneFactors.size(); ++k)
        detuneFactors[k] = std::exp2(kDetuneCents[k] / 1200.0);

    pitchSm.setCurrentAndTargetValue(readValue(*pitchParam));
    tuneSm.setCurrentAndTargetValue(readValue(*tuneParam));
    ringSm.setCurrentAndTargetValue(readValue(*ringParam));
    dampSm.setCurrentAndTargetValue(readValue(*dampParam));
    hpSm.setCurrentAndTargetValue(readValue(*hpParam));
    inputSm.setCurrentAndTargetValue(readValue(*inputParam));
    widthSm.setCurrentAndTargetValue(readValue(*widthParam));
    mixSm.setCurrentAndTargetValue(readValue(*mixParam) * 0.01);
    levelSm.setCurrentAndTargetValue(readValue(*levelParam));
    holdSm.setCurrentAndTargetValue(holdParam->get() ? 0.0 : 1.0);

    const int chordIndex = readChoiceIndex(*chordParam, static_cast<int>(kChordRatios.size()));
    for (size_t k = 0; k < logRatioCurrent.size(); ++k)
        logRatioCurrent[k] = std::log(kChordRatios[static_cast<size_t>(chordIndex)][k]);
}

PluginProcessor::~PluginProcessor() = default;

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == layouts.getMainInputChannelSet()
        && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    currentSampleRate = validSampleRate(sampleRate);
    ringCapacity = static_cast<int>(std::ceil(currentSampleRate / 25.0)) + 8;

    for (auto& channelRings : ringBuffers)
        for (auto& ring : channelRings)
        {
            ring.setSize(1, ringCapacity, false, false, false);
            ring.clear();
        }

    reset();
}

void PluginProcessor::reset()
{
    writePos = 0;
    dcPrev = {};
    dcState = {};
    dampState = {};
    exciterPrevX = {};
    exciterPrevOut = {};

    for (auto& channelRings : ringBuffers)
        for (auto& ring : channelRings)
            if (ring.getNumSamples() > 0)
                ring.clear();

    const double sr = validSampleRate(currentSampleRate);
    currentSampleRate = sr;
    dcBlockCoeff = std::exp(-kTwoPi * kDcBlockHz / sr);
    chordRatioStep = 1.0 - std::exp(-1.0 / (0.05 * sr)); // one-pole, 50 ms time constant

    const auto initSmoother = [this](juce::SmoothedValue<double>& smoother, double rampSeconds, double value)
    {
        smoother.reset(currentSampleRate, rampSeconds);
        smoother.setCurrentAndTargetValue(value);
    };

    if (pitchParam != nullptr) initSmoother(pitchSm, 0.03, readValue(*pitchParam));
    if (tuneParam != nullptr) initSmoother(tuneSm, 0.03, readValue(*tuneParam));
    if (ringParam != nullptr) initSmoother(ringSm, 0.05, readValue(*ringParam));
    if (dampParam != nullptr) initSmoother(dampSm, 0.03, readValue(*dampParam));
    if (hpParam != nullptr) initSmoother(hpSm, 0.03, readValue(*hpParam));
    if (inputParam != nullptr) initSmoother(inputSm, 0.02, readValue(*inputParam));
    if (widthParam != nullptr) initSmoother(widthSm, 0.03, readValue(*widthParam));
    if (mixParam != nullptr) initSmoother(mixSm, 0.02, readValue(*mixParam) * 0.01);
    if (levelParam != nullptr) initSmoother(levelSm, 0.02, readValue(*levelParam));
    if (holdParam != nullptr) initSmoother(holdSm, 0.025, holdParam->get() ? 0.0 : 1.0);

    if (chordParam != nullptr)
    {
        const int chordIndex = readChoiceIndex(*chordParam, static_cast<int>(kChordRatios.size()));
        for (size_t k = 0; k < logRatioCurrent.size(); ++k)
            logRatioCurrent[k] = std::log(kChordRatios[static_cast<size_t>(chordIndex)][k]);
    }
}

template <typename SampleType>
void PluginProcessor::render(juce::AudioBuffer<SampleType>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const auto* inputBus = getBus(true, 0);
    const auto* outputBus = getBus(false, 0);
    if (inputBus == nullptr || outputBus == nullptr || !inputBus->isEnabled() || !outputBus->isEnabled())
    {
        buffer.clear();
        return;
    }

    const int totalInputChannels = getTotalNumInputChannels();
    const int totalOutputChannels = getTotalNumOutputChannels();
    for (int ch = totalInputChannels; ch < totalOutputChannels && ch < buffer.getNumChannels(); ++ch)
        buffer.clear(ch, 0, buffer.getNumSamples());

    const int numSamples = buffer.getNumSamples();
    if (numSamples == 0)
        return;

    const int numChannels = juce::jmin(buffer.getNumChannels(), maxChannels);
    if (numChannels <= 0)
        return;
    for (int ch = maxChannels; ch < buffer.getNumChannels(); ++ch)
        buffer.clear(ch, 0, numSamples);

    SampleType* channelData[maxChannels] {};
    for (int ch = 0; ch < numChannels; ++ch)
        channelData[ch] = buffer.getWritePointer(ch);

    // Parameter snapshot once per block; smoothers advance once per sample.
    pitchSm.setTargetValue(readValue(*pitchParam));
    tuneSm.setTargetValue(readValue(*tuneParam));
    ringSm.setTargetValue(readValue(*ringParam));
    dampSm.setTargetValue(readValue(*dampParam));
    hpSm.setTargetValue(readValue(*hpParam));
    inputSm.setTargetValue(readValue(*inputParam));
    widthSm.setTargetValue(readValue(*widthParam));
    mixSm.setTargetValue(readValue(*mixParam) * 0.01);
    levelSm.setTargetValue(readValue(*levelParam));
    holdSm.setTargetValue(holdParam->get() ? 0.0 : 1.0);

    const int chordIndex = readChoiceIndex(*chordParam, static_cast<int>(kChordRatios.size()));
    std::array<double, numStrings> targetLogRatio {};
    for (size_t k = 0; k < targetLogRatio.size(); ++k)
        targetLogRatio[k] = std::log(kChordRatios[static_cast<size_t>(chordIndex)][k]);

    const bool hasRing = ringCapacity >= 4;
    const double sr = currentSampleRate;
    const double foldMax = juce::jmin(12000.0, 0.2 * sr);
    const double maxDelay = hasRing ? static_cast<double>(ringCapacity - 2) : 2.0;
    const double capacityD = static_cast<double>(juce::jmax(1, ringCapacity));

    for (int n = 0; n < numSamples; ++n)
    {
        const double pitchHz = juce::jlimit(40.0, 1000.0, sanitizeValue(pitchSm.getNextValue(), 110.0));
        const double tuneCents = juce::jlimit(-100.0, 100.0, sanitizeValue(tuneSm.getNextValue(), 0.0));
        const double ringSec = juce::jlimit(0.05, 12.0, sanitizeValue(ringSm.getNextValue(), 2.5));
        const double dampHz = juce::jlimit(200.0, 16000.0, sanitizeValue(dampSm.getNextValue(), 8000.0));
        const double hpHz = juce::jlimit(20.0, 2000.0, sanitizeValue(hpSm.getNextValue(), 80.0));
        const double inputDb = juce::jlimit(-24.0, 12.0, sanitizeValue(inputSm.getNextValue(), 6.0));
        const double widthPct = juce::jlimit(0.0, 200.0, sanitizeValue(widthSm.getNextValue(), 100.0));
        const double mix = juce::jlimit(0.0, 1.0, sanitizeValue(mixSm.getNextValue(), 0.5));
        const double levelDb = juce::jlimit(-24.0, 24.0, sanitizeValue(levelSm.getNextValue(), 0.0));
        const double holdGain = juce::jlimit(0.0, 1.0, sanitizeValue(holdSm.getNextValue(), 1.0));

        const double rootHz = pitchHz * std::exp2(tuneCents / 1200.0);
        const double dampCoeff = 1.0 - std::exp(-kTwoPi * dampHz / sr);
        const double hpCoeff = std::exp(-kTwoPi * hpHz / sr);
        const double inputGain = std::pow(10.0, inputDb * 0.05);
        const double levelGain = std::pow(10.0, levelDb * 0.05);
        const double widthFactor = widthPct * 0.01;

        std::array<double, numStrings> delaySamples {};
        std::array<double, numStrings> loopGain {};
        std::array<double, numStrings> injectionGain {};
        std::array<double, numStrings> panLeft {};
        std::array<double, numStrings> panRight {};

        for (int k = 0; k < numStrings; ++k)
        {
            const size_t stringIndex = static_cast<size_t>(k);
            const double ratioDiff = targetLogRatio[stringIndex] - logRatioCurrent[stringIndex];
            logRatioCurrent[stringIndex] += ratioDiff * chordRatioStep;
            if (std::abs(ratioDiff) < 1.0e-12)
                logRatioCurrent[stringIndex] = targetLogRatio[stringIndex];

            double freq = rootHz * std::exp(logRatioCurrent[stringIndex]) * detuneFactors[stringIndex];
            freq = sanitizeValue(freq, rootHz);
            if (freq <= 0.0)
                freq = rootHz;
            for (int fold = 0; fold < 32 && freq > foldMax; ++fold)
                freq *= 0.5;
            for (int fold = 0; fold < 32 && freq < 20.0; ++fold)
                freq *= 2.0;

            // Delay length corrected by the in-loop filters' phase delay at
            // freq, so the comb peaks at freq instead of sharp/flat.
            const double w = kTwoPi * freq / sr;
            const double sinW = std::sin(w);
            const double cosW = std::cos(w);
            const double hpPhase = (juce::MathConstants<double>::pi * 0.5 - w * 0.5)
                - std::atan2(dcBlockCoeff * sinW, 1.0 - dcBlockCoeff * cosW);
            const double lpPhase = -std::atan2((1.0 - dampCoeff) * sinW, 1.0 - (1.0 - dampCoeff) * cosW);
            const double delayLine = sr / freq + (hpPhase + lpPhase) / w;
            delaySamples[stringIndex] = juce::jlimit(2.0, maxDelay, sanitizeValue(delayLine, sr / freq));

            const double g = std::exp(-kNeg60dB / (freq * ringSec));
            loopGain[stringIndex] = juce::jlimit(0.0, kMaxLoopGain, sanitizeValue(g, 0.0));
            injectionGain[stringIndex] = (1.0 - loopGain[stringIndex]) * kInjectionGain;

            const double pan = juce::jlimit(-1.0, 1.0, kPanPositions[stringIndex] * widthFactor);
            const double angle = (pan + 1.0) * (juce::MathConstants<double>::pi * 0.25);
            panLeft[stringIndex] = std::cos(angle);
            panRight[stringIndex] = std::sin(angle);
        }

        double wetLeft = 0.0;
        double wetRight = 0.0;
        std::array<double, maxChannels> dry {};

        for (int ch = 0; ch < numChannels; ++ch)
        {
            const size_t channelIndex = static_cast<size_t>(ch);
            const double x = sanitizeClamp(static_cast<double>(channelData[ch][n]), kStateLimit);
            dry[channelIndex] = x;

            double hpOut = x - exciterPrevX[channelIndex] + hpCoeff * exciterPrevOut[channelIndex];
            hpOut = sanitizeClamp(hpOut, kStateLimit);
            exciterPrevX[channelIndex] = x;
            exciterPrevOut[channelIndex] = hpOut;
            const double excitation = hpOut * inputGain * holdGain;

            if (!hasRing)
                continue;

            for (int k = 0; k < numStrings; ++k)
            {
                const size_t stringIndex = static_cast<size_t>(k);
                auto* ring = ringBuffers[channelIndex][stringIndex].getWritePointer(0);
                if (ring == nullptr)
                    continue;

                double readPos = static_cast<double>(writePos) - delaySamples[stringIndex];
                while (readPos < 0.0)
                    readPos += capacityD;
                while (readPos >= capacityD)
                    readPos -= capacityD;

                int i0 = static_cast<int>(readPos);
                if (i0 < 0)
                    i0 = 0;
                if (i0 >= ringCapacity)
                    i0 = ringCapacity - 1;
                const int i1 = i0 + 1 < ringCapacity ? i0 + 1 : 0;
                const double frac = juce::jlimit(0.0, 1.0, readPos - static_cast<double>(i0));
                const double delayedRaw = ring[i0] * (1.0 - frac) + ring[i1] * frac;
                const double delayed = sanitizeClamp(delayedRaw, kStateLimit);

                double dcOut = delayed - dcPrev[channelIndex][stringIndex]
                    + dcBlockCoeff * dcState[channelIndex][stringIndex];
                dcOut = sanitizeClamp(dcOut, kStateLimit);
                dcPrev[channelIndex][stringIndex] = delayed;
                dcState[channelIndex][stringIndex] = dcOut;

                double lpOut = dampState[channelIndex][stringIndex]
                    + dampCoeff * (dcOut - dampState[channelIndex][stringIndex]);
                lpOut = sanitizeClamp(lpOut, kStateLimit);
                dampState[channelIndex][stringIndex] = lpOut;

                const double feedbackProduct = lpOut * loopGain[stringIndex];
                const double feedbackSoft = kFeedbackSoftCeiling
                    * std::tanh(feedbackProduct / kFeedbackSoftCeiling);
                const double writeValue = sanitizeClamp(excitation * injectionGain[stringIndex] + feedbackSoft,
                                                        kStateLimit);
                ring[writePos] = writeValue;

                const double combOut = kOutputSoftCeiling * std::tanh(lpOut / kOutputSoftCeiling);
                wetLeft += combOut * panLeft[stringIndex];
                wetRight += combOut * panRight[stringIndex];
            }
        }

        const double wetL = wetLeft / kWetDivisor;
        const double wetR = wetRight / kWetDivisor;

        for (int ch = 0; ch < numChannels; ++ch)
        {
            const double wet = numChannels == 1 ? wetL : (ch == 0 ? wetL : wetR);
            double out = 0.0;
            if (mix == 0.0)
                out = dry[static_cast<size_t>(ch)] * levelGain;
            else if (mix == 1.0)
                out = wet * levelGain;
            else
                out = (dry[static_cast<size_t>(ch)] * (1.0 - mix) + wet * mix) * levelGain;
            channelData[ch][n] = static_cast<SampleType>(sanitizeClamp(out, kStateLimit));
        }

        if (hasRing && ++writePos >= ringCapacity)
            writePos = 0;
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
    std::vector<BasePluginEditor::SwitchSpec> switches;
    switches.push_back({ "hold", BasePluginEditor::Type::Toggle });
    return new BasePluginEditor(*this, juce::StringArray{}, switches, nullptr);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("klangkasten");
    for (auto* param : getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml.setAttribute(withId->paramID, static_cast<double>(withId->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (!xml || !xml->hasTagName("klangkasten"))
        return;
    for (auto* param : getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param);
        if (withId == nullptr || !xml->hasAttribute(withId->paramID))
            continue;
        const double value = xml->getDoubleAttribute(withId->paramID);
        if (finiteValue(value))
            withId->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
