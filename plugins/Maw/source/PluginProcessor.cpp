#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <bit>
#include <cmath>
#include <cstdint>

namespace
{
// Adult-male Peterson & Barney (1952) vowel-average formants, Hz (see DESIGN.md).
constexpr double kAnchorF1[5] = { 300.0, 730.0, 660.0, 530.0, 270.0 };   // /u/ /a/ /ae/ /e/ /i/
constexpr double kAnchorF2[5] = { 870.0, 1090.0, 1720.0, 1840.0, 2290.0 };
constexpr char kAnchorLetters[5][3] = { "u", "a", "ae", "e", "i" };
constexpr double kTwoPi = 6.2831853071795864769;
constexpr double kRampSeconds = 0.02; // [DESIGN] smoother ramp, same value as the template plugin

bool finiteDouble(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

double sanitiseWetInput(double x) noexcept
{
    // NaN fails both comparisons and falls through to 0.0; +/-Inf clamps.
    if (x >= -8.0 && x <= 8.0)
        return x;
    if (x > 8.0)
        return 8.0;
    if (x < -8.0)
        return -8.0;
    return 0.0;
}

double runBandPass(juce::dsp::StateVariableTPTFilter<double>& filter, double input) noexcept
{
    if (!(input >= -100.0 && input <= 100.0))
    {
        filter.reset();
        return 0.0;
    }
    const double output = filter.processSample(0, input);
    if (!(output >= -100.0 && output <= 100.0))
    {
        filter.reset();
        return 0.0;
    }
    return output;
}

double anchorFrequency(const double (&anchors)[5], double morph) noexcept
{
    const double segmentPos = juce::jlimit(0.0, 4.0, morph * 4.0);
    const int segment = juce::jlimit(0, 3, static_cast<int>(std::floor(segmentPos)));
    const double t = segmentPos - static_cast<double>(segment);
    const double a = anchors[segment];
    return a * std::pow(anchors[segment + 1] / a, t);
}

juce::String percentLetterText(float value, int)
{
    const int letterIndex = juce::jlimit(0, 4, juce::roundToInt(value / 25.0f));
    return juce::String(juce::roundToInt(value)) + "% " + juce::String(kAnchorLetters[letterIndex]);
}

juce::String percentText(float value, int)
{
    return juce::String(juce::roundToInt(value)) + "%";
}

juce::String trimmedPercentText(float value, int)
{
    auto text = juce::String(value, 1) + "%";
    if (text.endsWith(".0%"))
        text = text.dropLastCharacters(3) + "%";
    return text;
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using Group = juce::AudioProcessorParameterGroup;
    auto addParam = [this](Group& group, Param index, const char* id, const char* name,
                           float lo, float hi, float interval, float defaultValue,
                           float skewCentre,
                           juce::String(*textFromValue)(float, int))
    {
        auto range = juce::NormalisableRange<float>(lo, hi, interval);
        if (skewCentre > lo && skewCentre < hi)
            range.setSkewForCentre(skewCentre);

        const auto attributes = juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction(textFromValue);
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(id, 1), name, std::move(range), defaultValue, attributes);
        params[static_cast<size_t>(index)] = param.get();
        group.addChild(std::move(param));
    };

    auto voice = std::make_unique<Group>("voice", "Voice", "|");
    addParam(*voice, vowel, "vowel", "Vowel", 0.0f, 100.0f, 0.1f, 50.0f, 0.0f, &percentLetterText);
    addParam(*voice, size, "size", "Size", 85.0f, 130.0f, 0.5f, 100.0f, 0.0f, &trimmedPercentText);
    addParam(*voice, resonance, "resonance", "Resonance", 0.71f, 12.0f, 0.01f, 3.5f, 3.5f,
             [](float v, int) { return juce::String(v, 2) + " Q"; });
    addParam(*voice, drive, "drive", "Drive", 0.0f, 100.0f, 0.1f, 35.0f, 0.0f, &percentText);
    addParameterGroup(std::move(voice));

    auto motion = std::make_unique<Group>("motion", "Motion", "|");
    addParam(*motion, rate, "rate", "Rate", 0.05f, 4.0f, 0.01f, 0.4f, 0.4f,
             [](float v, int) { return juce::String(v, 2) + " Hz"; });
    addParam(*motion, depth, "depth", "Depth", 0.0f, 100.0f, 0.1f, 0.0f, 0.0f, &percentText);
    addParameterGroup(std::move(motion));

    auto output = std::make_unique<Group>("output", "Output", "|");
    addParam(*output, mix, "mix", "Mix", 0.0f, 100.0f, 0.1f, 65.0f, 0.0f, &percentText);
    addParam(*output, level, "level", "Level", -18.0f, 18.0f, 0.01f, 0.0f, 0.0f,
             [](float v, int) { return juce::String(v, 2) + " dB"; });
    addParameterGroup(std::move(output));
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
    return 0.5; // formant ring-down at Q = 12 is ~0.12 s to -60 dB (DESIGN.md); generous bound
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
    return "Default";
}

void PluginProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

PluginProcessor::Values PluginProcessor::loadRawValues() const noexcept
{
    Values values {};
    for (size_t i = 0; i < count; ++i)
    {
        const auto* param = params[i];
        if (param == nullptr)
        {
            values[i] = 0.0f;
            continue;
        }
        const float value = param->get();
        const auto& range = param->getNormalisableRange();
        const auto& baseParam = static_cast<const juce::AudioProcessorParameter&>(*param);
        values[i] = (finiteDouble(value) && value >= range.start && value <= range.end)
            ? value
            : baseParam.getDefaultValue();
    }
    return values;
}

void PluginProcessor::snapSmoothersToParameters() noexcept
{
    const auto raw = loadRawValues();
    const auto resetTo = [this](juce::SmoothedValue<double>& smoother, double value)
    {
        smoother.reset(sampleRateHz, kRampSeconds);
        smoother.setCurrentAndTargetValue(value);
    };
    resetTo(vowelSmoother, static_cast<double>(raw[vowel]) / 100.0);
    resetTo(sizeSmoother, static_cast<double>(raw[size]));
    resetTo(resonanceSmoother, static_cast<double>(raw[resonance]));
    resetTo(driveSmoother, static_cast<double>(raw[drive]) / 100.0);
    resetTo(rateSmoother, static_cast<double>(raw[rate]));
    resetTo(depthSmoother, static_cast<double>(raw[depth]) / 100.0);
    resetTo(mixSmoother, static_cast<double>(raw[mix]) / 100.0);
    resetTo(levelSmoother, juce::Decibels::decibelsToGain(static_cast<double>(raw[level])));
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    sampleRateHz = (sampleRate > 0.0 && finiteDouble(sampleRate)) ? sampleRate : 44100.0;
    const int maxBlock = juce::jmax(1, samplesPerBlock);
    for (auto& filter : formant1)
    {
        filter.setType(juce::dsp::StateVariableTPTFilterType::bandpass);
        filter.prepare({ sampleRateHz, 1, static_cast<juce::uint32>(maxBlock) });
    }
    for (auto& filter : formant2)
    {
        filter.setType(juce::dsp::StateVariableTPTFilterType::bandpass);
        filter.prepare({ sampleRateHz, 1, static_cast<juce::uint32>(maxBlock) });
    }
    reset();
}

void PluginProcessor::releaseResources()
{
    reset();
}

void PluginProcessor::reset()
{
    for (auto& filter : formant1)
        filter.reset();
    for (auto& filter : formant2)
        filter.reset();
    lfoPhase = 0.0;
    snapSmoothersToParameters();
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

template<typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const int numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const int numChannels = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels());
    if (numChannels <= 0 || numSamples <= 0)
        return;

    T* outPtr[2] {};
    const T* inPtr[2] {};
    for (int ch = 0; ch < numChannels; ++ch)
    {
        outPtr[ch] = mainOutput.getWritePointer(ch);
        inPtr[ch] = mainInput.getReadPointer(ch);
    }

    const auto raw = loadRawValues();
    vowelSmoother.setTargetValue(static_cast<double>(raw[vowel]) / 100.0);
    sizeSmoother.setTargetValue(static_cast<double>(raw[size]));
    resonanceSmoother.setTargetValue(static_cast<double>(raw[resonance]));
    driveSmoother.setTargetValue(static_cast<double>(raw[drive]) / 100.0);
    rateSmoother.setTargetValue(static_cast<double>(raw[rate]));
    depthSmoother.setTargetValue(static_cast<double>(raw[depth]) / 100.0);
    mixSmoother.setTargetValue(static_cast<double>(raw[mix]) / 100.0);
    levelSmoother.setTargetValue(juce::Decibels::decibelsToGain(static_cast<double>(raw[level])));

    const double maxFrequency = 0.45 * sampleRateHz;

    for (int n = 0; n < numSamples; ++n)
    {
        double morph = vowelSmoother.getNextValue();
        const double sizeMultiplier = sizeSmoother.getNextValue() / 100.0;
        const double q = juce::jlimit(0.71, 12.0, resonanceSmoother.getNextValue());
        const double driveAmount = driveSmoother.getNextValue();
        const double rateHz = rateSmoother.getNextValue();
        const double depthAmount = depthSmoother.getNextValue();
        const double mixAmount = mixSmoother.getNextValue();
        const double levelGain = levelSmoother.getNextValue();

        lfoPhase += rateHz / sampleRateHz;
        lfoPhase -= std::floor(lfoPhase);
        if (depthAmount != 0.0)
            morph = juce::jlimit(0.0, 1.0, morph + depthAmount * 0.5 * std::sin(kTwoPi * lfoPhase));

        const double f1 = juce::jlimit(20.0, maxFrequency, anchorFrequency(kAnchorF1, morph) * sizeMultiplier);
        const double f2 = juce::jlimit(20.0, maxFrequency, anchorFrequency(kAnchorF2, morph) * sizeMultiplier);
        const double compensation = 1.0 / q;

        for (int ch = 0; ch < numChannels; ++ch)
        {
            formant1[ch].setCutoffFrequency(f1);
            formant1[ch].setResonance(q);
            formant2[ch].setCutoffFrequency(f2);
            formant2[ch].setResonance(q);

            const double dry = static_cast<double>(inPtr[ch][n]);
            const double wetInput = sanitiseWetInput(dry);
            const double shaped = driveAmount == 0.0
                ? wetInput
                : (1.0 - driveAmount) * wetInput + driveAmount * std::tanh(4.0 * wetInput) * 0.25;
            const double wet = (runBandPass(formant1[ch], shaped)
                                + 0.7 * runBandPass(formant2[ch], shaped)) * compensation;

            const double signal = mixAmount == 0.0 ? dry
                                : (mixAmount == 1.0 ? wet : (1.0 - mixAmount) * dry + mixAmount * wet);
            double output = signal * levelGain;
            if (!(output >= -2.0 && output <= 2.0))
                output = output > 2.0 ? 2.0 : (output < -2.0 ? -2.0 : 0.0);
            outPtr[ch][n] = static_cast<T>(output);
        }
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    render(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    render(buffer);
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
    juce::XmlElement xml("maw");
    for (auto* param : params)
        if (param != nullptr)
            xml.setAttribute(param->paramID,
                             static_cast<double>(static_cast<const juce::AudioProcessorParameter&>(*param).getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;

    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || !xmlState->hasTagName("maw"))
        return;

    for (auto* param : params)
    {
        if (param == nullptr || !xmlState->hasAttribute(param->paramID))
            continue;
        const double value = xmlState->getDoubleAttribute(param->paramID);
        if (finiteDouble(value))
            param->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
