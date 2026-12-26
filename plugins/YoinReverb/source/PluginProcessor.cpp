#include "PluginProcessor.h"
#include "YoinReverbEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kDcBlockerHz = 15.0;
constexpr double kDelayGlideHz = 20.0;
constexpr double kRampSeconds = 0.02;
constexpr double kDampQ = 0.71;                 // Butterworth point (AGENTS.md §6)
constexpr double kDampMinDb = -12.0;
constexpr double kDampMaxDb = 0.0;
constexpr double kAllpassMaxGain = 0.7;
constexpr double kEarlyTapDecay = 0.88;
constexpr double kEdgeHardHz = 12000.0;
constexpr double kEdgeSoftHz = 1500.0;
constexpr double kMineralDrive = 4.0;
constexpr double kModRatioStep = 0.113;
constexpr double kModPhaseRatio = 0.37;
constexpr double kModMaxMs = 8.0;
constexpr double kModMsPerPercent = 0.06;       // 6 ms at 100 % depth
constexpr double kPreDelayMaxMs = 200.0;
constexpr double kEarlyMaxMs = 80.0;
constexpr double kLineMaxMs = 140.0;
constexpr double kTailSeconds = 20.0;
constexpr int kControlInterval = 32;            // absolute-sample control grid (partition-invariant)
constexpr double kFanoutGain = 0.35355339059327373; // 1/sqrt(8): energy across 8 lines
constexpr double kEarlyGainMin = -60.0;

constexpr std::array<double, 4> kAllpassMsL { 4.8, 7.2, 10.1, 13.7 };
constexpr std::array<double, 4> kAllpassMsR { 5.3, 7.9, 10.9, 14.6 };
constexpr std::array<std::array<double, 12>, 2> kEarlyTapMs { {
    { 3.1, 6.9, 10.6, 14.8, 19.1, 25.9, 31.2, 37.3, 45.2, 53.1, 62.7, 73.2 },
    { 3.8, 7.5, 11.4, 15.6, 20.3, 27.0, 32.8, 39.1, 47.0, 55.5, 66.2, 79.5 },
} };
constexpr std::array<double, PluginProcessor::kFdnLines> kBaseLineMs {
    23.1, 25.7, 28.3, 30.9, 33.9, 36.6, 39.2, 42.1,
    44.8, 47.6, 50.3, 53.2, 56.1, 58.7, 60.4, 61.3 };

// Macro card (see DESIGN.md "Size, prime delays, Morph cards" for the record).
struct CardValues
{
    double sizeMul;
    double dampHighDeltaDb;
    double modMul;
    double washDelta;
    double edgeDelta;
    double mineralDelta;
};

constexpr std::array<CardValues, PluginProcessor::kCardCount> kCards { {
    { 0.80, +2.5, 0.5, -10.0, -30.0, -10.0 }, // Jan Matsu
    { 0.90, +1.5, 0.7, -5.0, -20.0, -5.0 },   // Feb Ume
    { 1.00, +1.0, 0.8, 0.0, -10.0, 0.0 },     // Mar Sakura
    { 1.10, 0.0, 1.2, +5.0, 0.0, 0.0 },       // Apr Wisteria
    { 1.00, -1.0, 1.0, 0.0, 0.0, +5.0 },      // May Iris
    { 1.20, -2.0, 0.9, +10.0, +5.0, +10.0 },  // Jun Peony
    { 1.10, -3.0, 1.1, 0.0, +5.0, +5.0 },     // Jul Lespedeza
    { 1.30, -4.0, 1.0, +5.0, +10.0, +25.0 },  // Aug Susuki
    { 1.05, -2.5, 1.3, -5.0, 0.0, +5.0 },     // Sep Chrysanthemum
    { 0.95, -1.5, 0.8, +5.0, -5.0, 0.0 },     // Oct Maple
    { 1.00, -5.0, 2.0, +25.0, +15.0, 0.0 },   // Nov Willow in Rain
    { 1.25, -2.0, 0.6, +10.0, +10.0, +15.0 }, // Dec Paulownia
} };

CardValues blendCards(const CardValues& a, const CardValues& b, double t)
{
    auto mix = [t](double x, double y) { return x + (y - x) * t; };
    return { mix(a.sizeMul, b.sizeMul), mix(a.dampHighDeltaDb, b.dampHighDeltaDb), mix(a.modMul, b.modMul),
             mix(a.washDelta, b.washDelta), mix(a.edgeDelta, b.edgeDelta), mix(a.mineralDelta, b.mineralDelta) };
}

bool isPrime(int value)
{
    if (value < 2)
        return false;
    for (int d = 2; d * d <= value; ++d)
        if (value % d == 0)
            return false;
    return true;
}

int nextPrime(int value)
{
    int candidate = std::max(2, value);
    while (! isPrime(candidate))
        ++candidate;
    return candidate;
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
    return static_cast<float>(text.trim().trimCharactersAtEnd(" ms").getDoubleValue());
}

juce::String formatSeconds(float value, int)
{
    return juce::String(static_cast<double>(value), 2) + " s";
}

float parseSeconds(const juce::String& text)
{
    return static_cast<float>(text.trim().trimCharactersAtEnd(" s").getDoubleValue());
}

juce::String formatHz(float value, int)
{
    return juce::String(static_cast<double>(value), 2) + " Hz";
}

float parseHz(const juce::String& text)
{
    return static_cast<float>(text.trim().trimCharactersAtEnd(" Hz").getDoubleValue());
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
    return static_cast<float>(text.trim().trimCharactersAtEnd(" dB").getDoubleValue());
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

// Biquad coefficients are normalised (a0 = 1) so the per-sample update needs no divide.
struct BiquadCoefficients
{
    double b0, b1, b2, a1, a2;
};

// RBJ cookbook shelves and peak, written out here (same formulas as juce::dsp::IIR::ArrayCoefficients)
// so the damping path does not depend on JUCE's IIR implementation (not compiled in the headless harness).
// Linear gain A = sqrt(gain); gain is in (0, 1] by construction (cut-only damping).
BiquadCoefficients lowShelfCoefficients(double sampleRate, double frequency, double q, double gain)
{
    const double A = std::sqrt(gain);
    const double am1 = A - 1.0, ap1 = A + 1.0;
    const double omega = 2.0 * juce::MathConstants<double>::pi * frequency / sampleRate;
    const double co = std::cos(omega);
    const double beta = std::sin(omega) * std::sqrt(A) / q;
    const double inverseA0 = 1.0 / (ap1 + am1 * co + beta);
    return { A * (ap1 - am1 * co + beta) * inverseA0, 2.0 * A * (am1 - ap1 * co) * inverseA0,
             A * (ap1 - am1 * co - beta) * inverseA0, -2.0 * (am1 + ap1 * co) * inverseA0,
             (ap1 + am1 * co - beta) * inverseA0 };
}

BiquadCoefficients highShelfCoefficients(double sampleRate, double frequency, double q, double gain)
{
    const double A = std::sqrt(gain);
    const double am1 = A - 1.0, ap1 = A + 1.0;
    const double omega = 2.0 * juce::MathConstants<double>::pi * frequency / sampleRate;
    const double co = std::cos(omega);
    const double beta = std::sin(omega) * std::sqrt(A) / q;
    const double inverseA0 = 1.0 / (ap1 - am1 * co + beta);
    return { A * (ap1 + am1 * co + beta) * inverseA0, -2.0 * A * (am1 + ap1 * co) * inverseA0,
             A * (ap1 + am1 * co - beta) * inverseA0, 2.0 * (am1 - ap1 * co) * inverseA0,
             (ap1 - am1 * co - beta) * inverseA0 };
}

BiquadCoefficients peakCoefficients(double sampleRate, double frequency, double q, double gain)
{
    const double A = std::sqrt(gain);
    const double omega = 2.0 * juce::MathConstants<double>::pi * frequency / sampleRate;
    const double alpha = std::sin(omega) / (2.0 * q);
    const double co = std::cos(omega);
    const double inverseA0 = 1.0 / (1.0 + alpha / A);
    return { (1.0 + alpha * A) * inverseA0, -2.0 * co * inverseA0, (1.0 - alpha * A) * inverseA0,
             -2.0 * co * inverseA0, (1.0 - alpha / A) * inverseA0 };
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto registration = std::make_unique<juce::AudioProcessorParameterGroup>("registration", "Registration", "|");
    predelayParam = addFloatParam(*registration, "predelay", "Pre-Delay",
                                  skewedRange(0.0f, 200.0f, 0.1f, 40.0f), 32.0f, "ms", formatMs, parseMs);
    earlyParam = addFloatParam(*registration, "early", "Early Level",
                               juce::NormalisableRange<float>(-60.0f, 0.0f, 0.1f), -6.0f, "dB", formatDb, parseDb);
    edgeParam = addFloatParam(*registration, "edge", "Edge",
                              juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 52.0f, "%", formatPercent, parsePercent);

    auto bokashi = std::make_unique<juce::AudioProcessorParameterGroup>("bokashi", "Bokashi", "|");
    washParam = addFloatParam(*bokashi, "wash", "Wash",
                              juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 64.0f, "%", formatPercent, parsePercent);
    decayParam = addFloatParam(*bokashi, "decay", "Decay",
                               skewedRange(0.5f, 20.0f, 0.01f, 3.8f), 3.8f, "s", formatSeconds, parseSeconds);
    sizeParam = addFloatParam(*bokashi, "size", "Size",
                              juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 55.0f, "%", formatPercent, parsePercent);

    auto paper = std::make_unique<juce::AudioProcessorParameterGroup>("paper", "Paper", "|");
    dampHighParam = addFloatParam(*paper, "dampHigh", "Damp High",
                                  juce::NormalisableRange<float>(kDampMinDb, kDampMaxDb, 0.1f), -3.2f, "dB", formatDb, parseDb);
    dampMidParam = addFloatParam(*paper, "dampMid", "Damp Mid",
                                 juce::NormalisableRange<float>(kDampMinDb, kDampMaxDb, 0.1f), -1.0f, "dB", formatDb, parseDb);
    dampLowParam = addFloatParam(*paper, "dampLow", "Damp Low",
                                 juce::NormalisableRange<float>(kDampMinDb, kDampMaxDb, 0.1f), -0.5f, "dB", formatDb, parseDb);
    mineralParam = addFloatParam(*paper, "mineral", "Mineral",
                                 juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 28.0f, "%", formatPercent, parsePercent);
    modDepthParam = addFloatParam(*paper, "modDepth", "Mod Depth",
                                  juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 22.0f, "%", formatPercent, parsePercent);
    modRateParam = addFloatParam(*paper, "modRate", "Mod Rate",
                                 skewedRange(0.05f, 5.0f, 0.01f, 0.42f), 0.42f, "Hz", formatHz, parseHz);
    mixParam = addFloatParam(*paper, "mix", "Mix",
                             juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 62.0f, "%", formatPercent, parsePercent);

    auto cards = std::make_unique<juce::AudioProcessorParameterGroup>("cards", "Cards", "|");
    auto* cardA = new juce::AudioParameterChoice(juce::ParameterID("cardA", 1), "Card A", cardNames(), 10);
    cards->addChild(std::unique_ptr<juce::AudioParameterChoice>(cardA));
    cardAParam = cardA;
    auto* cardB = new juce::AudioParameterChoice(juce::ParameterID("cardB", 1), "Card B", cardNames(), 7);
    cards->addChild(std::unique_ptr<juce::AudioParameterChoice>(cardB));
    cardBParam = cardB;
    morphParam = addFloatParam(*cards, "morph", "Morph",
                               juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f, "%", formatPercent, parsePercent);

    auto power = std::make_unique<juce::AudioProcessorParameterGroup>("power", "Power", "|");
    auto* powerBool = new juce::AudioParameterBool(juce::ParameterID("power", 1), "Power", true);
    power->addChild(std::unique_ptr<juce::AudioParameterBool>(powerBool));
    powerParam = powerBool;

    addParameterGroup(std::move(registration));
    addParameterGroup(std::move(bokashi));
    addParameterGroup(std::move(paper));
    addParameterGroup(std::move(cards));
    addParameterGroup(std::move(power));
}

PluginProcessor::~PluginProcessor() = default;

juce::StringArray PluginProcessor::cardNames()
{
    return { "Jan Matsu", "Feb Ume", "Mar Sakura", "Apr Wisteria", "May Iris", "Jun Peony",
             "Jul Lespedeza", "Aug Susuki", "Sep Chrysanthemum", "Oct Maple", "Nov Willow in Rain", "Dec Paulownia" };
}

const juce::String PluginProcessor::getName() const
{
    return JucePlugin_Name;
}

bool PluginProcessor::acceptsMidi() const
{
    return false;
}

bool PluginProcessor::producesMidi() const
{
    return false;
}

bool PluginProcessor::isMidiEffect() const
{
    return false;
}

double PluginProcessor::getTailLengthSeconds() const
{
    return kTailSeconds;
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
    preDelayLine.reset();
    for (auto& line : allpassLines)
        line.reset();
    for (auto& line : fdnLines)
        line.reset();

    for (auto& channel : earlyTapLp)
        channel.fill(0.0);
    lineSmoothedSamples.fill(0.0);
    lineThetaPhase.fill(0.0);
    lineSubPhase.fill(0.0);
    lineDcPrevX.fill(0.0);
    lineDcPrevY.fill(0.0);
    for (auto& line : lineDamping)
        for (auto& biquad : line)
            biquad = Biquad {};

    sampleCounter = 0;
    displayPeakL.store(0.0f, std::memory_order_relaxed);
    displayPeakR.store(0.0f, std::memory_order_relaxed);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;

    juce::dsp::ProcessSpec stereoSpec;
    stereoSpec.sampleRate = currentSampleRate;
    stereoSpec.maximumBlockSize = static_cast<juce::uint32>(juce::jmax(1, samplesPerBlock));
    stereoSpec.numChannels = static_cast<juce::uint32>(kMaxChannels);

    const int preCapacity = static_cast<int>(std::ceil((kPreDelayMaxMs + kEarlyMaxMs + 5.0) * 0.001 * currentSampleRate)) + 8;
    preDelayLine.prepare(stereoSpec);
    preDelayLine.setMaximumDelayInSamples(preCapacity);

    auto monoSpec = stereoSpec;
    monoSpec.numChannels = 1;
    const int allpassCapacity = static_cast<int>(std::ceil(20.0 * 0.001 * currentSampleRate)) + 8;
    for (int channel = 0; channel < kMaxChannels; ++channel)
    {
        for (int stage = 0; stage < kAllpassStages; ++stage)
        {
            auto& line = allpassLines[static_cast<size_t>(channel * kAllpassStages + stage)];
            line.prepare(monoSpec);
            line.setMaximumDelayInSamples(allpassCapacity);
            const double ms = channel == 0 ? kAllpassMsL[static_cast<size_t>(stage)] : kAllpassMsR[static_cast<size_t>(stage)];
            allpassDelaySamples[static_cast<size_t>(channel)][static_cast<size_t>(stage)] =
                juce::jmax(1, static_cast<int>(std::lround(ms * 0.001 * currentSampleRate)));
        }

        for (int tap = 0; tap < kEarlyTapsPerChannel; ++tap)
        {
            const double ms = kEarlyTapMs[static_cast<size_t>(channel)][static_cast<size_t>(tap)];
            earlyTapDelaySamples[static_cast<size_t>(channel)][static_cast<size_t>(tap)] = ms * 0.001 * currentSampleRate;
            earlyTapGainBase[static_cast<size_t>(channel)][static_cast<size_t>(tap)] =
                std::sqrt(1.0 - kEarlyTapDecay * kEarlyTapDecay) * std::pow(kEarlyTapDecay, tap);
        }
    }

    lineMaxSamples = std::ceil(kLineMaxMs * 0.001 * currentSampleRate) + 8.0;
    const int lineCapacity = static_cast<int>(lineMaxSamples);
    for (int line = 0; line < kFdnLines; ++line)
    {
        auto& delay = fdnLines[static_cast<size_t>(line)];
        delay.prepare(monoSpec);
        delay.setMaximumDelayInSamples(lineCapacity);
    }

    dcPole = std::exp(-kTwoPi * kDcBlockerHz / currentSampleRate);
    delayGlideAlpha = 1.0 - std::exp(-kTwoPi * kDelayGlideHz / currentSampleRate);

    predelaySmooth.reset(currentSampleRate, kRampSeconds);
    earlySmooth.reset(currentSampleRate, kRampSeconds);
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
    morphSmooth.reset(currentSampleRate, kRampSeconds);
    powerSmooth.reset(currentSampleRate, kRampSeconds);

    predelaySmooth.setCurrentAndTargetValue(predelayParam->get() * 0.001 * currentSampleRate);
    earlySmooth.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(static_cast<double>(earlyParam->get())));
    edgeSmooth.setCurrentAndTargetValue(edgeParam->get());
    washSmooth.setCurrentAndTargetValue(washParam->get());
    decaySmooth.setCurrentAndTargetValue(decayParam->get());
    sizeSmooth.setCurrentAndTargetValue(sizeParam->get());
    dampHighSmooth.setCurrentAndTargetValue(dampHighParam->get());
    dampMidSmooth.setCurrentAndTargetValue(dampMidParam->get());
    dampLowSmooth.setCurrentAndTargetValue(dampLowParam->get());
    // Mineral and mod depth are set on the control grid (card offsets apply), so they start at zero.
    mineralSmooth.setCurrentAndTargetValue(0.0);
    modDepthSmooth.setCurrentAndTargetValue(0.0);
    modRateSmooth.setCurrentAndTargetValue(modRateParam->get());
    mixSmooth.setCurrentAndTargetValue(mixParam->get() * 0.01);
    morphSmooth.setCurrentAndTargetValue(morphParam->get() * 0.01);
    powerSmooth.setCurrentAndTargetValue(powerParam->get() ? 1.0 : 0.0);

    resetDspState();
    setLatencySamples(0);
}

void PluginProcessor::releaseResources()
{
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

    if (numSamples <= 0 || numChannels <= 0)
        return;

    const double sampleRate = currentSampleRate;

    // Parameters are read once per block; the smoothers advance once per sample.
    predelaySmooth.setTargetValue(std::clamp(static_cast<double>(predelayParam->get()) * 0.001 * sampleRate,
                                             1.0, kPreDelayMaxMs * 0.001 * sampleRate));
    earlySmooth.setTargetValue(juce::Decibels::decibelsToGain(
        std::clamp(static_cast<double>(earlyParam->get()), kEarlyGainMin, kDampMaxDb)));
    edgeSmooth.setTargetValue(std::clamp(static_cast<double>(edgeParam->get()), 0.0, 100.0));
    washSmooth.setTargetValue(std::clamp(static_cast<double>(washParam->get()), 0.0, 100.0));
    decaySmooth.setTargetValue(std::clamp(static_cast<double>(decayParam->get()), 0.5, kTailSeconds));
    sizeSmooth.setTargetValue(std::clamp(static_cast<double>(sizeParam->get()), 0.0, 100.0));
    dampHighSmooth.setTargetValue(std::clamp(static_cast<double>(dampHighParam->get()), kDampMinDb, kDampMaxDb));
    dampMidSmooth.setTargetValue(std::clamp(static_cast<double>(dampMidParam->get()), kDampMinDb, kDampMaxDb));
    dampLowSmooth.setTargetValue(std::clamp(static_cast<double>(dampLowParam->get()), kDampMinDb, kDampMaxDb));
    const double mineralBase = std::clamp(static_cast<double>(mineralParam->get()) * 0.01, 0.0, 1.0);
    const double modDepthBase = std::clamp(static_cast<double>(modDepthParam->get()), 0.0, 100.0);
    modRateSmooth.setTargetValue(std::clamp(static_cast<double>(modRateParam->get()), 0.05, 5.0));
    mixSmooth.setTargetValue(std::clamp(static_cast<double>(mixParam->get()) * 0.01, 0.0, 1.0));
    morphSmooth.setTargetValue(std::clamp(static_cast<double>(morphParam->get()) * 0.01, 0.0, 1.0));
    powerSmooth.setTargetValue(powerParam->get() ? 1.0 : 0.0);

    const int cardIndexA = juce::jlimit(0, kCardCount - 1, cardAParam->getIndex());
    const int cardIndexB = juce::jlimit(0, kCardCount - 1, cardBParam->getIndex());


    SampleType* outChannels[kMaxChannels] = { nullptr, nullptr };
    const SampleType* inChannels[kMaxChannels] = { nullptr, nullptr };
    for (int channel = 0; channel < numChannels; ++channel)
    {
        outChannels[channel] = mainOutput.getWritePointer(channel);
        inChannels[channel] = mainInput.getReadPointer(channel);
    }

    double blockPeakL = 0.0;
    double blockPeakR = 0.0;

    std::array<double, kFdnLines> lineOut {};
    std::array<double, kFdnLines> lineIn {};

    for (int i = 0; i < numSamples; ++i)
    {
        // Advance every smoother exactly once per sample.
        const double predelaySamples = predelaySmooth.getNextValue();
        const double earlyLinear = earlySmooth.getNextValue();
        const double edgeValue = edgeSmooth.getNextValue();
        const double washValue = washSmooth.getNextValue();
        const double decaySeconds = decaySmooth.getNextValue();
        const double sizeValue = sizeSmooth.getNextValue();
        const double dampHighValue = dampHighSmooth.getNextValue();
        const double dampMidValue = dampMidSmooth.getNextValue();
        const double dampLowValue = dampLowSmooth.getNextValue();
        const double mineral = mineralSmooth.getNextValue();
        const double modDepthMs = modDepthSmooth.getNextValue();
        const double modRateHz = modRateSmooth.getNextValue();
        const double mix = mixSmooth.getNextValue();
        const double morph = morphSmooth.getNextValue();
        const double power = powerSmooth.getNextValue();

        if ((sampleCounter % kControlInterval) == 0)
        {
            const CardValues card = blendCards(kCards[static_cast<size_t>(cardIndexA)],
                                               kCards[static_cast<size_t>(cardIndexB)], morph);

            const double dampHigh = std::clamp(dampHighValue + card.dampHighDeltaDb, kDampMinDb, kDampMaxDb);
            const double dampMid = std::clamp(dampMidValue, kDampMinDb, kDampMaxDb);
            const double dampLow = std::clamp(dampLowValue, kDampMinDb, kDampMaxDb);
            const double cutoffCap = 0.45 * sampleRate;

            const auto low = lowShelfCoefficients(sampleRate, std::min(120.0, cutoffCap), kDampQ,
                                                  juce::Decibels::decibelsToGain(dampLow));
            const auto mid = peakCoefficients(sampleRate, std::min(1000.0, cutoffCap), kDampQ,
                                              juce::Decibels::decibelsToGain(dampMid));
            const auto high = highShelfCoefficients(sampleRate, std::min(8000.0, cutoffCap), kDampQ,
                                                    juce::Decibels::decibelsToGain(dampHigh));
            const std::array<BiquadCoefficients, 3> bands { low, mid, high };

            const double edgePercent = std::clamp(edgeValue + card.edgeDelta, 0.0, 100.0) * 0.01;
            const double edgeHz = std::min(kEdgeHardHz * std::pow(kEdgeSoftHz / kEdgeHardHz, edgePercent), cutoffCap);
            edgeCoeff = 1.0 - std::exp(-kTwoPi * edgeHz / sampleRate);

            const double washPercent = std::clamp(washValue + card.washDelta, 0.0, 100.0);
            allpassGain = kAllpassMaxGain * washPercent * 0.01;

            mineralSmooth.setTargetValue(std::clamp(mineralBase + card.mineralDelta * 0.01, 0.0, 1.0));
            modDepthSmooth.setTargetValue(std::min(kModMaxMs,
                kModMsPerPercent * std::clamp(modDepthBase * card.modMul, 0.0, 100.0)));

            sizeScale = (0.6 + 0.8 * std::clamp(sizeValue, 0.0, 100.0) * 0.01) * card.sizeMul;
            const double clampedDecay = std::clamp(decaySeconds, 0.5, kTailSeconds);

            const double lineLimit = lineMaxSamples - 8.0;
            for (int line = 0; line < kFdnLines; ++line)
            {
                const double targetSamples = static_cast<double>(nextPrime(static_cast<int>(std::lround(
                    kBaseLineMs[static_cast<size_t>(line)] * sizeScale * 0.001 * sampleRate))));
                lineTargetSamples[static_cast<size_t>(line)] = std::clamp(targetSamples, 4.0, lineLimit);
                if (sampleCounter == 0)
                    lineSmoothedSamples[static_cast<size_t>(line)] = lineTargetSamples[static_cast<size_t>(line)];

                // Decay (T60): each pass through this line is attenuated by 10^(-3 L / T60).
                const double lineSeconds = lineTargetSamples[static_cast<size_t>(line)] / sampleRate;
                lineGain[static_cast<size_t>(line)] = std::pow(10.0, -3.0 * lineSeconds / clampedDecay);

                for (int band = 0; band < 3; ++band)
                {
                    auto& biquad = lineDamping[static_cast<size_t>(line)][static_cast<size_t>(band)];
                    const auto& c = bands[static_cast<size_t>(band)];
                    biquad.b0 = c.b0;
                    biquad.b1 = c.b1;
                    biquad.b2 = c.b2;
                    biquad.a1 = c.a1;
                    biquad.a2 = c.a2;
                }
            }
        }
        ++sampleCounter;

        // Modulation depth is smoothed toward its grid target, so it cannot step the reads.
        const double depthSamples = modDepthMs * 0.001 * sampleRate;

        // Inputs, sanitised before any state is written.
        double inputL = sanitize(static_cast<double>(inChannels[0][i]));
        double inputR = numChannels > 1 ? sanitize(static_cast<double>(inChannels[1][i])) : inputL;

        // Pre-delay and the 24 early taps read the same delay line before it is written.
        // JUCE multi-tap rule: taps read without moving the read pointer; the pre-delay read,
        // which moves it once per sample, comes last.
        std::array<double, kMaxChannels> earlySum { 0.0, 0.0 };
        for (int channel = 0; channel < kMaxChannels; ++channel)
        {
            const auto cc = static_cast<size_t>(channel);
            for (int tap = 0; tap < kEarlyTapsPerChannel; ++tap)
            {
                const auto ct = static_cast<size_t>(tap);
                const double delay = predelaySamples + earlyTapDelaySamples[cc][ct];
                const double raw = static_cast<double>(
                    preDelayLine.popSample(channel, static_cast<float>(delay), false));
                double& state = earlyTapLp[cc][ct];
                state = clampState(state + edgeCoeff * (raw - state));
                earlySum[cc] += state * earlyTapGainBase[cc][ct] * earlyLinear;
            }
        }
        const double preRead[kMaxChannels] = {
            static_cast<double>(preDelayLine.popSample(0, static_cast<float>(predelaySamples), true)),
            static_cast<double>(preDelayLine.popSample(1, static_cast<float>(predelaySamples), true)),
        };
        preDelayLine.pushSample(0, static_cast<float>(inputL));
        preDelayLine.pushSample(1, static_cast<float>(inputR));

        // Diffuser: four Schroeder allpass stages per channel, outside the FDN loop.
        std::array<double, kMaxChannels> diffused { 0.0, 0.0 };
        for (int channel = 0; channel < kMaxChannels; ++channel)
        {
            const auto cc = static_cast<size_t>(channel);
            double x = preRead[channel];
            for (int stage = 0; stage < kAllpassStages; ++stage)
            {
                const auto cs = static_cast<size_t>(stage);
                auto& line = allpassLines[static_cast<size_t>(channel * kAllpassStages + stage)];
                const double delayed = static_cast<double>(
                    line.popSample(0, static_cast<float>(allpassDelaySamples[cc][cs]), true));
                const double w = clampState(x + allpassGain * delayed);
                const double y = clampState(delayed - allpassGain * w);
                line.pushSample(0, static_cast<float>(w));
                x = y;
            }
            diffused[cc] = x;
        }

        // FDN inputs: L feeds even lines, R feeds odd lines.
        for (int line = 0; line < kFdnLines; ++line)
            lineIn[static_cast<size_t>(line)] = (line % 2 == 0 ? diffused[0] : diffused[1]) * kFanoutGain;

        // 1. Read each line with cubic interpolation and asynchronous modulation.
        std::array<double, kFdnLines> delayed {};
        for (int line = 0; line < kFdnLines; ++line)
        {
            const auto cl = static_cast<size_t>(line);
            const double target = lineTargetSamples[cl];
            double& smoothed = lineSmoothedSamples[cl];
            smoothed += delayGlideAlpha * (target - smoothed);

            const double rateHz = modRateHz * (1.0 + kModRatioStep * line);
            const double thetaStep = kTwoPi * rateHz / sampleRate;
            double& theta = lineThetaPhase[cl];
            double& psi = lineSubPhase[cl];
            theta += thetaStep;
            psi += thetaStep * kModPhaseRatio;
            if (theta >= kTwoPi)
                theta -= kTwoPi;
            if (psi >= kTwoPi)
                psi -= kTwoPi;
            const double wobble = (std::sin(theta) + 0.5 * std::sin(psi)) / 1.5;

            const double readDelay = std::clamp(smoothed + depthSamples * wobble, 2.0, lineMaxSamples - 6.0);
            delayed[cl] = clampState(static_cast<double>(
                fdnLines[cl].popSample(0, static_cast<float>(readDelay))));
        }

        // 2-4. DC blocker, three-band damping, mineral soft-clip, then decay gain.
        for (int line = 0; line < kFdnLines; ++line)
        {
            const auto cl = static_cast<size_t>(line);

            const double dcOut = clampState(delayed[cl] - lineDcPrevX[cl] + dcPole * lineDcPrevY[cl]);
            lineDcPrevX[cl] = delayed[cl];
            lineDcPrevY[cl] = dcOut;

            double v = dcOut;
            for (auto& biquad : lineDamping[cl])
            {
                const double y = clampState(biquad.b0 * v + biquad.z1);
                biquad.z1 = clampState(biquad.b1 * v - biquad.a1 * y + biquad.z2);
                biquad.z2 = clampState(biquad.b2 * v - biquad.a2 * y);
                v = y;
            }

            if (mineral > 0.0)
                v = (1.0 - mineral) * v + mineral * std::tanh(kMineralDrive * v) / kMineralDrive;

            lineOut[cl] = v * lineGain[cl];
        }

        // Hadamard H16 (orthonormal, 1/4 scale), in-place butterflies.
        std::array<double, kFdnLines> mixed = lineOut;
        for (int span = 1; span < kFdnLines; span *= 2)
            for (int base = 0; base < kFdnLines; base += 2 * span)
                for (int k = base; k < base + span; ++k)
                {
                    const double a = mixed[static_cast<size_t>(k)];
                    const double b = mixed[static_cast<size_t>(k + span)];
                    mixed[static_cast<size_t>(k)] = a + b;
                    mixed[static_cast<size_t>(k + span)] = a - b;
                }

        // 5-6. Feedback-product soft clip, sum with input, write back.
        for (int line = 0; line < kFdnLines; ++line)
        {
            const auto cl = static_cast<size_t>(line);
            const double product = mixed[cl] * 0.25;
            const double clipped = product == 0.0 ? 0.0
                : kFeedbackClipCeiling * std::tanh(product / kFeedbackClipCeiling);
            const double written = std::clamp(sanitize(lineIn[cl] + clipped), -kSafetyClamp, kSafetyClamp);
            fdnLines[cl].pushSample(0, static_cast<float>(written));
        }

        // Late tail: even lines to the left, odd lines to the right.
        double lateL = 0.0;
        double lateR = 0.0;
        for (int line = 0; line < kFdnLines; ++line)
            (line % 2 == 0 ? lateL : lateR) += lineOut[static_cast<size_t>(line)] * kFanoutGain;

        const double wetL = earlySum[0] + lateL;
        const double wetR = earlySum[1] + lateR;

        // Mix with the Power switch folded in; both ends are exact.
        const double wet = juce::jlimit(0.0, 1.0, mix * power);
        const double outL = std::clamp(sanitize((1.0 - wet) * inputL + wet * wetL), -kSafetyClamp, kSafetyClamp);
        const double outR = std::clamp(sanitize((1.0 - wet) * inputR + wet * wetR), -kSafetyClamp, kSafetyClamp);

        blockPeakL = juce::jmax(blockPeakL, std::abs(outL));
        blockPeakR = juce::jmax(blockPeakR, std::abs(outR));

        outChannels[0][i] = static_cast<SampleType>(outL);
        if (numChannels > 1)
            outChannels[1][i] = static_cast<SampleType>(outR);
    }

    displayPeakL.store(static_cast<float>(blockPeakL), std::memory_order_relaxed);
    displayPeakR.store(static_cast<float>(blockPeakR), std::memory_order_relaxed);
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
        else if (auto* boolParam = dynamic_cast<juce::AudioParameterBool*>(parameter))
            xml->setAttribute(withId->paramID, boolParam->get() ? 1.0 : 0.0);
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
        else if (auto* boolParam = dynamic_cast<juce::AudioParameterBool*>(parameter))
        {
            boolParam->setValueNotifyingHost(stored >= 0.5);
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
