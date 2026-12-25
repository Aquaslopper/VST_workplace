#include "PluginProcessor.h"
#include "YoinReverbEditor.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <utility>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kDcBlockerHz = 15.0;
constexpr double kDelayGlideHz = 20.0;
constexpr double kRampSeconds = 0.02;
constexpr double kButterworthQ = 0.7071067811865476; // 1/sqrt(2) [DEF]
constexpr double kGoldenAngle = 2.39996322972865332; // pi * (3 - sqrt(5))

juce::NormalisableRange<float> skewedRange(float start, float end, float step, float centre)
{
    juce::NormalisableRange<float> range(start, end, step);
    range.setSkewForCentre(centre);
    return range;
}

// Formats with up to `places` decimals, dropping a trailing ".0" so the
// editor shows the mockup's integers ("32 ms", "64 %") at whole values.
juce::String formatTrimmed(double value, int places)
{
    auto text = juce::String(value, places);
    if (places > 0 && text.endsWith(".0"))
        text = text.dropLastCharacters(2);
    return text;
}

juce::String formatPreDelayMs(float value, int)
{
    return formatTrimmed(static_cast<double>(value), 1) + " ms";
}

float parseMs(const juce::String& text)
{
    const auto trimmed = text.trim();
    if (trimmed.endsWith("ms"))
        return static_cast<float>(trimmed.dropLastCharacters(2).getDoubleValue());
    if (trimmed.endsWith("s"))
        return static_cast<float>(trimmed.dropLastCharacters(1).getDoubleValue() * 1000.0);
    return static_cast<float>(trimmed.getDoubleValue());
}

juce::String formatDecay(float value, int)
{
    if (value < 1.0f)
        return juce::String(static_cast<double>(value) * 1000.0, 0) + " ms";
    return juce::String(static_cast<double>(value), 2) + " s";
}

float parseDecaySeconds(const juce::String& text)
{
    const auto trimmed = text.trim();
    if (trimmed.endsWith("ms"))
        return static_cast<float>(trimmed.dropLastCharacters(2).getDoubleValue() * 0.001);
    if (trimmed.endsWith("s"))
        return static_cast<float>(trimmed.dropLastCharacters(1).getDoubleValue());
    return static_cast<float>(trimmed.getDoubleValue());
}

juce::String formatPercent(float value, int)
{
    return formatTrimmed(static_cast<double>(value), 1) + " %";
}

float parsePercent(const juce::String& text)
{
    return static_cast<float>(text.trim().trimCharactersAtEnd("%").getDoubleValue());
}

juce::String formatDb(float value, int)
{
    return juce::String(static_cast<double>(value), 1) + " dB";
}

float parseDb(const juce::String& text)
{
    return static_cast<float>(text.trim().trimCharactersAtEnd("dB").getDoubleValue());
}

juce::String formatRateHz(float value, int)
{
    return juce::String(static_cast<double>(value), 2) + " Hz";
}

float parseHz(const juce::String& text)
{
    return static_cast<float>(text.trim().trimCharactersAtEnd("Hz").getDoubleValue());
}

juce::String formatCard(float value, int)
{
    const int index = juce::jlimit(0, PluginProcessor::kNumCards - 1,
                                   juce::roundToInt(value));
    return juce::String(PluginProcessor::kCardNames[index]);
}

float parseCard(const juce::String& text)
{
    const auto needle = text.trim().toLowerCase();
    for (int i = 0; i < PluginProcessor::kNumCards; ++i)
    {
        if (needle.contains(juce::String(PluginProcessor::kCardNames[i]).toLowerCase())
            || juce::String(PluginProcessor::kCardNames[i]).toLowerCase().contains(needle))
            return static_cast<float>(i);
    }
    return juce::jlimit(0.0f, static_cast<float>(PluginProcessor::kNumCards - 1),
                         static_cast<float>(needle.getDoubleValue()));
}

PluginProcessor::CardCoefficients cardCoefficientsAt(double cardValue)
{
    const double clamped = std::clamp(cardValue, 0.0,
                                      static_cast<double>(PluginProcessor::kNumCards - 1));
    const int lo = static_cast<int>(std::floor(clamped));
    const int hi = juce::jmin(lo + 1, PluginProcessor::kNumCards - 1);
    const double frac = clamped - static_cast<double>(lo);
    const auto& a = PluginProcessor::kCards[static_cast<size_t>(lo)];
    const auto& b = PluginProcessor::kCards[static_cast<size_t>(hi)];
    const auto lerp = [frac](double x, double y) { return x + frac * (y - x); };
    return { lerp(a.sizeMul, b.sizeMul),
             lerp(a.decayMul, b.decayMul),
             lerp(a.washAdd, b.washAdd),
             lerp(a.dampHighOffsetDb, b.dampHighOffsetDb),
             lerp(a.modMul, b.modMul),
             lerp(a.earlyMul, b.earlyMul) };
}

juce::AudioParameterFloat* addFloatParam(juce::AudioProcessorParameterGroup& group,
                                         const char* id, const char* name,
                                         juce::NormalisableRange<float> range, float defaultValue,
                                         const char* label,
                                         juce::String (*format)(float, int),
                                         float (*parse)(const juce::String&))
{
    auto* param = new juce::AudioParameterFloat(
        juce::ParameterID(id, 1), name, std::move(range), defaultValue,
        juce::AudioParameterFloatAttributes()
            .withLabel(label)
            .withStringFromValueFunction(format)
            .withValueFromStringFunction(parse));
    group.addChild(std::unique_ptr<juce::AudioParameterFloat>(param));
    return param;
}

double dbToGain(double db) noexcept
{
    return std::pow(10.0, db / 20.0);
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto registrationGroup = std::make_unique<juce::AudioProcessorParameterGroup>(
        "registration", "Registration", "|");
    preDelayParam = addFloatParam(*registrationGroup, "pre_delay", "Pre-Delay",
                                  skewedRange(0.0f, 200.0f, 0.1f, 40.0f), 32.0f,
                                  "ms", formatPreDelayMs, parseMs);
    earlyLevelParam = addFloatParam(*registrationGroup, "early_level", "Early Level",
                                    juce::NormalisableRange<float>(-24.0f, 0.0f, 0.1f), -6.0f,
                                    "dB", formatDb, parseDb);
    edgeParam = addFloatParam(*registrationGroup, "edge", "Edge",
                              juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 35.0f,
                              "%", formatPercent, parsePercent);

    auto bokashiGroup = std::make_unique<juce::AudioProcessorParameterGroup>(
        "bokashi", "Bokashi", "|");
    washParam = addFloatParam(*bokashiGroup, "wash", "Wash",
                              juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 64.0f,
                              "%", formatPercent, parsePercent);
    decayParam = addFloatParam(*bokashiGroup, "decay", "Decay",
                               skewedRange(0.4f, 8.0f, 0.01f, 2.5f), 3.8f,
                               "s", formatDecay, parseDecaySeconds);
    sizeParam = addFloatParam(*bokashiGroup, "size", "Size",
                              juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 55.0f,
                              "%", formatPercent, parsePercent);

    auto paperGroup = std::make_unique<juce::AudioProcessorParameterGroup>(
        "paper", "Paper", "|");
    dampHighParam = addFloatParam(*paperGroup, "damp_high", "Damping High",
                                  juce::NormalisableRange<float>(-18.0f, 0.0f, 0.1f), -3.2f,
                                  "dB", formatDb, parseDb);
    dampMidParam = addFloatParam(*paperGroup, "damp_mid", "Damping Mid",
                                 juce::NormalisableRange<float>(-18.0f, 0.0f, 0.1f), -1.0f,
                                 "dB", formatDb, parseDb);
    dampLowParam = addFloatParam(*paperGroup, "damp_low", "Damping Low",
                                 juce::NormalisableRange<float>(-18.0f, 0.0f, 0.1f), -0.5f,
                                 "dB", formatDb, parseDb);
    mineralParam = addFloatParam(*paperGroup, "mineral", "Mineral Pigment",
                                 juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 28.0f,
                                 "%", formatPercent, parsePercent);
    modDepthParam = addFloatParam(*paperGroup, "mod_depth", "Mod Depth",
                                  juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 22.0f,
                                  "%", formatPercent, parsePercent);
    modRateParam = addFloatParam(*paperGroup, "mod_rate", "Mod Rate",
                                 skewedRange(0.05f, 5.0f, 0.01f, 0.5f), 0.42f,
                                 "Hz", formatRateHz, parseHz);
    mixParam = addFloatParam(*paperGroup, "mix", "Mix",
                             juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 62.0f,
                             "%", formatPercent, parsePercent);

    auto cardsGroup = std::make_unique<juce::AudioProcessorParameterGroup>(
        "cards", "Cards", "|");
    cardParam = addFloatParam(*cardsGroup, "card", "Card",
                              juce::NormalisableRange<float>(0.0f, 11.0f, 0.01f), 10.0f,
                              "Card", formatCard, parseCard);

    addParameterGroup(std::move(registrationGroup));
    addParameterGroup(std::move(bokashiGroup));
    addParameterGroup(std::move(paperGroup));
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
    double maxDecayMul = 1.0;
    for (const auto& card : kCards)
        maxDecayMul = std::max(maxDecayMul, card.decayMul);
    // Decay parameter max (8 s) times the largest card multiplier.
    return 8.0 * maxDecayMul;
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

void PluginProcessor::resetDspState()
{
    for (auto& ring : fdnRings)
        ring.clear();
    for (auto& ring : preDelayRings)
        ring.clear();
    earlyRing.clear();
    for (auto& byChannel : diffuserXRings)
        for (auto& ring : byChannel)
            ring.clear();
    for (auto& byChannel : diffuserYRings)
        for (auto& ring : byChannel)
            ring.clear();

    dcPrevX.fill(0.0);
    dcPrevY.fill(0.0);
    for (auto& lineStates : dampStates)
        for (auto& state : lineStates)
            state = BiquadState {};
    earlyTapStates.fill(0.0);

    const double rateScale = currentSampleRate / kReferenceRate;
    const double sizeScale = 0.55 + 1.15 * std::clamp(static_cast<double>(sizeParam->get()), 0.0, 100.0) * 0.01;
    const auto card = cardCoefficientsAt(static_cast<double>(cardParam->get()));
    const int fdnCapacity = fdnRings[0].buffer.empty() ? 0
        : static_cast<int>(fdnRings[0].buffer.size());
    for (int i = 0; i < kNumLines; ++i)
    {
        // Deterministic asynchronous starting phases (golden-ratio spread).
        const double raw = static_cast<double>(i) * 0.3819660112501051;
        modPhases[static_cast<size_t>(i)] = raw - std::floor(raw);
        const double nominal = static_cast<double>(kBaseLengthsPrime[static_cast<size_t>(i)])
                               * rateScale * sizeScale * card.sizeMul;
        smoothedLengths[static_cast<size_t>(i)] = fdnCapacity > 8
            ? std::clamp(nominal, 16.0, static_cast<double>(fdnMaxLength))
            : nominal;
    }

    const int preCapacity = preDelayRings[0].buffer.empty() ? 0
        : static_cast<int>(preDelayRings[0].buffer.size());
    const double preTarget = static_cast<double>(preDelayParam->get()) * 0.001 * currentSampleRate;
    smoothedPreDelay = preCapacity > 8
        ? std::clamp(preTarget, 1.0, static_cast<double>(preCapacity - 4))
        : preTarget;

    writeCounter = 0;
    displayPeak.store(0.0f, std::memory_order_relaxed);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    currentSampleRate = sampleRate > 0.0 ? sampleRate : kReferenceRate;
    const double rateScale = currentSampleRate / kReferenceRate;

    double maxCardSizeMul = 1.0;
    double maxCardModMul = 1.0;
    for (const auto& card : kCards)
    {
        maxCardSizeMul = std::max(maxCardSizeMul, card.sizeMul);
        maxCardModMul = std::max(maxCardModMul, card.modMul);
    }

    const double sizeScaleMax = 1.70; // 0.55 + 1.15 at Size 100 %
    const int fdnRequired = static_cast<int>(std::ceil(
        static_cast<double>(kBaseLengthsPrime.back()) * rateScale * sizeScaleMax * maxCardSizeMul))
        + static_cast<int>(std::ceil(kMaxModDepthMs * maxCardModMul * 0.001 * currentSampleRate)) + 8;
    for (auto& ring : fdnRings)
        ring.prepare(fdnRequired);
    fdnMaxLength = fdnRequired - 4;

    const int preRequired = static_cast<int>(std::ceil(kMaxPreDelayMs * 0.001 * currentSampleRate)) + 8;
    for (auto& ring : preDelayRings)
        ring.prepare(preRequired);

    const int earlyRequired = static_cast<int>(std::ceil(140.0 * 0.001 * currentSampleRate)) + 8;
    earlyRing.prepare(earlyRequired);

    for (int stage = 0; stage < 4; ++stage)
    {
        const int required = static_cast<int>(std::ceil(
            static_cast<double>(kDiffuserDelaysPrime[static_cast<size_t>(stage)]) * rateScale)) + 4;
        for (int channel = 0; channel < kMaxChannels; ++channel)
        {
            diffuserXRings[static_cast<size_t>(channel)][static_cast<size_t>(stage)].prepare(required);
            diffuserYRings[static_cast<size_t>(channel)][static_cast<size_t>(stage)].prepare(required);
        }
    }

    // Injection / output patterns and per-line modulation detunes.
    for (int i = 0; i < kNumLines; ++i)
    {
        const double theta = static_cast<double>(i) * kGoldenAngle;
        injL[static_cast<size_t>(i)] = 0.25 * std::cos(theta);
        injR[static_cast<size_t>(i)] = 0.25 * std::sin(theta);
        outL[static_cast<size_t>(i)] = injL[static_cast<size_t>(i)];
        outR[static_cast<size_t>(i)] = injR[static_cast<size_t>(i)];

        const double raw = static_cast<double>(i) * 0.6180339887498949;
        modRateFactors[static_cast<size_t>(i)] = 0.92 + 0.16 * (raw - std::floor(raw));
    }

    // Early tap gains: pan law, then per-channel absolute-sum normalisation.
    std::array<double, kMaxChannels> sums { 0.0, 0.0 };
    for (int tap = 0; tap < kNumTaps; ++tap)
    {
        const auto& t = kEarlyTaps[static_cast<size_t>(tap)];
        const double panL = std::sqrt(std::max(0.0, (1.0 - static_cast<double>(t.pan)) * 0.5));
        const double panR = std::sqrt(std::max(0.0, (1.0 + static_cast<double>(t.pan)) * 0.5));
        earlyTapGains[0][static_cast<size_t>(tap)] = static_cast<double>(t.rawGain) * panL;
        earlyTapGains[1][static_cast<size_t>(tap)] = static_cast<double>(t.rawGain) * panR;
        sums[0] += earlyTapGains[0][static_cast<size_t>(tap)];
        sums[1] += earlyTapGains[1][static_cast<size_t>(tap)];
    }
    for (int channel = 0; channel < kMaxChannels; ++channel)
    {
        const double inv = sums[static_cast<size_t>(channel)] > 0.0
            ? 1.0 / sums[static_cast<size_t>(channel)] : 0.0;
        for (int tap = 0; tap < kNumTaps; ++tap)
            earlyTapGains[static_cast<size_t>(channel)][static_cast<size_t>(tap)] *= inv;
    }

    // Damping band angles: low shelf 120 Hz, peaking 1 kHz, high shelf 8 kHz,
    // each clamped below Nyquist (AGENTS.md §7).
    constexpr std::array<double, 3> bandHz { 120.0, 1000.0, 8000.0 };
    for (int band = 0; band < 3; ++band)
    {
        const double hz = std::min(bandHz[static_cast<size_t>(band)], currentSampleRate * 0.45);
        const double w = kTwoPi * hz / currentSampleRate;
        dampCos[static_cast<size_t>(band)] = std::cos(w);
        dampSin[static_cast<size_t>(band)] = std::sin(w);
        dampAlpha[static_cast<size_t>(band)] = dampSin[static_cast<size_t>(band)] / (2.0 * kButterworthQ);
    }

    dcAlpha = std::exp(-kTwoPi * kDcBlockerHz / currentSampleRate);
    glideAlpha = 1.0 - std::exp(-kTwoPi * kDelayGlideHz / currentSampleRate);

    preDelaySmooth.reset(currentSampleRate, kRampSeconds);
    earlyGainSmooth.reset(currentSampleRate, kRampSeconds);
    edgeSmooth.reset(currentSampleRate, kRampSeconds);
    washSmooth.reset(currentSampleRate, kRampSeconds);
    decaySmooth.reset(currentSampleRate, kRampSeconds);
    sizeSmooth.reset(currentSampleRate, kRampSeconds);
    dampHighSmooth.reset(currentSampleRate, kRampSeconds);
    dampMidSmooth.reset(currentSampleRate, kRampSeconds);
    dampLowSmooth.reset(currentSampleRate, kRampSeconds);
    mineralSmooth.reset(currentSampleRate, kRampSeconds);
    modDepthSmooth.reset(currentSampleRate, kRampSeconds);
    modRateSmooth.reset(currentSampleRate, kRampSeconds);
    mixSmooth.reset(currentSampleRate, kRampSeconds);
    cardSmooth.reset(currentSampleRate, kRampSeconds);

    const auto cardNow = cardCoefficientsAt(static_cast<double>(cardParam->get()));
    const double dampHighDb = std::clamp(static_cast<double>(dampHighParam->get())
                                             + cardNow.dampHighOffsetDb,
                                         -18.0, 0.0);
    preDelaySmooth.setCurrentAndTargetValue(static_cast<double>(preDelayParam->get()));
    earlyGainSmooth.setCurrentAndTargetValue(
        dbToGain(std::clamp(static_cast<double>(earlyLevelParam->get()), -24.0, 0.0)));
    edgeSmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(edgeParam->get()) * 0.01, 0.0, 1.0));
    washSmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(washParam->get()) * 0.01, 0.0, 1.0));
    decaySmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(decayParam->get()), 0.4, 8.0));
    sizeSmooth.setCurrentAndTargetValue(
        0.55 + 1.15 * std::clamp(static_cast<double>(sizeParam->get()) * 0.01, 0.0, 1.0));
    dampHighSmooth.setCurrentAndTargetValue(dbToGain(dampHighDb));
    dampMidSmooth.setCurrentAndTargetValue(
        dbToGain(std::clamp(static_cast<double>(dampMidParam->get()), -18.0, 0.0)));
    dampLowSmooth.setCurrentAndTargetValue(
        dbToGain(std::clamp(static_cast<double>(dampLowParam->get()), -18.0, 0.0)));
    mineralSmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(mineralParam->get()) * 0.01, 0.0, 1.0));
    modDepthSmooth.setCurrentAndTargetValue(
        std::clamp(static_cast<double>(modDepthParam->get()) * 0.01, 0.0, 1.0) * kMaxModDepthMs);
    modRateSmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(modRateParam->get()), 0.05, 5.0));
    mixSmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(mixParam->get()) * 0.01, 0.0, 1.0));
    cardSmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(cardParam->get()), 0.0, 11.0));

    resetDspState();
    setLatencySamples(0);
}

void PluginProcessor::releaseResources()
{
    resetDspState();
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

double PluginProcessor::readCubicClamped(const Ring& ring, double readPosition) const noexcept
{
    const double floorPos = std::floor(readPosition);
    const auto base = static_cast<std::int64_t>(floorPos);
    const double frac = readPosition - floorPos;
    const double p0 = static_cast<double>(ring.at(base - 1));
    const double p1 = static_cast<double>(ring.at(base));
    const double p2 = static_cast<double>(ring.at(base + 1));
    const double p3 = static_cast<double>(ring.at(base + 2));

    const double f2 = frac * frac;
    const double f3 = f2 * frac;
    double result = 0.5 * ((2.0 * p1)
                           + (-p0 + p2) * frac
                           + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * f2
                           + (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * f3);

    // Range-clamp to the four stored samples: the read can never exceed
    // them in magnitude (DSP_RULES.md §5).
    const double lo = std::min(std::min(p0, p1), std::min(p2, p3));
    const double hi = std::max(std::max(p0, p1), std::max(p2, p3));
    result = std::clamp(result, lo, hi);
    return clampState(result);
}

template <typename SampleType>
void PluginProcessor::processInternal(juce::AudioBuffer<SampleType>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const auto numChannels = juce::jmin(juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels()),
                                        kMaxChannels);

    if (numSamples <= 0 || numChannels <= 0 || fdnRings[0].buffer.empty()
        || preDelayRings[0].buffer.empty() || earlyRing.buffer.empty())
        return;

    const double sr = currentSampleRate;
    const double rateScale = sr / kReferenceRate;

    // Read each parameter once per block and hand the values to the smoothers.
    const double cardRaw = std::clamp(static_cast<double>(cardParam->get()), 0.0, 11.0);
    const auto cardBlock = cardCoefficientsAt(cardRaw);
    preDelaySmooth.setTargetValue(std::clamp(static_cast<double>(preDelayParam->get()), 0.0, kMaxPreDelayMs));
    earlyGainSmooth.setTargetValue(
        dbToGain(std::clamp(static_cast<double>(earlyLevelParam->get()), -24.0, 0.0)));
    edgeSmooth.setTargetValue(std::clamp(static_cast<double>(edgeParam->get()) * 0.01, 0.0, 1.0));
    washSmooth.setTargetValue(std::clamp(static_cast<double>(washParam->get()) * 0.01, 0.0, 1.0));
    decaySmooth.setTargetValue(std::clamp(static_cast<double>(decayParam->get()), 0.4, 8.0));
    sizeSmooth.setTargetValue(
        0.55 + 1.15 * std::clamp(static_cast<double>(sizeParam->get()) * 0.01, 0.0, 1.0));
    dampHighSmooth.setTargetValue(dbToGain(std::clamp(static_cast<double>(dampHighParam->get())
                                                          + cardBlock.dampHighOffsetDb,
                                                      -18.0, 0.0)));
    dampMidSmooth.setTargetValue(
        dbToGain(std::clamp(static_cast<double>(dampMidParam->get()), -18.0, 0.0)));
    dampLowSmooth.setTargetValue(
        dbToGain(std::clamp(static_cast<double>(dampLowParam->get()), -18.0, 0.0)));
    mineralSmooth.setTargetValue(std::clamp(static_cast<double>(mineralParam->get()) * 0.01, 0.0, 1.0));
    modDepthSmooth.setTargetValue(
        std::clamp(static_cast<double>(modDepthParam->get()) * 0.01, 0.0, 1.0) * kMaxModDepthMs);
    modRateSmooth.setTargetValue(std::clamp(static_cast<double>(modRateParam->get()), 0.05, 5.0));
    mixSmooth.setTargetValue(std::clamp(static_cast<double>(mixParam->get()) * 0.01, 0.0, 1.0));
    cardSmooth.setTargetValue(cardRaw);

    std::array<int, 4> diffuserDelays {};
    for (int stage = 0; stage < 4; ++stage)
        diffuserDelays[static_cast<size_t>(stage)] = std::max(
            1, static_cast<int>(std::lround(
                static_cast<double>(kDiffuserDelaysPrime[static_cast<size_t>(stage)]) * rateScale)));

    const int preCapacity = static_cast<int>(preDelayRings[0].buffer.size());

    SampleType* outChannels[kMaxChannels] = { nullptr, nullptr };
    const SampleType* inChannels[kMaxChannels] = { nullptr, nullptr };
    for (int channel = 0; channel < numChannels; ++channel)
    {
        outChannels[channel] = mainOutput.getWritePointer(channel);
        inChannels[channel] = mainInput.getReadPointer(channel);
    }

    // RBJ coefficient helpers ([b0,b1,b2,a1,a2], a0 normalised out). Gains
    // are cuts only: every section's magnitude lies between its cut gain
    // and unity, so the cascade can never exceed unity (see DESIGN.md).
    const auto makeLowShelf = [](double gainLin, double cosw, double alpha)
    {
        const double a = std::sqrt(std::max(gainLin, 1.0e-12));
        const double sqrtA = std::sqrt(a);
        const double b0 = a * ((a + 1.0) - (a - 1.0) * cosw + 2.0 * sqrtA * alpha);
        const double b1 = 2.0 * a * ((a - 1.0) - (a + 1.0) * cosw);
        const double b2 = a * ((a + 1.0) - (a - 1.0) * cosw - 2.0 * sqrtA * alpha);
        const double a0 = (a + 1.0) + (a - 1.0) * cosw + 2.0 * sqrtA * alpha;
        const double a1 = -2.0 * ((a - 1.0) + (a + 1.0) * cosw);
        const double a2 = (a + 1.0) + (a - 1.0) * cosw - 2.0 * sqrtA * alpha;
        const double inv = a0 != 0.0 ? 1.0 / a0 : 0.0;
        return std::array<double, 5> { b0 * inv, b1 * inv, b2 * inv, a1 * inv, a2 * inv };
    };
    const auto makeHighShelf = [](double gainLin, double cosw, double alpha)
    {
        const double a = std::sqrt(std::max(gainLin, 1.0e-12));
        const double sqrtA = std::sqrt(a);
        const double b0 = a * ((a + 1.0) + (a - 1.0) * cosw + 2.0 * sqrtA * alpha);
        const double b1 = -2.0 * a * ((a - 1.0) + (a + 1.0) * cosw);
        const double b2 = a * ((a + 1.0) + (a - 1.0) * cosw - 2.0 * sqrtA * alpha);
        const double a0 = (a + 1.0) - (a - 1.0) * cosw + 2.0 * sqrtA * alpha;
        const double a1 = 2.0 * ((a - 1.0) - (a + 1.0) * cosw);
        const double a2 = (a + 1.0) - (a - 1.0) * cosw - 2.0 * sqrtA * alpha;
        const double inv = a0 != 0.0 ? 1.0 / a0 : 0.0;
        return std::array<double, 5> { b0 * inv, b1 * inv, b2 * inv, a1 * inv, a2 * inv };
    };
    const auto makePeaking = [](double gainLin, double cosw, double alpha)
    {
        const double a = std::sqrt(std::max(gainLin, 1.0e-12));
        const double b0 = 1.0 + alpha * a;
        const double b1 = -2.0 * cosw;
        const double b2 = 1.0 - alpha * a;
        const double a0 = 1.0 + alpha / a;
        const double a1 = -2.0 * cosw;
        const double a2 = 1.0 - alpha / a;
        const double inv = a0 != 0.0 ? 1.0 / a0 : 0.0;
        return std::array<double, 5> { b0 * inv, b1 * inv, b2 * inv, a1 * inv, a2 * inv };
    };
    const auto applyBiquad = [](double x, BiquadState& state, const std::array<double, 5>& c)
    {
        const double y = c[0] * x + state.s1;
        // Every state write is range-sanitised and clamped (DSP_RULES.md §4).
        state.s1 = clampState(c[1] * x - c[3] * y + state.s2);
        state.s2 = clampState(c[2] * x - c[4] * y);
        return clampState(y);
    };

    double blockPeak = 0.0;

    for (int sample = 0; sample < numSamples; ++sample)
    {
        // Shared controls advance once per sample, never once per line/channel.
        const double preDelayMs = preDelaySmooth.getNextValue();
        const double earlyGain = earlyGainSmooth.getNextValue();
        const double edge = edgeSmooth.getNextValue();
        const double washRaw = washSmooth.getNextValue();
        const double decaySec = decaySmooth.getNextValue();
        const double sizeScaleRaw = sizeSmooth.getNextValue();
        const double dampHighGain = dampHighSmooth.getNextValue();
        const double dampMidGain = dampMidSmooth.getNextValue();
        const double dampLowGain = dampLowSmooth.getNextValue();
        const double mineral = mineralSmooth.getNextValue();
        const double modDepthMsRaw = modDepthSmooth.getNextValue();
        const double modRateHz = modRateSmooth.getNextValue();
        const double mix = mixSmooth.getNextValue();
        const double cardValue = cardSmooth.getNextValue();

        const auto card = cardCoefficientsAt(cardValue);
        const double washEff = std::clamp(washRaw + card.washAdd, 0.0, 1.0);
        const double sizeScaleEff = sizeScaleRaw * card.sizeMul;
        const double rtEff = std::max(decaySec * card.decayMul, 1.0e-6);
        const double gainsRatio = sizeScaleEff / rtEff; // g_i = exp(-3 ln10 * (base/44100) * gainsRatio)
        const double modDepthMs = modDepthMsRaw * card.modMul;
        const double earlyGainEff = earlyGain * card.earlyMul;
        const double edgeCoeff = 1.0 - 0.9 * edge;
        const double allpassCoeff = 0.30 + 0.45 * washEff;

        const double mineralDrive = 1.0 + 2.0 * mineral;
        const double mineralAsym = 0.25 * mineral;
        const double mineralOffset = mineral > 0.0 ? std::tanh(mineralAsym) : 0.0;

        const auto coeffLow = makeLowShelf(dampLowGain, dampCos[0], dampAlpha[0]);
        const auto coeffMid = makePeaking(dampMidGain, dampCos[1], dampAlpha[1]);
        const auto coeffHigh = makeHighShelf(dampHighGain, dampCos[2], dampAlpha[2]);

        const std::int64_t now = writeCounter;

        const double dryL = sanitize(static_cast<double>(inChannels[0][sample]));
        const double dryR = numChannels > 1
            ? sanitize(static_cast<double>(inChannels[1][sample])) : dryL;

        // --- Pre-delay (Section I) ---
        const double preTarget = std::clamp(preDelayMs * 0.001 * sr, 1.0,
                                            static_cast<double>(preCapacity - 4));
        smoothedPreDelay = std::clamp(smoothedPreDelay + glideAlpha * (preTarget - smoothedPreDelay),
                                      1.0, static_cast<double>(preCapacity - 4));
        const double predL = readCubicClamped(preDelayRings[0], static_cast<double>(now) - smoothedPreDelay);
        const double predR = readCubicClamped(preDelayRings[1], static_cast<double>(now) - smoothedPreDelay);
        preDelayRings[0].write(now, static_cast<float>(std::clamp(dryL, -kSafetyClamp, kSafetyClamp)));
        preDelayRings[1].write(now, static_cast<float>(std::clamp(dryR, -kSafetyClamp, kSafetyClamp)));

        // --- Early reflections: 24 taps over the mono history ---
        double earlyL = 0.0;
        double earlyR = 0.0;
        for (int tap = 0; tap < kNumTaps; ++tap)
        {
            const auto& t = kEarlyTaps[static_cast<size_t>(tap)];
            const double tapValue = readCubicClamped(
                earlyRing, static_cast<double>(now) - static_cast<double>(t.timeMs) * 0.001 * sr);
            double& state = earlyTapStates[static_cast<size_t>(tap)];
            state = edge == 0.0 ? tapValue : sanitize(state + edgeCoeff * (tapValue - state));
            state = std::clamp(state, -kStateCeiling, kStateCeiling);
            earlyL += state * earlyTapGains[0][static_cast<size_t>(tap)];
            earlyR += state * earlyTapGains[1][static_cast<size_t>(tap)];
        }
        earlyRing.write(now, static_cast<float>(std::clamp((predL + predR) * 0.5,
                                                           -kSafetyClamp, kSafetyClamp)));

        // --- Input diffusers (Section II, Bokashi) ---
        double diffL = predL;
        double diffR = predR;
        {
            double stageIn[2] = { predL, predR };
            for (int stage = 0; stage < 4; ++stage)
            {
                const std::int64_t d = diffuserDelays[static_cast<size_t>(stage)];
                for (int channel = 0; channel < kMaxChannels; ++channel)
                {
                    const size_t ch = static_cast<size_t>(channel);
                    const double xPrev = static_cast<double>(
                        diffuserXRings[ch][static_cast<size_t>(stage)].at(now - d));
                    const double yPrev = static_cast<double>(
                        diffuserYRings[ch][static_cast<size_t>(stage)].at(now - d));
                    double y = -allpassCoeff * stageIn[channel] + xPrev + allpassCoeff * yPrev;
                    y = clampState(y);
                    diffuserXRings[ch][static_cast<size_t>(stage)].write(
                        now, static_cast<float>(stageIn[channel]));
                    diffuserYRings[ch][static_cast<size_t>(stage)].write(now, static_cast<float>(y));
                    stageIn[channel] = y;
                }
            }
            diffL = washEff == 0.0 ? predL : (1.0 - washEff) * predL + washEff * stageIn[0];
            diffR = washEff == 0.0 ? predR : (1.0 - washEff) * predR + washEff * stageIn[1];
        }

        // --- FDN lines: read -> DC block -> damping -> mineral ---
        std::array<double, kNumLines> lineOut {};
        for (int line = 0; line < kNumLines; ++line)
        {
            const size_t idx = static_cast<size_t>(line);
            double phase = modPhases[idx] + (modRateHz * modRateFactors[idx]) / sr;
            if (phase >= 1.0)
                phase -= 1.0;
            if (!(phase >= 0.0 && phase < 1.0))
                phase = 0.0;
            modPhases[idx] = phase;

            const double modOffset = std::sin(kTwoPi * phase) * modDepthMs * 0.001 * sr;
            const double nominal = static_cast<double>(kBaseLengthsPrime[idx]) * rateScale * sizeScaleEff;
            const double target = std::clamp(nominal + modOffset, 16.0,
                                             static_cast<double>(fdnMaxLength));
            double len = smoothedLengths[idx] + glideAlpha * (target - smoothedLengths[idx]);
            len = std::clamp(len, 16.0, static_cast<double>(fdnMaxLength));
            smoothedLengths[idx] = len;

            const double delayedRaw = readCubicClamped(fdnRings[idx], static_cast<double>(now) - len);

            const double dcOut = clampState(dcAlpha * (dcPrevY[idx] + delayedRaw - dcPrevX[idx]));
            dcPrevX[idx] = clampState(delayedRaw);
            dcPrevY[idx] = dcOut;

            double v = dcOut;
            v = applyBiquad(v, dampStates[idx][0], coeffLow);
            v = applyBiquad(v, dampStates[idx][1], coeffMid);
            v = applyBiquad(v, dampStates[idx][2], coeffHigh);

            if (mineral > 0.0)
            {
                const double shaped = (std::tanh(mineralDrive * v + mineralAsym) - mineralOffset)
                                      / mineralDrive;
                v = (1.0 - mineral) * v + mineral * shaped;
            }
            lineOut[idx] = clampState(v);
        }

        // --- Hadamard scattering, feedback product clip, injection, write ---
        for (int line = 0; line < kNumLines; ++line)
        {
            const size_t idx = static_cast<size_t>(line);
            double scatteredSum = 0.0;
            for (int other = 0; other < kNumLines; ++other)
            {
                const unsigned bits = static_cast<unsigned>(line & other);
                int parity = 0;
                unsigned b = bits;
                while (b != 0u)
                {
                    parity ^= static_cast<int>(b & 1u);
                    b >>= 1u;
                }
                scatteredSum += (parity == 0 ? lineOut[static_cast<size_t>(other)]
                                             : -lineOut[static_cast<size_t>(other)]);
            }
            const double scattered = 0.25 * scatteredSum;

            const double exponent = -3.0 * 2.302585092994046
                                    * (static_cast<double>(kBaseLengthsPrime[idx]) / kReferenceRate)
                                    * gainsRatio;
            const double feedbackGain = std::clamp(std::exp(exponent), 0.0, kMaxFeedbackGain);

            const double product = scattered * feedbackGain;
            const double clipped = kFeedbackClipCeiling
                                   * std::tanh(product / kFeedbackClipCeiling);
            const double injection = injL[idx] * diffL + injR[idx] * diffR;
            const double writeSample = std::clamp(sanitize(injection + clipped),
                                                  -kSafetyClamp, kSafetyClamp);
            fdnRings[idx].write(now, static_cast<float>(writeSample));
        }

        double wetFdnL = 0.0;
        double wetFdnR = 0.0;
        for (int line = 0; line < kNumLines; ++line)
        {
            const size_t idx = static_cast<size_t>(line);
            wetFdnL += outL[idx] * lineOut[idx];
            wetFdnR += outR[idx] * lineOut[idx];
        }

        // --- Mix (exact branches at both ends) and the §7 final guard ---
        const double wetL = earlyL * earlyGainEff + wetFdnL;
        const double wetR = earlyR * earlyGainEff + wetFdnR;

        double outLDouble = mix == 0.0 ? dryL
                            : mix == 1.0 ? wetL
                                         : (1.0 - mix) * dryL + mix * wetL;
        double outRDouble = mix == 0.0 ? dryR
                            : mix == 1.0 ? wetR
                                         : (1.0 - mix) * dryR + mix * wetR;

        outLDouble = std::clamp(sanitize(outLDouble), -kSafetyClamp, kSafetyClamp);
        outRDouble = std::clamp(sanitize(outRDouble), -kSafetyClamp, kSafetyClamp);

        outChannels[0][sample] = static_cast<SampleType>(outLDouble);
        if (numChannels > 1)
            outChannels[1][sample] = static_cast<SampleType>(outRDouble);

        const double magnitude = std::max(std::abs(outLDouble), std::abs(outRDouble));
        if (magnitude > blockPeak)
            blockPeak = magnitude;

        ++writeCounter;
    }

    displayPeak.store(static_cast<float>(blockPeak), std::memory_order_relaxed);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    processInternal(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    processInternal(buffer);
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
    auto xml = std::make_unique<juce::XmlElement>("yoinreverb");
    for (auto* parameter : getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
        if (withId == nullptr)
            continue;
        if (auto* floatParam = dynamic_cast<juce::AudioParameterFloat*>(parameter))
            xml->setAttribute(withId->paramID, static_cast<double>(floatParam->get()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || !xmlState->hasTagName("yoinreverb"))
        return;

    for (auto* parameter : getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
        if (withId == nullptr || !xmlState->hasAttribute(withId->paramID))
            continue;
        const double stored = xmlState->getDoubleAttribute(withId->paramID, 0.0);
        if (auto* floatParam = dynamic_cast<juce::AudioParameterFloat*>(parameter))
            floatParam->setValueNotifyingHost(floatParam->convertTo0to1(static_cast<float>(stored)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
