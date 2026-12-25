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
constexpr double kGlideHz = 20.0;
constexpr double kRampSeconds = 0.02;
constexpr double kCardRampSeconds = 0.5;
constexpr double kReferenceRate = 44100.0;

constexpr std::array<int, PluginProcessor::kNumLines> kLinePrimes {
    1103, 1229, 1373, 1531, 1709, 1913, 2137, 2389,
    2671, 2971, 3331, 3719, 4159, 4649, 5189, 5791
};
constexpr std::array<double, PluginProcessor::kNumTaps> kTapMs {
    2.7, 4.3, 6.1, 8.9, 11.7, 14.3, 17.9, 21.3, 25.7, 29.9, 34.7, 39.1,
    44.3, 49.7, 55.9, 61.3, 67.1, 73.7, 79.3, 83.9, 89.7, 94.1, 98.3, 103.7
};
constexpr std::array<double, PluginProcessor::kNumTaps> kTapDb {
    -4.0, -6.0, -5.0, -8.0, -7.0, -10.0, -9.0, -12.0, -11.0, -14.0, -13.0, -16.0,
    -15.0, -18.0, -17.0, -20.0, -19.0, -22.0, -21.0, -24.0, -23.0, -26.0, -25.0, -28.0
};
constexpr std::array<double, PluginProcessor::kNumTaps> kTapPan {
    -0.70, -0.30, 0.40, 0.80, -0.50, 0.10, -0.85, 0.65, -0.20, 0.30, -0.45, 0.90,
    -0.10, -0.60, 0.50, -0.35, 0.75, -0.25, 0.00, -0.80, 0.55, -0.40, 0.20, -0.55
};
constexpr std::array<double, PluginProcessor::kNumLines> kModRateFactors {
    0.73, 0.91, 1.07, 0.83, 1.21, 0.67, 1.37, 0.97,
    1.13, 0.79, 1.47, 0.89, 1.29, 0.71, 1.61, 1.01
};
constexpr std::array<double, PluginProcessor::kNumDiffStages> kDiffMs { 2.9, 4.7, 7.9, 12.5 };

int pow2AtLeast(double needed)
{
    int capacity = 1;
    while (capacity < needed)
        capacity <<= 1;
    return capacity;
}

juce::NormalisableRange<float> skewedRange(float start, float end, float step, float centre)
{
    juce::NormalisableRange<float> range(start, end, step);
    range.setSkewForCentre(centre);
    return range;
}

juce::String formatTrimmed1(float value, int)
{
    juce::String text(static_cast<double>(value), 1);
    if (text.endsWith(".0"))
        text = text.dropLastCharacters(2);
    return text;
}

juce::String formatMs(float value, int)
{
    return formatTrimmed1(value, 0) + " ms";
}

float parseMs(const juce::String& text)
{
    return static_cast<float>(text.trim().trimCharactersAtEnd(" ms").getDoubleValue());
}

juce::String formatSeconds(float value, int)
{
    return juce::String(static_cast<double>(value), 1) + " s";
}

float parseSeconds(const juce::String& text)
{
    return static_cast<float>(text.trim().trimCharactersAtEnd(" s").getDoubleValue());
}

juce::String formatDb(float value, int)
{
    return juce::String(static_cast<double>(value), 1) + " dB";
}

float parseDb(const juce::String& text)
{
    return static_cast<float>(text.trim().trimCharactersAtEnd(" dB").getDoubleValue());
}

juce::String formatPercent(float value, int)
{
    return juce::String(static_cast<double>(value), 0) + " %";
}

float parsePercent(const juce::String& text)
{
    return static_cast<float>(text.trim().trimCharactersAtEnd("%").getDoubleValue());
}

juce::String formatRateHz(float value, int)
{
    return juce::String(static_cast<double>(value), 2) + " Hz";
}

float parseRateHz(const juce::String& text)
{
    return static_cast<float>(text.trim().trimCharactersAtEnd(" Hz").getDoubleValue());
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
    for (int row = 0; row < kNumLines; ++row)
        for (int col = 0; col < kNumLines; ++col)
        {
            int bits = row & col;
            int parity = 0;
            while (bits != 0)
            {
                parity ^= bits & 1;
                bits >>= 1;
            }
            hadamardSigns[static_cast<size_t>(row * kNumLines + col)] = parity == 0 ? 1 : -1;
        }

    auto registrationGroup = std::make_unique<juce::AudioProcessorParameterGroup>("registration", "Registration", "|");
    predelayParam = addFloatParam(*registrationGroup, "predelay", "Pre-Delay",
                                  skewedRange(0.0f, 100.0f, 0.1f, 30.0f), 32.0f,
                                  "ms", formatMs, parseMs);
    earlyParam = addFloatParam(*registrationGroup, "early", "Early Level",
                               juce::NormalisableRange<float>(-60.0f, 6.0f, 0.1f), -6.0f,
                               "dB", formatDb, parseDb);
    edgeParam = addFloatParam(*registrationGroup, "edge", "Edge",
                              juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 40.0f,
                              "%", formatPercent, parsePercent);

    auto bokashiGroup = std::make_unique<juce::AudioProcessorParameterGroup>("bokashi", "Bokashi", "|");
    washParam = addFloatParam(*bokashiGroup, "wash", "Wash",
                              juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 64.0f,
                              "%", formatPercent, parsePercent);
    decayParam = addFloatParam(*bokashiGroup, "decay", "Decay",
                               skewedRange(0.5f, 12.0f, 0.1f, 3.0f), 3.8f,
                               "s", formatSeconds, parseSeconds);
    sizeParam = addFloatParam(*bokashiGroup, "size", "Size",
                              juce::NormalisableRange<float>(20.0f, 120.0f, 0.1f), 55.0f,
                              "%", formatPercent, parsePercent);

    auto paperGroup = std::make_unique<juce::AudioProcessorParameterGroup>("paper", "Paper", "|");
    dampHighParam = addFloatParam(*paperGroup, "damphigh", "Damping High",
                                  juce::NormalisableRange<float>(-12.0f, 0.0f, 0.1f), -3.2f,
                                  "dB", formatDb, parseDb);
    dampMidParam = addFloatParam(*paperGroup, "dampmid", "Damping Mid",
                                 juce::NormalisableRange<float>(-12.0f, 0.0f, 0.1f), -1.0f,
                                 "dB", formatDb, parseDb);
    dampLowParam = addFloatParam(*paperGroup, "damplow", "Damping Low",
                                 juce::NormalisableRange<float>(-12.0f, 0.0f, 0.1f), -0.5f,
                                 "dB", formatDb, parseDb);
    pigmentParam = addFloatParam(*paperGroup, "pigment", "Mineral Pigment",
                                 juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 28.0f,
                                 "%", formatPercent, parsePercent);
    modDepthParam = addFloatParam(*paperGroup, "moddepth", "Mod Depth",
                                  juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 22.0f,
                                  "%", formatPercent, parsePercent);
    modRateParam = addFloatParam(*paperGroup, "modrate", "Mod Rate",
                                 skewedRange(0.05f, 4.0f, 0.01f, 0.5f), 0.42f,
                                 "Hz", formatRateHz, parseRateHz);
    mixParam = addFloatParam(*paperGroup, "mix", "Mix",
                             juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 62.0f,
                             "%", formatPercent, parsePercent);

    auto cardsGroup = std::make_unique<juce::AudioProcessorParameterGroup>("cards", "Cards", "|");
    auto* card = new juce::AudioParameterChoice(
        juce::ParameterID("card", 1), "Card",
        juce::StringArray { "Jan - Matsu (Pine & Crane)", "Feb - Ume (Plum Blossom)",
                            "Mar - Sakura (Cherry Blossom)", "Apr - Fuji (Wisteria)",
                            "May - Ayame (Iris)", "Jun - Botan (Peony)",
                            "Jul - Hagi (Bush Clover)", "Aug - Susuki (Pampas Grass)",
                            "Sep - Kiku (Chrysanthemum)", "Oct - Momiji (Maple)",
                            "Nov - Yanagi (Willow in Rain)", "Dec - Kiri (Paulownia)" },
        10);
    cardsGroup->addChild(std::unique_ptr<juce::AudioParameterChoice>(card));
    cardParam = card;

    addParameterGroup(std::move(registrationGroup));
    addParameterGroup(std::move(bokashiGroup));
    addParameterGroup(std::move(paperGroup));
    addParameterGroup(std::move(cardsGroup));
}

PluginProcessor::~PluginProcessor() = default;

const PluginProcessor::CardMacro& PluginProcessor::cardMacroForIndex(int index) const noexcept
{
    static constexpr std::array<CardMacro, 12> kCards {{
        { 0.55, 0.70, -20.0,  3.0,  0.0,  0.0,  3.0, 0.6 },
        { 0.70, 0.80, -10.0,  1.5,  0.0,  0.0,  2.0, 0.8 },
        { 0.90, 0.95,   0.0,  0.5,  0.0,  0.0,  0.0, 1.0 },
        { 1.00, 1.00,  10.0, -0.5,  0.0,  0.0,  0.0, 1.3 },
        { 0.95, 0.90,   5.0,  0.0,  0.0,  0.0, -1.0, 1.1 },
        { 1.15, 1.05,  15.0, -1.0, -0.5, -0.5, -2.0, 1.4 },
        { 1.10, 1.00,  10.0, -0.5,  0.0,  0.0, -1.0, 1.2 },
        { 1.60, 1.35,  20.0, -2.0, -0.5,  0.0, -3.0, 1.2 },
        { 1.00, 1.10,   5.0,  1.0,  0.0,  0.0,  0.0, 0.9 },
        { 0.85, 0.90,  -5.0,  0.5,  0.0,  0.0,  2.0, 1.0 },
        { 1.25, 1.15,  25.0, -3.0, -1.0, -0.5, -2.0, 2.0 },
        { 1.30, 1.20,  15.0, -1.5,  0.0,  0.0, -1.0, 1.5 },
    }};
    return kCards[static_cast<size_t>(juce::jlimit(0, 11, index))];
}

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
    // Effective T60 is clamped to 12 s (DESIGN.md); add pre-delay + early span.
    return 12.5;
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
        std::fill(ring.begin(), ring.end(), 0.0f);
    for (auto& ring : predelayRings)
        std::fill(ring.begin(), ring.end(), 0.0f);
    for (auto& ring : earlyRings)
        std::fill(ring.begin(), ring.end(), 0.0f);
    for (auto& perChannel : diffRings)
        for (auto& ring : perChannel)
            std::fill(ring.begin(), ring.end(), 0.0f);

    dcPrevX.fill(0.0);
    dcPrevY.fill(0.0);
    dampLp120.fill(0.0);
    dampLp1000.fill(0.0);
    wetDcPrevX.fill(0.0);
    wetDcPrevY.fill(0.0);
    for (auto& perChannel : earlyLpState)
        perChannel.fill(0.0);

    for (int i = 0; i < kNumLines; ++i)
    {
        const double phase = static_cast<double>(i) * 0.6180339887498949;
        modPhase[static_cast<size_t>(i)] = phase - std::floor(phase);
    }

    for (auto& slot : waveformLeft)
        slot.store(0.0f, std::memory_order_relaxed);
    for (auto& slot : waveformRight)
        slot.store(0.0f, std::memory_order_relaxed);
    waveformWriteIndex = 0;
    waveformHead.store(0, std::memory_order_relaxed);

    fdnWritePos = 0;
    predelayWritePos = 0;
    earlyWritePos = 0;
    diffPos.fill(0);
    predelaySmoothedSamples = predelayTargetSamples;
    displayPeak.store(0.0f, std::memory_order_relaxed);
}

void PluginProcessor::updateBlockTargets(bool initialiseSmoothers)
{
    const auto apply = [initialiseSmoothers](juce::SmoothedValue<double>& smoother, double value)
    {
        if (initialiseSmoothers)
            smoother.setCurrentAndTargetValue(value);
        else
            smoother.setTargetValue(value);
    };

    const CardMacro& card = cardMacroForIndex(cardParam != nullptr ? cardParam->getIndex() : 10);

    apply(cardDecaySmooth, card.decayScale);
    apply(cardSizeSmooth, card.sizeScale);
    apply(cardWashSmooth, card.washAdd);
    apply(cardDampHighSmooth, card.dampHighAdd);
    apply(cardDampMidSmooth, card.dampMidAdd);
    apply(cardDampLowSmooth, card.dampLowAdd);
    apply(cardEarlySmooth, card.earlyAdd);
    apply(cardModSmooth, card.modScale);

    apply(earlyDbSmooth, static_cast<double>(earlyParam->get()));

    const double edge01 = std::clamp(static_cast<double>(edgeParam->get()) * 0.01, 0.0, 1.0);
    const double edgeCoeff = edge01 == 0.0 ? 1.0 : 1.0 - edge01 * (1.0 - edgeDarkCoeff);
    apply(edgeCoeffSmooth, std::clamp(edgeCoeff, 0.0, 1.0));

    apply(washSmooth, static_cast<double>(washParam->get()));

    apply(sizeSmooth, static_cast<double>(sizeParam->get()));

    apply(dampHighDbSmooth, static_cast<double>(dampHighParam->get()));
    apply(dampMidDbSmooth, static_cast<double>(dampMidParam->get()));
    apply(dampLowDbSmooth, static_cast<double>(dampLowParam->get()));

    apply(pigmentSmooth, std::clamp(static_cast<double>(pigmentParam->get()) * 0.01, 0.0, 1.0));
    apply(modDepthSmooth, static_cast<double>(modDepthParam->get()));
    apply(modRateSmooth, std::clamp(static_cast<double>(modRateParam->get()), 0.05, 4.0));
    apply(mixSmooth, std::clamp(static_cast<double>(mixParam->get()) * 0.01, 0.0, 1.0));

    // Card-decay target comes from the 500 ms card smoother's current
    // value, so decay morphs follow the macro ramp, not the 20 ms one.
    const double effT60 = std::clamp(static_cast<double>(decayParam->get())
                                         * cardDecaySmooth.getCurrentValue(),
                                     0.5, 12.0);
    const double effSizeFrac = std::clamp(static_cast<double>(sizeParam->get()) * card.sizeScale, 10.0, 150.0) * 0.01;
    for (int i = 0; i < kNumLines; ++i)
    {
        const double len = fdnBaseSamples[static_cast<size_t>(i)] * effSizeFrac;
        const double gain = std::pow(10.0, -3.0 * len / (effT60 * currentSampleRate));
        apply(decayGainSmooth[static_cast<size_t>(i)], std::clamp(gain, 0.0, 0.999));
    }

    const int predelayCap = predelayRings[0].empty() ? 0 : static_cast<int>(predelayRings[0].size());
    const double wantSamples = static_cast<double>(predelayParam->get()) * 0.001 * currentSampleRate;
    predelayTargetSamples = std::clamp(wantSamples, 4.0,
                                       predelayCap > 8 ? static_cast<double>(predelayCap - 4) : 4.0);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    currentSampleRate = sampleRate > 0.0 ? sampleRate : kReferenceRate;
    const double sr = currentSampleRate;

    dcAlpha = std::exp(-kTwoPi * kDcBlockerHz / sr);
    glideAlpha = 1.0 - std::exp(-kTwoPi * kGlideHz / sr);
    dampCoeff120 = 1.0 - std::exp(-kTwoPi * 120.0 / sr);
    dampCoeff1000 = 1.0 - std::exp(-kTwoPi * 1000.0 / sr);
    edgeDarkCoeff = 1.0 - std::exp(-kTwoPi * 900.0 / sr);

    const int fdnCap = pow2AtLeast(5791.0 * (sr / kReferenceRate) * 1.5 * 1.03 + 16.0);
    for (int i = 0; i < kNumLines; ++i)
    {
        fdnRings[static_cast<size_t>(i)].assign(static_cast<size_t>(fdnCap), 0.0f);
        fdnMasks[static_cast<size_t>(i)] = fdnCap - 1;
        fdnBaseSamples[static_cast<size_t>(i)] =
            static_cast<double>(kLinePrimes[static_cast<size_t>(i)]) * sr / kReferenceRate;
    }

    const int predelayCap = pow2AtLeast(100.0 * 0.001 * sr + 8.0);
    for (int ch = 0; ch < kMaxChannels; ++ch)
    {
        predelayRings[static_cast<size_t>(ch)].assign(static_cast<size_t>(predelayCap), 0.0f);
        predelayMasks[static_cast<size_t>(ch)] = predelayCap - 1;
    }

    const int earlyCap = pow2AtLeast(105.0 * 0.001 * sr + 8.0);
    for (int ch = 0; ch < kMaxChannels; ++ch)
    {
        earlyRings[static_cast<size_t>(ch)].assign(static_cast<size_t>(earlyCap), 0.0f);
        earlyMasks[static_cast<size_t>(ch)] = earlyCap - 1;
    }

    for (int stage = 0; stage < kNumDiffStages; ++stage)
    {
        const double delaySamples = std::max(1.0, std::round(kDiffMs[static_cast<size_t>(stage)] * 0.001 * sr));
        diffDelaySamples[static_cast<size_t>(stage)] = delaySamples;
        const int cap = pow2AtLeast(delaySamples + 2.0);
        for (int ch = 0; ch < kMaxChannels; ++ch)
        {
            diffRings[static_cast<size_t>(ch)][static_cast<size_t>(stage)]
                .assign(static_cast<size_t>(cap), 0.0f);
            diffMasks[static_cast<size_t>(ch)][static_cast<size_t>(stage)] = cap - 1;
        }
    }

    double sumL = 0.0;
    double sumR = 0.0;
    for (int i = 0; i < kNumTaps; ++i)
    {
        const double pan = kTapPan[static_cast<size_t>(i)];
        const double gainLin = juce::Decibels::decibelsToGain(kTapDb[static_cast<size_t>(i)]);
        const double angle = (pan + 1.0) * kPi * 0.25;
        tapGainL[static_cast<size_t>(i)] = gainLin * std::cos(angle);
        tapGainR[static_cast<size_t>(i)] = gainLin * std::sin(angle);
        sumL += std::abs(tapGainL[static_cast<size_t>(i)]);
        sumR += std::abs(tapGainR[static_cast<size_t>(i)]);
        tapDelaySamplesL[static_cast<size_t>(i)] =
            std::max(0.5, kTapMs[static_cast<size_t>(i)] + pan * 0.35) * 0.001 * sr;
        tapDelaySamplesR[static_cast<size_t>(i)] =
            std::max(0.5, kTapMs[static_cast<size_t>(i)] - pan * 0.35) * 0.001 * sr;
    }
    if (sumL > 0.0)
        for (auto& g : tapGainL)
            g /= sumL;
    if (sumR > 0.0)
        for (auto& g : tapGainR)
            g /= sumR;

    earlyDbSmooth.reset(sr, kRampSeconds);
    edgeCoeffSmooth.reset(sr, kRampSeconds);
    washSmooth.reset(sr, kRampSeconds);
    sizeSmooth.reset(sr, kRampSeconds);
    dampHighDbSmooth.reset(sr, kRampSeconds);
    dampMidDbSmooth.reset(sr, kRampSeconds);
    dampLowDbSmooth.reset(sr, kRampSeconds);
    pigmentSmooth.reset(sr, kRampSeconds);
    modDepthSmooth.reset(sr, kRampSeconds);
    modRateSmooth.reset(sr, kRampSeconds);
    mixSmooth.reset(sr, kRampSeconds);
    for (auto& smoother : decayGainSmooth)
        smoother.reset(sr, kRampSeconds);
    cardDecaySmooth.reset(sr, kCardRampSeconds);
    cardSizeSmooth.reset(sr, kCardRampSeconds);
    cardWashSmooth.reset(sr, kCardRampSeconds);
    cardDampHighSmooth.reset(sr, kCardRampSeconds);
    cardDampMidSmooth.reset(sr, kCardRampSeconds);
    cardDampLowSmooth.reset(sr, kCardRampSeconds);
    cardEarlySmooth.reset(sr, kCardRampSeconds);
    cardModSmooth.reset(sr, kCardRampSeconds);

    updateBlockTargets(true);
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

double PluginProcessor::readLinear(const float* ring, int mask, int writePos, double delaySamples) const noexcept
{
    const double base = std::floor(delaySamples);
    const double frac = delaySamples - base;
    const int baseInt = static_cast<int>(base);
    const double s0 = static_cast<double>(ring[(writePos - baseInt) & mask]);
    const double s1 = static_cast<double>(ring[(writePos - baseInt - 1) & mask]);
    return (1.0 - frac) * s0 + frac * s1;
}

double PluginProcessor::readCubicClamped(const float* ring, int mask, int writePos, double delaySamples) const noexcept
{
    const double base = std::floor(delaySamples);
    const double frac = delaySamples - base;
    const int baseInt = static_cast<int>(base);
    const double sMinus = static_cast<double>(ring[(writePos - baseInt + 1) & mask]);
    const double s0 = static_cast<double>(ring[(writePos - baseInt) & mask]);
    const double s1 = static_cast<double>(ring[(writePos - baseInt - 1) & mask]);
    const double s2 = static_cast<double>(ring[(writePos - baseInt - 2) & mask]);

    const double x2 = frac * frac;
    const double x3 = x2 * frac;
    double value = 0.5 * ((2.0 * s0)
                          + (-sMinus + s1) * frac
                          + (2.0 * sMinus - 5.0 * s0 + 4.0 * s1 - s2) * x2
                          + (-sMinus + 3.0 * s0 - 3.0 * s1 + s2) * x3);

    const double lo = std::min(std::min(sMinus, s0), std::min(s1, s2));
    const double hi = std::max(std::max(sMinus, s0), std::max(s1, s2));
    return std::clamp(value, lo, hi);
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

    if (numSamples <= 0 || numChannels <= 0 || fdnRings[0].empty() || predelayRings[0].empty())
        return;

    updateBlockTargets(false);

    const double sr = currentSampleRate;
    double blockPeak = 0.0;

    SampleType* outChannels[kMaxChannels] = { nullptr, nullptr };
    const SampleType* inChannels[kMaxChannels] = { nullptr, nullptr };
    for (int channel = 0; channel < numChannels; ++channel)
    {
        outChannels[channel] = mainOutput.getWritePointer(channel);
        inChannels[channel] = mainInput.getReadPointer(channel);
    }

    std::array<double, kNumLines> loopVec {};
    std::array<double, kNumLines> feedbackVec {};
    std::array<double, kNumLines> blockLineEnergy {};
    std::array<double, kNumLines> blockLineDev {};
    blockLineEnergy.fill(0.0);
    blockLineDev.fill(0.0);

    for (int i = 0; i < numSamples; ++i)
    {
        // Shared controls advance once per sample, never once per channel.
        const double earlyDbVal = earlyDbSmooth.getNextValue();
        const double cardEarlyVal = cardEarlySmooth.getNextValue();
        const double earlyGain = juce::Decibels::decibelsToGain(
            std::clamp(earlyDbVal + cardEarlyVal, -70.0, 12.0));
        const double edgeCoeff = edgeCoeffSmooth.getNextValue();
        const double washVal = washSmooth.getNextValue();
        const double cardWashVal = cardWashSmooth.getNextValue();
        const double washT = std::clamp(washVal + cardWashVal, 0.0, 100.0) * 0.01;
        const double washCoeff = 0.9 * washT * washT * (3.0 - 2.0 * washT);
        const double sizeVal = sizeSmooth.getNextValue();
        const double cardSizeVal = cardSizeSmooth.getNextValue();
        cardDecaySmooth.getNextValue(); // advances here; consumed via per-block decay-gain targets
        const double cardModVal = cardModSmooth.getNextValue();
        const double dampHighVal = dampHighDbSmooth.getNextValue();
        const double cardDampHighVal = cardDampHighSmooth.getNextValue();
        const double dampMidVal = dampMidDbSmooth.getNextValue();
        const double cardDampMidVal = cardDampMidSmooth.getNextValue();
        const double dampLowVal = dampLowDbSmooth.getNextValue();
        const double cardDampLowVal = cardDampLowSmooth.getNextValue();
        const double gHigh = juce::Decibels::decibelsToGain(std::clamp(dampHighVal + cardDampHighVal, -18.0, 0.0));
        const double gMid = juce::Decibels::decibelsToGain(std::clamp(dampMidVal + cardDampMidVal, -18.0, 0.0));
        const double gLow = juce::Decibels::decibelsToGain(std::clamp(dampLowVal + cardDampLowVal, -18.0, 0.0));
        const double pigment = std::clamp(pigmentSmooth.getNextValue(), 0.0, 1.0);
        const double modDepthVal = modDepthSmooth.getNextValue();
        const double modRateHz = modRateSmooth.getNextValue();
        const double mix = mixSmooth.getNextValue();

        const double sizeScale = std::clamp(sizeVal * cardSizeVal, 10.0, 150.0) * 0.01;
        const double modDepthEff = std::clamp(modDepthVal * cardModVal, 0.0, 150.0);
        const double depthFrac = modDepthEff * 0.01 * 0.030;

        const double inL = sanitize(static_cast<double>(inChannels[0][i]));
        const double inR = numChannels > 1 ? sanitize(static_cast<double>(inChannels[1][i])) : inL;
        const double inputs[kMaxChannels] = { inL, inR };

        // Pre-delay: glide the read position, read before write.
        predelaySmoothedSamples = std::clamp(
            predelaySmoothedSamples + glideAlpha * (predelayTargetSamples - predelaySmoothedSamples),
            4.0, static_cast<double>(predelayRings[0].size() - 4));
        double wetDc[kMaxChannels] = { 0.0, 0.0 };
        for (int ch = 0; ch < kMaxChannels; ++ch)
        {
            const auto chIdx = static_cast<size_t>(ch);
            const double pd = readLinear(predelayRings[chIdx].data(), predelayMasks[chIdx],
                                         predelayWritePos, predelaySmoothedSamples);
            predelayRings[chIdx][static_cast<size_t>(predelayWritePos)] =
                static_cast<float>(std::clamp(inputs[ch], -kSafetyClamp, kSafetyClamp));

            const double dcOut = clampState(dcAlpha * (wetDcPrevY[chIdx] + pd - wetDcPrevX[chIdx]));
            wetDcPrevX[chIdx] = pd;
            wetDcPrevY[chIdx] = dcOut;
            wetDc[ch] = dcOut;
        }
        predelayWritePos = (predelayWritePos + 1) & predelayMasks[0];

        // Input diffusers: Schroeder all-passes per channel.
        double diffused[kMaxChannels] = { wetDc[0], wetDc[1] };
        for (int ch = 0; ch < kMaxChannels; ++ch)
        {
            const auto chIdx = static_cast<size_t>(ch);
            double x = wetDc[ch];
            for (int stage = 0; stage < kNumDiffStages; ++stage)
            {
                const auto stIdx = static_cast<size_t>(stage);
                float* ring = diffRings[chIdx][stIdx].data();
                const int idx = diffPos[stIdx];
                const double delayed = static_cast<double>(ring[idx]);
                const double y = clampState(-washCoeff * x + delayed);
                ring[idx] = static_cast<float>(std::clamp(sanitize(x + washCoeff * y),
                                                          -kSafetyClamp, kSafetyClamp));
                x = y;
            }
            diffused[ch] = x;
        }
        for (int stage = 0; stage < kNumDiffStages; ++stage)
            diffPos[static_cast<size_t>(stage)] =
                (diffPos[static_cast<size_t>(stage)] + 1) & diffMasks[0][static_cast<size_t>(stage)];

        // Early reflections: 24 taps from the pre-delayed ring history.
        double earlySum[kMaxChannels] = { 0.0, 0.0 };
        for (int tap = 0; tap < kNumTaps; ++tap)
        {
            const auto tapIdx = static_cast<size_t>(tap);
            const double coeff = std::clamp(1.0 - (1.0 - edgeCoeff) * (1.0 + static_cast<double>(tap) / 24.0),
                                            0.02, 1.0);
            const double sampleL = readLinear(earlyRings[0].data(), earlyMasks[0],
                                              earlyWritePos, tapDelaySamplesL[tapIdx]);
            const double sampleR = readLinear(earlyRings[1].data(), earlyMasks[1],
                                              earlyWritePos, tapDelaySamplesR[tapIdx]);
            double& stateL = earlyLpState[0][tapIdx];
            double& stateR = earlyLpState[1][tapIdx];
            stateL = clampState(stateL + coeff * (sampleL - stateL));
            stateR = clampState(stateR + coeff * (sampleR - stateR));
            earlySum[0] += tapGainL[tapIdx] * stateL;
            earlySum[1] += tapGainR[tapIdx] * stateR;
        }
        for (int ch = 0; ch < kMaxChannels; ++ch)
        {
            const auto chIdx = static_cast<size_t>(ch);
            earlyRings[chIdx][static_cast<size_t>(earlyWritePos)] =
                static_cast<float>(std::clamp(wetDc[ch], -kSafetyClamp, kSafetyClamp));
        }
        earlyWritePos = (earlyWritePos + 1) & earlyMasks[0];

        // FDN: read all lines before any write this sample.
        const double pigmentDrive = 1.0 + 7.0 * pigment;
        for (int line = 0; line < kNumLines; ++line)
        {
            const auto lineIdx = static_cast<size_t>(line);
            double phase = modPhase[lineIdx];
            phase += modRateHz * kModRateFactors[lineIdx] / sr;
            if (phase >= 1.0)
                phase -= 1.0;
            if (!(phase >= 0.0 && phase < 1.0))
                phase = 0.0;
            modPhase[lineIdx] = phase;

            const double len = fdnBaseSamples[lineIdx] * sizeScale;
            const double drift = std::clamp(
                (std::sin(kTwoPi * phase) + 0.3 * std::sin(kTwoPi * phase * 2.0 + 1.3)) / 1.3,
                -1.0, 1.0);
            const double delay = std::clamp(len + depthFrac * len * drift,
                                            4.0, static_cast<double>(fdnRings[lineIdx].size() - 5));

            const double delayed = readCubicClamped(fdnRings[lineIdx].data(), fdnMasks[lineIdx],
                                                    fdnWritePos, delay);

            const double dcOut = clampState(dcAlpha * (dcPrevY[lineIdx] + delayed - dcPrevX[lineIdx]));
            dcPrevX[lineIdx] = delayed;
            dcPrevY[lineIdx] = dcOut;

            double lp120 = dampLp120[lineIdx] + dampCoeff120 * (dcOut - dampLp120[lineIdx]);
            double lp1000 = dampLp1000[lineIdx] + dampCoeff1000 * (dcOut - dampLp1000[lineIdx]);
            lp120 = clampState(lp120);
            lp1000 = clampState(lp1000);
            dampLp120[lineIdx] = lp120;
            dampLp1000[lineIdx] = lp1000;

            const double lowBand = lp120;
            const double midBand = lp1000 - lp120;
            const double highBand = dcOut - lp1000;
            const double damped = clampState(gLow * lowBand + gMid * midBand + gHigh * highBand);

            double shaped = damped;
            if (pigment > 0.0)
            {
                const double saturated = std::tanh(pigmentDrive * (damped + 0.35 * pigment * damped * damped))
                                         / pigmentDrive;
                shaped = (1.0 - pigment) * damped + pigment * saturated;
                const double lim = std::abs(damped);
                shaped = std::clamp(shaped, -lim, lim);
            }

            loopVec[lineIdx] = shaped * decayGainSmooth[lineIdx].getNextValue();
            blockLineEnergy[lineIdx] += shaped * shaped;
            blockLineDev[lineIdx] = depthFrac * len * drift;
        }

        // Hadamard cross-feed, then soft-clip the feedback product vector.
        for (int row = 0; row < kNumLines; ++row)
        {
            double sum = 0.0;
            for (int col = 0; col < kNumLines; ++col)
                sum += static_cast<double>(hadamardSigns[static_cast<size_t>(row * kNumLines + col)])
                       * loopVec[static_cast<size_t>(col)];
            const double z = sum * 0.25;
            feedbackVec[static_cast<size_t>(row)] =
                kFeedbackClipCeiling * std::tanh(z / kFeedbackClipCeiling);

            const double inj = kInjectionGain * 0.25
                * (static_cast<double>(hadamardSigns[static_cast<size_t>(row * kNumLines)])
                   * diffused[0]
                   + static_cast<double>(hadamardSigns[static_cast<size_t>(row * kNumLines + 1)])
                   * diffused[1]);
            const double writeSample = std::clamp(sanitize(feedbackVec[static_cast<size_t>(row)] + inj),
                                                  -kSafetyClamp, kSafetyClamp);
            fdnRings[static_cast<size_t>(row)][static_cast<size_t>(fdnWritePos)] =
                static_cast<float>(writeSample);
        }
        fdnWritePos = (fdnWritePos + 1) & fdnMasks[0];

        // Wet taps: dense orthogonal sign rows over ALL 16 lines of the
        // clipped feedback vector (see kWetSignL/R in the header).
        double wetTap0 = 0.0;
        double wetTap1 = 0.0;
        for (int col = 0; col < kNumLines; ++col)
        {
            const auto colIdx = static_cast<size_t>(col);
            wetTap0 += static_cast<double>(kWetSignL[colIdx]) * feedbackVec[colIdx];
            wetTap1 += static_cast<double>(kWetSignR[colIdx]) * feedbackVec[colIdx];
        }
        const double wetL = earlyGain * earlySum[0] + kWetTapScale * wetTap0 * 0.25;
        const double wetR = earlyGain * earlySum[1] + kWetTapScale * wetTap1 * 0.25;

        const double dryPartL = mix == 0.0 ? inL : mix == 1.0 ? 0.0 : (1.0 - mix) * inL;
        const double dryPartR = mix == 0.0 ? inR : mix == 1.0 ? 0.0 : (1.0 - mix) * inR;
        const double wetPartL = mix == 0.0 ? 0.0 : mix * wetL;
        const double wetPartR = mix == 0.0 ? 0.0 : mix * wetR;

        double outL = std::clamp(sanitize(dryPartL + wetPartL), -kSafetyClamp, kSafetyClamp);
        double outR = std::clamp(sanitize(dryPartR + wetPartR), -kSafetyClamp, kSafetyClamp);
        {
            const int waveIdx = waveformWriteIndex & kWaveformMask;
            waveformLeft[static_cast<size_t>(waveIdx)].store(static_cast<float>(outL), std::memory_order_relaxed);
            waveformRight[static_cast<size_t>(waveIdx)].store(static_cast<float>(outR), std::memory_order_relaxed);
            ++waveformWriteIndex;
        }
        if (numChannels == 1)
        {
            const double mono = (outL + outR) * 0.5;
            outChannels[0][i] = static_cast<SampleType>(mono);
            blockPeak = std::max(blockPeak, std::abs(mono));
        }
        else
        {
            outChannels[0][i] = static_cast<SampleType>(outL);
            outChannels[1][i] = static_cast<SampleType>(outR);
            blockPeak = std::max(blockPeak, std::abs(outL));
            blockPeak = std::max(blockPeak, std::abs(outR));
        }
    }

    for (int line = 0; line < kNumLines; ++line)
    {
        const auto lineIdx = static_cast<size_t>(line);
        const double rms = std::sqrt(blockLineEnergy[lineIdx] / static_cast<double>(std::max(1, numSamples)));
        lineLevels[lineIdx].store(static_cast<float>(std::clamp(rms, 0.0, 100.0)), std::memory_order_relaxed);
        lineModDevs[lineIdx].store(static_cast<float>(std::clamp(blockLineDev[lineIdx], -10000.0, 10000.0)),
                                   std::memory_order_relaxed);
    }

    waveformHead.store(waveformWriteIndex, std::memory_order_relaxed);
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
        else if (auto* choiceParam = dynamic_cast<juce::AudioParameterChoice*>(parameter))
            xml->setAttribute(withId->paramID, static_cast<double>(choiceParam->getIndex()));
        else if (auto* boolParam = dynamic_cast<juce::AudioParameterBool*>(parameter))
            xml->setAttribute(withId->paramID, boolParam->get() ? 1.0 : 0.0);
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
        if (!(stored >= -1.0e9 && stored <= 1.0e9))
            continue;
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
        else if (auto* boolParam = dynamic_cast<juce::AudioParameterBool*>(parameter))
        {
            boolParam->setValueNotifyingHost(stored >= 0.5);
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
