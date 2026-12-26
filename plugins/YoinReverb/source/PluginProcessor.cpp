#include "PluginProcessor.h"
#include "YoinReverbEditor.h"
#include <juce_dsp/juce_dsp.h> // direct include: tools/headless-test/build.sh keys the DSP partial off this
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>

namespace
{
// DESIGN constants (DESIGN.md §2/§3). Every bound here is part of the safety case.
constexpr double kStateCeiling = 2.0;        // DSP_RULES §4: filter/ring state ceiling <= 2.0
constexpr double kLoopSoftClipCeiling = 0.5; // DSP_RULES §2: 0.35-0.5 ceiling range
constexpr double kFdnInputGain = 0.5;
constexpr double kDcBlockHz = 15.0;          // DSP_RULES §3: 10-20 Hz in-loop DC blocker
constexpr double kDampLowHz = 160.0;
constexpr double kDampMidHz = 900.0;
constexpr double kDampHighHz = 6500.0;
constexpr double kButterworthQ = 0.7071067811865476; // definitional flat point for the SVF
constexpr double kMaxFilterHzFractionOfSr = 0.42;    // AGENTS §7: cutoffs <= 0.45*sr
constexpr double kSmootherRampSeconds = 0.05;
constexpr double kInputClamp = 2.0;
constexpr double kGoldenRatioConjugate = 0.6180339887498949;
constexpr double kModWaveSecondHarmonic = 0.18;
constexpr double kModWaveNorm = 1.0 + kModWaveSecondHarmonic; // triangle bound of the wave shape
constexpr double kMineralAsymPerFullAmount = 0.12;
constexpr double kSizeScaleMin = 0.35; // recorded internal clamp (DESIGN.md §3)
constexpr double kSizeScaleMax = 2.75;
constexpr double kMaxPreDelaySeconds = 0.300;
constexpr double kMaxModDepthSeconds = 0.002;
constexpr double kLog2OfTenTimesThree = 9.965784284662087; // 3*log2(10), for RT60 gains via exp2

// Bitwise finite/magnitude test: safe under /fp:fast (AGENTS.md §7), never isnan/isinf.
inline bool isSane(double x) noexcept
{
    return (std::bit_cast<std::uint64_t>(x) & std::uint64_t { 0x7ff0000000000000ULL })
         < std::uint64_t { 0x4060000000000000ULL }; // |x| < 128 and finite
}

inline double sanitizeClamp(double x, double lo, double hi) noexcept
{
    return isSane(x) ? juce::jlimit(lo, hi, x) : 0.0;
}

inline double sanitizeState(double x) noexcept
{
    return sanitizeClamp(x, -kStateCeiling, kStateCeiling);
}

inline double sanitizeInput(double x) noexcept
{
    return sanitizeClamp(x, -kInputClamp, kInputClamp);
}

// AGENTS.md §7 mandatory final guard: hard clamp [-2, 2], no master soft-clipper.
inline double safetyGuard(double x) noexcept
{
    return sanitizeClamp(x, -2.0, 2.0);
}

// DSP_RULES §2: bound the feedback product. |out| <= |x| <= ceiling, slope <= 1.
inline double softClipFeedback(double x) noexcept
{
    if (! isSane(x))
        return 0.0;
    return kLoopSoftClipCeiling * std::tanh(x / kLoopSoftClipCeiling);
}

// Mineral Pigment shaper (DESIGN.md §3): magnitude-limited to |u| by construction,
// exactly linear at h == 0 through the convex blend.
inline double mineralShape(double u, double h) noexcept
{
    if (h <= 0.0 || ! isSane(u))
        return sanitizeState(u);
    const double drive = 1.0 + 2.0 * h;
    const double v = drive * u;
    const double shaped = std::tanh(v + (kMineralAsymPerFullAmount * h) * v * v) / drive;
    double blended = (1.0 - h) * u + h * shaped;
    const double mag = std::abs(u);
    blended = juce::jlimit(-mag, mag, blended);
    return sanitizeState(blended);
}

constexpr std::array<int, 4> kDiffuserBaseDelaysAt44100 { 149, 239, 397, 571 };
constexpr std::array<double, 4> kDiffuserCoeffs { 0.55, -0.62, 0.58, -0.66 };

// 24 early-reflection taps at 44.1 kHz (samples), alternating-sign decaying gains.
constexpr std::array<double, 12> kEarlyTapDelaysL {
    84.0, 163.0, 260.0, 392.0, 560.0, 763.0, 1010.0, 1310.0, 1671.0, 2086.0, 2562.0, 3144.0 };
constexpr std::array<double, 12> kEarlyTapDelaysR {
    115.0, 194.0, 313.0, 454.0, 657.0, 869.0, 1160.0, 1460.0, 1865.0, 2298.0, 2809.0, 3435.0 };
constexpr std::array<double, 12> kEarlyTapGains {
    0.38, -0.30, 0.25, -0.20, 0.16, -0.13, 0.11, -0.09, 0.07, -0.06, 0.045, -0.035 };

// Asynchronous per-line modulation factors [DESIGN lists, DESIGN.md §3].
constexpr std::array<double, PluginProcessor::kNumFdnLines> kModRateFactors {
    1.00, 1.31, 0.83, 1.47, 0.71, 1.19, 0.97, 1.61,
    0.89, 1.23, 0.77, 1.39, 1.07, 0.67, 1.53, 0.91 };
constexpr std::array<double, PluginProcessor::kNumFdnLines> kModDepthFactors {
    0.70, 0.82, 0.94, 0.76, 0.88, 1.00, 0.73, 0.85,
    0.97, 0.79, 0.91, 0.68, 0.84, 0.96, 0.74, 0.89 };

// Twelve Cards macro-topologies (DESIGN.md §4 table).
constexpr std::array<PluginProcessor::CardSpec, PluginProcessor::kNumCards> kCardSpecs { {
    { 0.78f, 0.85f, -20.0f, 1.25f, -20.0f, -25.0f,   0.0f,   0.0f, 0.5f, 0.8f,  0.0f }, // Matsu
    { 0.85f, 0.90f, -10.0f, 1.10f, -10.0f, -10.0f,   0.0f,   0.0f, 0.7f, 0.9f,  0.0f }, // Ume
    { 1.00f, 1.05f,  10.0f, 1.00f,   0.0f,  -5.0f, -10.0f,   0.0f, 1.0f, 1.0f, 10.0f }, // Sakura
    { 1.08f, 1.00f,  15.0f, 0.95f,   5.0f,  10.0f,   0.0f,   5.0f, 1.3f, 0.9f,  5.0f }, // Fuji
    { 0.92f, 0.90f, -15.0f, 1.10f, -15.0f,  -5.0f,   0.0f,   0.0f, 0.8f, 1.1f,  0.0f }, // Ayame
    { 1.12f, 1.10f,   5.0f, 0.90f,   5.0f,   5.0f,  10.0f,  15.0f, 0.9f, 0.8f, 15.0f }, // Botan
    { 1.05f, 1.05f,  15.0f, 0.95f,   5.0f,   5.0f,   0.0f,   5.0f, 1.2f, 1.3f,  5.0f }, // Hagi
    { 1.30f, 1.50f,  20.0f, 0.85f,  10.0f,  15.0f,   0.0f,   5.0f, 1.4f, 1.0f, 40.0f }, // Susuki
    { 1.00f, 1.00f,  -5.0f, 1.05f, -10.0f, -15.0f,  -5.0f,   0.0f, 0.9f, 1.0f,  5.0f }, // Kiku
    { 0.88f, 0.80f,   5.0f, 1.10f,  -5.0f,   0.0f,   0.0f, -10.0f, 0.9f, 1.0f,  5.0f }, // Momiji
    { 1.18f, 1.20f,  35.0f, 0.80f,  15.0f,  35.0f,   5.0f,  10.0f, 2.0f, 0.7f, 10.0f }, // Yanagi
    { 0.95f, 0.95f,   0.0f, 1.05f, -15.0f, -20.0f,   0.0f,  -5.0f, 0.8f, 1.1f,  0.0f }, // Kiri
} };

constexpr std::array<const char*, PluginProcessor::kNumCards> kCardIds {
    "card01", "card02", "card03", "card04", "card05", "card06",
    "card07", "card08", "card09", "card10", "card11", "card12" };
constexpr std::array<const char*, PluginProcessor::kNumCards> kCardNames {
    "Card Matsu", "Card Ume", "Card Sakura", "Card Fuji", "Card Ayame", "Card Botan",
    "Card Hagi", "Card Susuki", "Card Kiku", "Card Momiji", "Card Yanagi", "Card Kiri" };

juce::NormalisableRange<float> rangeWithCentre(float start, float end, float centre)
{
    juce::NormalisableRange<float> range(start, end);
    range.setSkewForCentre(centre);
    return range;
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    // Sylvester Hadamard variants: column permutation + column sign flips of an
    // orthogonal matrix keep it orthogonal (DESIGN.md §4).
    constexpr std::array<int, 4> kPermSteps { 5, 11, 3, 7 };
    for (int v = 0; v < 4; ++v)
    {
        for (int i = 0; i < kNumFdnLines; ++i)
        {
            for (int j = 0; j < kNumFdnLines; ++j)
            {
                const int permuted = (j * kPermSteps[static_cast<size_t>(v)] + v) % kNumFdnLines;
                int bits = 0;
                for (int b = permuted & i; b != 0; b >>= 1)
                    bits += b & 1;
                const int hadamard = (bits % 2 == 0) ? 1 : -1;
                const int sign = (((j >> v) & 1) != 0) ? -1 : 1;
                hadamardVariants[static_cast<size_t>(v)][static_cast<size_t>(i)][static_cast<size_t>(j)] = hadamard * sign;
            }
        }
    }

    const auto pctAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v)) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithChar('%'))
                return trimmed.dropLastCharacters(1).trim().getFloatValue();
            return trimmed.getFloatValue();
        });

    const auto msAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v, 1) + " ms";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto decayAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            if (v < 1.0f)
                return juce::String(juce::roundToInt(v * 1000.0f)) + " ms";
            return juce::String(v, 2) + " s";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithIgnoreCase("ms"))
                return trimmed.dropLastCharacters(2).trim().getFloatValue() * 0.001f;
            if (trimmed.endsWithChar('s'))
                return trimmed.dropLastCharacters(1).trim().getFloatValue();
            return trimmed.getFloatValue();
        });

    const auto hzAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v, 2) + " Hz";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithIgnoreCase("Hz"))
                return trimmed.dropLastCharacters(2).trim().getFloatValue();
            return trimmed.getFloatValue();
        });

    auto makePct = [&pctAttrs](const char* id, const char* name, float defaultValue)
    {
        return std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(id, 1), name,
            juce::NormalisableRange<float>(0.0f, 100.0f), defaultValue, pctAttrs);
    };

    // I. The Registration Notch.
    auto registrationGroup = std::make_unique<juce::AudioProcessorParameterGroup>("registration", "Registration", "|");
    {
        auto predelay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("predelay", 1), "Pre-Delay",
            rangeWithCentre(0.0f, 300.0f, 40.0f), 14.0f, msAttrs);
        auto earlyLevel = makePct("early_level", "Early Level", 40.0f);
        auto earlyTone = makePct("early_tone", "Early Tone", 35.0f);
        predelayParam = predelay.get();
        earlyLevelParam = earlyLevel.get();
        earlyToneParam = earlyTone.get();
        registrationGroup->addChild(std::move(predelay));
        registrationGroup->addChild(std::move(earlyLevel));
        registrationGroup->addChild(std::move(earlyTone));
        addParameterGroup(std::move(registrationGroup));
    }

    // II. Bokashi in Code.
    auto bokashiGroup = std::make_unique<juce::AudioProcessorParameterGroup>("bokashi", "Bokashi", "|");
    {
        auto wash = makePct("wash", "Wash", 65.0f);
        auto decay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("decay", 1), "Decay",
            rangeWithCentre(0.2f, 20.0f, 2.8f), 2.8f, decayAttrs);
        auto size = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("size", 1), "Size",
            juce::NormalisableRange<float>(50.0f, 200.0f), 100.0f, pctAttrs);
        washParam = wash.get();
        decayParam = decay.get();
        sizeParam = size.get();
        bokashiGroup->addChild(std::move(wash));
        bokashiGroup->addChild(std::move(decay));
        bokashiGroup->addChild(std::move(size));
        addParameterGroup(std::move(bokashiGroup));
    }

    // III. Absorbency of Paper.
    auto absorbencyGroup = std::make_unique<juce::AudioProcessorParameterGroup>("absorbency", "Absorbency", "|");
    {
        auto dampHigh = makePct("damp_high", "Damping High", 45.0f);
        auto dampMid = makePct("damp_mid", "Damping Mid", 20.0f);
        auto dampLow = makePct("damp_low", "Damping Low", 25.0f);
        auto harmonics = makePct("harmonics", "Harmonics", 15.0f);
        auto modDepth = makePct("mod_depth", "Mod Depth", 30.0f);
        auto modRate = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("mod_rate", 1), "Mod Rate",
            rangeWithCentre(0.05f, 3.0f, 0.35f), 0.35f, hzAttrs);
        auto dry = makePct("dry_level", "Dry", 100.0f);
        auto wet = makePct("wet_level", "Wet", 100.0f);
        dampHighParam = dampHigh.get();
        dampMidParam = dampMid.get();
        dampLowParam = dampLow.get();
        harmonicsParam = harmonics.get();
        modDepthParam = modDepth.get();
        modRateParam = modRate.get();
        dryParam = dry.get();
        wetParam = wet.get();
        absorbencyGroup->addChild(std::move(dampHigh));
        absorbencyGroup->addChild(std::move(dampMid));
        absorbencyGroup->addChild(std::move(dampLow));
        absorbencyGroup->addChild(std::move(harmonics));
        absorbencyGroup->addChild(std::move(modDepth));
        absorbencyGroup->addChild(std::move(modRate));
        absorbencyGroup->addChild(std::move(dry));
        absorbencyGroup->addChild(std::move(wet));
        addParameterGroup(std::move(absorbencyGroup));
    }

    // IV/V. The Twelve Cards (continuous morph weights, default neutral).
    auto cardsGroup = std::make_unique<juce::AudioProcessorParameterGroup>("cards", "Twelve Cards", "|");
    for (int c = 0; c < kNumCards; ++c)
    {
        auto card = makePct(kCardIds[static_cast<size_t>(c)], kCardNames[static_cast<size_t>(c)], 0.0f);
        cardParams[static_cast<size_t>(c)] = card.get();
        cardsGroup->addChild(std::move(card));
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
    return 20.0; // clamped maximum RT60eff (DESIGN.md §3)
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

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    currentSampleRate = (isSane(sampleRate) && sampleRate >= 1000.0) ? sampleRate : 44100.0;
    const double srRatio = currentSampleRate / 44100.0;
    const double maxFilterHz = kMaxFilterHzFractionOfSr * currentSampleRate;

    juce::dsp::ProcessSpec spec;
    spec.sampleRate = currentSampleRate;
    spec.maximumBlockSize = static_cast<juce::uint32>(juce::jmax(1, samplesPerBlock));
    spec.numChannels = 1;

    const int preDelayMax = static_cast<int>(std::ceil(kMaxPreDelaySeconds * currentSampleRate)) + 4;
    for (auto& line : preDelays)
    {
        line.setMaximumDelayInSamples(preDelayMax);
        line.prepare(spec);
    }

    // Early-reflection ring: sized for the longest tap at the largest card scale.
    earlyRingCapacity = static_cast<int>(std::ceil(3435.0 * 1.35 * srRatio)) + 8;
    earlyRingL.assign(static_cast<size_t>(earlyRingCapacity), 0.0);
    earlyRingR.assign(static_cast<size_t>(earlyRingCapacity), 0.0);
    for (int tap = 0; tap < kNumEarlyTapsPerChannel; ++tap)
    {
        const auto tapAlphaFor = [this, maxFilterHz](double baseDelaySamples)
        {
            const double fc = juce::jlimit(50.0, maxFilterHz,
                                           7000.0 * std::pow(84.0 / baseDelaySamples, 0.25));
            return 1.0 - std::exp(-2.0 * juce::MathConstants<double>::pi * fc / currentSampleRate);
        };
        earlyTapAlpha[static_cast<size_t>(tap)] = tapAlphaFor(kEarlyTapDelaysL[static_cast<size_t>(tap)]);
        earlyTapAlpha[static_cast<size_t>(kNumEarlyTapsPerChannel + tap)] = tapAlphaFor(kEarlyTapDelaysR[static_cast<size_t>(tap)]);
    }

    for (int ch = 0; ch < 2; ++ch)
    {
        for (int stage = 0; stage < kNumInputDiffuserStages; ++stage)
        {
            auto& diffuser = diffusers[static_cast<size_t>(ch)][static_cast<size_t>(stage)];
            diffuser.delaySamples = std::max(2, static_cast<int>(std::round(
                static_cast<double>(kDiffuserBaseDelaysAt44100[static_cast<size_t>(stage)]) * srRatio)));
            diffuser.coeff = kDiffuserCoeffs[static_cast<size_t>(stage)];
            diffuser.xHistory.assign(static_cast<size_t>(diffuser.delaySamples + 2), 0.0);
            diffuser.yHistory.assign(static_cast<size_t>(diffuser.delaySamples + 2), 0.0);
        }
    }

    const int modMarginSamples = static_cast<int>(std::ceil(kMaxModDepthSeconds * currentSampleRate)) + 8;
    for (int i = 0; i < kNumFdnLines; ++i)
    {
        auto& line = fdnLines[static_cast<size_t>(i)];
        const int capacity = static_cast<int>(std::ceil(
            static_cast<double>(kFdnBaseDelaysAt44100[static_cast<size_t>(i)]) * srRatio * kSizeScaleMax))
            + modMarginSamples;
        line.delay.setMaximumDelayInSamples(capacity);
        line.delay.prepare(spec);
        line.maxDelaySamples = line.delay.getMaximumDelayInSamples();


        line.dampLowHp.prepare(spec);
        line.dampLowHp.setType(juce::dsp::StateVariableTPTFilter<double>::Type::highpass);
        line.dampLowHp.setCutoffFrequency(juce::jmin(kDampLowHz, maxFilterHz));
        line.dampLowHp.setResonance(kButterworthQ);

        line.dampMidLp.prepare(spec);
        line.dampMidLp.setType(juce::dsp::StateVariableTPTFilter<double>::Type::lowpass);
        line.dampMidLp.setCutoffFrequency(juce::jmin(kDampMidHz, maxFilterHz));
        line.dampMidLp.setResonance(kButterworthQ);

        line.dampMidHp.prepare(spec);
        line.dampMidHp.setType(juce::dsp::StateVariableTPTFilter<double>::Type::highpass);
        line.dampMidHp.setCutoffFrequency(juce::jmin(kDampMidHz, maxFilterHz));
        line.dampMidHp.setResonance(kButterworthQ);

        line.dampHighLp.prepare(spec);
        line.dampHighLp.setType(juce::dsp::StateVariableTPTFilter<double>::Type::lowpass);
        line.dampHighLp.setCutoffFrequency(juce::jmin(kDampHighHz, maxFilterHz));
        line.dampHighLp.setResonance(kButterworthQ);
    }

    {
        // Bilinear one-pole LP coefficient for the in-loop DC blocker (HP = x - lp):
        // g = tan(pi*fc/sr), a = 2g/(1+g) — the direct form of JUCE's FirstOrderTPT
        // lowpass, with the state held (and clamped) here. See DESIGN.md §1.
        const double g = std::tan(juce::MathConstants<double>::pi
                                  * juce::jmin(kDcBlockHz, maxFilterHz) / currentSampleRate);
        dcBlockCoeff = sanitizeClamp(2.0 * g / (1.0 + g), 0.0, 1.0);
    }

    resetReverbState();

    const auto initSmoother = [this](Smoothed& smoother, juce::AudioParameterFloat* param)
    {
        smoother.reset(currentSampleRate, kSmootherRampSeconds);
        smoother.setCurrentAndTargetValue(static_cast<double>(param->get()));
    };
    initSmoother(smoothPredelay, predelayParam);
    initSmoother(smoothEarlyLevel, earlyLevelParam);
    initSmoother(smoothEarlyTone, earlyToneParam);
    initSmoother(smoothWash, washParam);
    initSmoother(smoothDecay, decayParam);
    initSmoother(smoothSize, sizeParam);
    initSmoother(smoothDampHigh, dampHighParam);
    initSmoother(smoothDampMid, dampMidParam);
    initSmoother(smoothDampLow, dampLowParam);
    initSmoother(smoothHarmonics, harmonicsParam);
    initSmoother(smoothModDepth, modDepthParam);
    initSmoother(smoothModRate, modRateParam);
    initSmoother(smoothDry, dryParam);
    initSmoother(smoothWet, wetParam);
    for (int c = 0; c < kNumCards; ++c)
        initSmoother(smoothCards[static_cast<size_t>(c)], cardParams[static_cast<size_t>(c)]);

    prepared = true;
}

void PluginProcessor::releaseResources()
{
}

void PluginProcessor::resetReverbState()
{
    for (auto& line : preDelays)
        line.reset();

    std::fill(earlyRingL.begin(), earlyRingL.end(), 0.0);
    std::fill(earlyRingR.begin(), earlyRingR.end(), 0.0);
    earlyRingWrite = 0;
    earlyTapLpState.fill(0.0);

    for (auto& channel : diffusers)
    {
        for (auto& stage : channel)
        {
            std::fill(stage.xHistory.begin(), stage.xHistory.end(), 0.0);
            std::fill(stage.yHistory.begin(), stage.yHistory.end(), 0.0);
            stage.writeIndex = 0;
        }
    }

    for (auto& line : fdnLines)
    {
        line.delay.reset();
        line.dcBlockLpState = 0.0;
        line.dampLowHp.reset();
        line.dampMidLp.reset();
        line.dampMidHp.reset();
        line.dampHighLp.reset();
    }

    for (int i = 0; i < kNumFdnLines; ++i)
    {
        const double phase = static_cast<double>(i) * kGoldenRatioConjugate;
        lfoPhase[static_cast<size_t>(i)] = phase - std::floor(phase);
    }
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

void PluginProcessor::updateParameterTargets()
{
    const auto setTarget = [](Smoothed& smoother, juce::AudioParameterFloat* param)
    {
        smoother.setTargetValue(static_cast<double>(param->get()));
    };
    setTarget(smoothPredelay, predelayParam);
    setTarget(smoothEarlyLevel, earlyLevelParam);
    setTarget(smoothEarlyTone, earlyToneParam);
    setTarget(smoothWash, washParam);
    setTarget(smoothDecay, decayParam);
    setTarget(smoothSize, sizeParam);
    setTarget(smoothDampHigh, dampHighParam);
    setTarget(smoothDampMid, dampMidParam);
    setTarget(smoothDampLow, dampLowParam);
    setTarget(smoothHarmonics, harmonicsParam);
    setTarget(smoothModDepth, modDepthParam);
    setTarget(smoothModRate, modRateParam);
    setTarget(smoothDry, dryParam);
    setTarget(smoothWet, wetParam);
    for (int c = 0; c < kNumCards; ++c)
        setTarget(smoothCards[static_cast<size_t>(c)], cardParams[static_cast<size_t>(c)]);
}

double PluginProcessor::readEarlyRing(const std::vector<double>& ring, double delaySamples) const noexcept
{
    const int cap = earlyRingCapacity;
    if (cap <= 0 || ring.empty())
        return 0.0;

    const double target = static_cast<double>(earlyRingWrite) - 1.0 - delaySamples;
    const int base = static_cast<int>(std::floor(target));
    const double frac = target - static_cast<double>(base);
    const auto at = [&ring, cap](int index)
    {
        int wrapped = index % cap;
        if (wrapped < 0)
            wrapped += cap;
        return ring[static_cast<size_t>(wrapped)];
    };

    // 4-point Lagrange basis for points {-1, 0, 1, 2} evaluated at frac in [0, 1).
    const double x = frac;
    const double wMinus1 = -(x * (x - 1.0) * (x - 2.0)) / 6.0;
    const double w0 = ((x + 1.0) * (x - 1.0) * (x - 2.0)) / 2.0;
    const double w1 = -((x + 1.0) * x * (x - 2.0)) / 2.0;
    const double w2 = ((x + 1.0) * x * (x - 1.0)) / 6.0;
    return wMinus1 * at(base - 1) + w0 * at(base) + w1 * at(base + 1) + w2 * at(base + 2);
}

double PluginProcessor::processDiffuserChannel(int channel, double input) noexcept
{
    double x = input;
    for (auto& stage : diffusers[static_cast<size_t>(channel)])
    {
        const int cap = static_cast<int>(stage.xHistory.size());
        if (cap <= 0)
            break;

        const double xc = sanitizeState(x);
        stage.xHistory[static_cast<size_t>(stage.writeIndex)] = xc;
        const auto delayedAt = [&stage, cap](const std::vector<double>& history)
        {
            int index = (stage.writeIndex - stage.delaySamples) % cap;
            if (index < 0)
                index += cap;
            return history[static_cast<size_t>(index)];
        };

        const double y = sanitizeState(-stage.coeff * xc
                                       + delayedAt(stage.xHistory)
                                       + stage.coeff * delayedAt(stage.yHistory));
        stage.yHistory[static_cast<size_t>(stage.writeIndex)] = y;
        stage.writeIndex = (stage.writeIndex + 1) % cap;
        x = y;
    }
    return x;
}

template <typename SampleType>
void PluginProcessor::processAudio(juce::AudioBuffer<SampleType>& buffer)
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

    if (! prepared)
    {
        buffer.clear();
        return;
    }

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const auto numChannels = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels());
    if (numChannels <= 0)
        return;

    updateParameterTargets();

    const bool stereo = numChannels >= 2;
    auto* outL = mainOutput.getWritePointer(0);
    auto* outR = stereo ? mainOutput.getWritePointer(1) : nullptr;
    const auto* inL = mainInput.getReadPointer(0);
    const auto* inR = stereo ? mainInput.getReadPointer(1) : inL;

    const double srRatio = currentSampleRate / 44100.0;
    const double twoPi = juce::MathConstants<double>::twoPi;

    for (int n = 0; n < numSamples; ++n)
    {
        // Advance every shared ramp exactly once per sample (B1 partition invariance).
        const double predelayMs = smoothPredelay.getNextValue();
        const double earlyLevelPct = smoothEarlyLevel.getNextValue();
        const double earlyTonePct = smoothEarlyTone.getNextValue();
        const double washPct = smoothWash.getNextValue();
        const double decaySeconds = smoothDecay.getNextValue();
        const double sizePct = smoothSize.getNextValue();
        const double dampHighPct = smoothDampHigh.getNextValue();
        const double dampMidPct = smoothDampMid.getNextValue();
        const double dampLowPct = smoothDampLow.getNextValue();
        const double harmonicsPct = smoothHarmonics.getNextValue();
        const double modDepthPct = smoothModDepth.getNextValue();
        const double modRateHz = smoothModRate.getNextValue();
        const double dryGain = smoothDry.getNextValue() * 0.01;
        const double wetGain = smoothWet.getNextValue() * 0.01;

        std::array<double, kNumCards> cardWeights {};
        double cardWeightSum = 0.0;
        for (int c = 0; c < kNumCards; ++c)
        {
            cardWeights[static_cast<size_t>(c)] = smoothCards[static_cast<size_t>(c)].getNextValue();
            cardWeightSum += cardWeights[static_cast<size_t>(c)];
        }

        double cardSizeScale = 1.0, cardDecayScale = 1.0;
        double washAdd = 0.0, earlyScale = 1.0, earlyToneAdd = 0.0;
        double dampHighAdd = 0.0, dampMidAdd = 0.0, dampLowAdd = 0.0;
        double cardModDepthScale = 1.0, cardModRateScale = 1.0, mineralAdd = 0.0;
        std::array<double, 4> variantWeights { 1.0, 0.0, 0.0, 0.0 };
        std::array<double, kNumFdnLines> lineCardFactor {};
        lineCardFactor.fill(1.0);

        if (cardWeightSum > 1.0e-6)
        {
            const double invSum = 1.0 / cardWeightSum;
            cardSizeScale = 0.0; cardDecayScale = 0.0;
            earlyScale = 0.0; cardModDepthScale = 0.0; cardModRateScale = 0.0;
            variantWeights.fill(0.0);
            lineCardFactor.fill(0.0);
            for (int c = 0; c < kNumCards; ++c)
            {
                const double w = cardWeights[static_cast<size_t>(c)] * invSum;
                if (w <= 0.0)
                    continue;
                const auto& spec = kCardSpecs[static_cast<size_t>(c)];
                cardSizeScale += w * static_cast<double>(spec.sizeScale);
                cardDecayScale += w * static_cast<double>(spec.decayScale);
                washAdd += w * static_cast<double>(spec.washAdd);
                earlyScale += w * static_cast<double>(spec.earlyScale);
                earlyToneAdd += w * static_cast<double>(spec.earlyToneAdd);
                dampHighAdd += w * static_cast<double>(spec.dampHighAdd);
                dampMidAdd += w * static_cast<double>(spec.dampMidAdd);
                dampLowAdd += w * static_cast<double>(spec.dampLowAdd);
                cardModDepthScale += w * static_cast<double>(spec.modDepthScale);
                cardModRateScale += w * static_cast<double>(spec.modRateScale);
                mineralAdd += w * static_cast<double>(spec.mineralAdd);
                variantWeights[static_cast<size_t>(c % 4)] += w;
                for (int i = 0; i < kNumFdnLines; ++i)
                {
                    const int pattern = (((c * 7 + i * 3) % 5) - 2);
                    lineCardFactor[static_cast<size_t>(i)] += w * (1.0 + 0.025 * static_cast<double>(pattern));
                }
            }

            // Amount ramp: weights are normalised for multi-card blends, but the
            // morph depth itself follows the total weight (one card at 50% is
            // halfway from neutral), so topology changes are continuous.
            const double cardAmount = juce::jlimit(0.0, 1.0, cardWeightSum * 0.01);
            cardSizeScale = 1.0 + cardAmount * (cardSizeScale - 1.0);
            cardDecayScale = 1.0 + cardAmount * (cardDecayScale - 1.0);
            earlyScale = 1.0 + cardAmount * (earlyScale - 1.0);
            cardModDepthScale = 1.0 + cardAmount * (cardModDepthScale - 1.0);
            cardModRateScale = 1.0 + cardAmount * (cardModRateScale - 1.0);
            washAdd *= cardAmount;
            earlyToneAdd *= cardAmount;
            dampHighAdd *= cardAmount;
            dampMidAdd *= cardAmount;
            dampLowAdd *= cardAmount;
            mineralAdd *= cardAmount;
            for (int v = 0; v < 4; ++v)
                variantWeights[static_cast<size_t>(v)] *= cardAmount;
            variantWeights[0] += (1.0 - cardAmount);
            for (int i = 0; i < kNumFdnLines; ++i)
                lineCardFactor[static_cast<size_t>(i)] =
                    1.0 + cardAmount * (lineCardFactor[static_cast<size_t>(i)] - 1.0);
        }

        const double washEff = juce::jlimit(0.0, 1.0, (washPct + washAdd) * 0.01);
        const double rt60Eff = juce::jlimit(0.2, 20.0, decaySeconds * cardDecayScale);
        const double earlyLevelEff = juce::jlimit(0.0, 100.0, earlyLevelPct * earlyScale) * 0.01;
        const double earlyToneEff = juce::jlimit(0.0, 1.0, (earlyTonePct + earlyToneAdd) * 0.01);
        const double dampHighEff = juce::jlimit(0.0, 1.0, (dampHighPct + dampHighAdd) * 0.01);
        const double dampMidEff = juce::jlimit(0.0, 1.0, (dampMidPct + dampMidAdd) * 0.01);
        const double dampLowEff = juce::jlimit(0.0, 1.0, (dampLowPct + dampLowAdd) * 0.01);
        const double mineralEff = juce::jlimit(0.0, 1.0, (harmonicsPct + mineralAdd) * 0.01);
        const double modDepthSamples = juce::jlimit(0.0, kMaxModDepthSeconds,
                                                    modDepthPct * 0.01 * kMaxModDepthSeconds * cardModDepthScale)
                                     * currentSampleRate;
        const double modRateEff = modRateHz * cardModRateScale;
        const double sizeBaseScale = sizePct * 0.01 * cardSizeScale;
        const double erScale = juce::jlimit(0.7, 1.35, cardSizeScale);
        const double rtGainFactor = -kLog2OfTenTimesThree / rt60Eff;

        const double inputL = sanitizeInput(static_cast<double>(inL[n]));
        const double inputR = sanitizeInput(static_cast<double>(inR[n]));

        // I. Registration notch: pre-delay (wet path only).
        preDelays[0].pushSample(0, inputL);
        preDelays[1].pushSample(0, inputR);
        const double predelaySamples = juce::jlimit(0.0, kMaxPreDelaySeconds * currentSampleRate,
                                                    predelayMs * 0.001 * currentSampleRate);
        const double pdL = sanitizeState(preDelays[0].popSample(0, predelaySamples, true));
        const double pdR = sanitizeState(preDelays[1].popSample(0, predelaySamples, true));

        // Early reflections: 12 taps/channel from the pre-delayed signal.
        earlyRingL[static_cast<size_t>(earlyRingWrite)] = pdL;
        earlyRingR[static_cast<size_t>(earlyRingWrite)] = pdR;
        earlyRingWrite = (earlyRingWrite + 1) % earlyRingCapacity;

        double earlyL = 0.0, earlyR = 0.0;
        for (int tap = 0; tap < kNumEarlyTapsPerChannel; ++tap)
        {
            const auto t = static_cast<size_t>(tap);
            const double tapL = readEarlyRing(earlyRingL, kEarlyTapDelaysL[t] * srRatio * erScale);
            double& stateL = earlyTapLpState[t];
            stateL = sanitizeState(stateL + earlyTapAlpha[t] * (tapL - stateL));
            earlyL += kEarlyTapGains[t] * ((1.0 - earlyToneEff) * tapL + earlyToneEff * stateL);

            const double tapR = readEarlyRing(earlyRingR, kEarlyTapDelaysR[t] * srRatio * erScale);
            double& stateR = earlyTapLpState[t + static_cast<size_t>(kNumEarlyTapsPerChannel)];
            const double alphaR = earlyTapAlpha[t + static_cast<size_t>(kNumEarlyTapsPerChannel)];
            stateR = sanitizeState(stateR + alphaR * (tapR - stateR));
            earlyR += kEarlyTapGains[t] * ((1.0 - earlyToneEff) * tapR + earlyToneEff * stateR);
        }
        earlyL *= earlyLevelEff;
        earlyR *= earlyLevelEff;

        // II. Input diffusers with Wash crossfade (0% = exact direct signal).
        const double diffL = processDiffuserChannel(0, pdL);
        const double diffR = processDiffuserChannel(1, pdR);
        const double wetInL = sanitizeState((1.0 - washEff) * pdL + washEff * diffL);
        const double wetInR = sanitizeState((1.0 - washEff) * pdR + washEff * diffR);

        // FDN lap, stages 1-5 (DSP_RULES §1 order): read, DC block, damping, decay, mineral.
        std::array<double, kNumFdnLines> damped {};
        std::array<double, kNumFdnLines> mineralOut {};
        for (int i = 0; i < kNumFdnLines; ++i)
        {
            const auto idx = static_cast<size_t>(i);
            auto& line = fdnLines[idx];

            const double lineScale = juce::jlimit(kSizeScaleMin, kSizeScaleMax,
                                                  sizeBaseScale * lineCardFactor[idx]);
            const double nominalDelay = static_cast<double>(kFdnBaseDelaysAt44100[idx]) * srRatio * lineScale;

            double& phase = lfoPhase[idx];
            phase += modRateEff * kModRateFactors[idx] / currentSampleRate;
            if (phase >= 1.0)
                phase -= std::floor(phase);
            const double wave = (std::sin(twoPi * phase)
                                 + kModWaveSecondHarmonic * std::sin(2.0 * twoPi * phase + 1.7))
                              / kModWaveNorm;
            const double modOffset = modDepthSamples * kModDepthFactors[idx] * wave;
            const double effDelay = juce::jlimit(3.0, static_cast<double>(line.maxDelaySamples - 2),
                                                 nominalDelay - modOffset);

            const double read = sanitizeState(line.delay.popSample(0, effDelay, true));
            line.dcBlockLpState = sanitizeState(line.dcBlockLpState
                                                + dcBlockCoeff * (read - line.dcBlockLpState));
            const double dcBlocked = sanitizeState(read - line.dcBlockLpState);

            const double hpLow = sanitizeState(line.dampLowHp.processSample(0, dcBlocked));
            const double afterLow = (1.0 - dampLowEff) * dcBlocked + dampLowEff * hpLow;

            const double lpHigh = sanitizeState(line.dampHighLp.processSample(0, afterLow));
            const double afterHigh = (1.0 - dampHighEff) * afterLow + dampHighEff * lpHigh;

            const double midLp = sanitizeState(line.dampMidLp.processSample(0, afterHigh));
            const double midHp = sanitizeState(line.dampMidHp.processSample(0, afterHigh));
            const double notch = sanitizeState(midLp + midHp);
            const double dampedSample = sanitizeState((1.0 - dampMidEff) * afterHigh + dampMidEff * notch);
            damped[idx] = dampedSample;

            const double decayGain = std::exp2(rtGainFactor * (nominalDelay / currentSampleRate));
            mineralOut[idx] = mineralShape(dampedSample * decayGain, mineralEff);
        }

        // Hadamard scattering: blend orthogonal variant outputs (convex, norm <= 1).
        std::array<double, kNumFdnLines> mixed {};
        for (int v = 0; v < 4; ++v)
        {
            const double vw = variantWeights[static_cast<size_t>(v)];
            if (vw <= 0.0)
                continue;
            for (int i = 0; i < kNumFdnLines; ++i)
            {
                double sum = 0.0;
                for (int j = 0; j < kNumFdnLines; ++j)
                    sum += static_cast<double>(hadamardVariants[static_cast<size_t>(v)][static_cast<size_t>(i)][static_cast<size_t>(j)])
                         * mineralOut[static_cast<size_t>(j)];
                mixed[static_cast<size_t>(i)] += vw * 0.25 * sum;
            }
        }

        // FDN outputs from the damped (pre-matrix) line signals, Hadamard rows 0/1.
        double fdnL = 0.0, fdnR = 0.0;
        for (int j = 0; j < kNumFdnLines; ++j)
        {
            fdnL += damped[static_cast<size_t>(j)];
            fdnR += (j % 2 == 0) ? damped[static_cast<size_t>(j)] : -damped[static_cast<size_t>(j)];
        }
        fdnL *= 0.25;
        fdnR *= 0.25;

        // Write back: soft-clip the feedback product, sum injection (DSP_RULES §1 steps 4-5).
        for (int i = 0; i < kNumFdnLines; ++i)
        {
            const auto idx = static_cast<size_t>(i);
            const double injSign = (i % 2 == 0) ? 1.0 : -1.0;
            const double injection = sanitizeClamp(kFdnInputGain * 0.25 * (wetInL + injSign * wetInR), -0.5, 0.5);
            const double writeValue = sanitizeState(softClipFeedback(mixed[idx]) + injection);
            fdnLines[idx].delay.pushSample(0, writeValue);
        }

        const double wetL = earlyL + fdnL;
        const double wetR = earlyR + fdnR;
        outL[n] = static_cast<SampleType>(safetyGuard(dryGain * inputL + wetGain * wetL));
        if (outR != nullptr)
            outR[n] = static_cast<SampleType>(safetyGuard(dryGain * inputR + wetGain * wetR));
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
    auto xml = std::make_unique<juce::XmlElement>("yoinreverb");
    for (auto* param : getParameters())
    {
        if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml->setAttribute(paramWithId->paramID, static_cast<double>(param->getValue()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;

    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("yoinreverb"))
    {
        for (auto* param : getParameters())
        {
            if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            {
                if (xmlState->hasAttribute(paramWithId->paramID))
                {
                    const double val = xmlState->getDoubleAttribute(paramWithId->paramID);
                    if (isSane(val))
                        param->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, val)));
                }
            }
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
