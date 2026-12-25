#include "PluginProcessor.h"
#include "YoinReverbEditor.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kSafetyClamp = 2.0;
constexpr double kFeedbackCeiling = 0.85;
constexpr double kMaxDecayGain = 0.996;
constexpr double kMaxPreDelayMs = 250.0;
constexpr double kMaxModExcursionMs = 1.8;

// 16 mutually prime base delay lengths (in samples at 48 kHz, ~23 ms .. 97 ms).
constexpr std::array<int, PluginProcessor::kNumFdnLines> kFdnBasePrimes = {
    1103, 1277, 1451, 1627, 1811, 2003, 2207, 2417,
    2633, 2857, 3089, 3331, 3581, 3847, 4127, 4421
};

// 4 mutually prime diffuser lengths per channel (at 48 kHz).
constexpr std::array<std::array<int, PluginProcessor::kNumDiffusers>, 2> kDiffuserBasePrimes = {{
    { 131, 223, 359, 541 },
    { 149, 239, 373, 563 }
}};

// 24-tap early reflection lattice (12 L, 12 R): uneven prime-inspired times in ms + ITD + amplitudes.
struct EarlyTap
{
    double delayMs;
    double gain;
    int channel; // 0 = L, 1 = R
};

constexpr std::array<EarlyTap, PluginProcessor::kNumEarlyTaps> kEarlyTaps = {{
    {  3.7,  0.140, 0 }, {  4.3, -0.135, 1 },
    {  7.1, -0.125, 0 }, {  7.9,  0.120, 1 },
    { 11.3,  0.112, 0 }, { 12.1, -0.108, 1 },
    { 15.7, -0.098, 0 }, { 16.9,  0.095, 1 },
    { 21.1,  0.088, 0 }, { 22.7, -0.085, 1 },
    { 26.3, -0.078, 0 }, { 28.1,  0.075, 1 },
    { 32.9,  0.068, 0 }, { 34.7, -0.066, 1 },
    { 39.1, -0.060, 0 }, { 41.3,  0.058, 1 },
    { 46.7,  0.052, 0 }, { 49.1, -0.050, 1 },
    { 54.1, -0.044, 0 }, { 57.7,  0.042, 1 },
    { 63.1,  0.036, 0 }, { 66.7, -0.034, 1 },
    { 72.3, -0.028, 0 }, { 76.1,  0.026, 1 }
}};

// 16 asynchronous prime-ratio LFO speed multipliers so no two lines march in lockstep.
constexpr std::array<double, PluginProcessor::kNumFdnLines> kLfoRatios = {
    0.73, 0.81, 0.89, 0.97, 1.03, 1.11, 1.19, 1.27,
    0.77, 0.85, 0.93, 1.01, 1.07, 1.15, 1.23, 1.31
};

// Twelve Hanafuda Cards macro-topology profiles.
struct CardMacro
{
    double delayScale;      // scales FDN prime delay lengths
    double crossFeed;       // 0..1 blend toward full orthogonal Hadamard scattering
    double dampHighOffset;  // dB offset added to damp_high (clamped <= 0 dB)
    double dampLowOffset;   // dB offset added to damp_low (clamped <= 0 dB)
    double washBias;        // additive bias to wash (clamped 0..1)
    double modScale;        // multiplier on modulation depth
};

constexpr std::array<CardMacro, PluginProcessor::kNumCards> kCardMacros = {{
    // 0: Jan — Matsu (Pine & Crane): crisp, tight winter temple eaves
    { 0.78, 0.82,  2.5,  0.0, -0.15, 0.65 },
    // 1: Feb — Ume (Plum Blossom): clear spring courtyard
    { 0.86, 0.88,  1.2,  0.0, -0.08, 0.80 },
    // 2: Mar — Sakura (Cherry): blooming airy hall
    { 0.96, 0.94,  0.5, -0.2,  0.05, 1.05 },
    // 3: Apr — Fuji (Wisteria): draping dense shimmer
    { 1.04, 0.96, -0.5, -0.3,  0.10, 1.15 },
    // 4: May — Ayame (Iris): water-surface reflections
    { 0.92, 0.90,  0.2, -0.4,  0.00, 1.10 },
    // 5: Jun — Botan (Peony): lush warm chamber
    { 1.02, 0.95, -1.2, -0.2,  0.08, 0.95 },
    // 6: Jul — Hagi (Lespedeza): dry intimate wood room
    { 0.82, 0.80, -0.8, -0.6, -0.12, 0.75 },
    // 7: Aug — Susuki (Pampas Grass): vast silver-moon horizon
    { 1.28, 1.00, -1.0, -0.5,  0.16, 1.25 },
    // 8: Sep — Kiku (Chrysanthemum): balanced golden hall
    { 1.00, 0.94,  0.0,  0.0,  0.02, 0.90 },
    // 9: Oct — Momiji (Maple): crisp autumn courtyard
    { 0.88, 0.86,  0.8, -0.8, -0.10, 0.85 },
    // 10: Nov — Yanagi (Willow in Rain): deep diffusion, dark tail, rain drift (default)
    { 1.08, 1.00, -1.8, -0.4,  0.14, 1.30 },
    // 11: Dec — Kiri (Paulownia): solemn cathedral resonance
    { 1.22, 1.00, -2.2,  0.0,  0.12, 1.00 }
}};

const juce::StringArray kCardNames {
    "Jan: Matsu (Pine & Crane)",
    "Feb: Ume (Plum Blossom)",
    "Mar: Sakura (Cherry)",
    "Apr: Fuji (Wisteria)",
    "May: Ayame (Iris)",
    "Jun: Botan (Peony)",
    "Jul: Hagi (Lespedeza)",
    "Aug: Susuki (Pampas Grass)",
    "Sep: Kiku (Chrysanthemum)",
    "Oct: Momiji (Maple)",
    "Nov: Yanagi (Willow in Rain)",
    "Dec: Kiri (Paulownia)"
};

inline double sanitizeSample(double v) noexcept
{
    return (v >= -100.0 && v <= 100.0) ? v : 0.0;
}

inline double clampSafety(double v) noexcept
{
    return v < -kSafetyClamp ? -kSafetyClamp : (v > kSafetyClamp ? kSafetyClamp : v);
}

inline double dbToLinear(double db) noexcept
{
    return std::pow(10.0, db * 0.05);
}

// Fast 16-point normalized Walsh-Hadamard Transform (H_16 / 4): exact orthogonal (||H x||_2 = ||x||_2).
inline void hadamard16(std::array<double, PluginProcessor::kNumFdnLines>& v) noexcept
{
    for (int len = 1; len < 16; len <<= 1)
    {
        for (int i = 0; i < 16; i += (len << 1))
        {
            for (int j = 0; j < len; ++j)
            {
                const double a = v[static_cast<size_t>(i + j)];
                const double b = v[static_cast<size_t>(i + j + len)];
                v[static_cast<size_t>(i + j)]       = a + b;
                v[static_cast<size_t>(i + j + len)] = a - b;
            }
        }
    }
    for (double& x : v)
        x *= 0.25;
}

juce::NormalisableRange<float> makeSkewedRange(float start, float end, float step, float centre)
{
    juce::NormalisableRange<float> r(start, end, step);
    r.setSkewForCentre(centre);
    return r;
}

juce::AudioParameterFloatAttributes makeFloatAttrs(const juce::String& unit, int decimals,
                                                   bool showPlus = false)
{
    return juce::AudioParameterFloatAttributes()
        .withLabel(unit)
        .withStringFromValueFunction([unit, decimals, showPlus](float v, int)
        {
            juce::String s = juce::String(v, decimals);
            if (showPlus && v > 0.0001f)
                s = "+" + s;
            return unit.isEmpty() ? s : (s + " " + unit);
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.retainCharacters("0123456789.-+").getFloatValue();
        });
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto pPreDelay = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("predelay", 1), "Pre-Delay",
        makeSkewedRange(0.0f, 250.0f, 0.1f, 40.0f), 32.0f,
        makeFloatAttrs("ms", 1));
    paramPreDelay = pPreDelay.get();

    auto pEarlyLevel = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("early_level", 1), "Early Level",
        juce::NormalisableRange<float>(-24.0f, 6.0f, 0.1f), -6.0f,
        makeFloatAttrs("dB", 1, true));
    paramEarlyLevel = pEarlyLevel.get();

    auto pEdge = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("edge", 1), "Edge",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 75.0f,
        makeFloatAttrs("%", 0));
    paramEdge = pEdge.get();

    auto pWash = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("wash", 1), "Wash",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 64.0f,
        makeFloatAttrs("%", 0));
    paramWash = pWash.get();

    auto pDecay = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("decay", 1), "Decay",
        makeSkewedRange(0.2f, 20.0f, 0.01f, 3.0f), 3.8f,
        makeFloatAttrs("s", 1));
    paramDecay = pDecay.get();

    auto pSize = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("size", 1), "Size",
        juce::NormalisableRange<float>(10.0f, 100.0f, 0.1f), 55.0f,
        makeFloatAttrs("%", 0));
    paramSize = pSize.get();

    auto pDampHigh = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("damp_high", 1), "Damp High",
        juce::NormalisableRange<float>(-18.0f, 0.0f, 0.1f), -3.2f,
        makeFloatAttrs("dB", 1));
    paramDampHigh = pDampHigh.get();

    auto pDampMid = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("damp_mid", 1), "Damp Mid",
        juce::NormalisableRange<float>(-12.0f, 0.0f, 0.1f), -1.0f,
        makeFloatAttrs("dB", 1));
    paramDampMid = pDampMid.get();

    auto pDampLow = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("damp_low", 1), "Damp Low",
        juce::NormalisableRange<float>(-12.0f, 0.0f, 0.1f), -0.5f,
        makeFloatAttrs("dB", 1));
    paramDampLow = pDampLow.get();

    auto pPigment = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("pigment", 1), "Mineral Pigment",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 28.0f,
        makeFloatAttrs("%", 0));
    paramPigment = pPigment.get();

    auto pModDepth = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("mod_depth", 1), "Mod Depth",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 22.0f,
        makeFloatAttrs("%", 0));
    paramModDepth = pModDepth.get();

    auto pModRate = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("mod_rate", 1), "Mod Rate",
        makeSkewedRange(0.05f, 4.0f, 0.01f, 0.5f), 0.42f,
        makeFloatAttrs("Hz", 2));
    paramModRate = pModRate.get();

    auto pMix = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("mix", 1), "Mix",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 62.0f,
        makeFloatAttrs("%", 0));
    paramMix = pMix.get();

    auto pCard = std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("card", 1), "Twelve Cards", kCardNames, 10);
    paramCard = pCard.get();

    auto pActive = std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("active", 1), "Active", true);
    paramActive = pActive.get();

    auto gNotch = std::make_unique<juce::AudioProcessorParameterGroup>(
        "notch", "Registration Notch", "|",
        std::move(pPreDelay), std::move(pEarlyLevel), std::move(pEdge));
    auto gBokashi = std::make_unique<juce::AudioProcessorParameterGroup>(
        "bokashi", "Bokashi FDN", "|",
        std::move(pWash), std::move(pDecay), std::move(pSize));
    auto gPaper = std::make_unique<juce::AudioProcessorParameterGroup>(
        "paper", "Absorbency", "|",
        std::move(pDampHigh), std::move(pDampMid), std::move(pDampLow),
        std::move(pPigment), std::move(pModDepth), std::move(pModRate),
        std::move(pMix));
    auto gCards = std::make_unique<juce::AudioProcessorParameterGroup>(
        "cards", "Twelve Cards", "|",
        std::move(pCard), std::move(pActive));

    addParameterGroup(std::move(gNotch));
    addParameterGroup(std::move(gBokashi));
    addParameterGroup(std::move(gPaper));
    addParameterGroup(std::move(gCards));

    for (auto& s : tailScope)
        s.store(0.0f, std::memory_order_relaxed);
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();
    const auto& in  = layouts.getMainInputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    return in == out;
}

void PluginProcessor::prepareToPlay(double sampleRate, int /*samplesPerBlock*/)
{
    sr = sampleRate > 1.0 ? sampleRate : 44100.0;
    currentSampleRate.store(sr, std::memory_order_relaxed);

    const int maxPreDelaySamples = static_cast<int>(std::ceil(kMaxPreDelayMs * 0.001 * sr)) + 16;
    const int maxEarlySamples    = static_cast<int>(std::ceil(0.090 * sr)) + 16;
    for (int ch = 0; ch < 2; ++ch)
    {
        preDelayLine[static_cast<size_t>(ch)].allocate(maxPreDelaySamples);
        earlyLine[static_cast<size_t>(ch)].allocate(maxEarlySamples);
        for (int s = 0; s < kNumDiffusers; ++s)
        {
            const int len = juce::jmax(16, static_cast<int>(std::round(
                static_cast<double>(kDiffuserBasePrimes[static_cast<size_t>(ch)][static_cast<size_t>(s)])
                * (sr / 48000.0))));
            diffuserLengths[static_cast<size_t>(ch)][static_cast<size_t>(s)] = len;
            diffuserLines[static_cast<size_t>(ch)][static_cast<size_t>(s)].allocate(len + 16);
        }
    }

    const double srScale = sr / 48000.0;
    const int modHeadroom = static_cast<int>(std::ceil(kMaxModExcursionMs * 0.001 * sr)) + 16;
    for (int i = 0; i < kNumFdnLines; ++i)
    {
        // Max size (1.0) * max card scale (1.28) + modulation headroom
        const int maxLen = juce::jmax(64, static_cast<int>(std::ceil(
            static_cast<double>(kFdnBasePrimes[static_cast<size_t>(i)]) * srScale * 1.40))) + modHeadroom;
        fdnLines[static_cast<size_t>(i)].allocate(maxLen);
        fdnDc[static_cast<size_t>(i)].setSampleRate(sr);
        fdnDamper[static_cast<size_t>(i)].setSampleRate(sr);
    }

    resetDspState();
    resetSmoothers();
}

void PluginProcessor::releaseResources() {}

void PluginProcessor::reset()
{
    resetDspState();
    resetSmoothers();
}

void PluginProcessor::resetDspState() noexcept
{
    for (int ch = 0; ch < 2; ++ch)
    {
        preDelayLine[static_cast<size_t>(ch)].clear();
        earlyLine[static_cast<size_t>(ch)].clear();
        earlyLpState[static_cast<size_t>(ch)] = 0.0;
        for (int s = 0; s < kNumDiffusers; ++s)
            diffuserLines[static_cast<size_t>(ch)][static_cast<size_t>(s)].clear();
    }

    const int cardIdx = juce::jlimit(0, kNumCards - 1, paramCard->getIndex());
    const auto& card = kCardMacros[static_cast<size_t>(cardIdx)];
    const double sizeNorm = juce::jlimit(0.1, 1.0, static_cast<double>(paramSize->get()) * 0.01);
    const double srScale = sr / 48000.0;

    for (int i = 0; i < kNumFdnLines; ++i)
    {
        fdnLines[static_cast<size_t>(i)].clear();
        fdnDc[static_cast<size_t>(i)].reset();
        fdnDamper[static_cast<size_t>(i)].reset();
        fdnDelaySmooth[static_cast<size_t>(i)] = juce::jmax(
            16.0, static_cast<double>(kFdnBasePrimes[static_cast<size_t>(i)]) * srScale * sizeNorm * card.delayScale);
        // Deterministic spread of initial LFO phases across the 16 lines.
        lfoPhase[static_cast<size_t>(i)] = static_cast<double>(i) / static_cast<double>(kNumFdnLines);
        lfoDriftPhase[static_cast<size_t>(i)] = std::fmod(0.37 * static_cast<double>(i), 1.0);
    }

    scopeWriteIdx = 0;
    scopeDecimCounter = 0;
    for (auto& s : tailScope)
        s.store(0.0f, std::memory_order_relaxed);
    outputPeakL.store(0.0f, std::memory_order_relaxed);
    outputPeakR.store(0.0f, std::memory_order_relaxed);
}

void PluginProcessor::resetSmoothers() noexcept
{
    const double rampSec = 0.020;
    const int cardIdx = juce::jlimit(0, kNumCards - 1, paramCard->getIndex());
    const auto& card = kCardMacros[static_cast<size_t>(cardIdx)];

    auto init = [&](juce::SmoothedValue<double>& sm, double val, double sec)
    {
        sm.reset(sr, sec);
        sm.setCurrentAndTargetValue(val);
    };

    const double preDelaySamps = juce::jlimit(0.0, kMaxPreDelayMs, static_cast<double>(paramPreDelay->get())) * 0.001 * sr;
    const double earlyGain = dbToLinear(juce::jlimit(-24.0, 6.0, static_cast<double>(paramEarlyLevel->get())));
    const double edgeNorm = juce::jlimit(0.0, 1.0, static_cast<double>(paramEdge->get()) * 0.01);
    const double edgeFc = juce::jmin(18000.0 - edgeNorm * 14500.0, 0.45 * sr);
    const double edgeCoeff = 1.0 - std::exp(-kTwoPi * edgeFc / sr);

    const double wash = juce::jlimit(0.0, 1.0, static_cast<double>(paramWash->get()) * 0.01 + card.washBias);
    const double decaySec = juce::jlimit(0.2, 20.0, static_cast<double>(paramDecay->get()));
    const double size = juce::jlimit(0.1, 1.0, static_cast<double>(paramSize->get()) * 0.01) * card.delayScale;

    const double dampHighDb = juce::jlimit(-18.0, 0.0, static_cast<double>(paramDampHigh->get()) + card.dampHighOffset);
    const double dampMidDb  = juce::jlimit(-12.0, 0.0, static_cast<double>(paramDampMid->get()));
    const double dampLowDb  = juce::jlimit(-12.0, 0.0, static_cast<double>(paramDampLow->get()) + card.dampLowOffset);

    const double pigment  = juce::jlimit(0.0, 1.0, static_cast<double>(paramPigment->get()) * 0.01);
    const double modDepth = juce::jlimit(0.0, 1.0, static_cast<double>(paramModDepth->get()) * 0.01 * card.modScale);
    const double modRate  = juce::jlimit(0.05, 4.0, static_cast<double>(paramModRate->get()));
    const double mix      = juce::jlimit(0.0, 1.0, static_cast<double>(paramMix->get()) * 0.01);
    const double active   = paramActive->get() ? 1.0 : 0.0;

    init(smPreDelaySamples, preDelaySamps, rampSec);
    init(smEarlyGain, earlyGain, rampSec);
    init(smEdgeCoeff, edgeCoeff, rampSec);
    init(smWash, wash, rampSec);
    init(smDecaySec, decaySec, rampSec);
    init(smSize, size, rampSec);
    init(smDampHigh, dbToLinear(dampHighDb), rampSec);
    init(smDampMid, dbToLinear(dampMidDb), rampSec);
    init(smDampLow, dbToLinear(dampLowDb), rampSec);
    init(smPigment, pigment, rampSec);
    init(smModDepth, modDepth, rampSec);
    init(smModRate, modRate, rampSec);
    init(smMix, mix, rampSec);
    init(smCrossFeed, card.crossFeed, rampSec);
    init(smActive, active, 0.010);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    processInternal(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer&)
{
    processInternal(buffer);
}

template <typename Sample>
void PluginProcessor::processInternal(juce::AudioBuffer<Sample>& buffer) noexcept
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0)
        return;

    const int totalIn  = getTotalNumInputChannels();
    const int totalOut = getTotalNumOutputChannels();
    const int numCh = juce::jmin(buffer.getNumChannels(), juce::jmin(totalIn, totalOut));
    for (int ch = totalIn; ch < totalOut && ch < buffer.getNumChannels(); ++ch)
        buffer.clear(ch, 0, numSamples);

    if (numCh <= 0)
        return;

    const int cardIdx = juce::jlimit(0, kNumCards - 1, paramCard->getIndex());
    const auto& card = kCardMacros[static_cast<size_t>(cardIdx)];

    const double preDelaySamps = juce::jlimit(0.0, kMaxPreDelayMs, static_cast<double>(paramPreDelay->get())) * 0.001 * sr;
    const double earlyGain     = dbToLinear(juce::jlimit(-24.0, 6.0, static_cast<double>(paramEarlyLevel->get())));
    const double edgeNorm      = juce::jlimit(0.0, 1.0, static_cast<double>(paramEdge->get()) * 0.01);
    const double edgeFc        = juce::jmin(18000.0 - edgeNorm * 14500.0, 0.45 * sr);
    const double edgeCoeff     = 1.0 - std::exp(-kTwoPi * edgeFc / sr);

    const double wash     = juce::jlimit(0.0, 1.0, static_cast<double>(paramWash->get()) * 0.01 + card.washBias);
    const double decaySec = juce::jlimit(0.2, 20.0, static_cast<double>(paramDecay->get()));
    const double size     = juce::jlimit(0.1, 1.0, static_cast<double>(paramSize->get()) * 0.01) * card.delayScale;

    const double dampHighDb = juce::jlimit(-18.0, 0.0, static_cast<double>(paramDampHigh->get()) + card.dampHighOffset);
    const double dampMidDb  = juce::jlimit(-12.0, 0.0, static_cast<double>(paramDampMid->get()));
    const double dampLowDb  = juce::jlimit(-12.0, 0.0, static_cast<double>(paramDampLow->get()) + card.dampLowOffset);

    const double pigment  = juce::jlimit(0.0, 1.0, static_cast<double>(paramPigment->get()) * 0.01);
    const double modDepth = juce::jlimit(0.0, 1.0, static_cast<double>(paramModDepth->get()) * 0.01 * card.modScale);
    const double modRate  = juce::jlimit(0.05, 4.0, static_cast<double>(paramModRate->get()));
    const double mix      = juce::jlimit(0.0, 1.0, static_cast<double>(paramMix->get()) * 0.01);
    const double active   = paramActive->get() ? 1.0 : 0.0;

    smPreDelaySamples.setTargetValue(preDelaySamps);
    smEarlyGain.setTargetValue(earlyGain);
    smEdgeCoeff.setTargetValue(edgeCoeff);
    smWash.setTargetValue(wash);
    smDecaySec.setTargetValue(decaySec);
    smSize.setTargetValue(size);
    smDampHigh.setTargetValue(dbToLinear(dampHighDb));
    smDampMid.setTargetValue(dbToLinear(dampMidDb));
    smDampLow.setTargetValue(dbToLinear(dampLowDb));
    smPigment.setTargetValue(pigment);
    smModDepth.setTargetValue(modDepth);
    smModRate.setTargetValue(modRate);
    smMix.setTargetValue(mix);
    smCrossFeed.setTargetValue(card.crossFeed);
    smActive.setTargetValue(active);

    const double srScale = sr / 48000.0;
    const double invSr = 1.0 / sr;
    const double delayGlideAlpha = 1.0 - std::exp(-kTwoPi * 20.0 * invSr);
    const double maxModSamples = kMaxModExcursionMs * 0.001 * sr;

    Sample* chL = buffer.getWritePointer(0);
    Sample* chR = numCh > 1 ? buffer.getWritePointer(1) : nullptr;

    double blockPeakL = 0.0;
    double blockPeakR = 0.0;
    const int scopeDecim = juce::jmax(1, static_cast<int>(sr / 1500.0));

    std::array<double, kNumFdnLines> fdnRead {};
    std::array<double, kNumFdnLines> fdnMixed {};

    for (int n = 0; n < numSamples; ++n)
    {
        const double rawInL = static_cast<double>(chL[n]);
        const double rawInR = chR != nullptr ? static_cast<double>(chR[n]) : rawInL;
        const double dryL = sanitizeSample(rawInL);
        const double dryR = sanitizeSample(rawInR);

        const double curPreDelay = smPreDelaySamples.getNextValue();
        const double curEarlyGain = smEarlyGain.getNextValue();
        const double curEdgeCoeff = smEdgeCoeff.getNextValue();
        const double curWash = smWash.getNextValue();
        const double curDecaySec = smDecaySec.getNextValue();
        const double curSize = smSize.getNextValue();
        const double curDampHigh = smDampHigh.getNextValue();
        const double curDampMid = smDampMid.getNextValue();
        const double curDampLow = smDampLow.getNextValue();
        const double curPigment = smPigment.getNextValue();
        const double curModDepth = smModDepth.getNextValue();
        const double curModRate = smModRate.getNextValue();
        const double curMix = smMix.getNextValue();
        const double curCrossFeed = smCrossFeed.getNextValue();
        const double curActive = smActive.getNextValue();

        // --- Stage I: Pre-Delay ---
        const double preL = curPreDelay < 1.0 ? dryL : preDelayLine[0].readLinear(curPreDelay);
        const double preR = curPreDelay < 1.0 ? dryR : preDelayLine[1].readLinear(curPreDelay);
        preDelayLine[0].push(static_cast<float>(clampSafety(dryL)));
        preDelayLine[1].push(static_cast<float>(clampSafety(dryR)));

        // --- Stage I: 24-Tap Early Reflections with ITD & Edge shadowing ---
        earlyLine[0].push(static_cast<float>(clampSafety(preL)));
        earlyLine[1].push(static_cast<float>(clampSafety(preR)));

        double erL = 0.0;
        double erR = 0.0;
        for (const auto& tap : kEarlyTaps)
        {
            const double tapSamps = tap.delayMs * 0.001 * sr;
            const double s = earlyLine[static_cast<size_t>(tap.channel)].readLinear(tapSamps);
            if (tap.channel == 0)
                erL += s * tap.gain;
            else
                erR += s * tap.gain;
        }
        // Gentle 1-pole lowpass shadowing (Edge)
        earlyLpState[0] += curEdgeCoeff * (erL - earlyLpState[0]);
        earlyLpState[1] += curEdgeCoeff * (erR - earlyLpState[1]);
        earlyLpState[0] = clampSafety(earlyLpState[0]);
        earlyLpState[1] = clampSafety(earlyLpState[1]);
        const double earlyOutL = earlyLpState[0] * curEarlyGain;
        const double earlyOutR = earlyLpState[1] * curEarlyGain;

        // --- Stage II: Bokashi Input Diffuser (4-stage Schroeder All-Pass per channel) ---
        double diffL = preL + 0.25 * earlyOutL;
        double diffR = preR + 0.25 * earlyOutR;
        const double apGain = curWash * 0.72; // strictly < 1.0

        if (apGain > 1.0e-5)
        {
            double* diffPtrs[2] = { &diffL, &diffR };
            for (int ch = 0; ch < 2; ++ch)
            {
                double x = *diffPtrs[ch];
                for (int s = 0; s < kNumDiffusers; ++s)
                {
                    auto& line = diffuserLines[static_cast<size_t>(ch)][static_cast<size_t>(s)];
                    const double d = static_cast<double>(diffuserLengths[static_cast<size_t>(ch)][static_cast<size_t>(s)]);
                    const double delayed = line.readLinear(d);
                    const double v = clampSafety(x + apGain * delayed);
                    line.push(static_cast<float>(v));
                    x = clampSafety(delayed - apGain * v);
                }
                *diffPtrs[ch] = x;
            }
        }

        // --- Stage II–IV: 16-Channel FDN ---
        const double modExcursion = curModDepth * maxModSamples;
        const double pigmentDrive = 1.0 + 2.2 * curPigment;
        const double pigmentBias  = 0.14 * curPigment;
        const double pigmentDcOff = curPigment > 1.0e-5 ? std::tanh(pigmentDrive * pigmentBias) : 0.0;

        for (int i = 0; i < kNumFdnLines; ++i)
        {
            const size_t idx = static_cast<size_t>(i);
            const double targetDelay = juce::jmax(
                16.0, static_cast<double>(kFdnBasePrimes[idx]) * srScale * curSize);
            fdnDelaySmooth[idx] += delayGlideAlpha * (targetDelay - fdnDelaySmooth[idx]);

            // Asynchronous wandering LFO (primary sine + slow incommensurate drift)
            const double rate = curModRate * kLfoRatios[idx];
            lfoPhase[idx] += rate * invSr;
            if (lfoPhase[idx] >= 1.0) lfoPhase[idx] -= 1.0;
            lfoDriftPhase[idx] += (rate * 0.317) * invSr;
            if (lfoDriftPhase[idx] >= 1.0) lfoDriftPhase[idx] -= 1.0;

            double readDelay = fdnDelaySmooth[idx];
            if (modExcursion > 1.0e-5)
            {
                const double lfo = 0.72 * std::sin(kTwoPi * lfoPhase[idx])
                                 + 0.28 * std::sin(kTwoPi * lfoDriftPhase[idx]);
                readDelay += modExcursion * lfo;
            }

            // 1. Read with cubic fractional-delay interpolation
            double y = fdnLines[idx].readCubic(readDelay);

            // 2. In-loop 15 Hz DC blocker
            y = fdnDc[idx].process(y);

            // 3. In-loop 3-band strictly attenuating damping (normalized to line length)
            const double lineSec = fdnDelaySmooth[idx] * invSr;
            const double dampExp = juce::jlimit(0.05, 1.0, lineSec * 4.0);
            const double gLow  = std::pow(curDampLow,  dampExp);
            const double gMid  = std::pow(curDampMid,  dampExp);
            const double gHigh = std::pow(curDampHigh, dampExp);
            y = fdnDamper[idx].process(y, gLow, gMid, gHigh);

            // 4. Per-line RT60 decay gain (hard-capped < 1.0)
            double g = std::pow(10.0, -3.0 * lineSec / curDecaySec);
            if (g > kMaxDecayGain) g = kMaxDecayGain;
            y *= g;

            // 5. Mineral Pigment soft-clip + static safety ceiling before Hadamard
            if (curPigment > 1.0e-5)
            {
                const double shaped = (std::tanh(pigmentDrive * (y + pigmentBias)) - pigmentDcOff) / pigmentDrive;
                y = (1.0 - curPigment) * y + curPigment * shaped;
            }
            y = kFeedbackCeiling * std::tanh(y / kFeedbackCeiling);

            fdnRead[idx] = y;
        }

        // 6. Orthogonal 16x16 Hadamard scattering matrix (with card cross-feed blend)
        fdnMixed = fdnRead;
        hadamard16(fdnMixed);
        if (curCrossFeed < 0.9999)
        {
            for (int i = 0; i < kNumFdnLines; ++i)
            {
                const size_t idx = static_cast<size_t>(i);
                fdnMixed[idx] = (1.0 - curCrossFeed) * fdnRead[idx] + curCrossFeed * fdnMixed[idx];
            }
        }

        // 7. Write back into the 16 delay lines + tap stereo wet output
        double fdnOutL = 0.0;
        double fdnOutR = 0.0;
        constexpr double kInScale = 0.25;   // 1 / sqrt(16)
        constexpr double kOutScale = 0.3535533905932738; // 1 / sqrt(8)
        for (int i = 0; i < kNumFdnLines; ++i)
        {
            const size_t idx = static_cast<size_t>(i);
            const double inject = ((i & 1) == 0 ? diffL : diffR) * kInScale;
            const double writeVal = clampSafety(fdnMixed[idx] + inject);
            fdnLines[idx].push(static_cast<float>(writeVal));

            const double sign = ((i & 2) == 0) ? 1.0 : -1.0;
            if ((i & 1) == 0)
                fdnOutL += sign * fdnRead[idx];
            else
                fdnOutR += sign * fdnRead[idx];
        }

        const double wetL = fdnOutL * kOutScale + earlyOutL * 0.5;
        const double wetR = fdnOutR * kOutScale + earlyOutR * 0.5;

        // --- Mix & Active Bypass ---
        double outL = dryL;
        double outR = dryR;
        if (curActive > 1.0e-6)
        {
            double mixedL = dryL;
            double mixedR = dryR;
            if (curMix <= 1.0e-6)
            {
                mixedL = dryL;
                mixedR = dryR;
            }
            else if (curMix >= 1.0 - 1.0e-6)
            {
                mixedL = wetL;
                mixedR = wetR;
            }
            else
            {
                mixedL = (1.0 - curMix) * dryL + curMix * wetL;
                mixedR = (1.0 - curMix) * dryR + curMix * wetR;
            }

            if (curActive >= 1.0 - 1.0e-6)
            {
                outL = mixedL;
                outR = mixedR;
            }
            else
            {
                outL = (1.0 - curActive) * dryL + curActive * mixedL;
                outR = (1.0 - curActive) * dryR + curActive * mixedR;
            }
        }

        // Mandatory final per-sample hard clamp [-2.0, 2.0] (AGENTS.md §7).
        outL = clampSafety(outL);
        outR = clampSafety(outR);

        // Preserve bit-exact dry when Mix == 0% and Active == ON (or bypassed) for finite inputs within [-2, 2].
        if (curActive <= 1.0e-6 || curMix <= 1.0e-6)
        {
            chL[n] = static_cast<Sample>(clampSafety(dryL));
            if (chR != nullptr)
                chR[n] = static_cast<Sample>(clampSafety(dryR));
        }
        else
        {
            chL[n] = static_cast<Sample>(outL);
            if (chR != nullptr)
                chR[n] = static_cast<Sample>(outR);
        }

        blockPeakL = std::max(blockPeakL, std::abs(outL));
        blockPeakR = std::max(blockPeakR, std::abs(outR));

        if (++scopeDecimCounter >= scopeDecim)
        {
            scopeDecimCounter = 0;
            const float monoTail = static_cast<float>(0.5 * (std::abs(wetL) + std::abs(wetR)));
            tailScope[static_cast<size_t>(scopeWriteIdx)].store(
                juce::jlimit(0.0f, 1.0f, monoTail * 1.4f), std::memory_order_relaxed);
            scopeWriteIdx = (scopeWriteIdx + 1) % kScopeSize;
        }
    }

    outputPeakL.store(static_cast<float>(blockPeakL), std::memory_order_relaxed);
    outputPeakR.store(static_cast<float>(blockPeakR), std::memory_order_relaxed);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("yoinreverb");
    xml.setAttribute("version", 1);
    for (auto* p : getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            xml.setAttribute(withId->paramID, static_cast<double>(p->getValue()));
    }
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;

    auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName("yoinreverb"))
        return;

    for (auto* p : getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
        {
            if (xml->hasAttribute(withId->paramID))
            {
                const float v = static_cast<float>(xml->getDoubleAttribute(withId->paramID, p->getDefaultValue()));
                if (v >= 0.0f && v <= 1.0f)
                    p->setValueNotifyingHost(v);
            }
        }
    }
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new YoinReverbEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
