#include "PluginProcessor.h"
#include "MundwerkEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <bit>
#include <cmath>
#include <type_traits>

namespace
{
// Peterson & Barney (1952) adult-male corner vowels, Hz (DESIGN.md §2):
// /i/ front-close, /æ/ front-open, /ɑ/ back-open, /u/ back-close.
constexpr std::array<std::array<double, 3>, 4> kCornerFormantsHz {{
    { 270.0, 2290.0, 3010.0 },
    { 660.0, 1720.0, 2410.0 },
    { 730.0, 1090.0, 2440.0 },
    { 300.0, 870.0, 2240.0 }
}};

// Parallel-bank weights (DESIGN.md §3): adjacent resonators alternate
// phase so no spectral zeros appear between formants.
constexpr std::array<double, 3> kFormantWeights { 1.0, -0.75, 0.50 };

constexpr double kPi = 3.14159265358979323846;
constexpr double kMinFormantHz = 40.0;
constexpr double kEnvMaxSemitones = 7.0;
constexpr double kSpreadMaxSemitones = 2.0;
constexpr double kSmoothingSeconds = 0.02;
constexpr double kEnvAttackSeconds = 0.005;
constexpr double kEnvReleaseSeconds = 0.150;

// §7: bitwise exponent test (safe under /fp:fast): false for NaN, Inf
// and magnitudes >= 128.
inline bool isSane(double x) noexcept
{
    return (std::bit_cast<std::uint64_t>(x) & std::uint64_t { 0x7ff0000000000000 }) < std::uint64_t { 0x4060000000000000 };
}

// Input sanitiser and final output guard share the ±2.0 (+6 dBFS) bound:
// non-finite input becomes silence, everything else is clamped.
inline double boundSample(double x) noexcept
{
    if (! isSane(x))
        return 0.0;

    return juce::jlimit(-2.0, 2.0, x);
}

inline double clamp01(double x) noexcept
{
    return x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);
}

auto makeLogCornerFormants()
{
    std::array<std::array<double, 3>, 4> table {};
    for (size_t corner = 0; corner < kCornerFormantsHz.size(); ++corner)
        for (size_t formant = 0; formant < 3; ++formant)
            table[corner][formant] = std::log2(kCornerFormantsHz[corner][formant]);

    return table;
}

std::array<double, 3> interpolateFormants(const std::array<std::array<double, 3>, 4>& logTable,
                                          double front01, double open01) noexcept
{
    const double backness = 1.0 - clamp01(front01);
    const double openness = clamp01(open01);

    const double wCloseFront = (1.0 - backness) * (1.0 - openness);
    const double wOpenFront = (1.0 - backness) * openness;
    const double wOpenBack = backness * openness;
    const double wCloseBack = backness * (1.0 - openness);

    std::array<double, 3> result {};
    for (size_t formant = 0; formant < result.size(); ++formant)
    {
        const double logFreq = wCloseFront * logTable[0][formant]
                             + wOpenFront * logTable[1][formant]
                             + wOpenBack * logTable[2][formant]
                             + wCloseBack * logTable[3][formant];
        result[formant] = std::exp2(logFreq);
    }

    return result;
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    logCornerFormants = makeLogCornerFormants();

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

    const auto dbAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return (v > 0.05f ? "+" : "") + juce::String(v, 1) + " dB";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto stAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return (v > 0.05f ? "+" : "") + juce::String(v, 1) + " st";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto qAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v, 2) + " Q";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    auto resonanceRange = juce::NormalisableRange<float>(0.7071f, 12.0f, 0.01f);
    resonanceRange.setSkewForCentre(2.5f);

    // Column 1: Vowel (pad position + tract size)
    auto vowelGroup = std::make_unique<juce::AudioProcessorParameterGroup>("vowel", "Vowel", "|");
    {
        auto front = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("front", 1), "Front",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.65f, pctAttrs);
        auto open = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("open", 1), "Open",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.60f, pctAttrs);
        auto shift = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("shift", 1), "Shift",
            juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f, stAttrs);

        frontParam = front.get();
        openParam = open.get();
        shiftParam = shift.get();

        vowelGroup->addChild(std::move(front));
        vowelGroup->addChild(std::move(open));
        vowelGroup->addChild(std::move(shift));
        addParameterGroup(std::move(vowelGroup));
    }

    // Column 2: Voice (bank character + performance modulation)
    auto voiceGroup = std::make_unique<juce::AudioProcessorParameterGroup>("voice", "Voice", "|");
    {
        auto resonance = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("resonance", 1), "Resonance", resonanceRange, 2.5f, qAttrs);
        auto env = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("env", 1), "Env",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.25f, pctAttrs);
        auto spread = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("spread", 1), "Spread",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.20f, pctAttrs);

        resonanceParam = resonance.get();
        envParam = env.get();
        spreadParam = spread.get();

        voiceGroup->addChild(std::move(resonance));
        voiceGroup->addChild(std::move(env));
        voiceGroup->addChild(std::move(spread));
        addParameterGroup(std::move(voiceGroup));
    }

    // Column 3: Output
    auto outputGroup = std::make_unique<juce::AudioProcessorParameterGroup>("output", "Output", "|");
    {
        auto mix = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("mix", 1), "Mix",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.70f, pctAttrs);
        auto level = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("level", 1), "Level",
            juce::NormalisableRange<float>(-24.0f, 12.0f, 0.1f), 0.0f, dbAttrs);

        mixParam = mix.get();
        levelParam = level.get();

        outputGroup->addChild(std::move(mix));
        outputGroup->addChild(std::move(level));
        addParameterGroup(std::move(outputGroup));
    }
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
    return 1.0;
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

std::array<double, 3> PluginProcessor::formantFrequencies(double front01, double open01) noexcept
{
    return interpolateFormants(makeLogCornerFormants(), front01, open01);
}

void PluginProcessor::resetState()
{
    for (auto& channel : banksFloat)
        for (auto& filter : channel)
            filter.reset();

    for (auto& channel : banksDouble)
        for (auto& filter : channel)
            filter.reset();

    envLevel = 0.0;
    snapToTargets = true; // The next block starts at the current parameter values
}

void PluginProcessor::prepareToPlay(double newSampleRate, int samplesPerBlock)
{
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;

    const juce::dsp::ProcessSpec spec { sampleRate,
                                        static_cast<juce::uint32>(juce::jmax(1, samplesPerBlock)),
                                        1 };

    for (auto& channel : banksFloat)
        for (auto& filter : channel)
        {
            filter.setType(juce::dsp::StateVariableTPTFilterType::bandpass);
            filter.prepare(spec);
        }

    for (auto& channel : banksDouble)
        for (auto& filter : channel)
        {
            filter.setType(juce::dsp::StateVariableTPTFilterType::bandpass);
            filter.prepare(spec);
        }

    for (auto* smoother : { &frontSmoothed, &openSmoothed, &shiftSmoothed, &resonanceSmoothed,
                            &envSmoothed, &spreadSmoothed, &mixSmoothed, &levelSmoothed })
        smoother->reset(sampleRate, kSmoothingSeconds);

    envAttackCoef = 1.0 - std::exp(-1.0 / (kEnvAttackSeconds * sampleRate));
    envReleaseCoef = 1.0 - std::exp(-1.0 / (kEnvReleaseSeconds * sampleRate));

    resetState();
    prepared = true;
}

void PluginProcessor::releaseResources()
{
    resetState();
}

void PluginProcessor::reset()
{
    resetState();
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

void PluginProcessor::updateParameterTargets()
{
    const bool snap = snapToTargets;
    snapToTargets = false;

    const auto setSmoothed = [snap](Smoothed& smoothed, double value)
    {
        if (snap)
            smoothed.setCurrentAndTargetValue(value);
        else
            smoothed.setTargetValue(value);
    };

    setSmoothed(frontSmoothed, static_cast<double>(frontParam->get()));
    setSmoothed(openSmoothed, static_cast<double>(openParam->get()));
    setSmoothed(shiftSmoothed, static_cast<double>(shiftParam->get()));
    setSmoothed(resonanceSmoothed, static_cast<double>(resonanceParam->get()));
    setSmoothed(envSmoothed, static_cast<double>(envParam->get()));
    setSmoothed(spreadSmoothed, static_cast<double>(spreadParam->get()));
    setSmoothed(mixSmoothed, static_cast<double>(mixParam->get()));
    setSmoothed(levelSmoothed, juce::Decibels::decibelsToGain(static_cast<double>(levelParam->get())));
}

template <typename SampleType, typename BankType>
void PluginProcessor::processWithBank(juce::AudioBuffer<SampleType>& buffer, BankType& banks)
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (numSamples <= 0 || ! prepared)
        return;

    if (! (getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const int numChannels = juce::jmin(maxChannels, juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels()));

    if (numChannels <= 0)
        return;

    updateParameterTargets();

    const bool stereo = numChannels > 1;
    const SampleType* inL = mainInput.getReadPointer(0);
    const SampleType* inR = stereo ? mainInput.getReadPointer(1) : inL;
    SampleType* outL = mainOutput.getWritePointer(0);
    SampleType* outR = stereo ? mainOutput.getWritePointer(1) : nullptr;

    const double maxFrequency = sampleRate * 0.45;
    double blockInPeak = 0.0;
    double blockOutPeak = 0.0;

    for (int i = 0; i < numSamples; ++i)
    {
        // Shared ramps advance once per sample, never once per channel.
        const double front = frontSmoothed.getNextValue();
        const double open = openSmoothed.getNextValue();
        const double shift = shiftSmoothed.getNextValue();
        const double q = juce::jmax(0.05, resonanceSmoothed.getNextValue());
        const double envAmount = envSmoothed.getNextValue();
        const double spreadAmount = spreadSmoothed.getNextValue();
        const double mix = mixSmoothed.getNextValue();
        const double levelGain = levelSmoothed.getNextValue();

        const double in0 = boundSample(static_cast<double>(inL[i]));
        const double in1 = stereo ? boundSample(static_cast<double>(inR[i])) : in0;
        blockInPeak = juce::jmax(blockInPeak, juce::jmax(std::abs(in0), std::abs(in1)));

        // Linked envelope detector: one vowel moves for both channels.
        const double detector = juce::jmax(std::abs(in0), std::abs(in1));
        const double envCoef = detector > envLevel ? envAttackCoef : envReleaseCoef;
        envLevel += (detector - envLevel) * envCoef;

        const double envSemitones = envAmount > 0.0
            ? envAmount * clamp01(envLevel) * kEnvMaxSemitones
            : 0.0;

        const auto formants = interpolateFormants(logCornerFormants, front, open);

        double dryWeight = 1.0;
        double wetWeight = 0.0;
        if (mix >= 1.0)
        {
            dryWeight = 0.0;
            wetWeight = 1.0;
        }
        else if (mix > 0.0)
        {
            const double angle = mix * kPi * 0.5;
            dryWeight = std::cos(angle);
            wetWeight = std::sin(angle);
        }

        const double invQ = 1.0 / q;

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const double in = channel == 0 ? in0 : in1;
            const double spreadSemitones = stereo
                ? (channel == 0 ? -spreadAmount : spreadAmount) * kSpreadMaxSemitones
                : 0.0;
            const double multiplier = std::exp2((shift + envSemitones + spreadSemitones) / 12.0);

            double wet = 0.0;
            for (size_t formant = 0; formant < numFormants; ++formant)
            {
                const double requested = formants[formant] * multiplier;
                const double frequency = requested < kMinFormantHz ? kMinFormantHz
                                       : (requested > maxFrequency ? maxFrequency : requested);

                auto& filter = banks[static_cast<size_t>(channel)][formant];
                filter.setCutoffFrequency(static_cast<SampleType>(frequency));
                filter.setResonance(static_cast<SampleType>(q));

                // JUCE bandpass peak gain equals Q; ×1/Q normalises each
                // band to 0 dB peak gain at any resonance (DESIGN.md §3).
                wet += kFormantWeights[formant]
                     * static_cast<double>(filter.processSample(0, static_cast<SampleType>(in)))
                     * invQ;
            }

            const double out = boundSample((in * dryWeight + wet * wetWeight) * levelGain);
            blockOutPeak = juce::jmax(blockOutPeak, std::abs(out));

            if (channel == 0)
                outL[i] = static_cast<SampleType>(out);
            else
                outR[i] = static_cast<SampleType>(out);
        }
    }

    inputPeak.store(static_cast<float>(blockInPeak), std::memory_order_relaxed);
    outputPeak.store(static_cast<float>(blockOutPeak), std::memory_order_relaxed);
}

template <typename SampleType>
void PluginProcessor::processAudio(juce::AudioBuffer<SampleType>& buffer)
{
    if constexpr (std::is_same_v<SampleType, float>)
        processWithBank(buffer, banksFloat);
    else
        processWithBank(buffer, banksDouble);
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

bool PluginProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new MundwerkEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = std::make_unique<juce::XmlElement>("mundwerk");
    for (auto* param : getParameters())
    {
        if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml->setAttribute(paramWithId->paramID, static_cast<double>(param->getValue()));
    }

    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;

    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("mundwerk"))
    {
        for (auto* param : getParameters())
        {
            if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            {
                if (xmlState->hasAttribute(paramWithId->paramID))
                {
                    const float val = static_cast<float>(xmlState->getDoubleAttribute(paramWithId->paramID));
                    if (isSane(static_cast<double>(val)))
                        param->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, val));
                }
            }
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
