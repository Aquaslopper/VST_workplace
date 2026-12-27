#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

namespace
{
constexpr double kTwoPi = 6.283185307179586476925286766559;
constexpr double kButterworthQ = 0.70710678118654752440084436210485;
constexpr double kSsbNorm = 0.985;
constexpr double kFeedbackClipCeiling = 0.45;
constexpr double kFilterStateCeiling = 2.0;
constexpr double kSafetyClamp = 2.0;
constexpr double kMaxExcite = 16.0;
constexpr double kContinuousRampSec = 0.020;
constexpr double kSwitchCrossfadeSec = 0.010;
constexpr double kMaxDelaySec = 4.1;
constexpr int kMaxStateBytes = 4 * 1024 * 1024;

constexpr std::array<double, 3> kRangeFullScaleHz { 5.0, 200.0, 2000.0 };
constexpr std::array<double, 8> kSyncNoteFractions {
    1.0 / 16.0,
    1.0 / 12.0,
    1.0 / 8.0,
    3.0 / 16.0,
    1.0 / 6.0,
    1.0 / 4.0,
    3.0 / 8.0,
    1.0 / 2.0
};

// Sean Costello / Bernie Hutchins 12-pole Hilbert phase-differencing prototype frequencies,
// as used in Emilie Gillet's Mutable Instruments Warps (MIT license).
constexpr std::array<double, 12> kHilbertProtoFreqs {
    0.3609, 1.2524, 2.7412, 5.5671, 11.1573, 22.3423,
    44.7581, 89.6271, 179.6242, 364.7914, 798.4578, 2770.1114
};

inline bool isFiniteBits(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

inline bool isFiniteBitsFloat(float x) noexcept
{
    return (std::bit_cast<uint32_t>(x) & 0x7f800000u) != 0x7f800000u;
}

inline double sanitizeBounded(double x, double limit) noexcept
{
    if (!isFiniteBits(x))
        return 0.0;
    if (x > limit)
        return limit;
    if (x < -limit)
        return -limit;
    return x;
}

inline double dbToLinearExactZero(double db) noexcept
{
    if (db == 0.0)
        return 1.0;
    return std::pow(10.0, db * 0.05);
}

inline double softClipFeedbackProduct(double product) noexcept
{
    if (product == 0.0)
        return 0.0;
    return kFeedbackClipCeiling * std::tanh(product / kFeedbackClipCeiling);
}

juce::NormalisableRange<float> makeSkewedRange(float startVal, float endVal, float stepVal, float centreVal)
{
    juce::NormalisableRange<float> r(startVal, endVal, stepVal);
    r.setSkewForCentre(centreVal);
    return r;
}

struct QuickPatch
{
    const char* title;
    float shiftPct;
    int rangeIdx;
    int sidebandIdx;
    float detuneHz;
    int routingIdx;
    float delayMs;
    bool syncOn;
    int syncDivIdx;
    float feedbackPct;
    bool pingPongOn;
    float modRateHz;
    float modDepthPct;
    float drivePct;
    float hpfHz;
    float lpfHz;
    float widthPct;
    float mixPct;
    float outputDb;
};

constexpr std::array<QuickPatch, 8> kQuickPatches {{
    { "I · BARBERPOLE",  12.0f, 0, 2, 0.35f, 0,  320.0f, false, 5, 45.0f, true,  0.45f, 15.0f, 10.0f,  60.0f,  7500.0f, 100.0f, 35.0f, 0.0f },
    { "II · DIMENSION",   0.0f, 0, 2, 0.65f, 1,   14.0f, false, 2, 12.0f, false, 0.30f, 22.0f,  6.0f,  45.0f, 12000.0f, 145.0f, 42.0f, 0.0f },
    { "III · CATHEDRAL", 85.0f, 0, 0, 0.50f, 0,  460.0f, false, 5, 76.0f, true,  0.35f, 28.0f, 14.0f,  85.0f,  6200.0f, 135.0f, 45.0f, 0.0f },
    { "IV · DUB VORTEX", -9.5f, 1, 1, 0.80f, 0,  280.0f, true,  3, 72.0f, true,  0.65f, 32.0f, 35.0f, 120.0f,  3400.0f, 125.0f, 40.0f, 0.0f },
    { "V · BODE BELL",   19.0f, 2, 2, 1.40f, 1,  195.0f, false, 2, 52.0f, true,  0.25f,  8.0f, 18.0f, 140.0f,  9000.0f, 130.0f, 48.0f, 0.0f },
    { "VI · TAPE HALO",  24.0f, 0, 2, 0.40f, 0,  375.0f, true,  3, 62.0f, true,  1.15f, 45.0f, 42.0f,  95.0f,  4200.0f, 115.0f, 36.0f, 0.0f },
    { "VII · ORBIT RING",28.0f, 1, 3, 1.10f, 1,  240.0f, false, 4, 54.0f, true,  0.50f, 18.0f, 22.0f,  90.0f,  8200.0f, 140.0f, 44.0f, 0.0f },
    { "VIII · LASER",   -65.0f, 1, 1, 1.80f, 0,   72.0f, false, 0, 78.0f, true,  0.90f, 12.0f, 25.0f, 110.0f,  6800.0f, 150.0f, 50.0f, 0.0f }
}};
} // namespace

void PluginProcessor::HilbertDome::prepare(double sampleRate) noexcept
{
    const double safeSr = std::max(1000.0, sampleRate);
    for (size_t k = 0; k < kNumStages; ++k)
    {
        const double alpha = kHilbertProtoFreqs[k] * 15.0 * juce::MathConstants<double>::pi / safeSr;
        const double pole = (1.0 - alpha) / (1.0 + alpha);
        coeff[k] = -pole;
    }
    reset();
}

void PluginProcessor::HilbertDome::reset() noexcept
{
    xState.fill(0.0);
    yState.fill(0.0);
    phase = 0.0;
}

void PluginProcessor::HilbertDome::processQuad(double input, double& outI, double& outQ) noexcept
{
    double branchI = input;
    double branchQ = input;

    for (size_t k = 0; k < kNumStages; k += 2)
    {
        const double yI = sanitizeBounded(coeff[k] * (branchI - yState[k]) + xState[k], kMaxExcite);
        xState[k] = branchI;
        yState[k] = yI;
        branchI = yI;

        const size_t kQ = k + 1;
        const double yQ = sanitizeBounded(coeff[kQ] * (branchQ - yState[kQ]) + xState[kQ], kMaxExcite);
        xState[kQ] = branchQ;
        yState[kQ] = yQ;
        branchQ = yQ;
    }

    outI = branchI;
    outQ = branchQ;
}

void PluginProcessor::DcBlocker::prepare(double sampleRate, double cutoffHz) noexcept
{
    const double safeSr = std::max(1000.0, sampleRate);
    const double clampedFc = std::clamp(cutoffHz, 5.0, 0.25 * safeSr);
    rCoeff = std::exp(-kTwoPi * clampedFc / safeSr);
    gain = 0.5 * (1.0 + rCoeff);
    reset();
}

double PluginProcessor::DcBlocker::process(double x) noexcept
{
    const double y = sanitizeBounded(gain * (x - x1) + rCoeff * y1, kFilterStateCeiling);
    x1 = x;
    y1 = y;
    return y;
}

void PluginProcessor::OnePoleLowpass::prepare(double sampleRate, double cutoffHz) noexcept
{
    const double safeSr = std::max(1000.0, sampleRate);
    const double clampedFc = std::clamp(cutoffHz, 100.0, 0.45 * safeSr);
    aCoeff = std::exp(-kTwoPi * clampedFc / safeSr);
    reset();
}

double PluginProcessor::OnePoleLowpass::process(double x) noexcept
{
    const double y = sanitizeBounded((1.0 - aCoeff) * x + aCoeff * y1, kFilterStateCeiling);
    y1 = y;
    return y;
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using Group = juce::AudioProcessorParameterGroup;

    auto registerFloat = [this](Group& grp, ParamIndex idx, const char* id, const char* name,
                                juce::NormalisableRange<float> range, float defaultVal,
                                const char* unit,
                                std::function<juce::String(float, int)> toText,
                                std::function<float(const juce::String&)> fromText = nullptr) -> juce::AudioParameterFloat*
    {
        auto attrs = juce::AudioParameterFloatAttributes()
                         .withLabel(unit)
                         .withStringFromValueFunction(std::move(toText));
        if (fromText != nullptr)
            attrs = attrs.withValueFromStringFunction(std::move(fromText));
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID { id, 1 }, name, std::move(range), defaultVal, attrs);
        auto* raw = param.get();
        paramByIndex[static_cast<size_t>(idx)] = raw;
        grp.addChild(std::move(param));
        return raw;
    };

    auto registerChoice = [this](Group& grp, ParamIndex idx, const char* id, const char* name,
                                 const juce::StringArray& choices, int defaultIdx) -> juce::AudioParameterChoice*
    {
        auto param = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID { id, 1 }, name, choices, defaultIdx);
        auto* raw = param.get();
        paramByIndex[static_cast<size_t>(idx)] = raw;
        grp.addChild(std::move(param));
        return raw;
    };

    auto registerBool = [this](Group& grp, ParamIndex idx, const char* id, const char* name,
                               bool defaultVal, const char* offLabel, const char* onLabel) -> juce::AudioParameterBool*
    {
        const juce::String offStr(offLabel);
        const juce::String onStr(onLabel);
        auto attrs = juce::AudioParameterBoolAttributes()
                         .withStringFromValueFunction([offStr, onStr](bool v, int) { return v ? onStr : offStr; })
                         .withValueFromStringFunction([onStr](const juce::String& s)
                         {
                             const auto trimmed = s.trim();
                             return trimmed.equalsIgnoreCase(onStr) || trimmed.equalsIgnoreCase("on")
                                 || trimmed.equalsIgnoreCase("true") || trimmed == "1";
                         });
        auto param = std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID { id, 1 }, name, defaultVal, attrs);
        auto* raw = param.get();
        paramByIndex[static_cast<size_t>(idx)] = raw;
        grp.addChild(std::move(param));
        return raw;
    };

    // Group 1: Bode Dome Shifter
    {
        auto domeGrp = std::make_unique<Group>("dome", "Dome Shifter", "|");
        juce::NormalisableRange<float> shiftRange(-100.0f, 100.0f, 0.01f, 0.55f, true);
        pShift = registerFloat(
            *domeGrp, kShift, "shift", "Shift", shiftRange, 12.0f, "%",
            [](float v, int)
            {
                if (std::abs(v) < 0.005f)
                    return juce::String("0.0 %");
                return (v > 0.0f ? "+" : "") + juce::String(v, 1) + " %";
            });

        pShiftRange = registerChoice(
            *domeGrp, kShiftRange, "shift_range", "Range",
            juce::StringArray { "Fine 5 Hz", "Mid 200 Hz", "Wide 2 kHz" }, 0);

        pSideband = registerChoice(
            *domeGrp, kSideband, "sideband", "Sideband",
            juce::StringArray { "Upper", "Lower", "Dual", "Ring" }, 2);

        pDetune = registerFloat(
            *domeGrp, kDetune, "detune", "Detune",
            makeSkewedRange(0.0f, 5.0f, 0.01f, 1.0f), 0.35f, "Hz",
            [](float v, int) { return juce::String(v, 2) + " Hz"; });

        pRouting = registerChoice(
            *domeGrp, kRouting, "routing", "Routing",
            juce::StringArray { "In-Loop", "Pre-Echo" }, 0);

        addParameterGroup(std::move(domeGrp));
    }

    // Group 2: Spiral Echo
    {
        auto echoGrp = std::make_unique<Group>("echo", "Spiral Echo", "|");
        pDelayTime = registerFloat(
            *echoGrp, kDelayTime, "delay_time", "Time",
            makeSkewedRange(1.0f, 2000.0f, 0.1f, 250.0f), 320.0f, "ms",
            [](float v, int)
            {
                if (v >= 1000.0f)
                    return juce::String(v * 0.001f, 2) + " s";
                return juce::String(v, 1) + " ms";
            },
            [](const juce::String& text)
            {
                const auto lower = text.trim().toLowerCase();
                const float val = lower.getFloatValue();
                if (lower.endsWith("ms"))
                    return val;
                if (lower.endsWithChar('s'))
                    return val * 1000.0f;
                return val;
            });

        pTempoSync = registerBool(*echoGrp, kTempoSync, "tempo_sync", "Sync", false, "FREE", "SYNC");

        pSyncDiv = registerChoice(
            *echoGrp, kSyncDiv, "sync_div", "Division",
            juce::StringArray { "1/16", "1/8T", "1/8", "1/8D", "1/4T", "1/4", "1/4D", "1/2" }, 5);

        pFeedback = registerFloat(
            *echoGrp, kFeedback, "feedback", "Feedback",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 45.0f, "%",
            [](float v, int) { return juce::String(v, 1) + " %"; });

        pPingPong = registerBool(*echoGrp, kPingPong, "ping_pong", "Ping-Pong", true, "STEREO", "PING");

        addParameterGroup(std::move(echoGrp));
    }

    // Group 3: Tape & Tone
    {
        auto toneGrp = std::make_unique<Group>("tone", "Tape & Tone", "|");
        pModRate = registerFloat(
            *toneGrp, kModRate, "mod_rate", "Mod Rate",
            makeSkewedRange(0.05f, 8.0f, 0.01f, 0.80f), 0.45f, "Hz",
            [](float v, int) { return juce::String(v, 2) + " Hz"; });

        pModDepth = registerFloat(
            *toneGrp, kModDepth, "mod_depth", "Mod Depth",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 15.0f, "%",
            [](float v, int) { return juce::String(v, 1) + " %"; });

        pDrive = registerFloat(
            *toneGrp, kDrive, "drive", "Drive",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 10.0f, "%",
            [](float v, int) { return juce::String(v, 1) + " %"; });

        pHpf = registerFloat(
            *toneGrp, kHpf, "hpf", "HPF",
            makeSkewedRange(20.0f, 800.0f, 0.1f, 120.0f), 60.0f, "Hz",
            [](float v, int) { return juce::String(juce::roundToInt(v)) + " Hz"; });

        pLpf = registerFloat(
            *toneGrp, kLpf, "lpf", "LPF",
            makeSkewedRange(800.0f, 16000.0f, 1.0f, 4000.0f), 7500.0f, "Hz",
            [](float v, int)
            {
                if (v >= 1000.0f)
                    return juce::String(v * 0.001f, 2) + " kHz";
                return juce::String(juce::roundToInt(v)) + " Hz";
            },
            [](const juce::String& text)
            {
                const auto lower = text.trim().toLowerCase();
                const float val = lower.getFloatValue();
                if (lower.contains("k"))
                    return val * 1000.0f;
                return val;
            });

        addParameterGroup(std::move(toneGrp));
    }

    // Group 4: Master
    {
        auto masterGrp = std::make_unique<Group>("master", "Master", "|");
        pWidth = registerFloat(
            *masterGrp, kWidth, "width", "Width",
            juce::NormalisableRange<float>(0.0f, 200.0f, 0.1f), 100.0f, "%",
            [](float v, int) { return juce::String(juce::roundToInt(v)) + " %"; });

        pMix = registerFloat(
            *masterGrp, kMix, "mix", "Mix",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 35.0f, "%",
            [](float v, int) { return juce::String(v, 1) + " %"; });

        pOutput = registerFloat(
            *masterGrp, kOutput, "output", "Output",
            makeSkewedRange(-24.0f, 12.0f, 0.01f, 0.0f), 0.0f, "dB",
            [](float v, int)
            {
                if (std::abs(v) < 0.005f)
                    return juce::String("0.00 dB");
                return (v > 0.0f ? "+" : "") + juce::String(v, 2) + " dB";
            });

        addParameterGroup(std::move(masterGrp));
    }

    prepareToPlay(44100.0, 512);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    const double safeSr = (isFiniteBits(sampleRate) && sampleRate >= 1000.0) ? sampleRate : 44100.0;
    const uint32_t safeBlock = static_cast<uint32_t>(std::max(1, samplesPerBlock));

    currentSampleRate = safeSr;
    maxDelaySamples = std::max(64, static_cast<int>(std::ceil(safeSr * kMaxDelaySec)) + 16);
    delayGlideCoeff = 1.0 - std::exp(-kTwoPi * 20.0 / safeSr);

    juce::dsp::ProcessSpec monoSpec { safeSr, safeBlock, 1u };

    delayLineL.setMaximumDelayInSamples(maxDelaySamples);
    delayLineR.setMaximumDelayInSamples(maxDelaySamples);
    delayLineL.prepare(monoSpec);
    delayLineR.prepare(monoSpec);

    const double antiFc = std::min(12000.0, 0.35 * safeSr);
    for (size_t ch = 0; ch < 2; ++ch)
    {
        preDome[ch].prepare(safeSr);
        loopDome[ch].prepare(safeSr);
        dcBlocker[ch].prepare(safeSr, 18.0);
        antiRunawayLp[ch].prepare(safeSr, antiFc);

        loopHpf[ch].prepare(monoSpec);
        loopHpf[ch].setType(juce::dsp::StateVariableTPTFilterType::highpass);
        loopHpf[ch].setResonance(kButterworthQ);

        loopLpf[ch].prepare(monoSpec);
        loopLpf[ch].setType(juce::dsp::StateVariableTPTFilterType::lowpass);
        loopLpf[ch].setResonance(kButterworthQ);
    }

    smoothShiftHz.reset(safeSr, kContinuousRampSec);
    smoothDetuneHz.reset(safeSr, kContinuousRampSec);
    smoothFeedback.reset(safeSr, kContinuousRampSec);
    smoothModRate.reset(safeSr, kContinuousRampSec);
    smoothModDepth.reset(safeSr, kContinuousRampSec);
    smoothDrive.reset(safeSr, kContinuousRampSec);
    smoothHpfHz.reset(safeSr, kContinuousRampSec);
    smoothLpfHz.reset(safeSr, kContinuousRampSec);
    smoothWidthPct.reset(safeSr, kContinuousRampSec);
    smoothMixPct.reset(safeSr, kContinuousRampSec);
    smoothOutputDb.reset(safeSr, kContinuousRampSec);

    smoothRouteInLoop.reset(safeSr, kSwitchCrossfadeSec);
    smoothPingCross.reset(safeSr, kSwitchCrossfadeSec);
    for (auto& sb : smoothSideband)
        sb.reset(safeSr, kSwitchCrossfadeSec);

    dspPrepared = true;
    reset();
}

void PluginProcessor::releaseResources()
{
    reset();
}

void PluginProcessor::reset()
{
    if (!dspPrepared)
        return;

    delayLineL.reset();
    delayLineR.reset();

    for (size_t ch = 0; ch < 2; ++ch)
    {
        preDome[ch].reset();
        loopDome[ch].reset();
        dcBlocker[ch].reset();
        antiRunawayLp[ch].reset();
        loopHpf[ch].reset();
        loopLpf[ch].reset();
    }

    modPhase = 0.0;
    lastAppliedHpfHz = -1.0;
    lastAppliedLpfHz = -1.0;
    scopeDecimator = 0;
    scopeFifo.reset();

    snapSmoothersToParameters();
    updateFilterCutoffs(smoothHpfHz.getCurrentValue(), smoothLpfHz.getCurrentValue(), true);
}

void PluginProcessor::snapSmoothersToParameters() noexcept
{
    const int rangeIdx = std::clamp(pShiftRange->getIndex(), 0, 2);
    const double shiftPct = static_cast<double>(pShift->get());
    const double targetShiftHz = (std::abs(shiftPct) < 1.0e-6)
        ? 0.0
        : (shiftPct * 0.01 * kRangeFullScaleHz[static_cast<size_t>(rangeIdx)]);

    const double detuneVal = static_cast<double>(pDetune->get());
    const double fbVal = static_cast<double>(pFeedback->get()) * 0.01;
    const double modRateVal = static_cast<double>(pModRate->get());
    const double modDepthVal = static_cast<double>(pModDepth->get()) * 0.01;
    const double driveVal = static_cast<double>(pDrive->get()) * 0.01;
    const double hpfVal = static_cast<double>(pHpf->get());
    const double lpfVal = static_cast<double>(pLpf->get());
    const double widthVal = static_cast<double>(pWidth->get());
    const double mixVal = static_cast<double>(pMix->get());
    const double outDbVal = static_cast<double>(pOutput->get());

    smoothShiftHz.setCurrentAndTargetValue(targetShiftHz);
    smoothDetuneHz.setCurrentAndTargetValue(detuneVal <= 1.0e-6 ? 0.0 : detuneVal);
    smoothFeedback.setCurrentAndTargetValue(fbVal <= 1.0e-6 ? 0.0 : std::clamp(fbVal, 0.0, 1.0));
    smoothModRate.setCurrentAndTargetValue(modRateVal);
    smoothModDepth.setCurrentAndTargetValue(modDepthVal <= 1.0e-6 ? 0.0 : std::clamp(modDepthVal, 0.0, 1.0));
    smoothDrive.setCurrentAndTargetValue(driveVal <= 1.0e-6 ? 0.0 : std::clamp(driveVal, 0.0, 1.0));
    smoothHpfHz.setCurrentAndTargetValue(hpfVal);
    smoothLpfHz.setCurrentAndTargetValue(lpfVal);
    smoothWidthPct.setCurrentAndTargetValue(widthVal);
    smoothMixPct.setCurrentAndTargetValue(mixVal);
    smoothOutputDb.setCurrentAndTargetValue(std::abs(outDbVal) < 1.0e-6 ? 0.0 : outDbVal);

    smoothRouteInLoop.setCurrentAndTargetValue(pRouting->getIndex() == 0 ? 1.0 : 0.0);
    smoothPingCross.setCurrentAndTargetValue(pPingPong->get() ? 1.0 : 0.0);

    const int sbIdx = std::clamp(pSideband->getIndex(), 0, 3);
    for (int m = 0; m < 4; ++m)
        smoothSideband[static_cast<size_t>(m)].setCurrentAndTargetValue(m == sbIdx ? 1.0 : 0.0);

    smoothedDelaySamples = computeTargetDelaySamples(readHostBpm());
}

void PluginProcessor::updateFilterCutoffs(double hpfHz, double lpfHz, bool force) noexcept
{
    const double maxHpf = std::max(20.0, 0.40 * currentSampleRate);
    const double clampedHpf = std::clamp(hpfHz, 20.0, std::min(800.0, maxHpf));

    const double maxLpf = std::max(200.0, 0.42 * currentSampleRate);
    const double minLpf = std::min(800.0, maxLpf);
    const double clampedLpf = std::clamp(lpfHz, minLpf, std::min(16000.0, maxLpf));

    if (force || std::abs(clampedHpf - lastAppliedHpfHz) > 1.0e-4)
    {
        loopHpf[0].setCutoffFrequency(clampedHpf);
        loopHpf[1].setCutoffFrequency(clampedHpf);
        lastAppliedHpfHz = clampedHpf;
    }

    if (force || std::abs(clampedLpf - lastAppliedLpfHz) > 1.0e-4)
    {
        loopLpf[0].setCutoffFrequency(clampedLpf);
        loopLpf[1].setCutoffFrequency(clampedLpf);
        lastAppliedLpfHz = clampedLpf;
    }
}

double PluginProcessor::readHostBpm() const noexcept
{
    if (auto* ph = getPlayHead())
    {
        if (const auto pos = ph->getPosition())
        {
            if (const auto bpm = pos->getBpm())
            {
                const double val = *bpm;
                if (isFiniteBits(val) && val > 1.0)
                    return std::clamp(val, 20.0, 400.0);
            }
        }
    }
    return 120.0;
}

double PluginProcessor::computeTargetDelaySamples(double hostBpm) const noexcept
{
    double delayMs = static_cast<double>(pDelayTime->get());
    if (pTempoSync->get())
    {
        const int divIdx = std::clamp(pSyncDiv->getIndex(), 0, static_cast<int>(kSyncNoteFractions.size()) - 1);
        const double delaySec = kSyncNoteFractions[static_cast<size_t>(divIdx)] * 240.0 / hostBpm;
        delayMs = std::clamp(delaySec * 1000.0, 1.0, 4000.0);
    }
    else
    {
        delayMs = std::clamp(delayMs, 1.0, 2000.0);
    }

    const double rawSamples = delayMs * 0.001 * currentSampleRate;
    const double maxAllowed = static_cast<double>(std::max(4, maxDelaySamples - 4));
    return std::clamp(rawSamples, 1.0, maxAllowed);
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto outSet = layouts.getMainOutputChannelSet();
    if (outSet != juce::AudioChannelSet::mono() && outSet != juce::AudioChannelSet::stereo())
        return false;

    return outSet == layouts.getMainInputChannelSet();
}

void PluginProcessor::pushScopeSample(float leftSample, float rightSample) noexcept
{
    int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
    scopeFifo.prepareToWrite(1, start1, size1, start2, size2);
    if (size1 > 0)
    {
        scopeBuffer[static_cast<size_t>(start1)] = { leftSample, rightSample };
        scopeFifo.finishedWrite(1);
    }
    else if (size2 > 0)
    {
        scopeBuffer[static_cast<size_t>(start2)] = { leftSample, rightSample };
        scopeFifo.finishedWrite(1);
    }
}

int PluginProcessor::pullScopeFrames(ScopeFrame* dest, int maxFrames) noexcept
{
    if (dest == nullptr || maxFrames <= 0)
        return 0;

    const int available = scopeFifo.getNumReady();
    const int toRead = std::min(available, maxFrames);
    if (toRead <= 0)
        return 0;

    int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
    scopeFifo.prepareToRead(toRead, start1, size1, start2, size2);
    if (size1 > 0)
        std::memcpy(dest, scopeBuffer.data() + start1, static_cast<size_t>(size1) * sizeof(ScopeFrame));
    if (size2 > 0)
        std::memcpy(dest + size1, scopeBuffer.data() + start2, static_cast<size_t>(size2) * sizeof(ScopeFrame));
    scopeFifo.finishedRead(size1 + size2);
    return size1 + size2;
}

template <typename SampleType>
void PluginProcessor::renderBlock(juce::AudioBuffer<SampleType>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const int totalIn = getTotalNumInputChannels();
    const int totalOut = getTotalNumOutputChannels();
    const int numSamples = buffer.getNumSamples();

    for (int ch = totalIn; ch < totalOut; ++ch)
        buffer.clear(ch, 0, numSamples);

    if (numSamples <= 0 || !dspPrepared)
        return;

    auto* inBus = getBus(true, 0);
    auto* outBus = getBus(false, 0);
    if (inBus == nullptr || outBus == nullptr || !inBus->isEnabled() || !outBus->isEnabled())
        return;

    auto mainInput = getBusBuffer(buffer, true, 0);
    auto mainOutput = getBusBuffer(buffer, false, 0);
    const int numChannels = std::min(mainInput.getNumChannels(), mainOutput.getNumChannels());
    if (numChannels <= 0)
        return;

    // Snapshot atomic parameters once per block.
    const int rangeIdx = std::clamp(pShiftRange->getIndex(), 0, 2);
    const double shiftPct = static_cast<double>(pShift->get());
    const double targetShiftHz = (std::abs(shiftPct) < 1.0e-6)
        ? 0.0
        : (shiftPct * 0.01 * kRangeFullScaleHz[static_cast<size_t>(rangeIdx)]);

    const double detuneParam = static_cast<double>(pDetune->get());
    const double fbParam = static_cast<double>(pFeedback->get()) * 0.01;
    const double modRateParam = static_cast<double>(pModRate->get());
    const double modDepthParam = static_cast<double>(pModDepth->get()) * 0.01;
    const double driveParam = static_cast<double>(pDrive->get()) * 0.01;
    const double hpfParam = static_cast<double>(pHpf->get());
    const double lpfParam = static_cast<double>(pLpf->get());
    const double widthParam = static_cast<double>(pWidth->get());
    const double mixParam = static_cast<double>(pMix->get());
    const double outDbParam = static_cast<double>(pOutput->get());
    const int sbIdx = std::clamp(pSideband->getIndex(), 0, 3);
    const bool inLoopSelected = (pRouting->getIndex() == 0);
    const bool pingSelected = pPingPong->get();

    smoothShiftHz.setTargetValue(targetShiftHz);
    smoothDetuneHz.setTargetValue(detuneParam <= 1.0e-6 ? 0.0 : detuneParam);
    smoothFeedback.setTargetValue(fbParam <= 1.0e-6 ? 0.0 : std::clamp(fbParam, 0.0, 1.0));
    smoothModRate.setTargetValue(modRateParam);
    smoothModDepth.setTargetValue(modDepthParam <= 1.0e-6 ? 0.0 : std::clamp(modDepthParam, 0.0, 1.0));
    smoothDrive.setTargetValue(driveParam <= 1.0e-6 ? 0.0 : std::clamp(driveParam, 0.0, 1.0));
    smoothHpfHz.setTargetValue(hpfParam);
    smoothLpfHz.setTargetValue(lpfParam);
    smoothWidthPct.setTargetValue(widthParam);
    smoothMixPct.setTargetValue(mixParam);
    smoothOutputDb.setTargetValue(std::abs(outDbParam) < 1.0e-6 ? 0.0 : outDbParam);
    smoothRouteInLoop.setTargetValue(inLoopSelected ? 1.0 : 0.0);
    smoothPingCross.setTargetValue(pingSelected ? 1.0 : 0.0);
    for (int m = 0; m < 4; ++m)
        smoothSideband[static_cast<size_t>(m)].setTargetValue(m == sbIdx ? 1.0 : 0.0);

    const double hostBpm = pTempoSync->get() ? readHostBpm() : 120.0;
    const double targetDelaySamples = computeTargetDelaySamples(hostBpm);
    const double maxTapSamples = static_cast<double>(std::max(4, maxDelaySamples - 4));
    const double maxModExcursionSamples = 0.003 * currentSampleRate;
    const double invSampleRate = 1.0 / currentSampleRate;
    const int scopeStride = std::max(1, static_cast<int>(currentSampleRate / 1200.0));

    if (!smoothHpfHz.isSmoothing() && !smoothLpfHz.isSmoothing())
        updateFilterCutoffs(smoothHpfHz.getCurrentValue(), smoothLpfHz.getCurrentValue(), false);

    const bool outGainSmoothing = smoothOutputDb.isSmoothing();
    const double staticOutGain = outGainSmoothing ? 1.0 : dbToLinearExactZero(smoothOutputDb.getCurrentValue());

    const SampleType* inPtr0 = mainInput.getReadPointer(0);
    const SampleType* inPtr1 = (numChannels > 1) ? mainInput.getReadPointer(1) : nullptr;
    SampleType* outPtr0 = mainOutput.getWritePointer(0);
    SampleType* outPtr1 = (numChannels > 1) ? mainOutput.getWritePointer(1) : nullptr;

    double blockInPeak = 0.0;
    double blockOutPeak = 0.0;
    double blockLoopClip = 0.0;

    auto evalDomePair = [&](std::array<HilbertDome, 2>& domes,
                            double inL, double inR,
                            double incL, double incR,
                            const std::array<double, 4>& sbWeights,
                            double& shiftedL, double& shiftedR) noexcept
    {
        for (size_t ch = 0; ch < 2; ++ch)
        {
            double quadI = 0.0;
            double quadQ = 0.0;
            domes[ch].processQuad(ch == 0 ? inL : inR, quadI, quadQ);

            const double inc = (ch == 0) ? incL : incR;
            if (inc != 0.0)
            {
                domes[ch].phase += inc;
                domes[ch].phase -= std::floor(domes[ch].phase);
            }

            const double angle = kTwoPi * domes[ch].phase;
            const double oscCos = std::cos(angle);
            const double oscSin = std::sin(angle);

            // Branch Q leads Branch I by +90 degrees in the Costello/Hutchins dome,
            // so I*cos + Q*sin yields the upper sideband (+Hz) and I*cos - Q*sin yields the lower sideband (-Hz).
            const double usb = kSsbNorm * (quadI * oscCos + quadQ * oscSin);
            const double lsb = kSsbNorm * (quadI * oscCos - quadQ * oscSin);
            const double dual = (ch == 0) ? usb : lsb;
            const double ring = kSsbNorm * (quadI * oscCos);

            const double combined = sbWeights[0] * usb
                                  + sbWeights[1] * lsb
                                  + sbWeights[2] * dual
                                  + sbWeights[3] * ring;
            if (ch == 0)
                shiftedL = combined;
            else
                shiftedR = combined;
        }
    };

    for (int i = 0; i < numSamples; ++i)
    {
        const double rawIn0 = static_cast<double>(inPtr0[i]);
        const double rawIn1 = (inPtr1 != nullptr) ? static_cast<double>(inPtr1[i]) : rawIn0;

        const double dryL = isFiniteBits(rawIn0) ? rawIn0 : 0.0;
        const double dryR = isFiniteBits(rawIn1) ? rawIn1 : 0.0;
        blockInPeak = std::max(blockInPeak, std::max(std::abs(dryL), std::abs(dryR)));

        const double baseShiftHz = smoothShiftHz.getNextValue();
        const double detuneHz = (numChannels > 1) ? smoothDetuneHz.getNextValue() : 0.0;
        const double fbGain = smoothFeedback.getNextValue();
        const double modRateHz = smoothModRate.getNextValue();
        const double modDepth = smoothModDepth.getNextValue();
        const double driveAmt = smoothDrive.getNextValue();
        const double hpfNow = smoothHpfHz.getNextValue();
        const double lpfNow = smoothLpfHz.getNextValue();
        const double widthPct = smoothWidthPct.getNextValue();
        const double mixPct = smoothMixPct.getNextValue();
        const double outDbNow = smoothOutputDb.getNextValue();
        const double routeInLoop = smoothRouteInLoop.getNextValue();
        const double pingCross = smoothPingCross.getNextValue();

        std::array<double, 4> sbWeights {
            smoothSideband[0].getNextValue(),
            smoothSideband[1].getNextValue(),
            smoothSideband[2].getNextValue(),
            smoothSideband[3].getNextValue()
        };

        if (smoothHpfHz.isSmoothing() || smoothLpfHz.isSmoothing())
            updateFilterCutoffs(hpfNow, lpfNow, false);

        smoothedDelaySamples += delayGlideCoeff * (targetDelaySamples - smoothedDelaySamples);

        // Quadrature tape wow/flutter LFO (exact 0 excursion when modDepth == 0).
        double modOffsetL = 0.0;
        double modOffsetR = 0.0;
        if (modDepth > 0.0)
        {
            const double modAngle = kTwoPi * modPhase;
            const double excursion = modDepth * maxModExcursionSamples;
            modOffsetL = excursion * std::sin(modAngle);
            modOffsetR = excursion * std::cos(modAngle);
        }
        modPhase += modRateHz * invSampleRate;
        if (modPhase >= 1.0)
            modPhase -= std::floor(modPhase);

        const double tapSamplesL = std::clamp(smoothedDelaySamples + modOffsetL, 1.0, maxTapSamples);
        const double tapSamplesR = std::clamp(smoothedDelaySamples + modOffsetR, 1.0, maxTapSamples);

        // Pre-loop harmonic drive (exact unity linear at Drive == 0%).
        double drivenL = std::clamp(dryL, -kMaxExcite, kMaxExcite);
        double drivenR = std::clamp(dryR, -kMaxExcite, kMaxExcite);
        if (driveAmt > 0.0)
        {
            const double drivePreGain = 1.0 + 3.0 * driveAmt;
            drivenL = (1.0 - driveAmt) * drivenL + driveAmt * std::tanh(drivePreGain * drivenL);
            drivenR = (1.0 - driveAmt) * drivenR + driveAmt * std::tanh(drivePreGain * drivenR);
        }

        const double domeIncL = (baseShiftHz == 0.0 && detuneHz == 0.0) ? 0.0 : ((baseShiftHz + detuneHz) * invSampleRate);
        const double domeIncR = (baseShiftHz == 0.0 && detuneHz == 0.0) ? 0.0 : ((baseShiftHz - detuneHz) * invSampleRate);

        double preShiftedL = 0.0;
        double preShiftedR = 0.0;
        evalDomePair(preDome, drivenL, drivenR, domeIncL, domeIncR, sbWeights, preShiftedL, preShiftedR);

        const double exciteL = (1.0 - routeInLoop) * preShiftedL + routeInLoop * drivenL;
        const double exciteR = (1.0 - routeInLoop) * preShiftedR + routeInLoop * drivenR;

        // Canonical feedback delay loop:
        // 1) Read delay line -> 2) DC blocker -> 3) Band-limiting filters -> 4) Loop Dome -> 5) Soft-clip product -> 6) Sum & write.
        const double rawDelayedL = sanitizeBounded(delayLineL.popSample(0, tapSamplesL, true), kFilterStateCeiling);
        const double rawDelayedR = sanitizeBounded(delayLineR.popSample(0, tapSamplesR, true), kFilterStateCeiling);

        const double crossedL = (1.0 - pingCross) * rawDelayedL + pingCross * rawDelayedR;
        const double crossedR = (1.0 - pingCross) * rawDelayedR + pingCross * rawDelayedL;

        double dampedL = dcBlocker[0].process(crossedL);
        double dampedR = dcBlocker[1].process(crossedR);

        dampedL = antiRunawayLp[0].process(dampedL);
        dampedR = antiRunawayLp[1].process(dampedR);

        dampedL = loopHpf[0].processSample(0, dampedL);
        if (!isFiniteBits(dampedL))
        {
            loopHpf[0].reset();
            dampedL = 0.0;
        }
        dampedL = std::clamp(dampedL, -kFilterStateCeiling, kFilterStateCeiling);

        dampedR = loopHpf[1].processSample(0, dampedR);
        if (!isFiniteBits(dampedR))
        {
            loopHpf[1].reset();
            dampedR = 0.0;
        }
        dampedR = std::clamp(dampedR, -kFilterStateCeiling, kFilterStateCeiling);

        dampedL = loopLpf[0].processSample(0, dampedL);
        if (!isFiniteBits(dampedL))
        {
            loopLpf[0].reset();
            dampedL = 0.0;
        }
        dampedL = std::clamp(dampedL, -kFilterStateCeiling, kFilterStateCeiling);

        dampedR = loopLpf[1].processSample(0, dampedR);
        if (!isFiniteBits(dampedR))
        {
            loopLpf[1].reset();
            dampedR = 0.0;
        }
        dampedR = std::clamp(dampedR, -kFilterStateCeiling, kFilterStateCeiling);

        double loopShiftedL = 0.0;
        double loopShiftedR = 0.0;
        evalDomePair(loopDome, dampedL, dampedR, domeIncL, domeIncR, sbWeights, loopShiftedL, loopShiftedR);

        const double circulatingL = (1.0 - routeInLoop) * dampedL + routeInLoop * loopShiftedL;
        const double circulatingR = (1.0 - routeInLoop) * dampedR + routeInLoop * loopShiftedR;

        double fbL = 0.0;
        double fbR = 0.0;
        if (fbGain > 0.0)
        {
            const double prodL = circulatingL * fbGain;
            const double prodR = circulatingR * fbGain;
            fbL = softClipFeedbackProduct(prodL);
            fbR = softClipFeedbackProduct(prodR);
            blockLoopClip = std::max(blockLoopClip, std::max(std::abs(prodL - fbL), std::abs(prodR - fbR)));
        }

        const double writeL = sanitizeBounded(exciteL + fbL, kSafetyClamp);
        const double writeR = sanitizeBounded(exciteR + fbR, kSafetyClamp);
        delayLineL.pushSample(0, writeL);
        delayLineR.pushSample(0, writeR);

        // Stereo Width on wet signal (exact anchors at 0% mono and 100% stereo).
        double wetL = circulatingL;
        double wetR = circulatingR;
        if (numChannels > 1)
        {
            if (widthPct <= 0.0)
            {
                const double mid = 0.5 * (wetL + wetR);
                wetL = mid;
                wetR = mid;
            }
            else if (widthPct != 100.0)
            {
                const double mid = 0.5 * (wetL + wetR);
                const double side = 0.5 * (wetL - wetR) * (widthPct * 0.01);
                wetL = mid + side;
                wetR = mid - side;
            }
        }

        // Dry/Wet Mix (exact dry at 0%, exact wet at 100%).
        double mixedL = 0.0;
        double mixedR = 0.0;
        if (mixPct <= 0.0)
        {
            mixedL = dryL;
            mixedR = dryR;
        }
        else if (mixPct >= 100.0)
        {
            mixedL = wetL;
            mixedR = wetR;
        }
        else
        {
            const double wetWeight = mixPct * 0.01;
            const double dryWeight = 1.0 - wetWeight;
            mixedL = dryWeight * dryL + wetWeight * wetL;
            mixedR = dryWeight * dryR + wetWeight * wetR;
        }

        const double outGain = outGainSmoothing ? dbToLinearExactZero(outDbNow) : staticOutGain;
        if (outGain != 1.0)
        {
            mixedL *= outGain;
            mixedR *= outGain;
        }

        // Mandatory final per-sample hard safety clamp [-2.0, 2.0] (+6 dBFS).
        const double finalL = sanitizeBounded(mixedL, kSafetyClamp);
        const double finalR = sanitizeBounded(mixedR, kSafetyClamp);

        outPtr0[i] = static_cast<SampleType>(finalL);
        if (outPtr1 != nullptr)
            outPtr1[i] = static_cast<SampleType>(finalR);

        blockOutPeak = std::max(blockOutPeak, std::max(std::abs(finalL), std::abs(finalR)));

        if (++scopeDecimator >= scopeStride)
        {
            scopeDecimator = 0;
            pushScopeSample(static_cast<float>(finalL), static_cast<float>(numChannels > 1 ? finalR : wetR));
        }
    }

    const auto& activeDome = inLoopSelected ? loopDome : preDome;
    uiInputPeak.store(static_cast<float>(blockInPeak), std::memory_order_relaxed);
    uiOutputPeak.store(static_cast<float>(blockOutPeak), std::memory_order_relaxed);
    uiLoopClip.store(static_cast<float>(blockLoopClip), std::memory_order_relaxed);
    uiPhaseLeft.store(static_cast<float>(activeDome[0].phase), std::memory_order_relaxed);
    uiPhaseRight.store(static_cast<float>(activeDome[1].phase), std::memory_order_relaxed);
    uiEffectiveDelayMs.store(static_cast<float>(smoothedDelaySamples * 1000.0 * invSampleRate), std::memory_order_relaxed);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    renderBlock(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    renderBlock(buffer);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = std::make_unique<juce::XmlElement>("heliodome");
    xml->setAttribute("schemaVersion", 1);

    for (auto* p : paramByIndex)
    {
        if (p == nullptr)
            continue;
        const float normVal = p->getValue();
        const float cleanVal = isFiniteBitsFloat(normVal) ? juce::jlimit(0.0f, 1.0f, normVal) : p->getDefaultValue();
        xml->setAttribute(p->paramID, static_cast<double>(cleanVal));
    }

    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0 || sizeInBytes > kMaxStateBytes)
        return;

    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));
    if (xml == nullptr || !xml->hasTagName("heliodome"))
        return;

    for (auto* p : paramByIndex)
    {
        if (p == nullptr || !xml->hasAttribute(p->paramID))
            continue;
        const double rawAttr = xml->getDoubleAttribute(p->paramID, static_cast<double>(p->getDefaultValue()));
        const float safeNorm = isFiniteBits(rawAttr)
            ? juce::jlimit(0.0f, 1.0f, static_cast<float>(rawAttr))
            : p->getDefaultValue();
        p->setValueNotifyingHost(safeNorm);
    }

    activeQuickPatch.store(-1, std::memory_order_relaxed);
}

// ============================================================================
// Custom Observatory Hardware Editor
// ============================================================================

class PluginProcessor::Editor final : public BasePluginEditor
{
public:
    explicit Editor(PluginProcessor& processorRef)
        : BasePluginEditor(processorRef, CustomPanel {}),
          proc(processorRef)
    {
        buildPanelControls();

        patchStrip = std::make_unique<QuickPatchStrip>(proc, hardware());
        addAndMakeVisible(*patchStrip);

        domeScope = std::make_unique<HelioDomeScope>(proc, hardware());
        addAndMakeVisible(*domeScope);

        setSize(kWidth, kHeight);
        syncControlEnablement();
        refreshMeters();
    }

    ~Editor() override
    {
        domeScope.reset();
        patchStrip.reset();
        ledButtons.clear();
    }

    void resized() override
    {
        BasePluginEditor::resized();
        if (patchStrip)
            patchStrip->setBounds(24, 50, kWidth - 48, 30);
        if (domeScope)
            domeScope->setBounds(358, 114, 264, 286);
    }

    void paint(juce::Graphics& g) override
    {
        BasePluginEditor::paint(g);
        auto& ui = hardware();

        // Side anodized bronze-walnut rails + corner screws.
        drawSideRail(g, { 0, kHeaderH, 14, getHeight() - kHeaderH }, true);
        drawSideRail(g, { getWidth() - 14, kHeaderH, 14, getHeight() - kHeaderH }, false);
        for (float sx : { 7.0f, static_cast<float>(getWidth() - 7) })
            for (float sy : { 58.0f, 212.0f, 388.0f, 540.0f })
                drawMachinedScrew(g, sx, sy, 3.8f);

        // Four outer hardware rack modules + central observatory frame.
        drawRackModule(g, ui, "BODE DOME SHIFTER",   24, 104, 310, 236, 146);
        drawRackModule(g, ui, "TAPE MOD & DRIVE",    24, 362, 310, 182, 136);
        drawRackModule(g, ui, "QUADRATURE HELIODOME", 346, 104, 288, 304, 168);
        drawRackModule(g, ui, "LEVEL & DYNAMICS",    346, 428, 288, 116, 136);
        drawRackModule(g, ui, "SPIRAL ECHO & DAMP",  646, 104, 310, 236, 152);
        drawRackModule(g, ui, "STEREO & MASTER",     646, 362, 310, 182, 134);

        // Internal etched module dividers.
        drawEtchedSeam(g, 224, 34, 324);
        drawEtchedSeam(g, 224, 656, 946);
        ui.drawSectionDivider(g, 230, 114, 218);

        // Sub-labels inside Bode Dome Shifter.
        g.setColour(juce::Colour(0xFF9E988B));
        g.setFont(ui.makeBoldFont(9.0f));
        g.drawText("RANGE", 236, 114, 90, 12, juce::Justification::centredLeft, false);
        g.drawText("SIDEBAND MODE", 36, 230, 186, 12, juce::Justification::centredLeft, false);
        g.drawText("ROUTING", 234, 230, 90, 12, juce::Justification::centredLeft, false);

        // Live L/R Physical Shift Readout OLED Pill inside Bode Dome Shifter.
        drawShiftReadoutBadge(g, ui, { 36.0f, 300.0f, 286.0f, 30.0f });

        // Cooling vents & Drive/Width telemetry on lower modules.
        drawVentSlots(g, { 36.0f, 494.0f, 174.0f, 36.0f });
        drawDriveStatus(g, ui, { 220.0f, 494.0f, 102.0f, 36.0f });

        drawVentSlots(g, { 658.0f, 494.0f, 174.0f, 36.0f });
        drawDelayReadoutBadge(g, ui, { 840.0f, 494.0f, 104.0f, 36.0f });

        // Dual Analog VU Meters + Peak Lamp in center lower module.
        ui.drawVUMeter(g, kInVuRect, shownInVu);
        ui.drawVUMeter(g, kOutVuRect, shownOutVu);

        g.setColour(juce::Colour(0xFFBDB7A9));
        g.setFont(ui.makeBoldFont(9.0f));
        g.drawText("INPUT VU",  static_cast<int>(kInVuRect.getX()),  static_cast<int>(kInVuRect.getBottom()) + 2,
                   static_cast<int>(kInVuRect.getWidth()), 12, juce::Justification::centred, false);
        g.drawText("OUTPUT VU", static_cast<int>(kOutVuRect.getX()), static_cast<int>(kOutVuRect.getBottom()) + 2,
                   static_cast<int>(kOutVuRect.getWidth()), 12, juce::Justification::centred, false);

        ui.drawIndicatorLamp(g, { 614.0f, 434.0f, 11.0f, 11.0f },
                             shownOutPeak >= 0.99f, juce::Colour(0xFFE44C35));
    }

protected:
    void refreshMeters() override
    {
        for (auto& b : ledButtons)
            b->syncIfDirty();

        syncControlEnablement();

        if (patchStrip)
            patchStrip->syncSelection();
        if (domeScope)
            domeScope->pullAndAdvance();

        // Smooth mechanical VU ballistics on 30 Hz UI timer (0 VU = -3 dBFS ~ 0.7079).
        const float rawIn = proc.uiInputPeak.load(std::memory_order_relaxed);
        const float rawOut = proc.uiOutputPeak.load(std::memory_order_relaxed);
        const float targetInVu = juce::jlimit(0.0f, 1.0f, rawIn / 1.4125f);
        const float targetOutVu = juce::jlimit(0.0f, 1.0f, rawOut / 1.4125f);

        shownInVu += (targetInVu > shownInVu ? 0.42f : 0.16f) * (targetInVu - shownInVu);
        shownOutVu += (targetOutVu > shownOutVu ? 0.42f : 0.16f) * (targetOutVu - shownOutVu);
        shownOutPeak = std::max(rawOut, shownOutPeak * 0.86f);
        shownDrivePct = proc.pDrive->get();
        shownEffectiveMs = proc.uiEffectiveDelayMs.load(std::memory_order_relaxed);

        repaint(34, 298, 290, 34);
        repaint(218, 492, 108, 40);
        repaint(838, 492, 108, 40);
        repaint(346, 428, 288, 116);
    }

private:
    static constexpr int kWidth = 980;
    static constexpr int kHeight = 560;
    static constexpr int kHeaderH = 42;

    static inline const juce::Rectangle<float> kInVuRect  { 358.0f, 442.0f, 126.0f, 82.0f };
    static inline const juce::Rectangle<float> kOutVuRect { 496.0f, 442.0f, 126.0f, 82.0f };

    class LedRadioControl final : public juce::Component,
                                  private juce::AudioProcessorParameter::Listener
    {
    public:
        LedRadioControl(Editor& ownerEditor, HardwareLookAndFeel& look,
                        juce::AudioProcessorParameter& parameter,
                        const juce::String& labelText, int indexValue, int countValue,
                        juce::Colour ledCol)
            : editorRef(ownerEditor), ui(look), param(parameter), label(labelText),
              choiceIndex(indexValue), totalChoices(std::max(2, countValue)), activeColour(ledCol)
        {
            setRepaintsOnMouseActivity(true);
            param.addListener(this);
        }

        ~LedRadioControl() override
        {
            param.removeListener(this);
        }

        bool isSelected() const noexcept
        {
            return juce::roundToInt(param.getValue() * static_cast<float>(totalChoices - 1)) == choiceIndex;
        }

        void syncIfDirty()
        {
            if (dirty.exchange(false, std::memory_order_acquire))
                repaint();
        }

        void paint(juce::Graphics& g) override
        {
            const auto b = getLocalBounds().toFloat();
            const bool on = isSelected();
            const bool hot = isMouseOverOrDragging();
            const float d = std::min(16.0f, b.getHeight() - 2.0f);
            ui.drawLedButton(g, { 1.0f, (b.getHeight() - d) * 0.5f, d, d }, on, hot, activeColour);

            g.setColour(on ? juce::Colour(0xFFF0ECE1)
                           : (hot ? juce::Colour(0xFFCBC5B8) : juce::Colour(0xFF9C978A)));
            g.setFont(ui.makeMediumFont(9.5f));
            g.drawText(label, b.withTrimmedLeft(d + 5.0f), juce::Justification::centredLeft, false);
        }

        void mouseDown(const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu())
            {
                editorRef.showContextMenuForParameter(param, *this);
                return;
            }
            const float norm = static_cast<float>(choiceIndex) / static_cast<float>(totalChoices - 1);
            param.beginChangeGesture();
            param.setValueNotifyingHost(norm);
            param.endChangeGesture();
            repaint();
        }

    private:
        void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
        void parameterGestureChanged(int, bool) override {}

        Editor& editorRef;
        HardwareLookAndFeel& ui;
        juce::AudioProcessorParameter& param;
        juce::String label;
        int choiceIndex;
        int totalChoices;
        juce::Colour activeColour;
        std::atomic<bool> dirty { false };
    };

    class QuickPatchStrip final : public juce::Component
    {
    public:
        QuickPatchStrip(PluginProcessor& p, HardwareLookAndFeel& look)
            : processor(p), ui(look)
        {
            setRepaintsOnMouseActivity(true);
        }

        void syncSelection()
        {
            const int cur = processor.activeQuickPatch.load(std::memory_order_relaxed);
            if (cur != shownPatch)
            {
                shownPatch = cur;
                repaint();
            }
        }

        void paint(juce::Graphics& g) override
        {
            const auto full = getLocalBounds().toFloat();
            g.setColour(juce::Colour(0xFF141311));
            g.fillRoundedRectangle(full, 4.5f);
            g.setColour(juce::Colour(0xFF47443E).withAlpha(0.55f));
            g.drawRoundedRectangle(full.reduced(0.5f), 4.5f, 1.0f);

            g.setColour(juce::Colour(0xFF8F8A7E));
            g.setFont(ui.makeBoldFont(8.5f));
            g.drawText("STUDIO PATCHES", 10, 0, 92, getHeight(), juce::Justification::centredLeft, false);

            for (int idx = 0; idx < static_cast<int>(kQuickPatches.size()); ++idx)
            {
                const auto r = slotBounds(idx).toFloat();
                const bool active = (shownPatch == idx);
                const bool hot = (hoverIdx == idx);

                if (active)
                {
                    juce::ColourGradient grad(juce::Colour(0xFF3E2D18), r.getCentreX(), r.getY(),
                                              juce::Colour(0xFF261C10), r.getCentreX(), r.getBottom(), false);
                    g.setGradientFill(grad);
                    g.fillRoundedRectangle(r, 3.0f);
                    g.setColour(juce::Colour(0xFFE3A145).withAlpha(0.85f));
                    g.drawRoundedRectangle(r, 3.0f, 1.1f);
                }
                else
                {
                    g.setColour(hot ? juce::Colour(0xFF282622) : juce::Colour(0xFF1D1C19));
                    g.fillRoundedRectangle(r, 3.0f);
                    g.setColour(juce::Colour(0xFF3A3833));
                    g.drawRoundedRectangle(r, 3.0f, 0.8f);
                }

                g.setColour(active ? juce::Colour(0xFFF5D08A)
                                   : (hot ? juce::Colour(0xFFDAD4C7) : juce::Colour(0xFFA5A093)));
                g.setFont(ui.makeBoldFont(8.8f));
                g.drawText(kQuickPatches[static_cast<size_t>(idx)].title, r.reduced(3.0f, 0.0f),
                           juce::Justification::centred, true);
            }
        }

        void mouseMove(const juce::MouseEvent& e) override
        {
            const int hit = hitSlot(e.getPosition());
            if (hit != hoverIdx)
            {
                hoverIdx = hit;
                setMouseCursor(hit >= 0 ? juce::MouseCursor::PointingHandCursor
                                        : juce::MouseCursor::NormalCursor);
                repaint();
            }
        }

        void mouseExit(const juce::MouseEvent&) override
        {
            if (hoverIdx != -1)
            {
                hoverIdx = -1;
                setMouseCursor(juce::MouseCursor::NormalCursor);
                repaint();
            }
        }

        void mouseDown(const juce::MouseEvent& e) override
        {
            const int hit = hitSlot(e.getPosition());
            if (hit >= 0)
                applyPatch(hit);
        }

    private:
        juce::Rectangle<int> slotBounds(int idx) const noexcept
        {
            const int leftX = 106;
            const int availW = getWidth() - leftX - 6;
            const int gap = 4;
            const int count = static_cast<int>(kQuickPatches.size());
            const int slotW = (availW - gap * (count - 1)) / count;
            return { leftX + idx * (slotW + gap), 4, slotW, getHeight() - 8 };
        }

        int hitSlot(juce::Point<int> pt) const noexcept
        {
            for (int i = 0; i < static_cast<int>(kQuickPatches.size()); ++i)
                if (slotBounds(i).contains(pt))
                    return i;
            return -1;
        }

        static void setFloat(juce::AudioParameterFloat* p, float rawVal)
        {
            if (p == nullptr) return;
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->convertTo0to1(rawVal));
            p->endChangeGesture();
        }

        static void setChoice(juce::AudioParameterChoice* p, int idx)
        {
            if (p == nullptr) return;
            const int n = std::max(2, static_cast<int>(p->choices.size()));
            p->beginChangeGesture();
            p->setValueNotifyingHost(static_cast<float>(std::clamp(idx, 0, n - 1)) / static_cast<float>(n - 1));
            p->endChangeGesture();
        }

        static void setBool(juce::AudioParameterBool* p, bool on)
        {
            if (p == nullptr) return;
            p->beginChangeGesture();
            p->setValueNotifyingHost(on ? 1.0f : 0.0f);
            p->endChangeGesture();
        }

        void applyPatch(int idx)
        {
            const auto& patch = kQuickPatches[static_cast<size_t>(idx)];
            setFloat(processor.pShift, patch.shiftPct);
            setChoice(processor.pShiftRange, patch.rangeIdx);
            setChoice(processor.pSideband, patch.sidebandIdx);
            setFloat(processor.pDetune, patch.detuneHz);
            setChoice(processor.pRouting, patch.routingIdx);
            setFloat(processor.pDelayTime, patch.delayMs);
            setBool(processor.pTempoSync, patch.syncOn);
            setChoice(processor.pSyncDiv, patch.syncDivIdx);
            setFloat(processor.pFeedback, patch.feedbackPct);
            setBool(processor.pPingPong, patch.pingPongOn);
            setFloat(processor.pModRate, patch.modRateHz);
            setFloat(processor.pModDepth, patch.modDepthPct);
            setFloat(processor.pDrive, patch.drivePct);
            setFloat(processor.pHpf, patch.hpfHz);
            setFloat(processor.pLpf, patch.lpfHz);
            setFloat(processor.pWidth, patch.widthPct);
            setFloat(processor.pMix, patch.mixPct);
            setFloat(processor.pOutput, patch.outputDb);

            processor.activeQuickPatch.store(idx, std::memory_order_relaxed);
            shownPatch = idx;
            repaint();
        }

        PluginProcessor& processor;
        HardwareLookAndFeel& ui;
        int hoverIdx = -1;
        int shownPatch = 0;
    };

    class HelioDomeScope final : public juce::Component
    {
    public:
        HelioDomeScope(PluginProcessor& p, HardwareLookAndFeel& look)
            : processor(p), ui(look)
        {
            setInterceptsMouseClicks(false, false);
        }

        void pullAndAdvance()
        {
            std::array<ScopeFrame, 256> incoming {};
            const int got = processor.pullScopeFrames(incoming.data(), static_cast<int>(incoming.size()));
            for (int i = 0; i < got; ++i)
            {
                history[writeHead] = incoming[static_cast<size_t>(i)];
                writeHead = (writeHead + 1) % kTrailLen;
                filledCount = std::min(kTrailLen, filledCount + 1);
            }

            phaseL = processor.uiPhaseLeft.load(std::memory_order_relaxed);
            phaseR = processor.uiPhaseRight.load(std::memory_order_relaxed);
            loopClip = processor.uiLoopClip.load(std::memory_order_relaxed);
            repaint();
        }

        void paint(juce::Graphics& g) override
        {
            const auto bounds = getLocalBounds().toFloat();
            const float domeDiameter = 224.0f;
            const juce::Rectangle<float> domeRect(
                (bounds.getWidth() - domeDiameter) * 0.5f, 4.0f, domeDiameter, domeDiameter);
            const auto centre = domeRect.getCentre();
            const float radius = domeDiameter * 0.5f - 6.0f;

            // Machined outer bezel ring.
            juce::ColourGradient bezelGrad(juce::Colour(0xFF47443D), centre.x, domeRect.getY(),
                                           juce::Colour(0xFF141310), centre.x, domeRect.getBottom(), false);
            g.setGradientFill(bezelGrad);
            g.fillEllipse(domeRect);
            g.setColour(juce::Colour(0xFF0A0908));
            g.drawEllipse(domeRect, 1.5f);

            // Deep obsidian phosphor CRT glass interior.
            const auto glassRect = domeRect.reduced(5.5f);
            juce::ColourGradient crtBg(juce::Colour(0xFF18201E), centre.x, centre.y,
                                       juce::Colour(0xFF090B0A), centre.x, glassRect.getY(), true);
            g.setGradientFill(crtBg);
            g.fillEllipse(glassRect);

            // Polar graticule rings (-6 dB, -12 dB, -18 dB) & quadrature axes.
            g.setColour(juce::Colour(0xFF3E5852).withAlpha(0.36f));
            for (float frac : { 0.33f, 0.66f, 0.92f })
                g.drawEllipse(centre.x - radius * frac, centre.y - radius * frac,
                              radius * frac * 2.0f, radius * frac * 2.0f, 0.8f);

            g.drawLine(centre.x - radius, centre.y, centre.x + radius, centre.y, 0.8f);
            g.drawLine(centre.x, centre.y - radius, centre.x, centre.y + radius, 0.8f);

            // Diagonal L/R 45-degree stereo axes.
            const float diag = radius * 0.70710678f;
            g.setColour(juce::Colour(0xFF3E5852).withAlpha(0.20f));
            g.drawLine(centre.x - diag, centre.y - diag, centre.x + diag, centre.y + diag, 0.7f);
            g.drawLine(centre.x - diag, centre.y + diag, centre.x + diag, centre.y - diag, 0.7f);

            // Degree ticks around perimeter.
            g.setColour(juce::Colour(0xFF7B938B).withAlpha(0.45f));
            for (int deg = 0; deg < 360; deg += 15)
            {
                const float rad = juce::degreesToRadians(static_cast<float>(deg));
                const float inner = (deg % 45 == 0) ? (radius - 6.5f) : (radius - 3.5f);
                g.drawLine(centre.x + std::cos(rad) * inner, centre.y + std::sin(rad) * inner,
                           centre.x + std::cos(rad) * radius, centre.y + std::sin(rad) * radius,
                           (deg % 90 == 0) ? 1.2f : 0.7f);
            }

            // Counter-rotating Left (Amber) and Right (Teal-Cyan) Bode quadrature phase vectors.
            const float angL = static_cast<float>(kTwoPi) * phaseL - juce::MathConstants<float>::halfPi;
            const float angR = static_cast<float>(kTwoPi) * phaseR - juce::MathConstants<float>::halfPi;
            const float orbitR = radius * 0.86f;

            auto drawPhaseVector = [&](float ang, juce::Colour col, float rScale)
            {
                const float rr = orbitR * rScale;
                const juce::Point<float> tip(centre.x + std::cos(ang) * rr, centre.y + std::sin(ang) * rr);
                g.setColour(col.withAlpha(0.22f));
                g.drawLine(centre.x, centre.y, tip.x, tip.y, 3.2f);
                g.setColour(col.withAlpha(0.85f));
                g.drawLine(centre.x, centre.y, tip.x, tip.y, 1.3f);
                g.fillEllipse(tip.x - 3.2f, tip.y - 3.2f, 6.4f, 6.4f);
            };
            drawPhaseVector(angR, juce::Colour(0xFF4EC5C1), 0.94f);
            drawPhaseVector(angL, juce::Colour(0xFFE5A244), 1.00f);

            // Live stereo Lissajous / quadrature phosphor trace (M/S rotated 45 deg).
            if (filledCount > 2)
            {
                juce::Path trace;
                const float scale = radius * 0.80f;
                for (size_t k = 0; k < filledCount; ++k)
                {
                    const size_t idx = (writeHead + kTrailLen - filledCount + k) % kTrailLen;
                    const float l = juce::jlimit(-1.25f, 1.25f, history[idx].left);
                    const float r = juce::jlimit(-1.25f, 1.25f, history[idx].right);
                    const float x = (l - r) * 0.70710678f;
                    const float y = -(l + r) * 0.70710678f;
                    const juce::Point<float> pt(
                        centre.x + juce::jlimit(-radius * 0.92f, radius * 0.92f, x * scale),
                        centre.y + juce::jlimit(-radius * 0.92f, radius * 0.92f, y * scale));
                    if (k == 0)
                        trace.startNewSubPath(pt);
                    else
                        trace.lineTo(pt);
                }

                g.setColour(juce::Colour(0xFF4EC5C1).withAlpha(0.20f));
                g.strokePath(trace, juce::PathStrokeType(3.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                g.setColour(juce::Colour(0xFFF3B359).withAlpha(0.88f));
                g.strokePath(trace, juce::PathStrokeType(1.35f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }

            // Engraved dome axis callouts.
            g.setColour(juce::Colour(0xFFA8B9B2).withAlpha(0.75f));
            g.setFont(ui.makeBoldFont(8.5f));
            g.drawText("I · 0°", static_cast<int>(centre.x - 24.0f), static_cast<int>(glassRect.getY() + 6.0f),
                       48, 11, juce::Justification::centred, false);
            g.drawText("LSB", static_cast<int>(glassRect.getX() + 9.0f), static_cast<int>(centre.y - 14.0f),
                       28, 11, juce::Justification::centredLeft, false);
            g.drawText("USB", static_cast<int>(glassRect.getRight() - 37.0f), static_cast<int>(centre.y - 14.0f),
                       28, 11, juce::Justification::centredRight, false);

            // Specular glass highlight arc.
            juce::Path glare;
            glare.addArc(glassRect.getX() + 8.0f, glassRect.getY() + 6.0f,
                         glassRect.getWidth() - 16.0f, glassRect.getHeight() - 16.0f,
                         -0.85f, 0.85f, true);
            g.setColour(juce::Colours::white.withAlpha(0.07f));
            g.strokePath(glare, juce::PathStrokeType(2.2f));

            // Bottom telemetry status bar below the circular dome.
            const juce::Rectangle<float> statusBox(6.0f, bounds.getHeight() - 46.0f, bounds.getWidth() - 12.0f, 40.0f);
            g.setColour(juce::Colour(0xFF141311));
            g.fillRoundedRectangle(statusBox, 4.0f);
            g.setColour(juce::Colour(0xFF47443E).withAlpha(0.55f));
            g.drawRoundedRectangle(statusBox, 4.0f, 0.9f);

            static const char* sbNames[] { "UPPER (+Hz)", "LOWER (-Hz)", "DUAL L/R", "RING DSB" };
            const int sbIdx = std::clamp(processor.pSideband->getIndex(), 0, 3);
            const bool inLoop = (processor.pRouting->getIndex() == 0);

            g.setColour(juce::Colour(0xFFE5A244));
            g.setFont(ui.makeBoldFont(9.5f));
            g.drawText(inLoop ? "SPIRAL IN-LOOP" : "FIXED PRE-ECHO",
                       static_cast<int>(statusBox.getX() + 10.0f), static_cast<int>(statusBox.getY() + 5.0f),
                       130, 14, juce::Justification::centredLeft, false);

            g.setColour(juce::Colour(0xFF4EC5C1));
            g.setFont(ui.makeMediumFont(9.0f));
            g.drawText(sbNames[sbIdx],
                       static_cast<int>(statusBox.getX() + 10.0f), static_cast<int>(statusBox.getY() + 20.0f),
                       130, 14, juce::Justification::centredLeft, false);

            g.setColour(juce::Colour(0xFF9F9A8E));
            g.setFont(ui.makeBoldFont(8.5f));
            g.drawText("LOOP SAT",
                       static_cast<int>(statusBox.getRight() - 88.0f), static_cast<int>(statusBox.getY() + 13.0f),
                       58, 14, juce::Justification::centredRight, false);
            ui.drawIndicatorLamp(g, { statusBox.getRight() - 24.0f, statusBox.getY() + 14.0f, 12.0f, 12.0f },
                                 loopClip > 0.005f, juce::Colour(0xFFE5A244));
        }

    private:
        static constexpr size_t kTrailLen = 320;
        PluginProcessor& processor;
        HardwareLookAndFeel& ui;
        std::array<ScopeFrame, kTrailLen> history {};
        size_t writeHead = 0;
        size_t filledCount = 0;
        float phaseL = 0.0f;
        float phaseR = 0.0f;
        float loopClip = 0.0f;
    };

    void addLedOption(juce::AudioProcessorParameter* param, const char* label, int idx, int total,
                      juce::Rectangle<int> bounds, juce::Colour col = juce::Colour(0xFFE5A244))
    {
        if (param == nullptr)
            return;
        auto btn = std::make_unique<LedRadioControl>(*this, hardware(), *param, label, idx, total, col);
        btn->setBounds(bounds);
        addAndMakeVisible(*btn);
        ledButtons.push_back(std::move(btn));
    }

    void buildPanelControls()
    {
        // Module 1: Bode Dome Shifter
        placeControl(*proc.pShift,  "SHIFT",  { 34,  114, 98, 102 }, Knob::PointerIvory);
        placeControl(*proc.pDetune, "DETUNE", { 138, 120, 88,  96 }, Knob::PointerBlue);

        addLedOption(proc.pShiftRange, "FINE 5 Hz", 0, 3, { 236, 130, 90, 24 }, juce::Colour(0xFF4EC5C1));
        addLedOption(proc.pShiftRange, "MID 200",   1, 3, { 236, 158, 90, 24 }, juce::Colour(0xFFE5A244));
        addLedOption(proc.pShiftRange, "WIDE 2k",   2, 3, { 236, 186, 90, 24 }, juce::Colour(0xFFE44C35));

        addLedOption(proc.pSideband, "UPPER", 0, 4, { 36,  246, 90, 22 }, juce::Colour(0xFFE5A244));
        addLedOption(proc.pSideband, "LOWER", 1, 4, { 132, 246, 90, 22 }, juce::Colour(0xFF4EC5C1));
        addLedOption(proc.pSideband, "DUAL",  2, 4, { 36,  271, 90, 22 }, juce::Colour(0xFFE5A244));
        addLedOption(proc.pSideband, "RING",  3, 4, { 132, 271, 90, 22 }, juce::Colour(0xFFE44C35));

        addLedOption(proc.pRouting, "IN-LOOP",  0, 2, { 234, 246, 92, 22 }, juce::Colour(0xFFE5A244));
        addLedOption(proc.pRouting, "PRE-ECHO", 1, 2, { 234, 271, 92, 22 }, juce::Colour(0xFF4EC5C1));

        // Module 2: Tape Mod & Drive
        placeControl(*proc.pModRate,  "MOD RATE",  { 34,  380, 94, 98 }, Knob::Standard);
        placeControl(*proc.pModDepth, "MOD DEPTH", { 132, 380, 94, 98 }, Knob::PointerBlue);
        placeControl(*proc.pDrive,    "DRIVE",     { 230, 380, 94, 98 }, Knob::PointerBrown);

        // Module 3: Spiral Echo & Damping
        placeControl(*proc.pDelayTime, "TIME",     { 656, 114, 94, 102 }, Knob::FlutedSilver);
        placeControl(*proc.pSyncDiv,   "DIVISION", { 754, 120, 88,  96 }, Knob::PointerIvory);
        placeControl(*proc.pFeedback,  "FEEDBACK", { 846, 114, 98, 102 }, Knob::SilverRed);

        const SwitchSpec syncSpec { "tempo_sync", Type::Toggle, Finish::Graphite };
        const SwitchSpec pingSpec { "ping_pong",  Type::Latch,  Finish::Ochre };
        placeControl(*proc.pTempoSync, "SYNC",      { 656, 232, 66, 96 }, Knob::Standard, &syncSpec);
        placeControl(*proc.pPingPong,  "PING-PONG", { 724, 232, 72, 96 }, Knob::Standard, &pingSpec);
        placeControl(*proc.pHpf,       "HPF",       { 798, 232, 72, 96 }, Knob::Standard);
        placeControl(*proc.pLpf,       "LPF",       { 872, 232, 74, 96 }, Knob::Standard);

        // Module 4: Stereo & Master
        placeControl(*proc.pWidth,  "WIDTH",  { 656, 380, 94, 98 }, Knob::PointerBlue);
        placeControl(*proc.pMix,    "MIX",    { 754, 380, 94, 98 }, Knob::PointerIvory);
        placeControl(*proc.pOutput, "OUTPUT", { 852, 380, 94, 98 }, Knob::FlutedSilver);
    }

    void syncControlEnablement()
    {
        const bool synced = proc.pTempoSync->get();
        if (synced != lastSyncState)
        {
            lastSyncState = synced;
            setControlEnabled(*proc.pDelayTime, !synced, 0.35f);
            setControlEnabled(*proc.pSyncDiv, synced, 0.35f);
        }
    }

    static void drawSideRail(juce::Graphics& g, juce::Rectangle<int> area, bool leftSide)
    {
        const auto f = area.toFloat();
        juce::ColourGradient rail(
            leftSide ? juce::Colour(0xFF4A3623) : juce::Colour(0xFF2B1F14), f.getX(), f.getY(),
            leftSide ? juce::Colour(0xFF2B1F14) : juce::Colour(0xFF4A3623), f.getRight(), f.getY(), false);
        g.setGradientFill(rail);
        g.fillRect(f);
        g.setColour(juce::Colour(0xFF0E0C0A));
        g.drawVerticalLine(leftSide ? area.getRight() - 1 : area.getX(), f.getY(), f.getBottom());
    }

    static void drawMachinedScrew(juce::Graphics& g, float cx, float cy, float r)
    {
        g.setColour(juce::Colour(0xFF100F0D));
        g.fillEllipse(cx - r - 1.0f, cy - r - 1.0f, (r + 1.0f) * 2.0f, (r + 1.0f) * 2.0f);
        juce::ColourGradient head(juce::Colour(0xFF77736A), cx - r, cy - r,
                                  juce::Colour(0xFF34322E), cx + r, cy + r, false);
        g.setGradientFill(head);
        g.fillEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);
        g.setColour(juce::Colour(0xFF1B1A17));
        g.drawLine(cx - r * 0.65f, cy - r * 0.35f, cx + r * 0.65f, cy + r * 0.35f, 1.2f);
    }

    static void drawRackModule(juce::Graphics& g, HardwareLookAndFeel& ui,
                               const char* title, int x, int bodyY, int w, int bodyH, int tabW)
    {
        const juce::Rectangle<float> body(static_cast<float>(x), static_cast<float>(bodyY),
                                          static_cast<float>(w), static_cast<float>(bodyH));
        g.setColour(juce::Colour(0xFF262521).withAlpha(0.78f));
        g.fillRoundedRectangle(body, 5.0f);
        g.setColour(juce::Colour(0xFF131210).withAlpha(0.95f));
        g.drawRoundedRectangle(body, 5.0f, 1.3f);
        g.setColour(juce::Colour(0xFF514E47).withAlpha(0.42f));
        g.drawRoundedRectangle(body.translated(0.8f, 0.8f), 5.0f, 0.7f);

        juce::Path tab;
        const float fx = static_cast<float>(x + 10);
        const float fy = static_cast<float>(bodyY);
        const float fw = static_cast<float>(tabW);
        tab.startNewSubPath(fx - 4.0f, fy);
        tab.lineTo(fx, fy - 14.0f);
        tab.quadraticTo(fx + 2.0f, fy - 18.0f, fx + 6.0f, fy - 18.0f);
        tab.lineTo(fx + fw - 6.0f, fy - 18.0f);
        tab.quadraticTo(fx + fw - 2.0f, fy - 18.0f, fx + fw, fy - 14.0f);
        tab.lineTo(fx + fw + 5.0f, fy);
        tab.closeSubPath();

        g.setColour(juce::Colour(0xFF35332E).withAlpha(0.90f));
        g.fillPath(tab);
        g.setColour(juce::Colour(0xFF131210));
        g.strokePath(tab, juce::PathStrokeType(1.2f));
        g.setColour(juce::Colour(0xFFE5DFD3));
        g.setFont(ui.makeBoldFont(10.0f));
        g.drawText(title, x + 16, bodyY - 17, tabW - 10, 16, juce::Justification::centredLeft, false);
    }

    static void drawEtchedSeam(juce::Graphics& g, int y, int x1, int x2)
    {
        g.setColour(juce::Colour(0xFF141311).withAlpha(0.9f));
        g.drawHorizontalLine(y, static_cast<float>(x1), static_cast<float>(x2));
        g.setColour(juce::Colour(0xFF524F48).withAlpha(0.38f));
        g.drawHorizontalLine(y + 1, static_cast<float>(x1), static_cast<float>(x2));
    }

    static void drawVentSlots(juce::Graphics& g, juce::Rectangle<float> area)
    {
        const int slots = 6;
        const float gap = area.getHeight() / static_cast<float>(slots);
        for (int i = 0; i < slots; ++i)
        {
            const juce::Rectangle<float> slot(area.getX(), area.getY() + static_cast<float>(i) * gap + 1.5f,
                                              area.getWidth(), 2.8f);
            g.setColour(juce::Colour(0xFF11100E));
            g.fillRoundedRectangle(slot, 1.4f);
            g.setColour(juce::Colour(0xFF47443D).withAlpha(0.35f));
            g.drawHorizontalLine(static_cast<int>(slot.getBottom()), slot.getX() + 1.0f, slot.getRight() - 1.0f);
        }
    }

    void drawShiftReadoutBadge(juce::Graphics& g, HardwareLookAndFeel& ui, juce::Rectangle<float> r) const
    {
        g.setColour(juce::Colour(0xFF141311));
        g.fillRoundedRectangle(r, 4.0f);
        g.setColour(juce::Colour(0xFF47443E).withAlpha(0.55f));
        g.drawRoundedRectangle(r, 4.0f, 0.9f);

        const int rIdx = std::clamp(proc.pShiftRange->getIndex(), 0, 2);
        const double baseHz = static_cast<double>(proc.pShift->get()) * 0.01 * kRangeFullScaleHz[static_cast<size_t>(rIdx)];
        const double detHz = static_cast<double>(proc.pDetune->get());
        const int sbIdx = std::clamp(proc.pSideband->getIndex(), 0, 3);

        const double effL = (sbIdx == 1 ? -1.0 : 1.0) * (baseHz + detHz);
        const double effR = (sbIdx == 1 || sbIdx == 2 ? -1.0 : 1.0) * (baseHz - detHz);

        auto fmtHz = [](double hz)
        {
            const int digits = std::abs(hz) < 10.0 ? 2 : (std::abs(hz) < 100.0 ? 1 : 0);
            if ( std::abs(hz) < 0.005 )
                return juce::String("0.00 Hz");
            return (hz > 0.0 ? "+" : "") + juce::String(hz, digits) + " Hz";
        };

        g.setFont(ui.makeBoldFont(10.0f));
        g.setColour(juce::Colour(0xFFE5A244));
        g.drawText("L  " + fmtHz(effL),
                   static_cast<int>(r.getX() + 10.0f), static_cast<int>(r.getY()),
                   static_cast<int>(r.getWidth() * 0.48f), static_cast<int>(r.getHeight()),
                   juce::Justification::centredLeft, false);

        g.setColour(juce::Colour(0xFF4EC5C1));
        g.drawText("R  " + fmtHz(effR),
                   static_cast<int>(r.getCentreX()), static_cast<int>(r.getY()),
                   static_cast<int>(r.getWidth() * 0.48f - 10.0f), static_cast<int>(r.getHeight()),
                   juce::Justification::centredRight, false);
    }

    void drawDriveStatus(juce::Graphics& g, HardwareLookAndFeel& ui, juce::Rectangle<float> r) const
    {
        g.setColour(juce::Colour(0xFF141311));
        g.fillRoundedRectangle(r, 4.0f);
        g.setColour(juce::Colour(0xFF47443E).withAlpha(0.55f));
        g.drawRoundedRectangle(r, 4.0f, 0.9f);

        const float preDb = 20.0f * std::log10(1.0f + 3.0f * (shownDrivePct * 0.01f));
        g.setColour(juce::Colour(0xFF9F9A8E));
        g.setFont(ui.makeBoldFont(8.2f));
        g.drawText("WARMTH", static_cast<int>(r.getX() + 8.0f), static_cast<int>(r.getY() + 4.0f),
                   64, 12, juce::Justification::centredLeft, false);
        g.setColour(shownDrivePct > 0.05f ? juce::Colour(0xFFE5A244) : juce::Colour(0xFF7D786E));
        g.setFont(ui.makeMediumFont(9.5f));
        g.drawText(shownDrivePct <= 0.01f ? "LINEAR" : ("+" + juce::String(preDb, 1) + " dB"),
                   static_cast<int>(r.getX() + 8.0f), static_cast<int>(r.getY() + 17.0f),
                   72, 14, juce::Justification::centredLeft, false);
        ui.drawIndicatorLamp(g, { r.getRight() - 20.0f, r.getCentreY() - 6.0f, 12.0f, 12.0f },
                             shownDrivePct > 1.0f, juce::Colour(0xFFE5A244));
    }

    void drawDelayReadoutBadge(juce::Graphics& g, HardwareLookAndFeel& ui, juce::Rectangle<float> r) const
    {
        g.setColour(juce::Colour(0xFF141311));
        g.fillRoundedRectangle(r, 4.0f);
        g.setColour(juce::Colour(0xFF47443E).withAlpha(0.55f));
        g.drawRoundedRectangle(r, 4.0f, 0.9f);

        g.setColour(juce::Colour(0xFF9F9A8E));
        g.setFont(ui.makeBoldFont(8.2f));
        g.drawText("ACTIVE TAP", static_cast<int>(r.getX() + 8.0f), static_cast<int>(r.getY() + 4.0f),
                   88, 12, juce::Justification::centredLeft, false);

        g.setColour(juce::Colour(0xFF4EC5C1));
        g.setFont(ui.makeBoldFont(10.0f));
        const juce::String msText = (shownEffectiveMs >= 1000.0f)
            ? (juce::String(shownEffectiveMs * 0.001f, 2) + " s")
            : (juce::String(shownEffectiveMs, 1) + " ms");
        g.drawText(msText, static_cast<int>(r.getX() + 8.0f), static_cast<int>(r.getY() + 17.0f),
                   88, 14, juce::Justification::centredLeft, false);
    }

    PluginProcessor& proc;
    std::vector<std::unique_ptr<LedRadioControl>> ledButtons;
    std::unique_ptr<QuickPatchStrip> patchStrip;
    std::unique_ptr<HelioDomeScope> domeScope;

    bool lastSyncState = true;
    float shownInVu = 0.0f;
    float shownOutVu = 0.0f;
    float shownOutPeak = 0.0f;
    float shownDrivePct = 10.0f;
    float shownEffectiveMs = 320.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Editor)
};

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new Editor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
