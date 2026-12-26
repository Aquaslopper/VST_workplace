#include "PluginProcessor.h"
#include "YoinReverbEditor.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace
{
// Longest possible tail: Decay max (12 s) x largest card decayScale (1.5),
// plus the maximum pre-delay. Keep in step with the ranges below.
constexpr double kMaxTailSeconds = 12.0 * 1.5 + 0.25;
constexpr double kSmoothingSeconds = 0.05; // DESIGN.md S3
constexpr const char* kXmlTag = "yoinreverb";

juce::AudioParameterFloatAttributes pctAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("%")
        .withStringFromValueFunction(
            [](float v, int) { return juce::String(juce::roundToInt(v)) + "%"; })
        .withValueFromStringFunction(
            [](const juce::String& text)
            {
                auto t = text.trim();
                if (t.endsWithChar('%'))
                    t = t.dropLastCharacters(1).trim();
                return t.getFloatValue();
            });
}

juce::AudioParameterFloatAttributes msAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("ms")
        .withStringFromValueFunction(
            [](float v, int) { return juce::String(v, 1) + " ms"; })
        .withValueFromStringFunction(
            [](const juce::String& text)
            {
                auto t = text.trim();
                if (t.endsWithIgnoreCase("ms"))
                    t = t.dropLastCharacters(2).trim();
                return t.getFloatValue();
            });
}

juce::AudioParameterFloatAttributes decayAttributes()
{
    // No fixed label: the text function switches between ms and s.
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction(
            [](float v, int)
            {
                if (v >= 1.0f)
                    return juce::String(static_cast<double>(v), 2) + " s";
                return juce::String(juce::roundToInt(v * 1000.0f)) + " ms";
            })
        .withValueFromStringFunction(
            [](const juce::String& text)
            {
                auto t = text.trim();
                if (t.endsWithIgnoreCase("ms"))
                    return t.dropLastCharacters(2).trim().getFloatValue() / 1000.0f;
                if (t.endsWithChar('s'))
                    t = t.dropLastCharacters(1).trim();
                return t.getFloatValue();
            });
}

juce::AudioParameterFloatAttributes hzAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("Hz")
        .withStringFromValueFunction(
            [](float v, int) { return juce::String(static_cast<double>(v), 2) + " Hz"; })
        .withValueFromStringFunction(
            [](const juce::String& text)
            {
                auto t = text.trim();
                if (t.endsWithIgnoreCase("Hz"))
                    t = t.dropLastCharacters(2).trim();
                return t.getFloatValue();
            });
}

juce::AudioParameterFloatAttributes bipolarPctAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("%")
        .withStringFromValueFunction(
            [](float v, int)
            {
                const int rounded = juce::roundToInt(v);
                return (rounded > 0 ? "+" : "") + juce::String(rounded) + "%";
            })
        .withValueFromStringFunction(
            [](const juce::String& text)
            {
                auto t = text.trim();
                if (t.endsWithChar('%'))
                    t = t.dropLastCharacters(1).trim();
                return t.getFloatValue();
            });
}

juce::AudioParameterFloatAttributes cardAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction(
            [](float v, int)
            {
                const int idx = juce::jlimit(0, 11, juce::roundToInt(v));
                return juce::String(yoin::kCardDisplayNames[static_cast<size_t>(idx)]);
            })
        .withValueFromStringFunction(
            [](const juce::String& text)
            {
                const auto t = text.trim();
                for (size_t i = 0; i < yoin::kCardDisplayNames.size(); ++i)
                    if (t.equalsIgnoreCase(yoin::kCardDisplayNames[i]))
                        return static_cast<float>(i);
                return t.getFloatValue();
            });
}

double sanitiseFinal(double x) noexcept
{
    if (! (x >= -100.0 && x <= 100.0))
        return 0.0;
    return juce::jlimit(-2.0, 2.0, x);
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    const yoin::Params def;

    auto makePct = [this](juce::AudioProcessorParameterGroup& group, const char* id, const char* name,
                          float defValue)
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(id, 1), name, juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f),
            defValue, pctAttributes());
        auto* raw = param.get();
        group.addChild(std::move(param));
        return raw;
    };

    auto notchGroup = std::make_unique<juce::AudioProcessorParameterGroup>(
        "notch", "I. Registration Notch", "|");
    {
        juce::NormalisableRange<float> range(0.0f, 250.0f, 0.1f);
        range.setSkewForCentre(25.0f);
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("predelay", 1), "Pre-Delay", range,
            static_cast<float>(def.predelaySec * 1000.0), msAttributes());
        predelayParam = param.get();
        notchGroup->addChild(std::move(param));
    }
    earlyLevelParam = makePct(*notchGroup, "early_level", "Early Level",
                              static_cast<float>(def.earlyLevel * 100.0));
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("edge_soft", 1), "Edge-Soft",
            juce::NormalisableRange<float>(-100.0f, 100.0f, 0.1f), 0.0f, bipolarPctAttributes());
        edgeSoftParam = param.get();
        notchGroup->addChild(std::move(param));
    }
    addParameterGroup(std::move(notchGroup));

    auto bokashiGroup = std::make_unique<juce::AudioProcessorParameterGroup>(
        "bokashi", "II. Bokashi in Code", "|");
    washParam = makePct(*bokashiGroup, "wash", "Wash", static_cast<float>(def.wash * 100.0));
    {
        juce::NormalisableRange<float> range(0.2f, 12.0f, 0.01f);
        range.setSkewForCentre(2.8f);
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("decay", 1), "Decay", range,
            static_cast<float>(def.decaySec), decayAttributes());
        decayParam = param.get();
        bokashiGroup->addChild(std::move(param));
    }
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("size", 1), "Size",
            juce::NormalisableRange<float>(50.0f, 200.0f, 1.0f),
            static_cast<float>(def.sizeFactor * 100.0), pctAttributes());
        sizeParam = param.get();
        bokashiGroup->addChild(std::move(param));
    }
    addParameterGroup(std::move(bokashiGroup));

    auto paperGroup = std::make_unique<juce::AudioProcessorParameterGroup>(
        "absorbency", "III. Absorbency of Paper", "|");
    dampHighParam = makePct(*paperGroup, "damp_high", "Damping High",
                            static_cast<float>(def.dampHigh * 100.0));
    dampMidParam = makePct(*paperGroup, "damp_mid", "Damping Mid",
                           static_cast<float>(def.dampMid * 100.0));
    dampLowParam = makePct(*paperGroup, "damp_low", "Damping Low",
                           static_cast<float>(def.dampLow * 100.0));
    harmonicsParam = makePct(*paperGroup, "harmonics", "Harmonics",
                             static_cast<float>(def.harmonics * 100.0));
    modDepthParam = makePct(*paperGroup, "mod_depth", "Depth",
                            static_cast<float>(def.modDepth * 100.0));
    {
        juce::NormalisableRange<float> range(0.05f, 2.0f, 0.01f);
        range.setSkewForCentre(0.20f);
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("mod_rate", 1), "Rate", range,
            static_cast<float>(def.modRateHz), hzAttributes());
        modRateParam = param.get();
        paperGroup->addChild(std::move(param));
    }
    dryParam = makePct(*paperGroup, "dry", "Dry", static_cast<float>(def.dryLevel * 100.0));
    wetParam = makePct(*paperGroup, "wet", "Wet", static_cast<float>(def.wetLevel * 100.0));
    addParameterGroup(std::move(paperGroup));

    auto cardsGroup = std::make_unique<juce::AudioProcessorParameterGroup>(
        "cards", "The Twelve Cards", "|");
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("card", 1), "Card",
            juce::NormalisableRange<float>(0.0f, 11.0f, 0.01f),
            static_cast<float>(def.cardPos), cardAttributes());
        cardParam = param.get();
        cardsGroup->addChild(std::move(param));
    }
    addParameterGroup(std::move(cardsGroup));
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
    return kMaxTailSeconds;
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

void PluginProcessor::snapSmoothersToParameters() noexcept
{
    const auto snap = [](juce::SmoothedValue<double>& smoother, double value)
    {
        smoother.setCurrentAndTargetValue(value);
    };
    snap(predelaySmooth, predelayParam->get() * 0.001);
    snap(earlySmooth, earlyLevelParam->get() / 100.0);
    snap(edgeSmooth, edgeSoftParam->get() / 100.0);
    snap(washSmooth, washParam->get() / 100.0);
    snap(decaySmooth, decayParam->get());
    snap(sizeSmooth, sizeParam->get() / 100.0);
    snap(dampHighSmooth, dampHighParam->get() / 100.0);
    snap(dampMidSmooth, dampMidParam->get() / 100.0);
    snap(dampLowSmooth, dampLowParam->get() / 100.0);
    snap(harmonicsSmooth, harmonicsParam->get() / 100.0);
    snap(modDepthSmooth, modDepthParam->get() / 100.0);
    snap(modRateSmooth, modRateParam->get());
    snap(drySmooth, dryParam->get() / 100.0);
    snap(wetSmooth, wetParam->get() / 100.0);
    snap(cardSmooth, cardParam->get());
}

void PluginProcessor::retargetSmoothers() noexcept
{
    predelaySmooth.setTargetValue(predelayParam->get() * 0.001);
    earlySmooth.setTargetValue(earlyLevelParam->get() / 100.0);
    edgeSmooth.setTargetValue(edgeSoftParam->get() / 100.0);
    washSmooth.setTargetValue(washParam->get() / 100.0);
    decaySmooth.setTargetValue(decayParam->get());
    sizeSmooth.setTargetValue(sizeParam->get() / 100.0);
    dampHighSmooth.setTargetValue(dampHighParam->get() / 100.0);
    dampMidSmooth.setTargetValue(dampMidParam->get() / 100.0);
    dampLowSmooth.setTargetValue(dampLowParam->get() / 100.0);
    harmonicsSmooth.setTargetValue(harmonicsParam->get() / 100.0);
    modDepthSmooth.setTargetValue(modDepthParam->get() / 100.0);
    modRateSmooth.setTargetValue(modRateParam->get());
    drySmooth.setTargetValue(dryParam->get() / 100.0);
    wetSmooth.setTargetValue(wetParam->get() / 100.0);
    cardSmooth.setTargetValue(cardParam->get());
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    setLatencySamples(0);

    floatEngine.prepare(currentSampleRate);
    doubleEngine.prepare(currentSampleRate);

    const auto resetSmooth = [this](juce::SmoothedValue<double>& smoother)
    {
        smoother.reset(currentSampleRate, kSmoothingSeconds);
    };
    resetSmooth(predelaySmooth);
    resetSmooth(earlySmooth);
    resetSmooth(edgeSmooth);
    resetSmooth(washSmooth);
    resetSmooth(decaySmooth);
    resetSmooth(sizeSmooth);
    resetSmooth(dampHighSmooth);
    resetSmooth(dampMidSmooth);
    resetSmooth(dampLowSmooth);
    resetSmooth(harmonicsSmooth);
    resetSmooth(modDepthSmooth);
    resetSmooth(modRateSmooth);
    resetSmooth(drySmooth);
    resetSmooth(wetSmooth);
    resetSmooth(cardSmooth);
    snapSmoothersToParameters();

    prepared = true;
}

void PluginProcessor::releaseResources()
{
    floatEngine.reset();
    doubleEngine.reset();
    prepared = false;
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

template <typename Sample>
void PluginProcessor::processAudio(juce::AudioBuffer<Sample>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (numSamples <= 0)
        return;

    if (! (getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const int numChannels = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels());

    if (numChannels <= 0)
        return;

    const Sample* inL = mainInput.getReadPointer(0);
    const Sample* inR = numChannels > 1 ? mainInput.getReadPointer(1) : inL;
    Sample* outL = mainOutput.getWritePointer(0);
    Sample* outR = numChannels > 1 ? mainOutput.getWritePointer(1) : nullptr;

    if (! prepared)
    {
        // Never prepared: sanitised dry passthrough rather than silence or
        // uninitialised engine state (engines are only valid after prepare).
        for (int i = 0; i < numSamples; ++i)
        {
            outL[i] = static_cast<Sample>(sanitiseFinal(static_cast<double>(inL[i])));
            if (outR != nullptr)
                outR[i] = static_cast<Sample>(sanitiseFinal(static_cast<double>(inR[i])));
        }
        return;
    }

    retargetSmoothers();

    for (int i = 0; i < numSamples; ++i)
    {
        yoin::Params params;
        params.predelaySec = predelaySmooth.getNextValue();
        params.earlyLevel = earlySmooth.getNextValue();
        params.edgeSoft = edgeSmooth.getNextValue();
        params.wash = washSmooth.getNextValue();
        params.decaySec = decaySmooth.getNextValue();
        params.sizeFactor = sizeSmooth.getNextValue();
        params.dampHigh = dampHighSmooth.getNextValue();
        params.dampMid = dampMidSmooth.getNextValue();
        params.dampLow = dampLowSmooth.getNextValue();
        params.harmonics = harmonicsSmooth.getNextValue();
        params.modDepth = modDepthSmooth.getNextValue();
        params.modRateHz = modRateSmooth.getNextValue();
        params.dryLevel = drySmooth.getNextValue();
        params.wetLevel = wetSmooth.getNextValue();
        params.cardPos = cardSmooth.getNextValue();

        double outSampleL = 0.0;
        double outSampleR = 0.0;
        if constexpr (std::is_same_v<Sample, double>)
        {
            doubleEngine.processSample(static_cast<double>(inL[i]), static_cast<double>(inR[i]),
                                       params, outSampleL, outSampleR);
        }
        else
        {
            floatEngine.processSample(static_cast<double>(inL[i]), static_cast<double>(inR[i]),
                                      params, outSampleL, outSampleR);
        }

        if (outR != nullptr)
        {
            outL[i] = static_cast<Sample>(sanitiseFinal(outSampleL));
            outR[i] = static_cast<Sample>(sanitiseFinal(outSampleR));
        }
        else
        {
            outL[i] = static_cast<Sample>(sanitiseFinal(0.5 * (outSampleL + outSampleR)));
        }
    }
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
    return new YoinReverbEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = std::make_unique<juce::XmlElement>(kXmlTag);
    for (auto* parameter : getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
        auto* floatParam = dynamic_cast<juce::AudioParameterFloat*>(parameter);
        if (withId != nullptr && floatParam != nullptr)
            xml->setAttribute(withId->paramID, static_cast<double>(floatParam->get()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || ! xmlState->hasTagName(kXmlTag))
        return;

    const std::array<juce::AudioParameterFloat*, 15> params {
        predelayParam, earlyLevelParam, edgeSoftParam, washParam, decayParam,
        sizeParam, dampHighParam, dampMidParam, dampLowParam, harmonicsParam,
        modDepthParam, modRateParam, dryParam, wetParam, cardParam
    };

    for (auto* param : params)
    {
        if (param == nullptr || ! xmlState->hasAttribute(param->paramID))
            continue;

        const auto range = param->getNormalisableRange();
        // Access the default through the base class: AudioParameterFloat's
        // override is private, AudioProcessorParameter::getDefaultValue is not.
        const auto* baseParam = static_cast<const juce::AudioProcessorParameter*>(param);
        const double defaultRaw = range.convertFrom0to1(baseParam->getDefaultValue());
        double value = xmlState->getDoubleAttribute(param->paramID, defaultRaw);
        if (! (value >= static_cast<double>(range.start) && value <= static_cast<double>(range.end)))
            value = defaultRaw;

        param->beginChangeGesture();
        param->setValueNotifyingHost(range.convertTo0to1(static_cast<float>(value)));
        param->endChangeGesture();
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
