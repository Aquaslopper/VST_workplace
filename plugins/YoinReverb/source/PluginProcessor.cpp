#include "PluginProcessor.h"
#include "YoinReverbEditor.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kDcBlockerHz = 15.0;       // DSP_RULES.md §3 (10–20 Hz range)
constexpr double kRampSeconds = 0.02;       // 20 ms parameter ramps [DESIGN]
constexpr double kLn10Times3 = 6.907755278982137; // 3·ln(10): RT60 → per-lap gain

// Mutually prime FDN delay lengths in milliseconds [DESIGN: the "prime numbers"
// of the design description, advanced to the next prime sample count in
// prepareToPlay so the property holds at every supported sample rate].
constexpr std::array<int, PluginProcessor::kNumFdnLines> kFdnPrimeMs {
    19, 23, 29, 31, 37, 41, 43, 47, 53, 59, 61, 67, 71, 73, 79, 83
};

// 24 uneven early-reflection taps in milliseconds [DESIGN].
constexpr std::array<double, PluginProcessor::kNumErTaps> kErTapMs {
    2.0, 4.0, 5.0, 6.0, 7.0, 9.0, 10.0, 12.0, 13.0, 15.0, 18.0, 22.0,
    26.0, 30.0, 35.0, 40.0, 45.0, 51.0, 57.0, 63.0, 70.0, 77.0, 84.0, 91.0
};

// Nested Schroeder all-pass diffuser delays in milliseconds [DESIGN].
constexpr std::array<double, PluginProcessor::kNumAllpassStages> kAllpassMs { 1.7, 2.3, 3.1, 4.7 };


double expInterp(double amount, double fromHz, double toHz) noexcept
{
    return std::exp(std::log(fromHz) + amount * (std::log(toHz) - std::log(fromHz)));
}

// Fractional ring read with linear interpolation: the weights sum to 1, so the
// result can never exceed the larger of the two neighbouring stored samples
// (DSP_RULES.md §5). `delaySamples` is the distance back from `writePos`
// (the most recently written slot for write-then-read rings, or the next
// write slot for the FDN read-before-write pattern); callers clamp it to
// [0, capacity - 2].
inline double readRing(const float* buffer, int capacity, int writePos, double delaySamples) noexcept
{
    const double pos = static_cast<double>(writePos) - delaySamples;
    const double floorPos = std::floor(pos);
    const double frac = pos - floorPos;
    long long index = static_cast<long long>(floorPos);
    index %= capacity;
    if (index < 0)
        index += capacity;
    const int i0 = static_cast<int>(index);
    const int i1 = (i0 + 1 == capacity) ? 0 : i0 + 1;
    const double a = static_cast<double>(buffer[i0]);
    return a + (static_cast<double>(buffer[i1]) - a) * frac;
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
    return juce::String(static_cast<double>(value), 2) + " s";
}

float parseSeconds(const juce::String& text)
{
    return static_cast<float>(text.trim().trimCharactersAtEnd("s").getDoubleValue());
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

float parseHz(const juce::String& text)
{
    return static_cast<float>(text.trim().trimCharactersAtEnd("Hz").getDoubleValue());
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
    auto notchGroup = std::make_unique<juce::AudioProcessorParameterGroup>(
        "notch", "Registration Notch", "|");
    preDelayParam = addFloatParam(*notchGroup, "predelay", "Pre-Delay",
                                  skewedRange(0.0f, 100.0f, 0.1f, 20.0f), 10.0f,
                                  "ms", formatMs, parseMs);
    earlyLevelParam = addFloatParam(*notchGroup, "earlylevel", "Early Level",
                                    juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f,
                                    "%", formatPercent, parsePercent);
    edgeParam = addFloatParam(*notchGroup, "edge", "Edge",
                              juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f,
                              "%", formatPercent, parsePercent);

    auto bokashiGroup = std::make_unique<juce::AudioProcessorParameterGroup>(
        "bokashi", "Bokashi in Code", "|");
    washParam = addFloatParam(*bokashiGroup, "wash", "Wash",
                              juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f,
                              "%", formatPercent, parsePercent);
    decayParam = addFloatParam(*bokashiGroup, "decay", "Decay",
                               skewedRange(0.3f, 8.0f, 0.01f, 2.0f), 2.5f,
                               "s", formatSeconds, parseSeconds);
    sizeParam = addFloatParam(*bokashiGroup, "size", "Size",
                              juce::NormalisableRange<float>(20.0f, 200.0f, 0.1f), 100.0f,
                              "%", formatPercent, parsePercent);

    auto absorbencyGroup = std::make_unique<juce::AudioProcessorParameterGroup>(
        "absorbency", "Absorbency of Paper", "|");
    dampHighParam = addFloatParam(*absorbencyGroup, "damphigh", "Damping High",
                                  juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f,
                                  "%", formatPercent, parsePercent);
    dampMidParam = addFloatParam(*absorbencyGroup, "dampmid", "Damping Mid",
                                 juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 30.0f,
                                 "%", formatPercent, parsePercent);
    dampLowParam = addFloatParam(*absorbencyGroup, "damplow", "Damping Low",
                                 juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 20.0f,
                                 "%", formatPercent, parsePercent);
    harmonicsParam = addFloatParam(*absorbencyGroup, "harmonics", "Harmonics",
                                   juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f,
                                   "%", formatPercent, parsePercent);
    modDepthParam = addFloatParam(*absorbencyGroup, "moddepth", "Mod Depth",
                                  juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 20.0f,
                                  "%", formatPercent, parsePercent);
    modRateParam = addFloatParam(*absorbencyGroup, "modrate", "Mod Rate",
                                 skewedRange(0.05f, 8.0f, 0.01f, 0.8f), 0.4f,
                                 "Hz", formatRateHz, parseHz);

    auto outputGroup = std::make_unique<juce::AudioProcessorParameterGroup>(
        "output", "Output", "|");
    dryParam = addFloatParam(*outputGroup, "dry", "Dry",
                             juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 100.0f,
                             "%", formatPercent, parsePercent);
    wetParam = addFloatParam(*outputGroup, "wet", "Wet",
                             juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 100.0f,
                             "%", formatPercent, parsePercent);

    auto cardsGroup = std::make_unique<juce::AudioProcessorParameterGroup>(
        "cards", "Twelve Cards", "|");
    juce::StringArray cardChoices;
    for (const char* name : { "Matsu", "Ume", "Sakura", "Fuji", "Ayame", "Botan",
                              "Hagi", "Susuki", "Kiku", "Momiji", "Yanagi", "Kiri" })
        cardChoices.add(name);
    auto* card = new juce::AudioParameterChoice(juce::ParameterID("card", 1), "Card",
                                                cardChoices, 0);
    cardsGroup->addChild(std::unique_ptr<juce::AudioParameterChoice>(card));
    cardParam = card;

    addParameterGroup(std::move(notchGroup));
    addParameterGroup(std::move(bokashiGroup));
    addParameterGroup(std::move(absorbencyGroup));
    addParameterGroup(std::move(outputGroup));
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
    return kMaxDecaySeconds;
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

double PluginProcessor::coefficientForCutoffHz(double cutoffHz) const noexcept
{
    const double clampedHz = std::clamp(cutoffHz, 20.0, currentSampleRate * 0.45);
    return 1.0 - std::exp(-kTwoPi * clampedHz / currentSampleRate);
}

double PluginProcessor::highPassCoefficientForCutoffHz(double cutoffHz) const noexcept
{
    const double clampedHz = std::clamp(cutoffHz, 5.0, currentSampleRate * 0.45);
    return std::exp(-kTwoPi * clampedHz / currentSampleRate);
}

double PluginProcessor::dampHighCoefficientForAmount(double amount) const noexcept
{
    // Amount 0 is bypassed by branch (coefficient exactly 1.0); otherwise the
    // 18000 → 800 Hz exponential slope [DESIGN].
    return amount <= 0.0 ? 1.0
                         : coefficientForCutoffHz(expInterp(amount, 18000.0, 800.0));
}

double PluginProcessor::dampLowAlphaForAmount(double amount) const noexcept
{
    // Amount 0 is bypassed by branch (alpha exactly 1.0); otherwise the
    // 20 → 400 Hz exponential trim [DESIGN].
    return amount <= 0.0 ? 1.0
                         : highPassCoefficientForCutoffHz(expInterp(amount, 20.0, 400.0));
}

void PluginProcessor::updateSmootherTargets()
{
    // Twelve Cards macro-topology morph table [DESIGN - see DESIGN.md].
    // Order is frozen and matches the supplied card strip left to right.
    // Defined here because CardMorph is a private nested type.
    static constexpr std::array<CardMorph, 12> kCards {{
        { 0.8, 0.7, -0.20, -0.20, 0.5, 1.2 },
        { 0.9, 0.8, -0.10, -0.10, 0.7, 1.1 },
        { 1.0, 1.0,  0.00,  0.00, 1.0, 1.0 },
        { 1.1, 1.1,  0.10,  0.10, 1.1, 0.9 },
        { 1.0, 0.9,  0.00, -0.05, 0.9, 1.0 },
        { 1.2, 1.2,  0.10,  0.10, 1.0, 0.8 },
        { 1.1, 1.0,  0.05,  0.05, 1.2, 0.9 },
        { 1.4, 1.5,  0.15,  0.20, 1.3, 0.7 },
        { 1.2, 1.3,  0.10,  0.15, 1.1, 0.8 },
        { 1.0, 1.1,  0.00,  0.10, 1.0, 1.3 },
        { 1.3, 1.4,  0.30,  0.30, 1.8, 0.6 },
        { 0.9, 0.9, -0.05,  0.00, 0.8, 1.0 },
    }};

    const int cardIndex = cardParam != nullptr
                             ? juce::jlimit(0, static_cast<int>(kCards.size()) - 1,
                                             cardParam->getIndex())
                             : 0;
    const CardMorph& card = kCards[static_cast<size_t>(cardIndex)];

    preDelaySmooth.setTargetValue(std::clamp(sanitizeParam(static_cast<double>(preDelayParam->get()), 0.0, kMaxPreDelayMs), 0.0, kMaxPreDelayMs));
    earlyLevelSmooth.setTargetValue(std::clamp(sanitizeParam(static_cast<double>(earlyLevelParam->get()), 0.0, 100.0) * 0.01
                                                   * card.earlyScale,
                                               0.0, 1.0));
    edgeCoeffSmooth.setTargetValue(coefficientForCutoffHz(
        expInterp(std::clamp(sanitizeParam(static_cast<double>(edgeParam->get()), 0.0, 100.0) * 0.01, 0.0, 1.0), 18000.0, 1000.0)));
    washCoeffSmooth.setTargetValue(0.7 * std::clamp(sanitizeParam(static_cast<double>(washParam->get()), 0.0, 100.0) * 0.01
                                                        + card.washAdd,
                                                    0.0, 1.0));
    sizeScaleSmooth.setTargetValue(std::clamp(sanitizeParam(static_cast<double>(sizeParam->get()), 20.0, 200.0) * 0.01
                                                  * card.sizeScale,
                                              0.25, 3.0));
    dampHighCoeffSmooth.setTargetValue(dampHighCoefficientForAmount(
        std::clamp(sanitizeParam(static_cast<double>(dampHighParam->get()), 0.0, 100.0) * 0.01 + card.highDampAdd, 0.0, 1.0)));
    dampMidBlendSmooth.setTargetValue(0.5 * std::clamp(sanitizeParam(static_cast<double>(dampMidParam->get()), 0.0, 100.0) * 0.01,
                                                       0.0, 1.0));
    dampLowCoeffSmooth.setTargetValue(dampLowAlphaForAmount(
        std::clamp(sanitizeParam(static_cast<double>(dampLowParam->get()), 0.0, 100.0) * 0.01, 0.0, 1.0)));
    harmonicsSmooth.setTargetValue(std::clamp(sanitizeParam(static_cast<double>(harmonicsParam->get()), 0.0, 100.0) * 0.01, 0.0, 1.0));
    modDepthSmooth.setTargetValue(std::clamp(sanitizeParam(static_cast<double>(modDepthParam->get()), 0.0, 100.0) * 0.01
                                                 * card.modScale,
                                             0.0, 1.0));
    modRateSmooth.setTargetValue(std::clamp(sanitizeParam(static_cast<double>(modRateParam->get()), 0.05, 8.0), 0.05, 8.0));
    drySmooth.setTargetValue(std::clamp(sanitizeParam(static_cast<double>(dryParam->get()), 0.0, 100.0) * 0.01, 0.0, 1.0));
    wetSmooth.setTargetValue(std::clamp(sanitizeParam(static_cast<double>(wetParam->get()), 0.0, 100.0) * 0.01, 0.0, 1.0));

    // Per-lap loop gain from the RT60-style decay time: always < 1 (see
    // DESIGN.md "Loop-energy argument"). The 0.9999 clamp is belt-and-braces
    // against floating-point rounding of exp() to exactly 1.
    const double effectiveDecay = std::clamp(sanitizeParam(static_cast<double>(decayParam->get()), 0.3, kMaxDecaySeconds), 0.3, kMaxDecaySeconds)
                                  * std::clamp(card.decayScale, 0.25, 2.0);
    for (int line = 0; line < kNumFdnLines; ++line)
    {
        const double lineSeconds = fdnNominalSamples[static_cast<size_t>(line)] / currentSampleRate;
        const double gain = std::exp(-kLn10Times3 * lineSeconds / effectiveDecay);
        decayGainSmooth[static_cast<size_t>(line)].setTargetValue(std::clamp(gain, 0.0, 0.9999));
    }
}

void PluginProcessor::resetDspState()
{
    for (auto& buffer : preDelayBuffer)
        std::fill(buffer.begin(), buffer.end(), 0.0f);
    for (auto& buffer : earlyBuffer)
        std::fill(buffer.begin(), buffer.end(), 0.0f);
    for (auto& channel : allpassBuffer)
        for (auto& buffer : channel)
            std::fill(buffer.begin(), buffer.end(), 0.0f);
    for (auto& buffer : fdnBuffer)
        std::fill(buffer.begin(), buffer.end(), 0.0f);

    preDelayPos.fill(0);
    earlyPos.fill(0);
    for (auto& channel : allpassPos)
        channel.fill(0);
    fdnPos.fill(0);

    dcPrevX.fill(0.0);
    dcPrevY.fill(0.0);
    dampHpPrevX.fill(0.0);
    dampHpPrevY.fill(0.0);
    dampLpState.fill(0.0);
    dampMidState.fill(0.0);
    for (auto& channel : erTapState)
        channel.fill(0.0);

    modPhase = 0.0;
    displayPeak.store(0.0f, std::memory_order_relaxed);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    const double sr = currentSampleRate;

    // Capacities cover the clamped maxima at this sample rate (DESIGN.md
    // "State"): pre-delay 100 ms; ER longest tap 91 ms + ITD headroom; FDN
    // residents are the 83 ms prime at the total size-scale clamp of 3.0,
    // plus modulation excursion and prime-advance headroom.
    preDelayCapacity = static_cast<int>(std::ceil(kMaxPreDelayMs * 0.001 * sr)) + 8;
    earlyCapacity = static_cast<int>(std::ceil(91.0 * 0.001 * sr)) + 16;
    fdnCapacity = static_cast<int>(std::ceil((83.0 * 3.0 + 4.0) * 0.001 * sr)) + 1024;

    for (int channel = 0; channel < kMaxChannels; ++channel)
    {
        preDelayBuffer[static_cast<size_t>(channel)].assign(static_cast<size_t>(preDelayCapacity), 0.0f);
        earlyBuffer[static_cast<size_t>(channel)].assign(static_cast<size_t>(earlyCapacity), 0.0f);
    }

    for (int stage = 0; stage < kNumAllpassStages; ++stage)
    {
        const int delaySamples = std::max(
            1, static_cast<int>(std::lround(kAllpassMs[static_cast<size_t>(stage)] * 0.001 * sr)));
        allpassDelaySamples[static_cast<size_t>(stage)] = delaySamples;
        for (int channel = 0; channel < kMaxChannels; ++channel)
            allpassBuffer[static_cast<size_t>(channel)][static_cast<size_t>(stage)]
                .assign(static_cast<size_t>(delaySamples + 2), 0.0f);
    }

    for (int line = 0; line < kNumFdnLines; ++line)
    {
        // Advance the prime-millisecond length to the next prime sample count
        // so lengths stay mutually prime at every sample rate.
        int samples = std::max(2, static_cast<int>(
                                      std::lround(static_cast<double>(kFdnPrimeMs[static_cast<size_t>(line)])
                                                  * 0.001 * sr)));
        while (! isPrime(samples))
            ++samples;
        fdnNominalSamples[static_cast<size_t>(line)] = static_cast<double>(samples);
        fdnBuffer[static_cast<size_t>(line)].assign(static_cast<size_t>(fdnCapacity), 0.0f);
    }

    double weightSum = 0.0;
    for (int tap = 0; tap < kNumErTaps; ++tap)
    {
        erTapSamples[static_cast<size_t>(tap)] = kErTapMs[static_cast<size_t>(tap)] * 0.001 * sr;
        const double weight = 1.0 / (1.0 + 0.15 * static_cast<double>(tap));
        erTapWeight[static_cast<size_t>(tap)] = weight;
        weightSum += weight;
    }
    erWeightInvSum = weightSum > 0.0 ? 1.0 / weightSum : 1.0;

    dcAlpha = std::exp(-kTwoPi * kDcBlockerHz / sr);
    midLpCoeff = coefficientForCutoffHz(1000.0);

    preDelaySmooth.reset(sr, kRampSeconds);
    earlyLevelSmooth.reset(sr, kRampSeconds);
    edgeCoeffSmooth.reset(sr, kRampSeconds);
    washCoeffSmooth.reset(sr, kRampSeconds);
    sizeScaleSmooth.reset(sr, kRampSeconds);
    dampHighCoeffSmooth.reset(sr, kRampSeconds);
    dampMidBlendSmooth.reset(sr, kRampSeconds);
    dampLowCoeffSmooth.reset(sr, kRampSeconds);
    harmonicsSmooth.reset(sr, kRampSeconds);
    modDepthSmooth.reset(sr, kRampSeconds);
    modRateSmooth.reset(sr, kRampSeconds);
    drySmooth.reset(sr, kRampSeconds);
    wetSmooth.reset(sr, kRampSeconds);
    for (auto& smoother : decayGainSmooth)
        smoother.reset(sr, kRampSeconds);

    updateSmootherTargets();

    // Seed every smoother at its target so a re-prepare renders identically
    // to a fresh instance (no ramp-up transient after a rate/layout switch).
    preDelaySmooth.setCurrentAndTargetValue(preDelaySmooth.getTargetValue());
    earlyLevelSmooth.setCurrentAndTargetValue(earlyLevelSmooth.getTargetValue());
    edgeCoeffSmooth.setCurrentAndTargetValue(edgeCoeffSmooth.getTargetValue());
    washCoeffSmooth.setCurrentAndTargetValue(washCoeffSmooth.getTargetValue());
    sizeScaleSmooth.setCurrentAndTargetValue(sizeScaleSmooth.getTargetValue());
    dampHighCoeffSmooth.setCurrentAndTargetValue(dampHighCoeffSmooth.getTargetValue());
    dampMidBlendSmooth.setCurrentAndTargetValue(dampMidBlendSmooth.getTargetValue());
    dampLowCoeffSmooth.setCurrentAndTargetValue(dampLowCoeffSmooth.getTargetValue());
    harmonicsSmooth.setCurrentAndTargetValue(harmonicsSmooth.getTargetValue());
    modDepthSmooth.setCurrentAndTargetValue(modDepthSmooth.getTargetValue());
    modRateSmooth.setCurrentAndTargetValue(modRateSmooth.getTargetValue());
    drySmooth.setCurrentAndTargetValue(drySmooth.getTargetValue());
    wetSmooth.setCurrentAndTargetValue(wetSmooth.getTargetValue());
    for (auto& smoother : decayGainSmooth)
        smoother.setCurrentAndTargetValue(smoother.getTargetValue());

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

    if (! (getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const auto numChannels = juce::jmin(juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels()),
                                        kMaxChannels);

    // Zero-length blocks advance nothing at all (realtime bar B4).
    if (numSamples <= 0 || numChannels <= 0 || preDelayCapacity <= 0 || fdnCapacity <= 2)
        return;

    // Read each parameter once per block and hand the values to the smoothers.
    updateSmootherTargets();

    SampleType* outChannels[kMaxChannels] = { nullptr, nullptr };
    const SampleType* inChannels[kMaxChannels] = { nullptr, nullptr };
    for (int channel = 0; channel < numChannels; ++channel)
    {
        outChannels[channel] = mainOutput.getWritePointer(channel);
        inChannels[channel] = mainInput.getReadPointer(channel);
    }

    const double sr = currentSampleRate;
    const double modExcursionFull = 1.5 * 0.001 * sr; // 1.5 ms at depth 100 % [DESIGN]
    double blockPeak = 0.0;

    for (int i = 0; i < numSamples; ++i)
    {
        // Shared controls advance once per sample, never once per channel (B1).
        const double preDelayMs = preDelaySmooth.getNextValue();
        const double earlyGain = earlyLevelSmooth.getNextValue();
        const double edgeCoeff = edgeCoeffSmooth.getNextValue();
        const double washG = washCoeffSmooth.getNextValue();
        const double sizeTotal = sizeScaleSmooth.getNextValue();
        const double dampHighCoeff = dampHighCoeffSmooth.getNextValue();
        const double dampMidBlend = dampMidBlendSmooth.getNextValue();
        const double dampLowAlpha = dampLowCoeffSmooth.getNextValue();
        const double harmonicsAmt = harmonicsSmooth.getNextValue();
        const double modDepthNow = modDepthSmooth.getNextValue();
        const double modRateNow = modRateSmooth.getNextValue();
        const double dryGain = drySmooth.getNextValue();
        const double wetGain = wetSmooth.getNextValue();
        std::array<double, kNumFdnLines> decayGain {};
        for (int line = 0; line < kNumFdnLines; ++line)
            decayGain[static_cast<size_t>(line)] =
                decayGainSmooth[static_cast<size_t>(line)].getNextValue();

        modPhase += modRateNow / sr;
        if (modPhase >= 1.0)
            modPhase -= 1.0;
        if (! (modPhase >= 0.0 && modPhase < 1.0))
            modPhase = 0.0;

        const bool modActive = modDepthNow > 0.0;
        const double modExcursion = modDepthNow * modExcursionFull;
        std::array<double, kNumFdnLines> modOffset {};
        if (modActive)
        {
            for (int line = 0; line < kNumFdnLines; ++line)
            {
                const double phase = modPhase + static_cast<double>(line) * 0.6180339887498949;
                modOffset[static_cast<size_t>(line)] =
                    modExcursion * std::sin(kTwoPi * phase);
            }
        }

        double dryIn[kMaxChannels] = { 0.0, 0.0 };
        double erOut[kMaxChannels] = { 0.0, 0.0 };
        double diffOut[kMaxChannels] = { 0.0, 0.0 };

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const size_t ch = static_cast<size_t>(channel);
            const double input = std::clamp(
                sanitize(static_cast<double>(inChannels[channel][i])),
                -kSafetyClamp, kSafetyClamp);
            dryIn[channel] = input;

            // I. Pre-delay: write, then fractional read back (0 ms reads the
            // sample just written).
            {
                auto& ring = preDelayBuffer[ch];
                const int pos = preDelayPos[ch];
                ring[static_cast<size_t>(pos)] = static_cast<float>(input);
                const double delay = std::clamp(preDelayMs * 0.001 * sr, 0.0,
                                                static_cast<double>(preDelayCapacity - 2));
                const double delayed = readRing(ring.data(), preDelayCapacity, pos, delay);
                preDelayPos[ch] = (pos + 1 == preDelayCapacity) ? 0 : pos + 1;
                diffOut[channel] = delayed; // refined by the diffuser chain below
            }
            const double delayedSig = diffOut[channel];

            // I. Early reflections: 24 uneven taps, per-tap low-pass shadow
            // (Edge darkens with tap index), right channel offset by a
            // sub-0.1 ms ITD. Output is a convex combination of tap states.
            {
                auto& ring = earlyBuffer[ch];
                const int pos = earlyPos[ch];
                ring[static_cast<size_t>(pos)] = static_cast<float>(clampState(delayedSig));
                double weighted = 0.0;
                for (int tap = 0; tap < kNumErTaps; ++tap)
                {
                    const size_t t = static_cast<size_t>(tap);
                    double tapDelay = erTapSamples[t]
                                      + (channel == 1 ? static_cast<double>(tap % 4) : 0.0);
                    tapDelay = std::clamp(tapDelay, 0.0, static_cast<double>(earlyCapacity - 2));
                    const double tapValue = readRing(ring.data(), earlyCapacity, pos, tapDelay);
                    const double coeff = edgeCoeff / (1.0 + 0.25 * static_cast<double>(tap));
                    const double state = clampState(erTapState[ch][t]
                                                    + coeff * (tapValue - erTapState[ch][t]));
                    erTapState[ch][t] = state;
                    weighted += erTapWeight[t] * state;
                }
                earlyPos[ch] = (pos + 1 == earlyCapacity) ? 0 : pos + 1;
                erOut[channel] = weighted * erWeightInvSum;
            }

            // II. Nested Schroeder all-pass input diffusers (Wash). Unit
            // magnitude at every frequency; bypassed by branch at 0 %.
            double diffused = delayedSig;
            if (washG > 0.0)
            {
                for (int stage = 0; stage < kNumAllpassStages; ++stage)
                {
                    const size_t s = static_cast<size_t>(stage);
                    auto& ring = allpassBuffer[ch][s];
                    const int ringSize = static_cast<int>(ring.size());
                    const int pos = allpassPos[ch][s];
                    const int delaySamples = allpassDelaySamples[s];
                    const double delayedW = static_cast<double>(
                        ring[static_cast<size_t>((pos - delaySamples + ringSize) % ringSize)]);
                    const double y = -washG * diffused + delayedW;
                    const double w = clampState(diffused + washG * y);
                    ring[static_cast<size_t>(pos)] = static_cast<float>(w);
                    allpassPos[ch][s] = (pos + 1 == ringSize) ? 0 : pos + 1;
                    diffused = clampState(y);
                }
            }
            diffOut[channel] = diffused;
        }

        // II. The tank is fed by the mid sum of the two diffused/ER signals
        // (recorded in DESIGN.md): one shared 16-line network, wet taps split
        // even/odd lines back into a stereo field.
        const double diffMono = numChannels == 2 ? 0.5 * (diffOut[0] + diffOut[1]) : diffOut[0];
        const double erMono = numChannels == 2 ? 0.5 * (erOut[0] + erOut[1]) : erOut[0];
        const double injection = 0.25 * diffMono + 0.0625 * erMono;

        std::array<double, kNumFdnLines> lineOut {};
        for (int line = 0; line < kNumFdnLines; ++line)
        {
            const size_t l = static_cast<size_t>(line);
            const double delay = std::clamp(fdnNominalSamples[l] * sizeTotal + modOffset[l],
                                            1.0, static_cast<double>(fdnCapacity - 2));
            double x = clampState(readRing(fdnBuffer[l].data(), fdnCapacity, fdnPos[l], delay));

            // In-loop DC blocker (15 Hz) — canonical order step 2.
            const double dcOut = clampState(dcAlpha * (dcPrevY[l] + x - dcPrevX[l]));
            dcPrevX[l] = x;
            dcPrevY[l] = dcOut;
            x = dcOut;

            // III. Absorbency of Paper: low trim, high damping slope, mid
            // contour — inside the loop, compounding every lap. Every stage
            // has magnitude ≤ 1 (see DESIGN.md).
            if (dampLowAlpha >= 1.0)
            {
                dampHpPrevX[l] = x;
                dampHpPrevY[l] = x;
            }
            else
            {
                const double y = clampState(dampLowAlpha * (dampHpPrevY[l] + x - dampHpPrevX[l]));
                dampHpPrevX[l] = x;
                dampHpPrevY[l] = y;
                x = y;
            }

            if (dampHighCoeff >= 1.0)
            {
                dampLpState[l] = x;
            }
            else
            {
                const double y = clampState(dampLpState[l]
                                            + dampHighCoeff * (x - dampLpState[l]));
                dampLpState[l] = y;
                x = y;
            }

            {
                const double lp = clampState(dampMidState[l]
                                             + midLpCoeff * (x - dampMidState[l]));
                dampMidState[l] = lp;
                x = (1.0 - dampMidBlend) * x + dampMidBlend * lp;
            }

            // IV. Mineral Pigment: odd-function saturation blend, exactly
            // linear at 0 %, never louder than its input.
            if (harmonicsAmt > 0.0)
            {
                const double drive = 1.0 + 3.0 * harmonicsAmt;
                const double saturated = std::tanh(drive * x) / drive;
                x = clampState((1.0 - harmonicsAmt) * x + harmonicsAmt * saturated);
            }

            lineOut[l] = x;
        }

        // II. Orthogonal Hadamard scattering (normalised Walsh–Hadamard,
        // scale 1/√16 = 0.25): energy-neutral cross-feed.
        std::array<double, kNumFdnLines> scattered = lineOut;
        for (int step = 1; step < kNumFdnLines; step <<= 1)
        {
            for (int base = 0; base < kNumFdnLines; base += step * 2)
            {
                for (int offset = 0; offset < step; ++offset)
                {
                    const size_t a = static_cast<size_t>(base + offset);
                    const size_t b = static_cast<size_t>(base + offset + step);
                    const double u = scattered[a];
                    const double v = scattered[b];
                    scattered[a] = u + v;
                    scattered[b] = u - v;
                }
            }
        }

        // Soft-clip the exact feedback product (scattered × per-lap decay
        // gain), sum the bounded injection, clamp, and write back.
        for (int line = 0; line < kNumFdnLines; ++line)
        {
            const size_t l = static_cast<size_t>(line);
            const double product = scattered[l] * 0.25 * decayGain[l];
            const double clipped = kFeedbackClipCeiling
                                   * std::tanh(product / kFeedbackClipCeiling);
            const double writeSample = std::clamp(sanitize(clipped + injection),
                                                  -kSafetyClamp, kSafetyClamp);
            fdnBuffer[l][static_cast<size_t>(fdnPos[l])] = static_cast<float>(writeSample);
            fdnPos[l] = (fdnPos[l] + 1 == fdnCapacity) ? 0 : fdnPos[l] + 1;
        }

        double evenSum = 0.0;
        double oddSum = 0.0;
        for (int line = 0; line < kNumFdnLines; line += 2)
        {
            evenSum += lineOut[static_cast<size_t>(line)];
            oddSum += lineOut[static_cast<size_t>(line + 1)];
        }
        const double fdnLeft = evenSum * 0.125;       // mean of 8 even lines
        const double fdnRight = oddSum * 0.125;       // mean of 8 odd lines
        const double fdnMono = (evenSum + oddSum) * 0.0625; // mean of 16

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const double fdnOut = numChannels == 2 ? (channel == 0 ? fdnLeft : fdnRight)
                                                   : fdnMono;
            const double wetSignal = 0.5 * erOut[channel] * earlyGain + fdnOut;

            // Wet 0 % with Dry 100 % is bit-exact dry by branch (tested).
            double output = (wetGain == 0.0 && dryGain == 1.0)
                                ? dryIn[channel]
                                : dryIn[channel] * dryGain + wetSignal * wetGain;
            output = std::clamp(sanitize(output), -kSafetyClamp, kSafetyClamp);

            const double magnitude = std::abs(output);
            if (magnitude > blockPeak)
                blockPeak = magnitude;

            outChannels[channel][i] = static_cast<SampleType>(output);
        }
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
        else if (auto* choiceParam = dynamic_cast<juce::AudioParameterChoice*>(parameter))
            xml->setAttribute(withId->paramID, static_cast<double>(choiceParam->getIndex()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || ! xmlState->hasTagName("yoinreverb"))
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
