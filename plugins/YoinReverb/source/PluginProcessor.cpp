#include "PluginProcessor.h"
#include "YoinReverbEditor.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <utility>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kDcBlockerHz = 15.0;
constexpr double kRampSeconds = 0.02;
constexpr double kCardRampSeconds = 0.5;
constexpr double kMaxPredelayMs = 200.0;
constexpr double kModulationMaxMs = 3.0;
constexpr double kDiffuserGain = 0.75;
constexpr double kLowBandTrim = 0.55;
constexpr double kSizeMaxFactor = 2.0;
constexpr double kLn1000 = 6.907755278982137; // -60 dB time constant [DEF]

// Prime diffuser delays at the 44.1 kHz reference (samples), L then R.
constexpr std::array<double, PluginProcessor::kNumDiffuserStages> kDiffuserDelays44 { 157.0, 277.0, 197.0, 331.0 };
// Asynchronous per-line modulation rates in Hz [DESIGN: slow, mutually incommensurate drift].
constexpr std::array<double, PluginProcessor::kNumLines> kModulationRatesHz {
    0.17, 0.31, 0.13, 0.43, 0.23, 0.59, 0.19, 0.37,
    0.53, 0.27, 0.67, 0.15, 0.41, 0.21, 0.73, 0.33
};

// Early Reflections is a level in dB; below the bottom of the range it is
// exactly silent by branch, never a small residual gain.
double earlyGainFromDb(double db) noexcept
{
    if (db <= -47.9)
        return 0.0;
    return std::clamp(juce::Decibels::decibelsToGain(std::clamp(db, -48.0, 6.0)), 0.0, 2.0);
}

int wrapIndex(int pos, int length) noexcept
{
    int idx = pos % length;
    return idx < 0 ? idx + length : idx;
}

double onePoleCoeff(double cutoffHz, double sampleRate) noexcept
{
    const double clampedHz = std::clamp(cutoffHz, 1.0, sampleRate * 0.45);
    return 1.0 - std::exp(-kTwoPi * clampedHz / sampleRate);
}

// Linear interpolation: weights sum to 1, so a read never exceeds the stored samples.
double readLinear(const std::vector<float>& ring, int writePos, double delaySamples) noexcept
{
    const int length = static_cast<int>(ring.size());
    if (length <= 0)
        return 0.0;
    const double delay = std::clamp(delaySamples, 0.0, static_cast<double>(length - 1));
    const int base = static_cast<int>(std::floor(delay));
    const double frac = delay - static_cast<double>(base);
    const double a = static_cast<double>(ring[static_cast<size_t>(wrapIndex(writePos - 1 - base, length))]);
    const double b = static_cast<double>(ring[static_cast<size_t>(wrapIndex(writePos - 2 - base, length))]);
    return frac == 0.0 ? a : a + frac * (b - a);
}

// Catmull-Rom cubic clamped to the tap range: smooth fractional reads that
// can never boost above the stored samples (DSP_RULES.md §5).
double readCubicClamped(const std::vector<float>& ring, int writePos, double delaySamples) noexcept
{
    const int length = static_cast<int>(ring.size());
    if (length <= 0)
        return 0.0;
    const double delay = std::clamp(delaySamples, 2.0, static_cast<double>(length - 1));
    const int base = static_cast<int>(std::floor(delay));
    const double frac = delay - static_cast<double>(base);
    const double p0 = static_cast<double>(ring[static_cast<size_t>(wrapIndex(writePos - base, length))]);
    const double p1 = static_cast<double>(ring[static_cast<size_t>(wrapIndex(writePos - 1 - base, length))]);
    const double p2 = static_cast<double>(ring[static_cast<size_t>(wrapIndex(writePos - 2 - base, length))]);
    const double p3 = static_cast<double>(ring[static_cast<size_t>(wrapIndex(writePos - 3 - base, length))]);
    if (frac == 0.0)
        return p1;
    const double f2 = frac * frac;
    const double value = 0.5 * ((2.0 * p1)
                                + (-p0 + p2) * frac
                                + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * f2
                                + (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * f2 * frac);
    const double lo = std::min(std::min(p0, p1), std::min(p2, p3));
    const double hi = std::max(std::max(p0, p1), std::max(p2, p3));
    return std::clamp(value, lo, hi);
}

juce::NormalisableRange<float> skewedRange(float start, float end, float step, float centre)
{
    juce::NormalisableRange<float> range(start, end, step);
    range.setSkewForCentre(centre);
    return range;
}

juce::String formatMs(float value, int)
{
    return juce::String(static_cast<double>(value), 1) + " ms";
}

float parseMs(const juce::String& text)
{
    return static_cast<float>(text.trim().trimCharactersAtEnd("ms").getDoubleValue());
}

juce::String formatSeconds(float value, int)
{
    if (value >= 1.0f)
        return juce::String(static_cast<double>(value), 2) + " s";
    return juce::String(static_cast<double>(value) * 1000.0, 0) + " ms";
}

float parseSeconds(const juce::String& text)
{
    const auto trimmed = text.trim();
    if (trimmed.endsWith("ms"))
        return static_cast<float>(trimmed.dropLastCharacters(2).getDoubleValue() / 1000.0);
    if (trimmed.endsWith("s"))
        return static_cast<float>(trimmed.dropLastCharacters(1).getDoubleValue());
    return static_cast<float>(trimmed.getDoubleValue());
}

juce::String formatHz(float value, int)
{
    if (value >= 1000.0f)
        return juce::String(static_cast<double>(value) / 1000.0, 2) + " kHz";
    return juce::String(static_cast<double>(value), 0) + " Hz";
}

float parseHz(const juce::String& text)
{
    const auto trimmed = text.trim();
    if (trimmed.endsWith("kHz"))
        return static_cast<float>(trimmed.dropLastCharacters(3).getDoubleValue() * 1000.0);
    if (trimmed.endsWith("Hz"))
        return static_cast<float>(trimmed.dropLastCharacters(2).getDoubleValue());
    return static_cast<float>(trimmed.getDoubleValue());
}

juce::String formatPercent(float value, int)
{
    return juce::String(static_cast<double>(value), 0) + " %";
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

juce::StringArray makeCardChoices()
{
    return {
        "Jan - Matsu (Pine & Crane)",
        "Feb - Ume (Plum & Bush Warbler)",
        "Mar - Sakura (Cherry & Nightingale)",
        "Apr - Fuji (Wisteria & Cuckoo)",
        "May - Shobu (Iris & Bridge)",
        "Jun - Botan (Peony & Butterflies)",
        "Jul - Hagi (Bush Clover & Boar)",
        "Aug - Susuki (Pampas & Moon)",
        "Sep - Kiku (Chrysanthemum & Sake Cup)",
        "Oct - Momiji (Maple & Deer)",
        "Nov - Yanagi (Willow & Rain)",
        "Dec - Kiri (Paulownia & Phoenix)"
    };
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
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto spaceGroup = std::make_unique<juce::AudioProcessorParameterGroup>("space", "Space", "|");
    predelayParam = addFloatParam(*spaceGroup, "predelay", "Pre-Delay",
                                  skewedRange(0.0f, 200.0f, 0.1f, 40.0f), 15.0f,
                                  "ms", formatMs, parseMs);
    earlyParam = addFloatParam(*spaceGroup, "early", "Early",
                               juce::NormalisableRange<float>(-48.0f, 6.0f, 0.1f), -5.0f,
                               "dB", formatDb, parseDb);
    sizeParam = addFloatParam(*spaceGroup, "size", "Size",
                              juce::NormalisableRange<float>(25.0f, 200.0f, 0.1f), 100.0f,
                              "%", formatPercent, parsePercent);
    decayParam = addFloatParam(*spaceGroup, "decay", "Decay",
                               skewedRange(0.3f, 12.0f, 0.01f, 2.5f), 3.2f,
                               "s", formatSeconds, parseSeconds);

    auto paperGroup = std::make_unique<juce::AudioProcessorParameterGroup>("paper", "Paper", "|");
    washParam = addFloatParam(*paperGroup, "wash", "Wash",
                              juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 70.0f,
                              "%", formatPercent, parsePercent);
    dampingParam = addFloatParam(*paperGroup, "damping", "Damping",
                                 skewedRange(400.0f, 18000.0f, 1.0f, 4000.0f), 6000.0f,
                                 "Hz", formatHz, parseHz);
    lowParam = addFloatParam(*paperGroup, "low", "Low",
                             skewedRange(20.0f, 500.0f, 0.1f, 100.0f), 120.0f,
                             "Hz", formatHz, parseHz);
    modulationParam = addFloatParam(*paperGroup, "modulation", "Modulation",
                                    juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f,
                                    "%", formatPercent, parsePercent);

    auto inkGroup = std::make_unique<juce::AudioProcessorParameterGroup>("ink", "Ink", "|");
    pigmentParam = addFloatParam(*inkGroup, "pigment", "Mineral",
                                 juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f,
                                 "%", formatPercent, parsePercent);
    auto* card = new juce::AudioParameterChoice(juce::ParameterID("card", 1), "Card",
                                                makeCardChoices(), 0);
    inkGroup->addChild(std::unique_ptr<juce::AudioParameterChoice>(card));
    cardParam = card;
    mixParam = addFloatParam(*inkGroup, "mix", "Mix",
                             juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 35.0f,
                             "%", formatPercent, parsePercent);
    outputParam = addFloatParam(*inkGroup, "output", "Output",
                                juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
                                "dB", formatDb, parseDb);

    addParameterGroup(std::move(spaceGroup));
    addParameterGroup(std::move(paperGroup));
    addParameterGroup(std::move(inkGroup));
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
    // Longest effective decay: 12 s knob x the largest card decay factor (1.30) = 15.6 s.
    return 18.0;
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

void PluginProcessor::allocateRings(double sampleRate)
{
    const double sr = sampleRate;
    const int predelayCapacity = static_cast<int>(std::ceil(kMaxPredelayMs * 0.001 * sr)) + 4;
    for (auto& ring : predelayRings)
        ring.assign(static_cast<size_t>(std::max(1, predelayCapacity)), 0.0f);

    double maxTapMs = 0.0;
    for (int i = 0; i < kNumEarlyTaps; ++i)
    {
        const double tapMs = 1.7 + 2.6 * static_cast<double>(i) + 0.045 * static_cast<double>(i * i);
        maxTapMs = std::max(maxTapMs, tapMs);
        earlyTapDelaySamples[static_cast<size_t>(i)] = tapMs * 0.001 * sr;
        const double pan = std::sin(static_cast<double>(i) * 2.39996322972865332);
        const double angle = (pan + 1.0) * kPi * 0.25;
        earlyPanGainL[static_cast<size_t>(i)] = std::cos(angle);
        earlyPanGainR[static_cast<size_t>(i)] = std::sin(angle);
        const double magnitude = 0.09 * std::exp(-static_cast<double>(i) / 8.5);
        earlyTapGain[static_cast<size_t>(i)] = (i % 3 == 2 ? -magnitude : magnitude);
        earlyTapCoeff[static_cast<size_t>(i)] =
            onePoleCoeff(16000.0 * std::exp(-static_cast<double>(i) / 7.0), sr);
    }
    const int earlyCapacity = static_cast<int>(std::ceil((maxTapMs + 0.6) * 0.001 * sr)) + 4;
    earlyRing.assign(static_cast<size_t>(std::max(1, earlyCapacity)), 0.0f);

    for (int stage = 0; stage < kNumDiffuserStages; ++stage)
    {
        auto& diffuser = diffuserStages[static_cast<size_t>(stage)];
        diffuser.delaySamples = std::max(1, static_cast<int>(std::round(
            kDiffuserDelays44[static_cast<size_t>(stage)] * sr / 44100.0)));
        const size_t capacity = static_cast<size_t>(diffuser.delaySamples) + 4;
        diffuser.inputRing.assign(capacity, 0.0f);
        diffuser.outputRing.assign(capacity, 0.0f);
        diffuser.writePos = 0;
    }

    double maxCardLength = 0.0;
    double maxCardModulation = 0.0;
    for (const auto& card : kCards)
    {
        maxCardLength = std::max(maxCardLength, card.lengthScale);
        maxCardModulation = std::max(maxCardModulation, card.modulationScale);
    }
    const double maxPrime = *std::max_element(kPrimeLengths44.begin(), kPrimeLengths44.end());
    const int modulationHeadroom = static_cast<int>(std::ceil(
        kModulationMaxMs * maxCardModulation * 0.001 * sr)) + 4;
    fdnCapacity = static_cast<int>(std::ceil(maxPrime * kSizeMaxFactor * maxCardLength * sr / 44100.0))
                  + modulationHeadroom + 4;
    for (auto& ring : fdnRings)
        ring.assign(static_cast<size_t>(std::max(1, fdnCapacity)), 0.0f);
}

void PluginProcessor::resetDspState()
{
    for (auto& ring : predelayRings)
        std::fill(ring.begin(), ring.end(), 0.0f);
    std::fill(earlyRing.begin(), earlyRing.end(), 0.0f);
    for (auto& stage : diffuserStages)
    {
        std::fill(stage.inputRing.begin(), stage.inputRing.end(), 0.0f);
        std::fill(stage.outputRing.begin(), stage.outputRing.end(), 0.0f);
        stage.writePos = 0;
    }
    for (auto& ring : fdnRings)
        std::fill(ring.begin(), ring.end(), 0.0f);

    predelayWritePos = 0;
    earlyWritePos = 0;
    fdnWritePos = 0;
    dcPrevX.fill(0.0);
    dcPrevY.fill(0.0);
    dampLowState.fill(0.0);
    dampMidState.fill(0.0);
    dampHiState.fill(0.0);
    modPhase.fill(0.0);
    earlyDcPrevX = 0.0;
    earlyDcPrevY = 0.0;
    earlyTapState.fill(0.0);
    displayPeak.store(0.0f, std::memory_order_relaxed);
    for (auto& level : lineLevels)
        level.store(0.0f, std::memory_order_relaxed);
    wetPeakL.store(0.0f, std::memory_order_relaxed);
    wetPeakR.store(0.0f, std::memory_order_relaxed);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    allocateRings(currentSampleRate);
    dcAlpha = std::exp(-kTwoPi * kDcBlockerHz / currentSampleRate);

    predelaySmooth.reset(currentSampleRate, kRampSeconds);
    earlySmooth.reset(currentSampleRate, kRampSeconds);
    sizeSmooth.reset(currentSampleRate, kRampSeconds);
    decaySmooth.reset(currentSampleRate, kRampSeconds);
    washSmooth.reset(currentSampleRate, kRampSeconds);
    dampingHzSmooth.reset(currentSampleRate, kRampSeconds);
    lowHzSmooth.reset(currentSampleRate, kRampSeconds);
    modulationSmooth.reset(currentSampleRate, kRampSeconds);
    pigmentSmooth.reset(currentSampleRate, kRampSeconds);
    mixSmooth.reset(currentSampleRate, kRampSeconds);
    outputGainSmooth.reset(currentSampleRate, kRampSeconds);
    cardLengthSmooth.reset(currentSampleRate, kCardRampSeconds);
    cardDecaySmooth.reset(currentSampleRate, kCardRampSeconds);
    cardDampingSmooth.reset(currentSampleRate, kCardRampSeconds);
    cardModulationSmooth.reset(currentSampleRate, kCardRampSeconds);
    cardWashSmooth.reset(currentSampleRate, kCardRampSeconds);
    cardEarlySmooth.reset(currentSampleRate, kCardRampSeconds);

    predelaySmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(predelayParam->get()), 0.0, kMaxPredelayMs));
    earlySmooth.setCurrentAndTargetValue(earlyGainFromDb(static_cast<double>(earlyParam->get())));
    sizeSmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(sizeParam->get()) * 0.01, 0.25, kSizeMaxFactor));
    decaySmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(decayParam->get()), 0.3, 12.0));
    washSmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(washParam->get()) * 0.01, 0.0, 1.0));
    dampingHzSmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(dampingParam->get()), 400.0, 18000.0));
    lowHzSmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(lowParam->get()), 20.0, 500.0));
    modulationSmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(modulationParam->get()) * 0.01, 0.0, 1.0));
    pigmentSmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(pigmentParam->get()) * 0.01, 0.0, 1.0));
    mixSmooth.setCurrentAndTargetValue(std::clamp(static_cast<double>(mixParam->get()) * 0.01, 0.0, 1.0));
    outputGainSmooth.setCurrentAndTargetValue(
        juce::Decibels::decibelsToGain(std::clamp(static_cast<double>(outputParam->get()), -12.0, 12.0)));

    const int cardIndex = juce::jlimit(0, static_cast<int>(kCards.size()) - 1, cardParam->getIndex());
    const auto& card = kCards[static_cast<size_t>(cardIndex)];
    cardLengthSmooth.setCurrentAndTargetValue(card.lengthScale);
    cardDecaySmooth.setCurrentAndTargetValue(card.decayScale);
    cardDampingSmooth.setCurrentAndTargetValue(card.dampingScale);
    cardModulationSmooth.setCurrentAndTargetValue(card.modulationScale);
    cardWashSmooth.setCurrentAndTargetValue(card.washAdd);
    cardEarlySmooth.setCurrentAndTargetValue(card.earlyScale);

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

    const int predelayCapacity = predelayRings[0].empty() ? 0 : static_cast<int>(predelayRings[0].size());
    if (numSamples <= 0 || numChannels <= 0 || fdnCapacity <= 0 || predelayCapacity <= 0)
        return;

    // Read each parameter once per block and hand the values to the smoothers.
    predelaySmooth.setTargetValue(std::clamp(static_cast<double>(predelayParam->get()), 0.0, kMaxPredelayMs));
    earlySmooth.setTargetValue(earlyGainFromDb(static_cast<double>(earlyParam->get())));
    sizeSmooth.setTargetValue(std::clamp(static_cast<double>(sizeParam->get()) * 0.01, 0.25, kSizeMaxFactor));
    decaySmooth.setTargetValue(std::clamp(static_cast<double>(decayParam->get()), 0.3, 12.0));
    washSmooth.setTargetValue(std::clamp(static_cast<double>(washParam->get()) * 0.01, 0.0, 1.0));
    dampingHzSmooth.setTargetValue(std::clamp(static_cast<double>(dampingParam->get()), 400.0, 18000.0));
    lowHzSmooth.setTargetValue(std::clamp(static_cast<double>(lowParam->get()), 20.0, 500.0));
    modulationSmooth.setTargetValue(std::clamp(static_cast<double>(modulationParam->get()) * 0.01, 0.0, 1.0));
    pigmentSmooth.setTargetValue(std::clamp(static_cast<double>(pigmentParam->get()) * 0.01, 0.0, 1.0));
    mixSmooth.setTargetValue(std::clamp(static_cast<double>(mixParam->get()) * 0.01, 0.0, 1.0));
    outputGainSmooth.setTargetValue(
        juce::Decibels::decibelsToGain(std::clamp(static_cast<double>(outputParam->get()), -12.0, 12.0)));

    const int cardIndex = juce::jlimit(0, static_cast<int>(kCards.size()) - 1, cardParam->getIndex());
    const auto& card = kCards[static_cast<size_t>(cardIndex)];
    cardLengthSmooth.setTargetValue(card.lengthScale);
    cardDecaySmooth.setTargetValue(card.decayScale);
    cardDampingSmooth.setTargetValue(card.dampingScale);
    cardModulationSmooth.setTargetValue(card.modulationScale);
    cardWashSmooth.setTargetValue(card.washAdd);
    cardEarlySmooth.setTargetValue(card.earlyScale);

    const double sr = currentSampleRate;
    const double itdMaxSamples = 0.0006 * sr;
    const double maxReadDelay = static_cast<double>(std::max(2, fdnCapacity - 3));
    double blockPeak = 0.0;
    double blockPeakL = 0.0;
    double blockPeakR = 0.0;
    double blockLinePeak[kNumLines] = {};

    SampleType* outChannels[kMaxChannels] = { nullptr, nullptr };
    const SampleType* inChannels[kMaxChannels] = { nullptr, nullptr };
    for (int channel = 0; channel < numChannels; ++channel)
    {
        outChannels[channel] = mainOutput.getWritePointer(channel);
        inChannels[channel] = mainInput.getReadPointer(channel);
    }

    for (int i = 0; i < numSamples; ++i)
    {
        // Shared controls advance once per sample, never once per channel or block.
        const double predelayMs = predelaySmooth.getNextValue();
        const double earlyAmount = earlySmooth.getNextValue();
        const double sizeFactor = sizeSmooth.getNextValue();
        const double decaySeconds = decaySmooth.getNextValue();
        const double wash = washSmooth.getNextValue();
        const double dampingHz = dampingHzSmooth.getNextValue();
        const double lowHz = lowHzSmooth.getNextValue();
        const double modulation = modulationSmooth.getNextValue();
        const double pigment = pigmentSmooth.getNextValue();
        const double mix = mixSmooth.getNextValue();
        const double outputGain = outputGainSmooth.getNextValue();
        const double cardLength = cardLengthSmooth.getNextValue();
        const double cardDecay = cardDecaySmooth.getNextValue();
        const double cardDamping = cardDampingSmooth.getNextValue();
        const double cardModulation = cardModulationSmooth.getNextValue();
        const double cardWash = cardWashSmooth.getNextValue();
        const double cardEarly = cardEarlySmooth.getNextValue();

        double dryInput[kMaxChannels] = { 0.0, 0.0 };
        dryInput[0] = sanitize(static_cast<double>(inChannels[0][i]));
        dryInput[1] = numChannels > 1 ? sanitize(static_cast<double>(inChannels[1][i])) : dryInput[0];

        // Pre-delay: write, then read (delay 0 is the most recent sample).
        const double predelaySamples = std::clamp(predelayMs * 0.001 * sr, 0.0,
                                                  static_cast<double>(predelayCapacity - 1));
        double predelayed[kMaxChannels] = { 0.0, 0.0 };
        for (int channel = 0; channel < kMaxChannels; ++channel)
        {
            auto& ring = predelayRings[static_cast<size_t>(channel)];
            ring[static_cast<size_t>(predelayWritePos)] =
                static_cast<float>(std::clamp(dryInput[channel], -kSafetyClamp, kSafetyClamp));
        }
        predelayWritePos = (predelayWritePos + 1) % predelayCapacity;
        for (int channel = 0; channel < kMaxChannels; ++channel)
            predelayed[channel] = readLinear(predelayRings[static_cast<size_t>(channel)],
                                             predelayWritePos, predelaySamples);

        // Early reflections: one mono tap engine, per-tap LP, ITD in the reads, pan law out.
        // The lattice is feedforward, so it needs its own DC blocker: without one a DC
        // input would pass straight through the tap sum to the output.
        const double predelayMonoRaw = (predelayed[0] + predelayed[1]) * 0.5;
        const double predelayMono = clampState(dcAlpha * (earlyDcPrevY + predelayMonoRaw - earlyDcPrevX));
        earlyDcPrevX = predelayMonoRaw;
        earlyDcPrevY = predelayMono;
        earlyRing[static_cast<size_t>(earlyWritePos)] = static_cast<float>(predelayMono);
        earlyWritePos = (earlyWritePos + 1) % static_cast<int>(earlyRing.size());
        double earlyL = 0.0;
        double earlyR = 0.0;
        for (int tap = 0; tap < kNumEarlyTaps; ++tap)
        {
            const size_t t = static_cast<size_t>(tap);
            const double baseDelay = earlyTapDelaySamples[t];
            const double itdLeft = earlyPanGainL[t] < earlyPanGainR[t]
                                       ? (earlyPanGainR[t] - earlyPanGainL[t]) * itdMaxSamples : 0.0;
            const double itdRight = earlyPanGainR[t] < earlyPanGainL[t]
                                        ? (earlyPanGainL[t] - earlyPanGainR[t]) * itdMaxSamples : 0.0;
            const double readL = readLinear(earlyRing, earlyWritePos, baseDelay + itdLeft);
            const double readR = readLinear(earlyRing, earlyWritePos, baseDelay + itdRight);
            const double tapIn = (readL + readR) * 0.5;
            const double state = clampState(earlyTapState[t] + earlyTapCoeff[t] * (tapIn - earlyTapState[t]));
            earlyTapState[t] = state;
            const double contribution = state * earlyTapGain[t];
            earlyL += contribution * earlyPanGainL[t];
            earlyR += contribution * earlyPanGainR[t];
        }
        const double earlyLevel = earlyAmount * cardEarly;
        const double earlyOutL = std::clamp(sanitize(earlyL * earlyLevel), -kSafetyClamp, kSafetyClamp);
        const double earlyOutR = std::clamp(sanitize(earlyR * earlyLevel), -kSafetyClamp, kSafetyClamp);

        // Input diffusers: two Schroeder all-pass stages per channel, blended by Wash.
        double diffused[kMaxChannels] = { predelayed[0], predelayed[1] };
        for (int channel = 0; channel < kMaxChannels; ++channel)
        {
            double stageIn = predelayed[channel];
            for (int s = 0; s < 2; ++s)
            {
                auto& stage = diffuserStages[static_cast<size_t>(channel * 2 + s)];
                const double delay = static_cast<double>(stage.delaySamples);
                const double xDelayed = readLinear(stage.inputRing, stage.writePos, delay);
                const double yDelayed = readLinear(stage.outputRing, stage.writePos, delay);
                const double y = clampState(-kDiffuserGain * stageIn + xDelayed + kDiffuserGain * yDelayed);
                stage.inputRing[static_cast<size_t>(stage.writePos)] =
                    static_cast<float>(std::clamp(stageIn, -kSafetyClamp, kSafetyClamp));
                stage.outputRing[static_cast<size_t>(stage.writePos)] =
                    static_cast<float>(std::clamp(y, -kSafetyClamp, kSafetyClamp));
                stage.writePos = (stage.writePos + 1) % static_cast<int>(stage.inputRing.size());
                stageIn = y;
            }
            diffused[channel] = stageIn;
        }
        const double washEffective = std::clamp(wash + cardWash, 0.0, 1.0);
        double diffuserOut[kMaxChannels] = { 0.0, 0.0 };
        for (int channel = 0; channel < kMaxChannels; ++channel)
        {
            diffuserOut[channel] = washEffective == 0.0
                ? predelayed[channel]
                : clampState(predelayed[channel] + washEffective * (diffused[channel] - predelayed[channel]));
        }

        // Damping coefficients for this sample (from the smoothed Hz values).
        const double dampingEffectiveHz = std::clamp(dampingHz * cardDamping, 20.0, sr * 0.45);
        const double lowEffectiveHz = std::min(std::clamp(lowHz, 20.0, sr * 0.45),
                                               0.5 * dampingEffectiveHz);
        const double lowCoeff = onePoleCoeff(std::max(1.0, lowEffectiveHz), sr);
        const double dampCoeff = onePoleCoeff(dampingEffectiveHz, sr);
        const double decayTime = std::max(0.05, decaySeconds * cardDecay);
        const double lengthScale = sizeFactor * cardLength;
        const double modulationDepthSamples = modulation * cardModulation * kModulationMaxMs * 0.001 * sr;
        const double pigmentDrive = 1.0 + 7.0 * pigment;

        double dampedVec[kNumLines] = {};
        double clippedVec[kNumLines] = {};
        for (int line = 0; line < kNumLines; ++line)
        {
            const size_t l = static_cast<size_t>(line);
            double phase = modPhase[l] + kModulationRatesHz[l] / sr;
            if (phase >= 1.0)
                phase -= 1.0;
            if (!(phase >= 0.0 && phase < 1.0))
                phase = 0.0;
            modPhase[l] = phase;

            const double delaySeconds = kPrimeLengths44[l] / 44100.0 * lengthScale;
            const double baseSamples = delaySeconds * sr;
            // Depth is also capped at a quarter of this line's own length, so the
            // shortest lines at minimum Size can never be driven into the clamp.
            const double depthSamples = std::min(modulationDepthSamples, 0.25 * baseSamples);
            const double readDelay = std::clamp(baseSamples + depthSamples * std::sin(kTwoPi * phase),
                                                2.0, maxReadDelay);
            const double delayed = clampState(readCubicClamped(fdnRings[l], fdnWritePos, readDelay));

            // In-loop DC blocker, then the three-band damping split.
            const double dcOut = clampState(dcAlpha * (dcPrevY[l] + delayed - dcPrevX[l]));
            dcPrevX[l] = delayed;
            dcPrevY[l] = dcOut;

            // Series three-region damping: low shelf, then two cascaded one-pole
            // sections at the damping corner. Every section has magnitude <= 1 at
            // every frequency (a one-pole LP, and the complementary shelf
            // 1 - (1-trim)*LP), so the cascade can never exceed unity -- unlike a
            // parallel band split, whose phase-lagged bands can sum above 1 near
            // the crossover and sustain a limit cycle against the clipper.
            const double lowBand = clampState(dampLowState[l] + lowCoeff * (dcOut - dampLowState[l]));
            dampLowState[l] = lowBand;
            const double shelved = clampState(dcOut - (1.0 - kLowBandTrim) * lowBand);
            const double midBand = clampState(dampMidState[l] + dampCoeff * (shelved - dampMidState[l]));
            dampMidState[l] = midBand;
            const double hiFiltered = clampState(dampHiState[l] + dampCoeff * (midBand - dampHiState[l]));
            dampHiState[l] = hiFiltered;

            double damped = hiFiltered;

            // Mineral saturation: exactly linear at 0 %, never boosts at any depth.
            if (pigment > 0.0)
            {
                const double saturated = std::tanh(pigmentDrive * damped) / pigmentDrive;
                damped = (1.0 - pigment) * damped + pigment * saturated;
            }
            dampedVec[l] = damped;
            const double dampedMagnitude = std::abs(damped);
            if (dampedMagnitude > blockLinePeak[l])
                blockLinePeak[l] = dampedMagnitude;

            // Decay gain, then soft-clip the feedback product (never the gain after clipping).
            const double gainRaw = std::exp(-kLn1000 * delaySeconds / decayTime);
            const double gain = std::clamp(sanitize(gainRaw), 0.0, 0.99);
            const double product = damped * gain;
            clippedVec[l] = kFeedbackClipCeiling * std::tanh(product / kFeedbackClipCeiling);
        }

        // Orthogonal Hadamard scattering (Sylvester butterfly, scaled by 1/4: norm preserving).
        for (int h = 1; h < kNumLines; h <<= 1)
        {
            for (int base = 0; base < kNumLines; base += h * 2)
            {
                for (int j = base; j < base + h; ++j)
                {
                    const double a = clippedVec[j];
                    const double b = clippedVec[j + h];
                    clippedVec[j] = a + b;
                    clippedVec[j + h] = a - b;
                }
            }
        }

        for (int line = 0; line < kNumLines; ++line)
        {
            const size_t l = static_cast<size_t>(line);
            const double signL = (line & 1) != 0 ? -1.0 : 1.0;
            const double signR = (line & 2) != 0 ? -1.0 : 1.0;
            const double injection = (signL * diffuserOut[0] + signR * diffuserOut[1]) * 0.25;
            const double writeSample = std::clamp(sanitize(clippedVec[l] * 0.25 + injection),
                                                  -kSafetyClamp, kSafetyClamp);
            fdnRings[l][static_cast<size_t>(fdnWritePos)] = static_cast<float>(writeSample);
        }
        fdnWritePos = (fdnWritePos + 1) % fdnCapacity;

        double evenSum = 0.0;
        double oddSum = 0.0;
        for (int line = 0; line < kNumLines; ++line)
        {
            if ((line & 1) == 0)
                evenSum += dampedVec[static_cast<size_t>(line)];
            else
                oddSum += dampedVec[static_cast<size_t>(line)];
        }
        constexpr double kInvSqrt8 = 0.35355339059327373;
        const double wetL = std::clamp(sanitize(earlyOutL + evenSum * kInvSqrt8), -kSafetyClamp, kSafetyClamp);
        const double wetR = std::clamp(sanitize(earlyOutR + oddSum * kInvSqrt8), -kSafetyClamp, kSafetyClamp);

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const double input = dryInput[channel];
            const double wet = channel == 0 ? wetL : wetR;
            const double dryPart = mix == 0.0 ? input : mix == 1.0 ? 0.0 : (1.0 - mix) * input;
            const double wetPart = mix == 0.0 ? 0.0 : mix * wet;
            double output = sanitize((dryPart + wetPart) * outputGain);
            output = std::clamp(output, -kSafetyClamp, kSafetyClamp);

            const double magnitude = std::abs(output);
            if (magnitude > blockPeak)
                blockPeak = magnitude;
            if (channel == 0 && magnitude > blockPeakL)
                blockPeakL = magnitude;
            if (channel == 1 && magnitude > blockPeakR)
                blockPeakR = magnitude;

            outChannels[channel][i] = static_cast<SampleType>(output);
        }
    }

    displayPeak.store(static_cast<float>(blockPeak), std::memory_order_relaxed);
    wetPeakL.store(static_cast<float>(blockPeakL), std::memory_order_relaxed);
    wetPeakR.store(static_cast<float>(blockPeakR), std::memory_order_relaxed);
    for (int line = 0; line < kNumLines; ++line)
    {
        const double level = std::clamp(blockLinePeak[line], 0.0, kSafetyClamp);
        lineLevels[static_cast<size_t>(line)].store(static_cast<float>(level), std::memory_order_relaxed);
    }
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
        else if (auto* choiceParam = dynamic_cast<juce::AudioParameterChoice*>(parameter))
            xml->setAttribute(withId->paramID, static_cast<double>(choiceParam->getIndex()));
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
        if (withId == nullptr || ! xmlState->hasAttribute(withId->paramID))
            continue;
        const double stored = xmlState->getDoubleAttribute(withId->paramID, 0.0);
        if (auto* floatParam = dynamic_cast<juce::AudioParameterFloat*>(parameter))
        {
            floatParam->setValueNotifyingHost(floatParam->convertTo0to1(static_cast<float>(stored)));
        }
        else if (auto* choiceParam = dynamic_cast<juce::AudioParameterChoice*>(parameter))
        {
            const int index = juce::jlimit(0, choiceParam->choices.size() - 1,
                                           juce::roundToInt(stored));
            choiceParam->setValueNotifyingHost(choiceParam->convertTo0to1(static_cast<float>(index)));
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
