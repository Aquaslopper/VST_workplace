#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kFallbackBpm = 120.0;
constexpr double kMinBpm = 24.0;
constexpr double kMaxBpm = 999.0;

const juce::StringArray kTactChoices {
    "1/16", "1/16D", "1/8T", "1/8", "1/8D", "1/4T",
    "1/4", "1/4D", "1/2T", "1/2", "1/2D", "1/1"
};

constexpr std::array<double, 12> kTactBeats {
    0.25,           // 1/16
    0.375,          // 1/16D
    1.0 / 3.0,      // 1/8T
    0.5,            // 1/8
    0.75,           // 1/8D
    2.0 / 3.0,      // 1/4T
    1.0,            // 1/4
    1.5,            // 1/4D
    4.0 / 3.0,      // 1/2T
    2.0,            // 1/2
    3.0,            // 1/2D
    4.0             // 1/1
};
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    const auto freqRange = juce::NormalisableRange<float>(20.0f, 20000.0f, 0.0f, 0.25f);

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

    const auto freqAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            if (v >= 1000.0f)
                return juce::String(v / 1000.0f, 1) + " kHz";
            return juce::String(juce::roundToInt(v)) + " Hz";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithIgnoreCase("kHz"))
                return trimmed.dropLastCharacters(3).trim().getFloatValue() * 1000.0f;
            return trimmed.getFloatValue();
        });

    for (int t = 0; t < numTaps; ++t)
    {
        const auto idx = static_cast<size_t>(t);
        const auto num = juce::String(t + 1);

        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "delay" + num, "Delay " + num, "|");

        auto vol = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("vol" + num, 1), "Delay " + num + " Vol",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.0f, pctAttrs);
        auto tact = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("tact" + num, 1), "Delay " + num + " Tact", kTactChoices, 6);
        auto lp = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("lp" + num, 1), "Delay " + num + " Lowpass", freqRange, 20000.0f, freqAttrs);
        auto hp = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("hp" + num, 1), "Delay " + num + " Highpass", freqRange, 20.0f, freqAttrs);
        auto fb = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("fb" + num, 1), "Delay " + num + " Feedback",
            juce::NormalisableRange<float>(0.0f, 0.95f, 0.0f), 0.0f, pctAttrs);

        volParams[idx] = vol.get();
        tactParams[idx] = tact.get();
        lpParams[idx] = lp.get();
        hpParams[idx] = hp.get();
        fbParams[idx] = fb.get();

        group->addChild(std::move(vol));
        group->addChild(std::move(tact));
        group->addChild(std::move(lp));
        group->addChild(std::move(hp));
        group->addChild(std::move(fb));
        addParameterGroup(std::move(group));
    }

    resetDelayState();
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
    return maxDelaySeconds;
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

void PluginProcessor::resetDelayState()
{
    for (int t = 0; t < numTaps; ++t)
    {
        delayBuffers[t].clear();
        lpState[t].fill(0.0);
        hpState[t].fill(0.0);
        volA[t] = static_cast<double>(volParams[t]->get());
        fbA[t] = static_cast<double>(fbParams[t]->get());
        currentDelaySamples[t] = 1.0;
    }

    writePos = 0;
    delayInitialized = false;
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);

    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    delaySmoothCoef = 1.0 - std::exp(-1.0 / (0.025 * currentSampleRate));
    bufferSize = std::max(4, static_cast<int>(std::ceil(maxDelaySeconds * currentSampleRate)) + 4);

    for (int t = 0; t < numTaps; ++t)
        delayBuffers[t].setSize(maxChannels, bufferSize, false, true, false);

    resetDelayState();
}

void PluginProcessor::releaseResources()
{
    resetDelayState();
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

template <typename SampleType>
void PluginProcessor::processAudio(juce::AudioBuffer<SampleType>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (numSamples <= 0 || bufferSize < 4)
        return;

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const int numChannels = juce::jmin(maxChannels, juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels()));

    if (numChannels <= 0)
        return;

    double bpm = kFallbackBpm;
    if (auto* playHead = getPlayHead())
    {
        if (const auto pos = playHead->getPosition())
        {
            if (const auto hostBpm = pos->getBpm())
            {
                if (*hostBpm > 0.0)
                    bpm = std::clamp(*hostBpm, kMinBpm, kMaxBpm);
            }
        }
    }

    const double secondsPerBeat = 60.0 / bpm;
    const double maxDelaySamples = static_cast<double>(bufferSize - 2);
    const double bufferSizeDouble = static_cast<double>(bufferSize);
    const double maxCutoff = 0.45 * currentSampleRate;

    std::array<double, numTaps> targetDelaySamples {};
    std::array<double, numTaps> volB {};
    std::array<double, numTaps> fbB {};
    std::array<double, numTaps> lpCoef {};
    std::array<double, numTaps> hpCoef {};
    std::array<bool, numTaps> lpBypass {};
    std::array<bool, numTaps> hpBypass {};

    for (int t = 0; t < numTaps; ++t)
    {
        const int tactIdx = std::clamp(tactParams[t]->getIndex(), 0, static_cast<int>(kTactBeats.size()) - 1);
        const double rawSamples = kTactBeats[static_cast<size_t>(tactIdx)] * secondsPerBeat * currentSampleRate;
        targetDelaySamples[t] = std::clamp(rawSamples, 1.0, maxDelaySamples);

        if (!delayInitialized)
            currentDelaySamples[t] = targetDelaySamples[t];

        volB[t] = static_cast<double>(volParams[t]->get());
        fbB[t] = static_cast<double>(fbParams[t]->get());

        const double lpFreq = static_cast<double>(lpParams[t]->get());
        lpBypass[t] = (lpFreq >= 19900.0);
        if (!lpBypass[t])
        {
            const double clampedLp = std::min(lpFreq, maxCutoff);
            lpCoef[t] = 1.0 - std::exp(-kTwoPi * clampedLp / currentSampleRate);
        }

        const double hpFreq = static_cast<double>(hpParams[t]->get());
        hpBypass[t] = (hpFreq <= 20.5);
        if (!hpBypass[t])
        {
            const double clampedHp = std::min(hpFreq, maxCutoff);
            hpCoef[t] = 1.0 - std::exp(-kTwoPi * clampedHp / currentSampleRate);
        }
    }
    delayInitialized = true;

    std::array<const SampleType*, maxChannels> inPtrs {};
    std::array<SampleType*, maxChannels> outPtrs {};
    for (int ch = 0; ch < numChannels; ++ch)
    {
        inPtrs[static_cast<size_t>(ch)] = mainInput.getReadPointer(ch);
        outPtrs[static_cast<size_t>(ch)] = mainOutput.getWritePointer(ch);
    }

    std::array<std::array<double*, maxChannels>, numTaps> delayPtrs {};
    for (int t = 0; t < numTaps; ++t)
    {
        for (int ch = 0; ch < numChannels; ++ch)
            delayPtrs[t][static_cast<size_t>(ch)] = delayBuffers[t].getWritePointer(ch);
    }

    const double invNumSamples = 1.0 / static_cast<double>(numSamples);

    for (int i = 0; i < numSamples; ++i)
    {
        const double ramp = static_cast<double>(i + 1) * invNumSamples;

        std::array<int, numTaps> idx0 {};
        std::array<int, numTaps> idx1 {};
        std::array<double, numTaps> frac {};
        std::array<double, numTaps> vol {};
        std::array<double, numTaps> fb {};

        for (int t = 0; t < numTaps; ++t)
        {
            const double diff = targetDelaySamples[t] - currentDelaySamples[t];
            if (std::abs(diff) < 0.001)
                currentDelaySamples[t] = targetDelaySamples[t];
            else
                currentDelaySamples[t] += diff * delaySmoothCoef;

            double readPos = static_cast<double>(writePos) - currentDelaySamples[t];
            if (readPos < 0.0)
                readPos += bufferSizeDouble;

            const int p0 = static_cast<int>(readPos);
            int p1 = p0 + 1;
            if (p1 >= bufferSize)
                p1 = 0;

            idx0[t] = p0;
            idx1[t] = p1;
            frac[t] = readPos - static_cast<double>(p0);

            vol[t] = volA[t] + (volB[t] - volA[t]) * ramp;
            fb[t] = fbA[t] + (fbB[t] - fbA[t]) * ramp;
        }

        for (int ch = 0; ch < numChannels; ++ch)
        {
            const size_t chIdx = static_cast<size_t>(ch);
            const double dry = static_cast<double>(inPtrs[chIdx][i]);
            double wetSum = 0.0;

            for (int t = 0; t < numTaps; ++t)
            {
                double* buf = delayPtrs[t][chIdx];
                const double s0 = buf[idx0[t]];
                const double s1 = buf[idx1[t]];
                double delayed = s0 + frac[t] * (s1 - s0);

                if (!lpBypass[t])
                {
                    lpState[t][chIdx] += lpCoef[t] * (delayed - lpState[t][chIdx]);
                    delayed = lpState[t][chIdx];
                }
                else
                {
                    lpState[t][chIdx] = delayed;
                }

                if (!hpBypass[t])
                {
                    hpState[t][chIdx] += hpCoef[t] * (delayed - hpState[t][chIdx]);
                    delayed -= hpState[t][chIdx];
                }
                else
                {
                    hpState[t][chIdx] = 0.0;
                }

                buf[writePos] = dry + delayed * fb[t];
                wetSum += delayed * vol[t];
            }

            outPtrs[chIdx][i] = static_cast<SampleType>(dry + wetSum);
        }

        if (++writePos >= bufferSize)
            writePos = 0;
    }

    for (int t = 0; t < numTaps; ++t)
    {
        volA[t] = volB[t];
        fbA[t] = fbB[t];
    }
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
    auto xml = std::make_unique<juce::XmlElement>("fourdelayer");
    for (auto* param : getParameters())
    {
        if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml->setAttribute(paramWithId->paramID, static_cast<double>(param->getValue()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("fourdelayer"))
    {
        for (auto* param : getParameters())
        {
            if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            {
                if (xmlState->hasAttribute(paramWithId->paramID))
                {
                    const float val = static_cast<float>(xmlState->getDoubleAttribute(paramWithId->paramID));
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
