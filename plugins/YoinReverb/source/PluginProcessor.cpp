#include "PluginProcessor.h"

#include <cmath>
#include <cstring>
#include <memory>
#include <utility>

namespace
{

juce::AudioParameterFloatAttributes pctAttrs()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int) { return juce::String(juce::roundToInt(v)) + "%"; })
        .withValueFromStringFunction([](const juce::String& t) { return t.trim().getFloatValue(); })
        .withLabel("%");
}

juce::AudioParameterFloatAttributes msAttrs()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int) { return juce::String(v, 1) + " ms"; })
        .withValueFromStringFunction([](const juce::String& t) { return t.trim().getFloatValue(); })
        .withLabel("ms");
}

juce::AudioParameterFloatAttributes secAttrs()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int) { return juce::String(v, 2) + " s"; })
        .withValueFromStringFunction([](const juce::String& t) { return t.trim().getFloatValue(); })
        .withLabel("s");
}

juce::AudioParameterFloatAttributes hzAttrs()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int) { return juce::String(v, 2) + " Hz"; })
        .withValueFromStringFunction([](const juce::String& t) { return t.trim().getFloatValue(); })
        .withLabel("Hz");
}

} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using Group = juce::AudioProcessorParameterGroup;

    {
        auto group = std::make_unique<Group>("registration", "Registration Notch", "|");
        auto range = juce::NormalisableRange<float>(0.0f, 300.0f, 0.1f);
        range.setSkewForCentre(50.0f);
        auto preDelay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("pre_delay", 1), "Pre-Delay", range, 20.0f, msAttrs());
        auto early = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("early_level", 1), "Early Level",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 35.0f, pctAttrs());
        auto edge = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("edge", 1), "Edge",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f, pctAttrs());
        preDelayParam = preDelay.get();
        earlyLevelParam = early.get();
        edgeParam = edge.get();
        group->addChild(std::move(preDelay));
        group->addChild(std::move(early));
        group->addChild(std::move(edge));
        addParameterGroup(std::move(group));
    }
    {
        auto group = std::make_unique<Group>("bokashi", "Bokashi", "|");
        auto wash = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wash", 1), "Wash",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 65.0f, pctAttrs());
        auto decayRange = juce::NormalisableRange<float>(0.20f, 6.00f, 0.01f);
        decayRange.setSkewForCentre(std::sqrt(0.20f * 6.00f));
        auto decay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("decay", 1), "Decay", decayRange, 1.80f, secAttrs());
        auto sizeRange = juce::NormalisableRange<float>(25.0f, 300.0f, 1.0f);
        sizeRange.setSkewForCentre(100.0f);
        auto size = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("size", 1), "Size", sizeRange, 100.0f, pctAttrs());
        washParam = wash.get();
        decayParam = decay.get();
        sizeParam = size.get();
        group->addChild(std::move(wash));
        group->addChild(std::move(decay));
        group->addChild(std::move(size));
        addParameterGroup(std::move(group));
    }
    {
        auto group = std::make_unique<Group>("absorbency", "Absorbency", "|");
        auto dampHigh = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("damp_high", 1), "Damp High",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 35.0f, pctAttrs());
        auto dampMid = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("damp_mid", 1), "Damp Mid",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 20.0f, pctAttrs());
        auto dampLow = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("damp_low", 1), "Damp Low",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 10.0f, pctAttrs());
        auto harmonics = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("harmonics", 1), "Harmonics",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 20.0f, pctAttrs());
        auto modDepth = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("mod_depth", 1), "Mod Depth",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 18.0f, pctAttrs());
        auto rateRange = juce::NormalisableRange<float>(0.05f, 5.00f, 0.01f);
        rateRange.setSkewForCentre(0.5f);
        auto modRate = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("mod_rate", 1), "Mod Rate", rateRange, 0.40f, hzAttrs());
        auto dry = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("dry", 1), "Dry",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 100.0f, pctAttrs());
        auto wet = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wet", 1), "Wet",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 70.0f, pctAttrs());
        dampHighParam = dampHigh.get();
        dampMidParam = dampMid.get();
        dampLowParam = dampLow.get();
        harmonicsParam = harmonics.get();
        modDepthParam = modDepth.get();
        modRateParam = modRate.get();
        dryParam = dry.get();
        wetParam = wet.get();
        group->addChild(std::move(dampHigh));
        group->addChild(std::move(dampMid));
        group->addChild(std::move(dampLow));
        group->addChild(std::move(harmonics));
        group->addChild(std::move(modDepth));
        group->addChild(std::move(modRate));
        group->addChild(std::move(dry));
        group->addChild(std::move(wet));
        addParameterGroup(std::move(group));
    }
    {
        auto group = std::make_unique<Group>("cards", "Twelve Cards", "|");
        const juce::StringArray choices {
            "Jan Pine", "Feb Plum", "Mar Cherry", "Apr Wisteria",
            "May Iris", "Jun Peony", "Jul Bush Clover", "Aug Pampas",
            "Sep Chrysanthemum", "Oct Maple", "Nov Willow", "Dec Paulownia"
        };
        auto card = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("card", 1), "Card", choices, 0);
        cardParam = card.get();
        group->addChild(std::move(card));
        addParameterGroup(std::move(group));
    }

    engineF_.snapParams(currentParams());
    engineD_.snapParams(currentParams());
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
    return 12.0; // longest legal T60 (6 s x Aug card 1.6) + pre-delay, rounded up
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

yoinreverb::Params PluginProcessor::currentParams() const noexcept
{
    // One atomic load per parameter per block (AudioParameterFloat::get()
    // is the relaxed atomic load of the stored value; there is no APVTS
    // state tree in this plugin to read getRawParameterValue from).
    yoinreverb::Params p;
    p.preDelayMs = preDelayParam != nullptr ? preDelayParam->get() : 20.0f;
    p.earlyLevel = earlyLevelParam != nullptr ? earlyLevelParam->get() * 0.01f : 0.35f;
    p.edge = edgeParam != nullptr ? edgeParam->get() * 0.01f : 0.50f;
    p.wash = washParam != nullptr ? washParam->get() * 0.01f : 0.65f;
    p.decaySec = decayParam != nullptr ? decayParam->get() : 1.80f;
    p.sizePct = sizeParam != nullptr ? sizeParam->get() : 100.0f;
    p.dampHigh = dampHighParam != nullptr ? dampHighParam->get() * 0.01f : 0.35f;
    p.dampMid = dampMidParam != nullptr ? dampMidParam->get() * 0.01f : 0.20f;
    p.dampLow = dampLowParam != nullptr ? dampLowParam->get() * 0.01f : 0.10f;
    p.harmonics = harmonicsParam != nullptr ? harmonicsParam->get() * 0.01f : 0.20f;
    p.modDepth = modDepthParam != nullptr ? modDepthParam->get() * 0.01f : 0.18f;
    p.modRateHz = modRateParam != nullptr ? modRateParam->get() : 0.40f;
    p.dry = dryParam != nullptr ? dryParam->get() * 0.01f : 1.00f;
    p.wet = wetParam != nullptr ? wetParam->get() * 0.01f : 0.70f;
    p.card = cardParam != nullptr ? cardParam->getIndex() : 0;
    return p.sanitised();
}

void PluginProcessor::snapEngines() noexcept
{
    const auto p = currentParams();
    engineF_.snapParams(p);
    engineD_.snapParams(p);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    engineF_.prepare(sampleRate);
    engineD_.prepare(sampleRate);

    const auto scratchCount = static_cast<size_t>(std::max(1, samplesPerBlock));
    scratchFL_.assign(scratchCount, 0.0f);
    scratchFR_.assign(scratchCount, 0.0f);
    scratchDL_.assign(scratchCount, 0.0);
    scratchDR_.assign(scratchCount, 0.0);

    snapEngines();
    prepared_ = true;
}

void PluginProcessor::releaseResources()
{
    engineF_.reset();
    engineD_.reset();
    prepared_ = false;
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

template <typename SampleType>
void PluginProcessor::processAudio(juce::AudioBuffer<SampleType>& buffer) noexcept
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (numSamples <= 0 || ! prepared_)
        return;

    if (! (getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const int numChannels = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels());
    if (numChannels <= 0)
        return;

    const auto p = currentParams();
    engineF_.setParams(p);
    engineD_.setParams(p);

    SampleType* outL = mainOutput.getWritePointer(0);
    const SampleType* inL = mainInput.getReadPointer(0);

    if (numChannels > 1)
    {
        SampleType* outR = mainOutput.getWritePointer(1);
        const SampleType* inR = mainInput.getReadPointer(1);
        if constexpr (std::is_same_v<SampleType, float>)
            engineF_.processBlock(inL, inR, outL, outR, numSamples);
        else
            engineD_.processBlock(inL, inR, outL, outR, numSamples);
        return;
    }

    // Mono: run the stereo engine on duplicated input, average down.
    if constexpr (std::is_same_v<SampleType, float>)
    {
        const int chunk = scratchFL_.empty() ? numSamples : static_cast<int>(scratchFL_.size());
        for (int start = 0; start < numSamples; start += chunk)
        {
            const int n = std::min(chunk, numSamples - start);
            engineF_.processBlock(inL + start, inL + start, scratchFL_.data(), scratchFR_.data(), n);
            for (int i = 0; i < n; ++i)
                outL[start + i] = static_cast<float>(0.5 * (static_cast<double>(scratchFL_[static_cast<size_t>(i)])
                                                           + static_cast<double>(scratchFR_[static_cast<size_t>(i)])));
        }
    }
    else
    {
        const int chunk = scratchDL_.empty() ? numSamples : static_cast<int>(scratchDL_.size());
        for (int start = 0; start < numSamples; start += chunk)
        {
            const int n = std::min(chunk, numSamples - start);
            engineD_.processBlock(inL + start, inL + start, scratchDL_.data(), scratchDR_.data(), n);
            for (int i = 0; i < n; ++i)
                outL[start + i] = static_cast<SampleType>(0.5 * (scratchDL_[static_cast<size_t>(i)]
                                                                 + scratchDR_[static_cast<size_t>(i)]));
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
    return createYoinReverbEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = std::make_unique<juce::XmlElement>("yoinreverb");
    const struct { const juce::AudioParameterFloat* param; const char* id; } floats[] = {
        { preDelayParam, "pre_delay" }, { earlyLevelParam, "early_level" }, { edgeParam, "edge" },
        { washParam, "wash" }, { decayParam, "decay" }, { sizeParam, "size" },
        { dampHighParam, "damp_high" }, { dampMidParam, "damp_mid" }, { dampLowParam, "damp_low" },
        { harmonicsParam, "harmonics" }, { modDepthParam, "mod_depth" }, { modRateParam, "mod_rate" },
        { dryParam, "dry" }, { wetParam, "wet" },
    };
    for (const auto& entry : floats)
        if (entry.param != nullptr)
            xml->setAttribute(entry.id, static_cast<double>(entry.param->get()));
    xml->setAttribute("card", cardParam != nullptr ? cardParam->getIndex() : 0);
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || ! xmlState->hasTagName("yoinreverb"))
        return;

    const struct { juce::AudioParameterFloat* param; const char* id; } floats[] = {
        { preDelayParam, "pre_delay" }, { earlyLevelParam, "early_level" }, { edgeParam, "edge" },
        { washParam, "wash" }, { decayParam, "decay" }, { sizeParam, "size" },
        { dampHighParam, "damp_high" }, { dampMidParam, "damp_mid" }, { dampLowParam, "damp_low" },
        { harmonicsParam, "harmonics" }, { modDepthParam, "mod_depth" }, { modRateParam, "mod_rate" },
        { dryParam, "dry" }, { wetParam, "wet" },
    };
    for (const auto& entry : floats)
    {
        if (entry.param == nullptr || ! xmlState->hasAttribute(entry.id))
            continue;
        const double v = xmlState->getDoubleAttribute(entry.id, 0.0);
        const auto range = entry.param->range;
        // Corrupt values degrade to "unchanged", never to a blast.
        if (v >= static_cast<double>(range.start) && v <= static_cast<double>(range.end))
            entry.param->setValueNotifyingHost(range.convertTo0to1(static_cast<float>(v)));
    }

    if (cardParam != nullptr && xmlState->hasAttribute("card"))
    {
        const int idx = xmlState->getIntAttribute("card", 0);
        if (idx >= 0 && idx < cardParam->choices.size())
            cardParam->setValueNotifyingHost(
                static_cast<float>(idx) / static_cast<float>(std::max(1, cardParam->choices.size() - 1)));
    }

    if (prepared_)
        snapEngines();
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
