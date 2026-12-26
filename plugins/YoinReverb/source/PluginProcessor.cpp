#include "PluginProcessor.h"
#include "YoinReverbEditor.h"

#include <cmath>
#include <cstring>
#include <memory>

namespace
{

// --- text conversion (parameter-rules §2.5, defined once here) ---

float parseNumericText(const juce::String& text)
{
    juce::String numeric;
    for (int i = 0; i < text.length(); ++i)
    {
        const juce::juce_wchar c = text[i];
        if ((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+')
            numeric << c;
    }
    return numeric.isEmpty() ? 0.0f : static_cast<float>(numeric.getDoubleValue());
}

juce::String percentText(float v)
{
    return juce::String(static_cast<double>(std::round(v)), 0) + " %";
}

juce::String decibelText(float v)
{
    return juce::String(static_cast<double>(v), 1) + " dB";
}

juce::String millisecondText(float v)
{
    return v < 9.95f ? juce::String(static_cast<double>(v), 1) + " ms"
                     : juce::String(static_cast<double>(v), 0) + " ms";
}

juce::String hertzText(float v)
{
    return juce::String(static_cast<double>(v), 2) + " Hz";
}

juce::AudioParameterFloat* makePercent(const char* id, const char* name, float defaultValue)
{
    juce::NormalisableRange<float> range { 0.0f, 100.0f, 0.1f };
    auto attrs = juce::AudioParameterFloatAttributes {}
                     .withLabel("%")
                     .withStringFromValueFunction([](float v, int) { return percentText(v); })
                     .withValueFromStringFunction(parseNumericText);
    return new juce::AudioParameterFloat(juce::ParameterID { id, 1 }, name, range, defaultValue, attrs);
}

juce::AudioParameterFloat* makeDecibel(const char* id, const char* name, float lo, float hi, float def)
{
    juce::NormalisableRange<float> range { lo, hi, 0.1f };
    auto attrs = juce::AudioParameterFloatAttributes {}
                     .withLabel("dB")
                     .withStringFromValueFunction([](float v, int) { return decibelText(v); })
                     .withValueFromStringFunction(parseNumericText);
    return new juce::AudioParameterFloat(juce::ParameterID { id, 1 }, name, range, def, attrs);
}

} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    // Panel I — The Registration Notch.
    {
        juce::NormalisableRange<float> range { 0.0f, 200.0f, 0.1f };
        range.setSkewForCentre(40.0f); // interior centre: fine resolution at short pre-delays
        auto attrs = juce::AudioParameterFloatAttributes {}
                         .withLabel("ms")
                         .withStringFromValueFunction([](float v, int) { return millisecondText(v); })
                         .withValueFromStringFunction(parseNumericText);
        addParameter(new juce::AudioParameterFloat(juce::ParameterID { "pre_delay", 1 }, "Pre-Delay",
                                                   range, 20.0f, attrs));
    }
    addParameter(makeDecibel("early_level", "Early Level", -60.0f, 0.0f, -12.0f));
    addParameter(makePercent("edge", "Edge", 50.0f));

    // Panel II — Bokashi in Code.
    addParameter(makePercent("wash", "Wash", 50.0f));
    addParameter(makePercent("decay", "Decay", 55.0f));
    addParameter(makePercent("size", "Size", 50.0f));

    // Panel III — The Absorbency of Paper.
    addParameter(makePercent("damping_high", "Damping High", 45.0f));
    addParameter(makePercent("damping_mid", "Damping Mid", 30.0f));
    addParameter(makePercent("damping_low", "Damping Low", 20.0f));
    addParameter(makePercent("harmonics", "Harmonics", 0.0f));
    addParameter(makePercent("mod_depth", "Mod Depth", 35.0f));
    {
        juce::NormalisableRange<float> range { 0.05f, 8.0f, 0.01f };
        range.setSkewForCentre(0.6f); // interior centre: fine resolution at slow drift rates
        auto attrs = juce::AudioParameterFloatAttributes {}
                         .withLabel("Hz")
                         .withStringFromValueFunction([](float v, int) { return hertzText(v); })
                         .withValueFromStringFunction(parseNumericText);
        addParameter(new juce::AudioParameterFloat(juce::ParameterID { "mod_rate", 1 }, "Mod Rate",
                                                   range, 0.4f, attrs));
    }
    addParameter(makeDecibel("dry_level", "Dry", -60.0f, 6.0f, 0.0f));
    addParameter(makeDecibel("wet_level", "Wet", -60.0f, 6.0f, -6.0f));

    // The Twelve Cards (strip order, January..December).
    static const char* const cardIds[12] = {
        "card_matsu", "card_ume", "card_sakura", "card_fuji", "card_ayame", "card_botan",
        "card_hagi", "card_susuki", "card_kiku", "card_momiji", "card_yanagi", "card_kiri"
    };
    static const char* const cardNames[12] = {
        "Card Matsu", "Card Ume", "Card Sakura", "Card Fuji", "Card Ayame", "Card Botan",
        "Card Hagi", "Card Susuki", "Card Kiku", "Card Momiji", "Card Yanagi", "Card Kiri"
    };
    for (int i = 0; i < 12; ++i)
        addParameter(new juce::AudioParameterBool(juce::ParameterID { cardIds[i], 1 }, cardNames[i], false));

    // Cache typed pointers after registration; reads in the audio
    // thread are AudioParameterFloat::get() atomic loads, once per block.
    auto findFloat = [this](const char* id) -> juce::AudioParameterFloat* {
        for (auto* p : getParameters())
            if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                if (withId->paramID == id)
                    return dynamic_cast<juce::AudioParameterFloat*>(p);
        return nullptr;
    };
    auto findBool = [this](const char* id) -> juce::AudioParameterBool* {
        for (auto* p : getParameters())
            if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                if (withId->paramID == id)
                    return dynamic_cast<juce::AudioParameterBool*>(p);
        return nullptr;
    };
    preDelayParam = findFloat("pre_delay");
    earlyLevelParam = findFloat("early_level");
    edgeParam = findFloat("edge");
    washParam = findFloat("wash");
    decayParam = findFloat("decay");
    sizeParam = findFloat("size");
    dampHighParam = findFloat("damping_high");
    dampMidParam = findFloat("damping_mid");
    dampLowParam = findFloat("damping_low");
    harmonicsParam = findFloat("harmonics");
    modDepthParam = findFloat("mod_depth");
    modRateParam = findFloat("mod_rate");
    dryParam = findFloat("dry_level");
    wetParam = findFloat("wet_level");
    for (int i = 0; i < 12; ++i)
        cardParams[static_cast<size_t>(i)] = findBool(cardIds[i]);
}

PluginProcessor::~PluginProcessor() = default;

const juce::String PluginProcessor::getName() const { return JucePlugin_Name; }

bool PluginProcessor::acceptsMidi() const { return false; }
bool PluginProcessor::producesMidi() const { return false; }
bool PluginProcessor::isMidiEffect() const { return false; }

double PluginProcessor::getTailLengthSeconds() const
{
    const double decay01 = decayParam != nullptr ? static_cast<double>(decayParam->get()) / 100.0 : 0.55;
    std::uint32_t mask = 0;
    for (int i = 0; i < 12; ++i)
    {
        auto* card = cardParams[static_cast<size_t>(i)];
        if (card != nullptr && card->get())
            mask |= (1u << static_cast<unsigned>(i));
    }
    const auto morph = yoin::morphForMask(mask);
    return yoin::rt60Seconds(decay01, morph[yoin::kMorphDecayMul]);
}

int PluginProcessor::getNumPrograms() { return 1; }
int PluginProcessor::getCurrentProgram() { return 0; }
void PluginProcessor::setCurrentProgram(int index) { juce::ignoreUnused(index); }

const juce::String PluginProcessor::getProgramName(int index)
{
    juce::ignoreUnused(index);
    return "Default"; // required by VST3 validation
}

void PluginProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

yoin::Params PluginProcessor::loadParams() const noexcept
{
    auto load = [](const juce::AudioParameterFloat* param, float fallback) noexcept {
        return param != nullptr ? param->get() : fallback;
    };
    yoin::Params p;
    p.preDelayMs = load(preDelayParam, 20.0f);
    p.earlyGainLin = yoin::dbToGain(static_cast<double>(load(earlyLevelParam, -12.0f)));
    p.edge01 = load(edgeParam, 50.0f) / 100.0;
    p.wash01 = load(washParam, 50.0f) / 100.0;
    p.decay01 = load(decayParam, 55.0f) / 100.0;
    p.size01 = load(sizeParam, 50.0f) / 100.0;
    p.dampHigh01 = load(dampHighParam, 45.0f) / 100.0;
    p.dampMid01 = load(dampMidParam, 30.0f) / 100.0;
    p.dampLow01 = load(dampLowParam, 20.0f) / 100.0;
    p.harmonics01 = load(harmonicsParam, 0.0f) / 100.0;
    p.modDepth01 = load(modDepthParam, 35.0f) / 100.0;
    p.modRateHz = load(modRateParam, 0.4f);
    p.dryGainLin = yoin::dbToGain(static_cast<double>(load(dryParam, 0.0f)));
    p.wetGainLin = yoin::dbToGain(static_cast<double>(load(wetParam, -6.0f)));
    std::uint32_t mask = 0;
    for (int i = 0; i < 12; ++i)
    {
        auto* card = cardParams[static_cast<size_t>(i)];
        if (card != nullptr && card->get())
            mask |= (1u << static_cast<unsigned>(i));
    }
    p.cardMask = mask;
    return p;
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock); // per-sample engine: no block buffers exist
    const auto params = loadParams();
    floatEngine.prepare(sampleRate, params);
    doubleEngine.prepare(sampleRate, params);
    setLatencySamples(0); // all processing is causal; pre-delay is a wet-path effect parameter
}

void PluginProcessor::releaseResources()
{
    // Buffers are intentionally retained: processBlock must never
    // dereference freed storage, and the engine allocates nothing
    // per block, so there is nothing to release for safety.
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

bool PluginProcessor::supportsDoublePrecisionProcessing() const { return true; }

template <typename Sample>
void PluginProcessor::process(juce::AudioBuffer<Sample>& buffer)
{
    juce::ScopedNoDenormals noDenormals;
    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    const int numChannels = juce::jmin(totalNumInputChannels, totalNumOutputChannels);
    if (numChannels <= 0 || numSamples <= 0)
        return;

    const auto params = loadParams(); // one atomic snapshot per block

    Sample* left = buffer.getWritePointer(0);
    Sample* right = numChannels > 1 && totalNumOutputChannels > 1 ? buffer.getWritePointer(1) : nullptr;

    if constexpr (std::is_same_v<Sample, float>)
        floatEngine.processBlock(left, right, numSamples, params);
    else
        doubleEngine.processBlock(left, right, numSamples, params);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    process(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    process(buffer);
}

bool PluginProcessor::hasEditor() const { return true; }

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new YoinReverbEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = std::make_unique<juce::XmlElement>("yoinreverb");
    xml->setAttribute("version", 1);
    for (auto* param : getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml->setAttribute(withId->paramID, static_cast<double>(param->getValue()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || !xmlState->hasTagName("yoinreverb"))
        return; // corrupt/foreign state: keep safe defaults (DESIGN.md §10)

    for (auto* param : getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param);
        if (withId == nullptr || !xmlState->hasAttribute(withId->paramID))
            continue;
        const double normalised = xmlState->getDoubleAttribute(withId->paramID, param->getValue());
        param->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, normalised)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
