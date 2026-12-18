#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <type_traits>

namespace
{
using Group = juce::AudioProcessorParameterGroup;
constexpr double kTwoPi = 6.28318530717958647692;

float readParameter(const juce::AudioParameterFloat* parameter, float fallback) noexcept
{
    if (parameter == nullptr)
        return fallback;
    const float value = parameter->get();
    return value >= -100000.0f && value <= 100000.0f ? value : fallback;
}

double onePole(double milliseconds, double sampleRate) noexcept
{
    const double time = juce::jmax(0.0001, milliseconds * 0.001);
    return 1.0 - std::exp(-1.0 / (time * sampleRate));
}

uint32_t xorshift32(uint32_t& state) noexcept
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

template <typename Sample>
Sample outputGuard(double sample, uint32_t& seed) noexcept
{
    // Explicit magnitude guard also clears NaN/Inf without relying on isfinite under /fp:fast.
    if (!(sample >= -100.0 && sample <= 100.0))
        sample = 0.0;

    const double noise = (static_cast<double>(xorshift32(seed)) / 4294967295.0) - 0.5;
    if constexpr (std::is_same_v<Sample, float>)
        sample += noise * 1.0e-8;
    else
        sample += noise * 1.0e-16;

    if (!(sample >= -100.0 && sample <= 100.0))
        sample = 0.0;
    return static_cast<Sample>(juce::jlimit(-2.0, 2.0, sample));
}

juce::AudioParameterFloatAttributes percentText()
{
    return juce::AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int)
    {
        return juce::String(v, 0) + "%";
    });
}

juce::AudioParameterFloatAttributes timeText()
{
    return juce::AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int)
    {
        return juce::String(v, 0) + " ms";
    });
}

juce::AudioParameterFloatAttributes frequencyText()
{
    return juce::AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int)
    {
        return juce::String(v, 0) + " Hz";
    });
}
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto pulseGroup = std::make_unique<Group>("pulse", "Pulse", "|");
    auto mode = std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("mode", 1), "Mode",
        juce::StringArray { "Pulse", "Lo-Fi", "Glass", "Tape" }, 0);
    modeParameter = mode.get();
    pulseGroup->addChild(std::move(mode));

    auto pulse = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("pulse", 1), "Pulse",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 45.0f, percentText());
    pulseParameter = pulse.get();
    pulseGroup->addChild(std::move(pulse));

    auto mix = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("mix", 1), "Mix",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 100.0f, percentText());
    mixParameter = mix.get();
    pulseGroup->addChild(std::move(mix));

    auto characterGroup = std::make_unique<Group>("character", "Character", "|");
    juce::NormalisableRange<float> bodyRange(45.0f, 180.0f);
    bodyRange.setSkewForCentre(88.0f);
    auto body = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("body", 1), "Body", bodyRange, 90.0f, frequencyText());
    bodyParameter = body.get();
    characterGroup->addChild(std::move(body));

    juce::NormalisableRange<float> gapRange(35.0f, 180.0f);
    gapRange.setSkewForCentre(75.0f);
    auto gap = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("gap", 1), "Gap", gapRange, 72.0f, timeText());
    gapParameter = gap.get();
    characterGroup->addChild(std::move(gap));

    juce::NormalisableRange<float> decayRange(60.0f, 700.0f);
    decayRange.setSkewForCentre(220.0f);
    auto decay = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("decay", 1), "Decay", decayRange, 260.0f, timeText());
    decayParameter = decay.get();
    characterGroup->addChild(std::move(decay));

    addParameterGroup(std::move(pulseGroup));
    addParameterGroup(std::move(characterGroup));
}

const juce::String PluginProcessor::getName() const
{
    return JucePlugin_Name;
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    const double safeRate = sampleRate > 0.0 && sampleRate <= 768000.0 ? sampleRate : 44100.0;
    const double overallscale = safeRate / 44100.0;
    currentSampleRate = 44100.0 * overallscale;
    const double nyquistSafe = currentSampleRate * 0.45;
    juce::ignoreUnused(nyquistSafe);

    fastCoefficient = onePole(3.0, currentSampleRate);
    slowCoefficient = onePole(90.0, currentSampleRate);
    lowCoefficient = 1.0 - std::exp(-kTwoPi * juce::jmin(900.0, currentSampleRate * 0.45) / currentSampleRate);
    featureCoefficient = onePole(6.0, currentSampleRate);

    pulseSmooth.reset(currentSampleRate, 0.02);
    bodySmooth.reset(currentSampleRate, 0.02);
    gapSmooth.reset(currentSampleRate, 0.02);
    decaySmooth.reset(currentSampleRate, 0.02);
    mixSmooth.reset(currentSampleRate, 0.02);
    pulseSmooth.setCurrentAndTargetValue(readParameter(pulseParameter, 45.0f));
    bodySmooth.setCurrentAndTargetValue(readParameter(bodyParameter, 90.0f));
    gapSmooth.setCurrentAndTargetValue(readParameter(gapParameter, 72.0f));
    decaySmooth.setCurrentAndTargetValue(readParameter(decayParameter, 260.0f));
    mixSmooth.setCurrentAndTargetValue(readParameter(mixParameter, 100.0f));
    reset();
}

void PluginProcessor::releaseResources()
{
    reset();
}

void PluginProcessor::reset()
{
    voices.fill({});
    fastEnvelope = 0.0;
    slowEnvelope = 0.0;
    detectorLow = 0.0;
    bodyEnergy = 0.0;
    airEnergy = 0.0;
    retriggerWait = 0;
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto output = layouts.getMainOutputChannelSet();
    return output == layouts.getMainInputChannelSet()
        && (output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo());
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;
    render(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;
    render(buffer);
}

void PluginProcessor::triggerVoice(PulseVoice& voice, int mode, double strength, double brightness,
                                   double bodyHz, double decayMs, double gapMs) noexcept
{
    const double character = 0.82 + 0.90 * juce::jlimit(0.0, 1.0, brightness);
    double frequencyA = bodyHz * character;
    double ratio = 1.55 + 0.25 * brightness;
    double decayScale = 1.0;

    if (mode == 1) // Lo-Fi: the same hit-derived note, stepped and quantized below.
    {
        frequencyA *= 1.22;
        ratio = 1.92;
        decayScale = 0.82;
    }
    else if (mode == 2) // Glass: high, inharmonic partials with a longer, bell-like ring.
    {
        frequencyA *= 3.2 + 2.0 * brightness;
        ratio = 2.37 + 0.36 * brightness;
        decayScale = 1.28;
    }
    else if (mode == 3) // Tape: a warm, slightly unstable low body.
    {
        frequencyA *= 0.86;
        ratio = 1.48;
        decayScale = 1.08;
    }

    const double maxFrequency = currentSampleRate * 0.45;
    voice.frequencyA = juce::jlimit(25.0, maxFrequency, frequencyA);
    voice.frequencyB = juce::jlimit(35.0, maxFrequency, frequencyA * ratio);
    const double lifetime = juce::jlimit(0.06, 0.70, decayMs * 0.001 * decayScale);
    voice.decay = std::exp(-6.90775527898 / (lifetime * currentSampleRate));
    voice.amplitudeA = juce::jlimit(0.0, 1.0, strength) * 0.58;
    voice.amplitudeB = juce::jlimit(0.0, 1.0, strength) * 0.32;
    voice.pendingAmplitude = juce::jlimit(0.0, 1.0, strength) * 0.52;
    voice.pendingSamples = juce::jmax(1, juce::roundToInt(gapMs * 0.001 * currentSampleRate));
    voice.phaseA = 0.0;
    voice.phaseB = 0.0;
    voice.wowPhase = 0.0;
    voice.holdSamples = mode == 1 ? juce::jmax(1, juce::roundToInt(currentSampleRate / 11025.0)) : 1;
    voice.holdCounter = 0;
    voice.heldSample = 0.0;
    voice.mode = mode;
    voice.active = true;
}

template <typename Sample>
void PluginProcessor::render(juce::AudioBuffer<Sample>& buffer) noexcept
{
    const int totalInputs = getTotalNumInputChannels();
    const int totalOutputs = getTotalNumOutputChannels();
    const int numSamples = buffer.getNumSamples();

    for (int channel = totalInputs; channel < totalOutputs; ++channel)
        buffer.clear(channel, 0, numSamples);

    auto* inputBus = getBus(true, 0);
    auto* outputBus = getBus(false, 0);
    if (inputBus == nullptr || outputBus == nullptr || !inputBus->isEnabled() || !outputBus->isEnabled())
        return;

    auto input = getBusBuffer(buffer, true, 0);
    auto output = getBusBuffer(buffer, false, 0);
    const int channels = juce::jmin(input.getNumChannels(), output.getNumChannels());
    if (channels <= 0)
        return;

    const float pulseTarget = juce::jlimit(0.0f, 100.0f, readParameter(pulseParameter, 45.0f));
    const float bodyTarget = juce::jlimit(45.0f, 180.0f, readParameter(bodyParameter, 90.0f));
    const float gapTarget = juce::jlimit(35.0f, 180.0f, readParameter(gapParameter, 72.0f));
    const float decayTarget = juce::jlimit(60.0f, 700.0f, readParameter(decayParameter, 260.0f));
    const float mixTarget = juce::jlimit(0.0f, 100.0f, readParameter(mixParameter, 100.0f));
    pulseSmooth.setTargetValue(pulseTarget);
    bodySmooth.setTargetValue(bodyTarget);
    gapSmooth.setTargetValue(gapTarget);
    decaySmooth.setTargetValue(decayTarget);
    mixSmooth.setTargetValue(mixTarget);
    const int mode = modeParameter != nullptr ? juce::jlimit(0, 3, modeParameter->getIndex()) : 0;

    const int minRetrigger = juce::jmax(1, juce::roundToInt(0.045 * currentSampleRate));
    constexpr double pulseScale = 0.32;

    for (int sampleIndex = 0; sampleIndex < numSamples; ++sampleIndex)
    {
        double inputMono = 0.0;
        double peak = 0.0;
        for (int channel = 0; channel < channels; ++channel)
        {
            double x = static_cast<double>(input.getSample(channel, sampleIndex));
            if (!(x >= -100.0 && x <= 100.0))
                x = 0.0;
            input.setSample(channel, sampleIndex, static_cast<Sample>(x));
            inputMono += x;
            peak = juce::jmax(peak, std::abs(x));
        }
        inputMono /= static_cast<double>(channels);

        detectorLow += lowCoefficient * (inputMono - detectorLow);
        bodyEnergy += featureCoefficient * (std::abs(detectorLow) - bodyEnergy);
        airEnergy += featureCoefficient * (std::abs(inputMono - detectorLow) - airEnergy);
        fastEnvelope += fastCoefficient * (peak - fastEnvelope);
        slowEnvelope += slowCoefficient * (peak - slowEnvelope);

        const double bodyNow = bodySmooth.getNextValue();
        const double gapNow = gapSmooth.getNextValue();
        const double decayNow = decaySmooth.getNextValue();
        if (retriggerWait > 0)
            --retriggerWait;
        else if (fastEnvelope > juce::jmax(0.003, slowEnvelope * 1.65))
        {
            // Use the instantaneous hit level for pulse strength: a one-sample transient
            // should not be attenuated by the slower envelope detector's attack coefficient.
            const double strength = juce::jlimit(0.0, 1.0, peak - slowEnvelope * 1.65);
            const double brightness = airEnergy / (airEnergy + bodyEnergy + 1.0e-9);

            int selected = -1;
            double quietest = 1.0e9;
            for (int i = 0; i < static_cast<int>(voices.size()); ++i)
            {
                const auto& voice = voices[static_cast<size_t>(i)];
                if (!voice.active)
                {
                    selected = i;
                    break;
                }
                const double energy = voice.amplitudeA + voice.amplitudeB + voice.pendingAmplitude;
                if (energy < quietest)
                {
                    quietest = energy;
                    selected = i;
                }
            }
            if (selected >= 0)
                triggerVoice(voices[static_cast<size_t>(selected)], mode, strength, brightness,
                            bodyNow, decayNow, gapNow);
            retriggerWait = minRetrigger;
        }

        double pulse = 0.0;
        for (auto& voice : voices)
        {
            if (!voice.active)
                continue;

            if (voice.pendingSamples > 0 && --voice.pendingSamples == 0)
            {
                voice.amplitudeA = juce::jmin(1.25, voice.amplitudeA + voice.pendingAmplitude * 0.58);
                voice.amplitudeB = juce::jmin(1.25, voice.amplitudeB + voice.pendingAmplitude * 0.34);
                voice.pendingAmplitude = 0.0;
            }

            const double wobble = voice.mode == 3 ? std::sin(voice.wowPhase) * 0.0025 : 0.0;
            const double sampleA = std::sin(voice.phaseA) * voice.amplitudeA;
            const double sampleB = std::sin(voice.phaseB) * voice.amplitudeB;
            double voiceSample = sampleA + sampleB;
            voice.phaseA += kTwoPi * voice.frequencyA * (1.0 + wobble) / currentSampleRate;
            voice.phaseB += kTwoPi * voice.frequencyB * (1.0 + wobble) / currentSampleRate;
            voice.wowPhase += kTwoPi * 0.55 / currentSampleRate;
            if (voice.phaseA >= kTwoPi) voice.phaseA -= kTwoPi;
            if (voice.phaseB >= kTwoPi) voice.phaseB -= kTwoPi;
            if (voice.wowPhase >= kTwoPi) voice.wowPhase -= kTwoPi;
            voice.amplitudeA *= voice.decay;
            voice.amplitudeB *= voice.decay;

            if (voice.mode == 1)
            {
                if (voice.holdCounter <= 0)
                {
                    voice.heldSample = std::round(voiceSample * 127.0) / 127.0;
                    voice.holdCounter = voice.holdSamples;
                }
                --voice.holdCounter;
                voiceSample = voice.heldSample;
            }
            else if (voice.mode == 3)
            {
                voiceSample /= 1.0 + 0.45 * std::abs(voiceSample);
            }

            pulse += voiceSample;
            if (voice.amplitudeA < 1.0e-6 && voice.amplitudeB < 1.0e-6 && voice.pendingSamples <= 0)
                voice.active = false;
        }

        const double pulseAmount = static_cast<double>(pulseSmooth.getNextValue()) * 0.01;
        const double wetMix = static_cast<double>(mixSmooth.getNextValue()) * 0.01;
        const double heartbeat = pulse * pulseScale * pulseAmount * wetMix;
        for (int channel = 0; channel < channels; ++channel)
        {
            const double dry = static_cast<double>(input.getSample(channel, sampleIndex));
            const double mixed = dry + heartbeat;
            auto& seed = channel == 0 ? fpdL : fpdR;
            output.setSample(channel, sampleIndex, outputGuard<Sample>(mixed, seed));
        }
    }
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new BasePluginEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("heartbeat");
    xml.setAttribute("mode", modeParameter->getIndex());
    xml.setAttribute("pulse", pulseParameter->get());
    xml.setAttribute("body", bodyParameter->get());
    xml.setAttribute("gap", gapParameter->get());
    xml.setAttribute("decay", decayParameter->get());
    xml.setAttribute("mix", mixParameter->get());
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));
    if (xml == nullptr || !xml->hasTagName("heartbeat"))
        return;

    const int mode = juce::jlimit(0, 3, xml->getIntAttribute("mode", modeParameter->getIndex()));
    modeParameter->setValueNotifyingHost(modeParameter->convertTo0to1(static_cast<float>(mode)));

    const auto restore = [&xml](juce::AudioParameterFloat& parameter, const juce::String& key)
    {
        const auto& range = parameter.getNormalisableRange();
        const float value = juce::jlimit(range.start, range.end,
            static_cast<float>(xml->getDoubleAttribute(key, parameter.get())));
        parameter.setValueNotifyingHost(parameter.convertTo0to1(value));
    };
    restore(*pulseParameter, "pulse");
    restore(*bodyParameter, "body");
    restore(*gapParameter, "gap");
    restore(*decayParameter, "decay");
    restore(*mixParameter, "mix");
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
