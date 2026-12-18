#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <memory>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kMaxZeroCrossSeconds = 0.025;
constexpr double kInvSqrt8 = 0.35355339059327376220;

const juce::StringArray kWaveChoices { "Sine", "Tri", "Saw", "Pulse", "Super" };
const juce::StringArray kModRatioChoices { "0.25x", "0.5x", "1x", "1.41x", "1.5x", "2x", "2.76x", "3x", "4x", "7x" };
constexpr std::array<double, 10> kModRatioVals { 0.25, 0.5, 1.0, 1.41421356, 1.5, 2.0, 2.756, 3.0, 4.0, 7.0 };

const juce::StringArray kTimbreChoices { "Fold", "Tape", "Tube", "Clip", "Bit" };
const juce::StringArray kFilterChoices { "Ladder", "Cascade", "SVF LP", "SVF BP", "SVF HP" };
const juce::StringArray kLpgChoices { "Combo", "LPF", "VCA" };
const juce::StringArray kLfoChoices { "Sine", "Tri", "Saw", "Square", "S&H" };
const juce::StringArray kModSrcChoices { "Off", "Env2", "LFO", "Uncert", "RndNote", "Vel", "ModWhl", "KeyTrk" };
const juce::StringArray kStepRateChoices { "1/2", "1/4", "1/8", "1/16", "1/32", "1/64" };

const juce::StringArray kDelayTacts {
    "1/2D", "1/2", "1/2T",
    "1/4D", "1/4", "1/4T",
    "1/8D", "1/8", "1/8T",
    "1/16D", "1/16", "1/16T",
    "1/32D", "1/32", "1/32T",
    "1/64D", "1/64", "1/64T"
};
constexpr std::array<double, 18> kDelayBeats {
    3.0, 2.0, 4.0 / 3.0,
    1.5, 1.0, 2.0 / 3.0,
    0.75, 0.5, 1.0 / 3.0,
    0.375, 0.25, 1.0 / 6.0,
    0.1875, 0.125, 1.0 / 12.0,
    0.09375, 0.0625, 1.0 / 24.0
};

// Prime lengths at 44.1 kHz (adapted from DeepVerb)
constexpr std::array<double, 4> kDiffLengths { 149.0, 223.0, 379.0, 563.0 };
constexpr std::array<double, 8> kFdnLengths { 1310.0, 1523.0, 1759.0, 2017.0, 2293.0, 2579.0, 2879.0, 3191.0 };
constexpr std::array<double, 8> kRevLfoRates { 0.27, 0.37, 0.43, 0.53, 0.61, 0.71, 0.79, 0.89 };

bool finiteValue(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

bool crossedZero(double previous, double current) noexcept
{
    return current == 0.0 || previous == 0.0 || ((previous < 0.0) != (current < 0.0));
}

double wrap01(double p) noexcept
{
    p -= std::floor(p);
    return p < 0.0 ? p + 1.0 : p;
}

uint32_t xorshift32(uint32_t& state) noexcept
{
    if (state == 0u) state = 0x9e3779b9u;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

double nextBipolar(uint32_t& state) noexcept
{
    return static_cast<double>(xorshift32(state)) * (2.0 / 4294967296.0) - 1.0;
}

double polyBlep(double t, double dt) noexcept
{
    if (dt <= 0.0 || dt >= 0.5) return 0.0;
    if (t < dt) { const double x = t / dt; return x + x - x * x - 1.0; }
    if (t > 1.0 - dt) { const double x = (t - 1.0) / dt; return x * x + x + x + 1.0; }
    return 0.0;
}

double evalWave(int wave, double phase, double step, double shape) noexcept
{
    const double t = wrap01(phase);
    switch (wave)
    {
        case 0: // Sine with gentle harmonic tilt
            return std::sin(kTwoPi * t + shape * 0.45 * std::sin(kTwoPi * t));
        case 1: // Variable-slope Triangle
        {
            const double split = juce::jlimit(0.08, 0.92, 0.5 + (shape - 0.5) * 0.8);
            return t < split ? (2.0 * t / split - 1.0) : (1.0 - 2.0 * (t - split) / (1.0 - split));
        }
        case 2: // PolyBLEP Sawtooth
        {
            double s = 2.0 * t - 1.0 - polyBlep(t, step);
            if (shape > 0.01)
            {
                const double t2 = wrap01(t + 0.5 * shape);
                s = 0.72 * s + 0.28 * (2.0 * t2 - 1.0 - polyBlep(t2, step));
            }
            return s;
        }
        case 3: // PolyBLEP Pulse with PWM
        default:
        {
            const double pw = juce::jlimit(0.08, 0.92, 0.1 + shape * 0.8);
            double s = t < pw ? 1.0 : -1.0;
            s += polyBlep(t, step);
            s -= polyBlep(wrap01(t - pw + 1.0), step);
            return s;
        }
    }
}

double readLinear(const double* buf, int size, int writeIdx, double delaySamples) noexcept
{
    if (size < 4 || buf == nullptr) return 0.0;
    const double maxD = static_cast<double>(size - 2);
    const double d = juce::jlimit(1.0, maxD, delaySamples);
    double r = static_cast<double>(writeIdx) - d;
    if (r < 0.0) r += static_cast<double>(size);
    if (r >= static_cast<double>(size)) r -= static_cast<double>(size);
    const int i0 = juce::jlimit(0, size - 1, static_cast<int>(r));
    const int i1 = (i0 + 1 == size) ? 0 : (i0 + 1);
    const double frac = juce::jlimit(0.0, 1.0, r - static_cast<double>(i0));
    const double y = buf[i0] + frac * (buf[i1] - buf[i0]);
    return finiteValue(y) && std::abs(y) >= 1.0e-24 ? y : 0.0;
}

double stepSpeed(double dt, double ms) noexcept
{
    return 1.0 - std::exp(-6907.755279 * dt / ms);
}

template <typename T>
T ditherOut(double x, uint32_t& seed) noexcept
{
    if (!finiteValue(x) || std::abs(x) < 1.0e-24) return T{};
    int exp = 0;
    std::frexp(x, &exp);
    const double n = (static_cast<double>(xorshift32(seed)) - 2147483648.0) * (sizeof(T) == 4 ? 5.5e-36 : 1.1e-44);
    return static_cast<T>(juce::jlimit(-0.98, 0.98, x + std::ldexp(n, exp + 62)));
}
} // namespace

double PluginProcessor::Env::process(double dt, double aSec, double dSec, double sLevel, double rSec, bool loopAD) noexcept
{
    switch (stage)
    {
        case EnvStage::Idle:
            return 0.0;
        case EnvStage::Attack:
        {
            const double rate = dt / std::max(0.001, aSec);
            level += rate;
            if (level >= 1.0)
            {
                level = 1.0;
                stage = EnvStage::Decay;
            }
            return level;
        }
        case EnvStage::Decay:
        {
            const double target = loopAD ? 0.0 : sLevel;
            const double k = 1.0 - std::exp(-4.60517 * dt / std::max(0.002, dSec));
            level += (target - level) * k;
            if (loopAD && level <= 0.004)
            {
                level = 0.0;
                stage = EnvStage::Attack;
            }
            else if (!loopAD && std::abs(level - sLevel) < 1.0e-4)
            {
                level = sLevel;
                stage = EnvStage::Sustain;
            }
            return level;
        }
        case EnvStage::Sustain:
            if (loopAD) { stage = EnvStage::Decay; return level; }
            level = sLevel;
            return level;
        case EnvStage::Release:
        {
            const double k = 1.0 - std::exp(-4.60517 * dt / std::max(0.002, rSec));
            level -= level * k;
            if (level < 1.0e-4) { level = 0.0; stage = EnvStage::Idle; }
            return level;
        }
    }
    return 0.0;
}

double PluginProcessor::TimbreStage::process(double x, int mode, double drive, double bias, double dcCoef, double sr) noexcept
{
    if (drive <= 0.0005 && std::abs(bias) <= 0.0005)
        return x;

    double shaped = x;
    switch (mode)
    {
        case 0: // West-Coast Buchla-style wavefolder
        {
            const double gain = 1.0 + drive * 11.0;
            const double v = x * gain + bias * 2.0;
            shaped = std::sin(v);
            break;
        }
        case 1: // Warm magnetic tape saturation
        {
            const double v = x * (1.0 + drive * 3.8) + bias * 0.65;
            shaped = std::tanh(v) + 0.14 * drive * (v * v / (1.0 + v * v));
            break;
        }
        case 2: // Asymmetric Class-A triode tube
        {
            const double v = x * (1.1 + drive * 4.5) + bias * 0.75;
            shaped = v >= 0.0 ? (v / (1.0 + 0.45 * v))
                              : (-0.55 * (1.0 - std::exp(std::max(-10.0, v * 1.45 / 0.55))));
            break;
        }
        case 3: // Diode soft/hard clip
        {
            const double v = juce::jlimit(-1.41421356, 1.41421356, x * (1.0 + drive * 9.0) + bias * 0.8);
            shaped = v - (v * v * v) * (1.0 / 6.0);
            break;
        }
        default: // Bit / sample-rate crush
        {
            const double stepSamples = 1.0 + drive * drive * 32.0 * (sr / 44100.0);
            holdCnt += 1.0;
            if (holdCnt >= stepSamples)
            {
                holdCnt -= stepSamples;
                const double levels = 2.0 + (1.0 - drive) * 20.0;
                holdVal = std::round((x + bias * 0.5) * levels) / levels;
            }
            shaped = holdVal;
            break;
        }
    }

    const double mix = juce::jlimit(0.0, 1.0, drive * 2.5 + std::abs(bias));
    const double blended = x + mix * (shaped - x);
    // 9 Hz DC blocker removes asymmetric bias offset
    const double hp = blended - dcX1 + (1.0 - dcCoef) * dcY1;
    dcX1 = blended;
    dcY1 = hp;
    return finiteValue(hp) ? hp : 0.0;
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto group = std::make_unique<juce::AudioProcessorParameterGroup>("agentsynth", "AgentSynth", "|");

    auto addF = [&](Param p, const char* id, const char* name, float lo, float hi, float init,
                    const char* unit, float skew = 1.0f, int decimals = -1, bool isInt = false)
    {
        const auto attrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [unit, decimals, isInt, hi](float v, int)
            {
                const int d = isInt ? 0 : (decimals >= 0 ? decimals : (hi >= 100.0f ? 0 : (hi <= 5.0f ? 2 : 1)));
                return juce::String(v, d) + unit;
            });
        auto param = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name,
            juce::NormalisableRange<float>(lo, hi, isInt ? 1.0f : 0.0f, skew), init, attrs);
        fltParams[p] = param.get();
        allParams[p] = param.get();
        group->addChild(std::move(param));
    };

    auto addPct = [&](Param p, const char* id, const char* name, float init, float lo = 0.0f, float hi = 1.0f)
    {
        const auto attrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; });
        auto param = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name,
            juce::NormalisableRange<float>(lo, hi, 0.0f), init, attrs);
        fltParams[p] = param.get();
        allParams[p] = param.get();
        group->addChild(std::move(param));
    };

    auto addHz = [&](Param p, const char* id, const char* name, float lo, float hi, float init, bool allowOpen = false)
    {
        const auto attrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [allowOpen](float f, int)
            {
                if (allowOpen && f >= 19950.0f) return juce::String("Open");
                return f >= 1000.0f ? juce::String(f / 1000.0f, 2) + "k" : juce::String(f, 0) + " Hz";
            });
        juce::NormalisableRange<float> r(lo, hi, 0.0f);
        r.setSkewForCentre(std::sqrt(lo * hi) * 1.4f);
        auto param = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name, r, init, attrs);
        fltParams[p] = param.get();
        allParams[p] = param.get();
        group->addChild(std::move(param));
    };

    auto addC = [&](Param p, const char* id, const char* name, const juce::StringArray& choices, int init)
    {
        auto param = std::make_unique<juce::AudioParameterChoice>(juce::ParameterID(id, 1), name, choices, init);
        chcParams[p] = param.get();
        allParams[p] = param.get();
        group->addChild(std::move(param));
    };

    auto addB = [&](Param p, const char* id, const char* name, bool init)
    {
        auto param = std::make_unique<juce::AudioParameterBool>(juce::ParameterID(id, 1), name, init);
        bolParams[p] = param.get();
        allParams[p] = param.get();
        group->addChild(std::move(param));
    };

    // Osc / Complex
    addC(oscWave, "osc_wave", "Wave", kWaveChoices, 4);
    addPct(oscShape, "osc_shape", "Shape", 0.42f);
    addPct(oscSub, "osc_sub", "Sub", 0.28f);
    addB(oscSync, "osc_sync", "Sync", false);
    addC(modRatio, "mod_ratio", "Mod Ratio", kModRatioChoices, 2);
    addPct(modFm, "mod_fm", "FM", 0.03f);
    addPct(modRing, "mod_ring", "Ring", 0.0f);
    addPct(oscDrift, "osc_drift", "Drift", 0.32f);
    addPct(oscSpread, "osc_spread", "Spread", 0.55f);
    addF(glide, "glide", "Glide", 0.0f, 0.5f, 0.015f, " s", 0.4f, 3);
    addF(voices, "voices", "Voices", 1.0f, static_cast<float>(maxVoices), 8.0f, "", 1.0f, 0, true);
    addB(monoMode, "mono_mode", "Mono", false);

    // Timbre / Wavefolder
    addC(timbreMode, "timbre_mode", "Timbre", kTimbreChoices, 1);
    addPct(timbreDrive, "timbre_drive", "Drive", 0.18f);
    addPct(timbreBias, "timbre_bias", "Bias", 0.0f, -1.0f, 1.0f);

    // Filter ZDF + Routing
    addC(fltMode, "flt_mode", "Filter", kFilterChoices, 0);
    addHz(fltCutoff, "flt_cutoff", "Cutoff", 20.0f, 20000.0f, 1350.0f);
    addPct(fltReso, "flt_reso", "Reso", 0.22f, 0.0f, 0.99f);
    addPct(fltDrive, "flt_drive", "Flt Drive", 0.20f);
    addPct(fltEnv, "flt_env", "Env Amt", 0.44f, -1.0f, 1.0f);
    addPct(fltKey, "flt_key", "Key Trk", 0.60f);
    addPct(fltFm, "flt_fm", "Flt FM", 0.0f);
    addB(routePar, "route_par", "Parallel", false);

    // Buchla 292 Vactrol LPG
    addC(lpgMode, "lpg_mode", "LPG Mode", kLpgChoices, 0);
    addPct(lpgOffset, "lpg_offset", "Offset", 1.0f);
    addPct(lpgStrike, "lpg_strike", "Strike", 0.0f);
    addF(lpgDecay, "lpg_decay", "Decay", 0.02f, 2.5f, 0.38f, " s", 0.4f, 2);

    // Envelopes
    addF(ampA, "amp_a", "Amp A", 0.001f, 5.0f, 0.025f, " s", 0.35f, 3);
    addF(ampD, "amp_d", "Amp D", 0.005f, 5.0f, 0.48f, " s", 0.35f, 2);
    addPct(ampS, "amp_s", "Amp S", 0.76f);
    addF(ampR, "amp_r", "Amp R", 0.005f, 8.0f, 0.72f, " s", 0.35f, 2);
    addF(modA, "mod_a", "Mod A", 0.001f, 5.0f, 0.065f, " s", 0.35f, 3);
    addF(modD, "mod_d", "Mod D", 0.005f, 5.0f, 0.65f, " s", 0.35f, 2);
    addPct(modS, "mod_s", "Mod S", 0.40f);
    addF(modR, "mod_r", "Mod R", 0.005f, 8.0f, 0.55f, " s", 0.35f, 2);
    addB(env2Loop, "env2_loop", "Loop", false);

    // LFO & Source of Uncertainty
    addC(lfoWave, "lfo_wave", "LFO Wave", kLfoChoices, 0);
    addF(lfoRate, "lfo_rate", "LFO Hz", 0.05f, 20.0f, 0.42f, " Hz", 0.35f, 2);
    addPct(lfoWarp, "lfo_warp", "Warp", 0.15f);
    addF(uncRate, "unc_rate", "Unc Hz", 0.1f, 20.0f, 1.8f, " Hz", 0.4f, 1);
    addPct(uncSlew, "unc_slew", "Slew", 0.75f);
    addPct(uncAmt, "unc_amt", "Amount", 0.18f);

    // 6 direct bipolar mod matrix slots
    constexpr std::array<int, numModSlots> defSrc { 2, 3, 0, 0, 2, 0 };
    constexpr std::array<float, numModSlots> defAmt { 0.04f, 0.22f, 0.0f, 0.0f, 0.18f, 0.0f };
    constexpr const char* slotNames[numModSlots] { "Pitch", "Shape", "FM", "Fold", "Cutoff", "LPG" };
    for (size_t s = 0; s < numModSlots; ++s)
    {
        const auto pSrc = static_cast<Param>(mod0Src + static_cast<int>(s * 2));
        const auto pAmt = static_cast<Param>(mod0Amt + static_cast<int>(s * 2));
        const auto num = juce::String(static_cast<int>(s + 1));
        addC(pSrc, ("mod" + num + "_src").toRawUTF8(), (juce::String(slotNames[s]) + " Src").toRawUTF8(),
             kModSrcChoices, defSrc[s]);
        addPct(pAmt, ("mod" + num + "_amt").toRawUTF8(), (juce::String(slotNames[s]) + " Amt").toRawUTF8(),
               defAmt[s], -1.0f, 1.0f);
    }

    // FX Rack
    addPct(choMix, "cho_mix", "Chorus", 0.36f);
    addF(choRate, "cho_rate", "Cho Hz", 0.05f, 5.0f, 0.55f, " Hz", 0.5f, 2);
    addPct(choDepth, "cho_depth", "Depth", 0.52f);

    addPct(dlyMix, "dly_mix", "Delay", 0.16f);
    addPct(dlyFb, "dly_fb", "Feedback", 0.34f, 0.0f, 0.85f);
    addC(dlyTactL, "dly_tact_l", "Tact L", kDelayTacts, 6); // 1/8D
    addC(dlyTactR, "dly_tact_r", "Tact R", kDelayTacts, 4); // 1/4
    addHz(dlyTone, "dly_tone", "Tone", 200.0f, 18000.0f, 3600.0f);

    addPct(revMix, "rev_mix", "Reverb", 0.26f);
    addPct(revSize, "rev_size", "Size", 0.68f, 0.25f, 1.0f);
    addPct(revDecay, "rev_decay", "Decay", 0.62f, 0.0f, 0.96f);
    addHz(revDamp, "rev_damp", "Damp", 400.0f, 18000.0f, 4200.0f);

    // Master
    addPct(masterDrive, "master_drive", "Glue", 0.16f);
    addF(masterGain, "master_gain", "Output", -24.0f, 12.0f, -4.0f, " dB", 1.0f, 1);

    // 16-Step Zero-Crossing Gate Strip
    addB(stepOn, "step_on", "Seq", false);
    addC(stepRate, "step_rate", "Seq Rate", kStepRateChoices, 3);
    addPct(stepDepth, "step_depth", "Depth", 0.85f);
    addHz(stepLp, "step_lp", "Step LP", 30.0f, 20000.0f, 20000.0f, true);
    constexpr std::array<bool, numSteps> starterGate {
        true, false, false, true, false, false, true, false,
        true, false, true, false, false, true, false, false
    };
    for (size_t i = 0; i < numSteps; ++i)
    {
        const auto num = juce::String(static_cast<int>(i + 1)).paddedLeft('0', 2);
        addB(static_cast<Param>(gate01 + static_cast<int>(i)),
             ("gate_" + num).toRawUTF8(), ("Step " + num).toRawUTF8(), starterGate[i]);
    }

    addParameterGroup(std::move(group));
    for (auto& s : scopeRing) s.store(0.0f, std::memory_order_relaxed);
    reset();
}

double PluginProcessor::readFlt(Param p) const noexcept
{
    const auto* pr = fltParams[p];
    if (pr == nullptr) return 0.0;
    const double v = pr->get();
    const auto& r = pr->getNormalisableRange();
    return finiteValue(v) ? juce::jlimit<double>(r.start, r.end, v) : r.start;
}

int PluginProcessor::readChc(Param p) const noexcept
{
    const auto* pr = chcParams[p];
    return pr != nullptr ? juce::jlimit(0, pr->choices.size() - 1, pr->getIndex()) : 0;
}

bool PluginProcessor::readBol(Param p) const noexcept
{
    const auto* pr = bolParams[p];
    return pr != nullptr && pr->get();
}

void PluginProcessor::prepareToPlay(double sampleRate, int)
{
    const double sr = finiteValue(sampleRate) && sampleRate > 0.0 ? sampleRate : 44100.0;
    currentSampleRate = sr;
    dt = 1.0 / sr;
    const double scale = sr / 44100.0;
    dcCoef = 1.0 - std::exp(-kTwoPi * 9.0 / sr);
    maxZeroCrossWait = std::max(1, static_cast<int>(kMaxZeroCrossSeconds * sr));

    chorusSize = std::max(16, static_cast<int>(std::ceil(maxChorusSeconds * sr)) + 4);
    chorusBuffer.setSize(2, chorusSize, false, true, false);

    delaySmoothCoef = 1.0 - std::exp(-1.0 / (0.025 * sr));
    delaySize = std::max(16, static_cast<int>(std::ceil(maxDelaySeconds * sr)) + 4);
    delayBuffer.setSize(2, delaySize, false, true, false);

    for (size_t i = 0; i < numDiffusers; ++i)
    {
        diffSize[i] = std::max(8, static_cast<int>(std::ceil(kDiffLengths[i] * scale)) + 2);
        diffBufL[i].setSize(1, diffSize[i], false, true, false);
        diffBufR[i].setSize(1, diffSize[i], false, true, false);
    }
    for (size_t i = 0; i < numFdnLines; ++i)
    {
        fdnBaseLen[i] = kFdnLengths[i] * scale;
        fdnSize[i] = std::max(16, static_cast<int>(std::ceil(fdnBaseLen[i] * 1.15)) + 8);
        fdnBuf[i].setSize(1, fdnSize[i], false, true, false);
    }
    reset();
}

void PluginProcessor::reset()
{
    for (size_t i = 0; i < maxVoices; ++i)
    {
        voiceList[i].hardReset();
        voiceList[i].driftSeed = static_cast<uint32_t>(0x9e3779b9u + i * 0x45d9f3bu);
    }
    noteAge = 0;
    pitchBendSemis = 0.0;
    modWheel = 0.0;
    sustainDown = false;
    lastMonoNote = -1;
    monoStackSize = 0;

    lfoPhase = lfoHold = lfoVal = 0.0;
    uncPhase = uncTarget = uncVal = 0.0;

    stepGate.fill(0.0);
    stepPole.fill(0.0);
    stepLow.fill(0.0);
    stepLatchedGate.fill(0.0);
    stepLatchedPole.fill(0.0);
    stepPrevFilt.fill(0.0);
    stepPrevDiff.fill(0.0);
    stepGateWait.fill(0);
    stepPoleWait.fill(0);
    freeStepPhase = 0.0;
    runningStep.store(-1, std::memory_order_relaxed);

    chorusBuffer.clear();
    chorusWrite = 0;
    chorusPhase = 0.0;

    delayBuffer.clear();
    delayWrite = 0;
    delayCurL = delayCurR = 1.0;
    delayLp.fill(0.0);
    delayReady = false;

    for (size_t i = 0; i < numDiffusers; ++i)
    {
        diffBufL[i].clear();
        diffBufR[i].clear();
        diffWrite[i] = 0;
    }
    for (size_t i = 0; i < numFdnLines; ++i)
    {
        fdnBuf[i].clear();
        fdnWrite[i] = 0;
        fdnLp[i] = 0.0;
    }
    revLfoPhase = 0.0;

    smCutoff = readFlt(fltCutoff);
    smReso = readFlt(fltReso);
    smShape = readFlt(oscShape);
    smSub = readFlt(oscSub);
    smFm = readFlt(modFm);
    smRing = readFlt(modRing);
    smDrive = readFlt(timbreDrive);
    smBias = readFlt(timbreBias);
    smLpgOffset = readFlt(lpgOffset);
    smMasterGain = std::pow(10.0, readFlt(masterGain) / 20.0);

    uiVu = 0.0f;
    uiPeakHold = 0;
    vuLevel.store(0.0f, std::memory_order_relaxed);
    peakFlag.store(0.0f, std::memory_order_relaxed);
    lpgGlow.store(0.0f, std::memory_order_relaxed);
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void PluginProcessor::updateStereoPan(int maxV, double spread) noexcept
{
    for (int i = 0; i < maxV; ++i)
    {
        const double slot = (maxV <= 1) ? 0.0 : (static_cast<double>(i % 2 == 0 ? -1 : 1)
                                                  * (0.35 + 0.65 * static_cast<double>(i / 2) / std::max(1, maxV / 2)));
        const double pan = juce::jlimit(-1.0, 1.0, slot * spread);
        const double angle = (pan + 1.0) * (kPi * 0.25);
        voiceList[static_cast<size_t>(i)].panL = std::cos(angle);
        voiceList[static_cast<size_t>(i)].panR = std::sin(angle);
    }
}

void PluginProcessor::triggerNoteOn(int note, float velocity) noexcept
{
    const bool mono = readBol(monoMode);
    const int maxV = mono ? 1 : juce::jlimit(1, maxVoices, juce::roundToInt(readFlt(voices)));
    const double targetHz = 440.0 * std::pow(2.0, (static_cast<double>(note) - 69.0) / 12.0);
    const double vel = juce::jlimit(0.05, 1.0, static_cast<double>(velocity));
    const double glideSec = readFlt(glide);

    if (mono)
    {
        bool found = false;
        for (int i = 0; i < monoStackSize; ++i)
            if (monoStack[static_cast<size_t>(i)] == note) { found = true; break; }
        if (!found && monoStackSize < static_cast<int>(monoStack.size()))
            monoStack[static_cast<size_t>(monoStackSize++)] = note;
        auto& v = voiceList[0];
        const bool wasActive = v.active && v.env1.stage != EnvStage::Idle && v.env1.stage != EnvStage::Release;
        v.active = true;
        v.held = true;
        v.sustained = false;
        v.note = note;
        v.age = ++noteAge;
        v.velocity = vel;
        v.targetFreqHz = targetHz;
        if (!wasActive || glideSec < 0.001)
            v.freqHz = targetHz;
        if (!wasActive)
        {
            v.rndNote = nextBipolar(noteSeed);
            v.env1.noteOn();
            v.env2.noteOn();
            v.pingEnv = vel;
            v.stealGain = 1.0;
        }
        lastMonoNote = note;
        return;
    }

    int chosen = -1;
    // 1. Retrigger same note if already active
    for (int i = 0; i < maxV; ++i)
        if (voiceList[static_cast<size_t>(i)].active && voiceList[static_cast<size_t>(i)].note == note)
        { chosen = i; break; }
    // 2. Idle voice
    if (chosen < 0)
        for (int i = 0; i < maxV; ++i)
            if (!voiceList[static_cast<size_t>(i)].active || voiceList[static_cast<size_t>(i)].env1.stage == EnvStage::Idle)
            { chosen = i; break; }
    // 3. Quietest released voice
    if (chosen < 0)
    {
        double quiet = 1.0e9;
        for (int i = 0; i < maxV; ++i)
        {
            const auto& v = voiceList[static_cast<size_t>(i)];
            if (v.env1.stage == EnvStage::Release && v.env1.level < quiet)
            { quiet = v.env1.level; chosen = i; }
        }
    }
    // 4. Oldest active voice
    if (chosen < 0)
    {
        uint64_t oldest = UINT64_MAX;
        for (int i = 0; i < maxV; ++i)
        {
            if (voiceList[static_cast<size_t>(i)].age < oldest)
            { oldest = voiceList[static_cast<size_t>(i)].age; chosen = i; }
        }
    }
    if (chosen < 0) chosen = 0;

    auto& v = voiceList[static_cast<size_t>(chosen)];
    const bool stealing = v.active && v.env1.stage != EnvStage::Idle && v.note != note;
    if (!v.active || v.env1.stage == EnvStage::Idle)
    {
        v.carPhase = nextBipolar(noteSeed) * 0.5 + 0.5;
        v.superL = nextBipolar(noteSeed) * 0.5 + 0.5;
        v.superR = nextBipolar(noteSeed) * 0.5 + 0.5;
        v.modPhase = 0.0;
        v.syncPhase = 0.0;
        v.subPhase = 0.0;
        v.clearFilters();
    }
    v.active = true;
    v.held = true;
    v.sustained = false;
    v.note = note;
    v.age = ++noteAge;
    v.velocity = vel;
    v.targetFreqHz = targetHz;
    v.freqHz = (glideSec >= 0.001 && lastMonoNote >= 0 && !stealing)
        ? 440.0 * std::pow(2.0, (static_cast<double>(lastMonoNote) - 69.0) / 12.0)
        : targetHz;
    v.rndNote = nextBipolar(noteSeed);
    v.pingEnv = vel;
    v.stealGain = stealing ? 0.85 : 1.0;
    v.env1.noteOn();
    v.env2.noteOn();
    lastMonoNote = note;
}

void PluginProcessor::triggerNoteOff(int note) noexcept
{
    if (readBol(monoMode))
    {
        for (int i = 0; i < monoStackSize; ++i)
        {
            if (monoStack[static_cast<size_t>(i)] == note)
            {
                for (int j = i; j < monoStackSize - 1; ++j)
                    monoStack[static_cast<size_t>(j)] = monoStack[static_cast<size_t>(j + 1)];
                --monoStackSize;
                break;
            }
        }
        auto& v = voiceList[0];
        if (!v.active) return;
        if (monoStackSize > 0)
        {
            const int prev = monoStack[static_cast<size_t>(monoStackSize - 1)];
            v.note = prev;
            v.targetFreqHz = 440.0 * std::pow(2.0, (static_cast<double>(prev) - 69.0) / 12.0);
            if (readFlt(glide) < 0.001) v.freqHz = v.targetFreqHz;
            lastMonoNote = prev;
        }
        else if (sustainDown)
        {
            v.held = false;
            v.sustained = true;
        }
        else
        {
            v.held = false;
            v.env1.noteOff();
            v.env2.noteOff();
        }
        return;
    }

    for (auto& v : voiceList)
    {
        if (v.active && v.note == note && v.held)
        {
            v.held = false;
            if (sustainDown) v.sustained = true;
            else { v.env1.noteOff(); v.env2.noteOff(); }
        }
    }
}

void PluginProcessor::handleMidi(const juce::MidiMessage& msg) noexcept
{
    if (msg.isNoteOn())
        triggerNoteOn(msg.getNoteNumber(), msg.getFloatVelocity());
    else if (msg.isNoteOff())
        triggerNoteOff(msg.getNoteNumber());
    else if (msg.isAllNotesOff() || msg.isAllSoundOff())
    {
        sustainDown = false;
        monoStackSize = 0;
        for (auto& v : voiceList) { v.held = v.sustained = false; v.env1.noteOff(); v.env2.noteOff(); }
    }
    else if (msg.isPitchWheel())
        pitchBendSemis = (static_cast<double>(msg.getPitchWheelValue()) - 8192.0) * (2.0 / 8192.0);
    else if (msg.isController())
    {
        const int cc = msg.getControllerNumber();
        const double val = static_cast<double>(msg.getControllerValue()) / 127.0;
        if (cc == 1) modWheel = val;
        else if (cc == 64)
        {
            sustainDown = val >= 0.5;
            if (!sustainDown)
                for (auto& v : voiceList)
                    if (v.active && v.sustained) { v.sustained = false; v.env1.noteOff(); v.env2.noteOff(); }
        }
    }
}

void PluginProcessor::processReverb(double inL, double inR, double size, double decay, double damp,
                                    double& outL, double& outR) noexcept
{
    if (fdnSize[0] < 16) { outL = outR = 0.0; return; }
    // 4-stage prime input diffusion allpasses (L & R)
    constexpr double diffG = 0.58;
    double dl = inL, dr = inR;
    for (size_t i = 0; i < numDiffusers; ++i)
    {
        const int sz = diffSize[i];
        const int w = diffWrite[i];
        double* bl = diffBufL[i].getWritePointer(0);
        double* br = diffBufR[i].getWritePointer(0);
        const double zL = bl[w];
        const double zR = br[w];
        const double vL = dl - diffG * zL;
        const double vR = dr - diffG * zR;
        bl[w] = finiteValue(vL) ? vL : 0.0;
        br[w] = finiteValue(vR) ? vR : 0.0;
        dl = zL + diffG * vL;
        dr = zR + diffG * vR;
        diffWrite[i] = (w + 1 == sz) ? 0 : (w + 1);
    }

    const double dampCoef = 1.0 - std::exp(-kTwoPi * std::clamp(damp, 200.0, 0.44 * currentSampleRate) / currentSampleRate);
    revLfoPhase = wrap01(revLfoPhase + dt);

    std::array<double, numFdnLines> y {};
    for (size_t i = 0; i < numFdnLines; ++i)
    {
        const double mod = std::sin(kTwoPi * revLfoPhase * kRevLfoRates[i] + static_cast<double>(i) * 0.785) * 3.5;
        const double len = fdnBaseLen[i] * size + mod;
        double s = readLinear(fdnBuf[i].getWritePointer(0), fdnSize[i], fdnWrite[i], len);
        fdnLp[i] += dampCoef * (s - fdnLp[i]);
        y[i] = finiteValue(fdnLp[i]) ? fdnLp[i] : 0.0;
    }

    // Fast 8x8 Walsh-Hadamard orthogonal mixing matrix
    auto fwht = [](std::array<double, numFdnLines>& a) noexcept
    {
        for (size_t step = 1; step < numFdnLines; step <<= 1)
            for (size_t i = 0; i < numFdnLines; i += step * 2)
                for (size_t j = 0; j < step; ++j)
                {
                    const double u = a[i + j];
                    const double v = a[i + j + step];
                    a[i + j] = u + v;
                    a[i + j + step] = u - v;
                }
        for (auto& x : a) x *= kInvSqrt8;
    };
    auto mix = y;
    fwht(mix);

    const double fb = juce::jlimit(0.0, 0.96, decay);
    for (size_t i = 0; i < numFdnLines; ++i)
    {
        const double inj = (i & 1) == 0 ? dl : dr;
        const double wVal = inj * 0.35 + mix[i] * fb;
        fdnBuf[i].getWritePointer(0)[fdnWrite[i]] = finiteValue(wVal) ? wVal : 0.0;
        fdnWrite[i] = (fdnWrite[i] + 1 == fdnSize[i]) ? 0 : (fdnWrite[i] + 1);
    }

    outL = 0.25 * (y[0] - y[2] + y[4] - y[6]);
    outR = 0.25 * (y[1] - y[3] + y[5] - y[7]);
}

template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& audio, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const auto* outBus = getBus(false, 0);
    if (!outBus || !outBus->isEnabled() || audio.getNumChannels() == 0)
    {
        audio.clear();
        runningStep.store(-1, std::memory_order_relaxed);
        return;
    }
    const int samples = audio.getNumSamples();
    if (samples == 0) return;

    auto* outL = audio.getWritePointer(0);
    auto* outR = audio.getNumChannels() > 1 ? audio.getWritePointer(1) : nullptr;
    audio.clear();

    // Read block parameters
    const int wave = readChc(oscWave);
    const bool syncOn = readBol(oscSync);
    const double modRatioVal = kModRatioVals[static_cast<size_t>(readChc(modRatio))];
    const double driftAmt = readFlt(oscDrift);
    const double spreadAmt = readFlt(oscSpread);
    const double glideSec = readFlt(glide);
    const double glideCoef = glideSec < 0.001 ? 1.0 : (1.0 - std::exp(-1.0 / (glideSec * currentSampleRate)));
    const int maxV = readBol(monoMode) ? 1 : juce::jlimit(1, maxVoices, juce::roundToInt(readFlt(voices)));
    updateStereoPan(maxV, spreadAmt);

    const int tMode = readChc(timbreMode);
    const int fMode = readChc(fltMode);
    const double fEnvAmt = readFlt(fltEnv);
    const double fKey = readFlt(fltKey);
    const double fFm = readFlt(fltFm);
    const double fDrive = readFlt(fltDrive);
    const bool parallel = readBol(routePar);

    const int lpgM = readChc(lpgMode);
    const double lpgStrk = readFlt(lpgStrike);
    const double lpgDec = readFlt(lpgDecay);

    const double a1 = readFlt(ampA), d1 = readFlt(ampD), s1 = readFlt(ampS), r1 = readFlt(ampR);
    const double a2 = readFlt(modA), d2 = readFlt(modD), s2 = readFlt(modS), r2 = readFlt(modR);
    const bool loop2 = readBol(env2Loop);

    const int lWave = readChc(lfoWave);
    const double lRate = readFlt(lfoRate);
    const double lWarp = readFlt(lfoWarp);
    const double uRate = readFlt(uncRate);
    const double uSlew = readFlt(uncSlew);
    const double uAmt = readFlt(uncAmt);
    const double uSlewCoef = uSlew <= 0.001 ? 1.0
        : (1.0 - std::exp(-kTwoPi * (0.25 + (1.0 - uSlew) * 40.0) * dt));

    std::array<int, numModSlots> mSrc {};
    std::array<double, numModSlots> mAmt {};
    for (size_t i = 0; i < numModSlots; ++i)
    {
        mSrc[i] = readChc(static_cast<Param>(mod0Src + static_cast<int>(i * 2)));
        mAmt[i] = readFlt(static_cast<Param>(mod0Amt + static_cast<int>(i * 2)));
    }

    const double choW = readFlt(choMix);
    const double choR = readFlt(choRate);
    const double choD = readFlt(choDepth);
    const double dlyW = readFlt(dlyMix);
    const double dlyF = readFlt(dlyFb);
    const double dlyToneHz = readFlt(dlyTone);
    const double dlyLpCoef = 1.0 - std::exp(-kTwoPi * std::clamp(dlyToneHz, 120.0, 0.44 * currentSampleRate) / currentSampleRate);
    const double revW = readFlt(revMix);
    const double revSz = readFlt(revSize);
    const double revDc = readFlt(revDecay);
    const double revDp = readFlt(revDamp);
    const double mDrive = readFlt(masterDrive);

    const bool seqOn = readBol(stepOn);
    const int seqRateIdx = readChc(stepRate);
    const double seqDepth = readFlt(stepDepth);
    const double seqLpHz = readFlt(stepLp);
    const double seqLpPole = seqLpHz >= 19950.0 ? 0.0 : std::exp(-kTwoPi * seqLpHz * dt);
    const double seqSpeed = stepSpeed(dt, 0.1);

    // Host playhead BPM / PPQ
    double bpm = 120.0, seqStart = 0.0, seqAdv = 0.0;
    bool hostPlaying = false;
    if (auto* host = getPlayHead())
    {
        if (const auto pos = host->getPosition())
        {
            if (const auto hb = pos->getBpm(); hb && finiteValue(*hb) && *hb > 0.0 && *hb < 100000.0)
                bpm = juce::jlimit(24.0, 999.0, *hb);
            if (pos->getIsPlaying())
            {
                hostPlaying = true;
                if (const auto ppq = pos->getPpqPosition(); ppq && finiteValue(*ppq))
                {
                    const double perBeat = 0.5 * (1 << seqRateIdx);
                    seqStart = std::fmod(*ppq, static_cast<double>(numSteps) / perBeat) * perBeat;
                    if (seqStart < 0.0) seqStart += static_cast<double>(numSteps);
                    seqAdv = perBeat * bpm * dt / 60.0;
                }
            }
        }
    }

    const double maxDlyS = delaySize >= 16 ? static_cast<double>(delaySize - 2) : 1.0;
    const double targetDlyL = juce::jlimit(1.0, maxDlyS, kDelayBeats[static_cast<size_t>(readChc(dlyTactL))] * (60.0 / bpm) * currentSampleRate);
    const double targetDlyR = juce::jlimit(1.0, maxDlyS, kDelayBeats[static_cast<size_t>(readChc(dlyTactR))] * (60.0 / bpm) * currentSampleRate);
    if (!delayReady && delaySize >= 16)
    {
        delayCurL = targetDlyL;
        delayCurR = targetDlyR;
        delayReady = true;
    }

    // Block-to-block parameter smoothing steps
    const double invS = 1.0 / static_cast<double>(samples);
    const double dCut = (readFlt(fltCutoff) - smCutoff) * invS;
    const double dRes = (readFlt(fltReso) - smReso) * invS;
    const double dShp = (readFlt(oscShape) - smShape) * invS;
    const double dSub = (readFlt(oscSub) - smSub) * invS;
    const double dFm = (readFlt(modFm) - smFm) * invS;
    const double dRng = (readFlt(modRing) - smRing) * invS;
    const double dDrv = (readFlt(timbreDrive) - smDrive) * invS;
    const double dBia = (readFlt(timbreBias) - smBias) * invS;
    const double dLpg = (readFlt(lpgOffset) - smLpgOffset) * invS;
    const double dMst = (std::pow(10.0, readFlt(masterGain) / 20.0) - smMasterGain) * invS;

    auto midiIt = midi.cbegin();
    const auto midiEnd = midi.cend();
    double maxGlow = 0.0;
    float blockPeak = 0.0f;
    int lastStep = -1;
    const double voiceNorm = 1.0 / std::sqrt(static_cast<double>(std::max(1, maxV)) * 0.65);

    const auto evalSrc = [](int src, double e2, double lfo, double unc, double rnd, double vel, double mw, double kt) noexcept
    {
        switch (src)
        {
            case 1: return e2;
            case 2: return lfo;
            case 3: return unc;
            case 4: return rnd;
            case 5: return vel;
            case 6: return mw;
            case 7: return kt;
            default: return 0.0;
        }
    };

    const double pingDecayCoef = 1.0 - std::exp(-1.0 / (0.012 * currentSampleRate));
    const double vactrolRiseCoef = 1.0 - std::exp(-1.0 / (0.0025 * currentSampleRate));

    for (int n = 0; n < samples; ++n)
    {
        while (midiIt != midiEnd && (*midiIt).samplePosition <= n)
        {
            handleMidi((*midiIt).getMessage());
            ++midiIt;
        }

        smCutoff += dCut; smReso += dRes; smShape += dShp; smSub += dSub;
        smFm += dFm; smRing += dRng; smDrive += dDrv; smBias += dBia;
        smLpgOffset += dLpg; smMasterGain += dMst;

        // Global LFO with symmetric harmonic Warp
        lfoPhase += lRate * dt;
        if (lfoPhase >= 1.0)
        {
            lfoPhase -= std::floor(lfoPhase);
            lfoHold = nextBipolar(uncSeed);
        }
        double rawLfo = 0.0;
        switch (lWave)
        {
            case 0: rawLfo = std::sin(kTwoPi * lfoPhase); break;
            case 1: rawLfo = lfoPhase < 0.5 ? (4.0 * lfoPhase - 1.0) : (3.0 - 4.0 * lfoPhase); break;
            case 2: rawLfo = 2.0 * lfoPhase - 1.0; break;
            case 3: rawLfo = lfoPhase < 0.5 ? 1.0 : -1.0; break;
            default: rawLfo = lfoHold; break;
        }
        lfoVal = lWarp > 0.001 ? std::sin(kPi * 0.5 * rawLfo * (1.0 + lWarp * 2.2)) : rawLfo;

        // Source of Uncertainty (Buchla 266-style stepped/slewed random voltage)
        uncPhase += uRate * dt;
        if (uncPhase >= 1.0)
        {
            uncPhase -= std::floor(uncPhase);
            uncTarget = nextBipolar(uncSeed);
        }
        uncVal += (uncTarget - uncVal) * uSlewCoef;
        const double uncSig = uncVal * uAmt;

        double sumL = 0.0, sumR = 0.0;
        const double bendMul = std::pow(2.0, pitchBendSemis / 12.0);
        const double driftScale = driftAmt * 0.012; // up to ~20 cents per voice

        for (int vi = 0; vi < maxV; ++vi)
        {
            auto& v = voiceList[static_cast<size_t>(vi)];
            if (!v.active) continue;

            const double e1 = v.env1.process(dt, a1, d1, s1, r1, false);
            const double e2 = v.env2.process(dt, a2, d2, s2, r2, loop2);
            if (v.env1.stage == EnvStage::Idle)
            {
                v.active = false;
                v.vactrol *= 0.9;
                continue;
            }
            v.stealGain += (1.0 - v.stealGain) * 0.02;

            // Glide + slow analog pitch drift
            v.freqHz += (v.targetFreqHz - v.freqHz) * glideCoef;
            v.driftCnt -= dt;
            if (v.driftCnt <= 0.0)
            {
                v.driftCnt = 0.25 + (nextBipolar(v.driftSeed) * 0.5 + 0.5) * 0.6;
                v.driftTarget = nextBipolar(v.driftSeed);
            }
            v.driftVal += (v.driftTarget - v.driftVal) * (dt * 2.5);

            const double kt = (static_cast<double>(v.note) - 60.0) / 36.0;
            const double mPitch = evalSrc(mSrc[0], e2, lfoVal, uncSig, v.rndNote, v.velocity, modWheel, kt) * mAmt[0];
            const double mShape = evalSrc(mSrc[1], e2, lfoVal, uncSig, v.rndNote, v.velocity, modWheel, kt) * mAmt[1];
            const double mFm    = evalSrc(mSrc[2], e2, lfoVal, uncSig, v.rndNote, v.velocity, modWheel, kt) * mAmt[2];
            const double mFold  = evalSrc(mSrc[3], e2, lfoVal, uncSig, v.rndNote, v.velocity, modWheel, kt) * mAmt[3];
            const double mCut   = evalSrc(mSrc[4], e2, lfoVal, uncSig, v.rndNote, v.velocity, modWheel, kt) * mAmt[4];
            const double mLpg   = evalSrc(mSrc[5], e2, lfoVal, uncSig, v.rndNote, v.velocity, modWheel, kt) * mAmt[5];

            const double freq = juce::jlimit(12.0, 0.42 * currentSampleRate,
                                             v.freqHz * bendMul * std::pow(2.0, mPitch * 1.0 + v.driftVal * driftScale));
            const double baseStep = freq * dt;
            const double shapeEff = juce::jlimit(0.0, 1.0, smShape + mShape * 0.6);
            const double fmEff = juce::jlimit(0.0, 1.5, smFm + mFm + modWheel * 0.15);
            const double driveEff = juce::jlimit(0.0, 1.0, smDrive + mFold);

            // Modulator oscillator
            const double modFreq = juce::jlimit(2.0, 0.44 * currentSampleRate, freq * modRatioVal);
            v.modPhase = wrap01(v.modPhase + modFreq * dt);
            const double modOsc = std::sin(kTwoPi * v.modPhase);

            // Carrier oscillator (with optional hard sync & phase modulation FM)
            double carFreq = freq;
            if (syncOn)
            {
                carFreq = juce::jlimit(12.0, 0.44 * currentSampleRate, freq * (1.0 + modRatioVal * 0.5 + fmEff * 3.0));
                v.syncPhase += baseStep;
                if (v.syncPhase >= 1.0)
                {
                    v.syncPhase -= std::floor(v.syncPhase);
                    v.carPhase = 0.0;
                    v.superL = 0.0;
                    v.superR = 0.0;
                }
            }
            const double carStep = carFreq * dt;
            v.carPhase = wrap01(v.carPhase + carStep);
            const double pmOffset = fmEff * 0.85 * modOsc;

            double oscL = 0.0, oscR = 0.0;
            if (wave == 4) // Lush Diva-style stereo SuperSaw
            {
                const double detune = 0.002 + shapeEff * 0.022;
                v.superL = wrap01(v.superL + carStep * (1.0 - detune));
                v.superR = wrap01(v.superR + carStep * (1.0 + detune));
                const double c = evalWave(2, v.carPhase + pmOffset, carStep, 0.0);
                const double sL = evalWave(2, v.superL + pmOffset, carStep * (1.0 - detune), 0.0);
                const double sR = evalWave(2, v.superR + pmOffset, carStep * (1.0 + detune), 0.0);
                oscL = 0.55 * c + 0.45 * sL;
                oscR = 0.55 * c + 0.45 * sR;
            }
            else
            {
                oscL = evalWave(wave, v.carPhase + pmOffset, carStep, shapeEff);
                oscR = oscL;
            }

            // Ring modulation + Sub (-12 st)
            if (smRing > 0.001)
            {
                oscL += smRing * (oscL * modOsc - oscL);
                oscR += smRing * (oscR * modOsc - oscR);
            }
            if (smSub > 0.001)
            {
                v.subPhase = wrap01(v.subPhase + 0.5 * baseStep);
                const double sub = (std::sin(kTwoPi * v.subPhase) * 0.7 + (v.subPhase < 0.5 ? 0.3 : -0.3)) * smSub;
                oscL += sub;
                oscR += sub;
            }

            // West-Coast wavefolder / Tape / Tube / Clip / Bit
            double sig = 0.5 * (oscL + oscR);
            double sigL = v.timbre.process(sig, tMode, driveEff, smBias, dcCoef, currentSampleRate);
            double sigR = (wave == 4) ? (sigL + (oscR - oscL) * 0.85) : sigL;

            // ZDF Filter (Path A)
            const double cutOct = e2 * fEnvAmt * 5.0 + mCut * 4.0 + modWheel * 0.5;
            const double fcBase = smCutoff * std::pow(freq / 261.63, fKey) * std::pow(2.0, cutOct);
            const double fc = juce::jlimit(20.0, 0.42 * currentSampleRate,
                                           fcBase * (1.0 + fFm * 1.4 * modOsc));
            const double g = std::tan(kPi * fc / currentSampleRate);
            const double G = g / (1.0 + g);
            const double xFlt = std::tanh(0.5 * (sigL + sigR) * (1.0 + fDrive * 3.2));
            double fltOut = 0.0;
            if (fMode == 0) // 4-pole ZDF Ladder LP24
            {
                const double k = smReso * 3.92;
                const double G2 = G * G, G3 = G2 * G, G4 = G3 * G;
                const double S = G3 * v.ladS1 + G2 * v.ladS2 + G * v.ladS3 + v.ladS4;
                const double u = (xFlt * (1.0 + k * 0.24) - k * std::tanh(S)) / (1.0 + k * G4);
                auto stg = [&](double in, double& s) noexcept
                {
                    const double dv = (in - s) * G;
                    const double y = dv + s;
                    s = y + dv;
                    return y;
                };
                const double y1 = stg(u, v.ladS1);
                const double y2 = stg(y1, v.ladS2);
                const double y3 = stg(y2, v.ladS3);
                fltOut = stg(y3, v.ladS4);
            }
            else // TPT SVF (Cascade LP12 / SVF LP / BP / HP)
            {
                const double k = fMode == 1 ? (2.0 - 1.92 * smReso) : (2.0 - 1.88 * smReso);
                const double a1c = 1.0 / (1.0 + g * (g + k));
                const double a2c = g * a1c;
                const double a3c = g * a2c;
                const double v3 = xFlt - v.svfIc2;
                const double v1 = a1c * v.svfIc1 + a2c * v3;
                const double v2 = v.svfIc2 + a2c * v.svfIc1 + a3c * v3;
                v.svfIc1 = 2.0 * v1 - v.svfIc1;
                v.svfIc2 = 2.0 * v2 - v.svfIc2;
                if (fMode == 3) fltOut = v1;
                else if (fMode == 4) fltOut = xFlt - k * v1 - v2;
                else fltOut = v2;
            }
            const double side = 0.5 * (sigL - sigR);
            const double fL = fltOut + side * 0.55;
            const double fR = fltOut - side * 0.55;

            // Buchla 292 Vactrol Low-Pass Gate (Path B)
            v.pingEnv *= (1.0 - pingDecayCoef);
            const double lpgCv = juce::jlimit(0.0, 1.0, smLpgOffset + lpgStrk * v.pingEnv + mLpg);
            if (lpgCv > v.vactrol)
                v.vactrol += (lpgCv - v.vactrol) * vactrolRiseCoef;
            else
            {
                // Two-stage nonlinear CdS cell tail: fast initial drop, glowing warm decay
                const double tau = std::max(0.015, lpgDec * (0.18 + 0.82 * (1.0 - v.vactrol)));
                v.vactrol += (lpgCv - v.vactrol) * (1.0 - std::exp(-dt / tau));
            }
            if (v.vactrol > maxGlow) maxGlow = v.vactrol;

            const double lpgIn = parallel ? (0.5 * (sigL + sigR)) : fltOut;
            double lpgOut = lpgIn;
            if (lpgM != 2) // Combo or LPF
            {
                const double lpgFc = juce::jlimit(60.0, 0.42 * currentSampleRate, 70.0 * std::pow(260.0, v.vactrol));
                const double lg = std::tan(kPi * lpgFc / currentSampleRate);
                const double lG = lg / (1.0 + lg);
                const double dv1 = (lpgIn - v.lpgS1) * lG;
                const double ly1 = dv1 + v.lpgS1;
                v.lpgS1 = ly1 + dv1;
                const double dv2 = (ly1 - v.lpgS2) * lG;
                const double ly2 = dv2 + v.lpgS2;
                v.lpgS2 = ly2 + dv2;
                lpgOut = ly2;
            }
            if (lpgM != 1) // Combo or VCA
                lpgOut *= std::pow(v.vactrol, 1.15);

            const double vOutL = parallel ? (0.5 * (fL + lpgOut + side * 0.45)) : (lpgOut + side * (0.55 * v.vactrol));
            const double vOutR = parallel ? (0.5 * (fR + lpgOut - side * 0.45)) : (lpgOut - side * (0.55 * v.vactrol));

            const double amp = e1 * (0.45 + 0.55 * v.velocity) * v.stealGain * voiceNorm;
            sumL += vOutL * amp * v.panL;
            sumR += vOutR * amp * v.panR;
        }

        // 16-Step Zero-Crossing Gate & LP Strip (post-voice, pre-FX)
        double gL = sumL, gR = sumR;
        if (seqOn)
        {
            int curStep = -1;
            if (hostPlaying && seqAdv > 0.0)
                curStep = static_cast<int>(seqStart + n * seqAdv) & 15;
            else
            {
                const double perBeat = 0.5 * (1 << seqRateIdx);
                freeStepPhase += perBeat * bpm * dt / 60.0;
                if (freeStepPhase >= static_cast<double>(numSteps))
                    freeStepPhase -= static_cast<double>(numSteps);
                curStep = static_cast<int>(freeStepPhase) & 15;
            }
            lastStep = curStep;
            const bool gated = readBol(static_cast<Param>(gate01 + curStep));
            const double tGate = gated ? 1.0 : 0.0;
            const double tPole = gated ? seqLpPole : 0.0;

            auto applyStep = [&](double x, size_t ch) noexcept
            {
                if (!finiteValue(x)) { stepLow[ch] = stepPrevFilt[ch] = stepPrevDiff[ch] = 0.0; return 0.0; }
                const double diff = x - stepLow[ch];
                if (tPole != stepLatchedPole[ch])
                {
                    if (crossedZero(stepPrevDiff[ch], diff) || stepPoleWait[ch] >= maxZeroCrossWait)
                    { stepLatchedPole[ch] = tPole; stepPoleWait[ch] = 0; }
                    else ++stepPoleWait[ch];
                }
                else stepPoleWait[ch] = 0;
                stepPole[ch] += (stepLatchedPole[ch] - stepPole[ch]) * seqSpeed;
                const double filt = (1.0 - stepPole[ch]) * x + stepPole[ch] * stepLow[ch];
                if (tGate != stepLatchedGate[ch])
                {
                    if (crossedZero(stepPrevFilt[ch], filt) || stepGateWait[ch] >= maxZeroCrossWait)
                    { stepLatchedGate[ch] = tGate; stepGateWait[ch] = 0; }
                    else ++stepGateWait[ch];
                }
                else stepGateWait[ch] = 0;
                stepGate[ch] += (stepLatchedGate[ch] - stepGate[ch]) * seqSpeed;
                stepLow[ch] = stepPrevFilt[ch] = filt;
                stepPrevDiff[ch] = diff;
                return filt * juce::jlimit(0.0, 1.0, 1.0 - stepGate[ch] * seqDepth);
            };
            gL = applyStep(gL, 0);
            gR = applyStep(gR, 1);
        }

        // Stereo Chorus / Ensemble
        if (chorusSize >= 16)
        {
            double* cL = chorusBuffer.getWritePointer(0);
            double* cR = chorusBuffer.getWritePointer(1);
            cL[chorusWrite] = finiteValue(gL) ? gL : 0.0;
            cR[chorusWrite] = finiteValue(gR) ? gR : 0.0;
            if (choW > 0.001)
            {
                chorusPhase = wrap01(chorusPhase + choR * dt);
                const double choModL = std::sin(kTwoPi * chorusPhase);
                const double choModR = std::cos(kTwoPi * chorusPhase);
                const double baseMs = 0.013 * currentSampleRate;
                const double swing = choD * 0.0055 * currentSampleRate;
                const double wL = readLinear(cL, chorusSize, chorusWrite, baseMs + choModL * swing);
                const double wR = readLinear(cR, chorusSize, chorusWrite, baseMs + choModR * swing);
                gL += choW * (wL - gL) * 0.7;
                gR += choW * (wR - gR) * 0.7;
            }
            if (++chorusWrite >= chorusSize) chorusWrite = 0;
        }

        // 2-Tap BPM-Synced Stereo Delay
        if (delaySize >= 16)
        {
            const double dDiffL = targetDlyL - delayCurL;
            const double dDiffR = targetDlyR - delayCurR;
            delayCurL = std::abs(dDiffL) < 0.001 ? targetDlyL : delayCurL + dDiffL * delaySmoothCoef;
            delayCurR = std::abs(dDiffR) < 0.001 ? targetDlyR : delayCurR + dDiffR * delaySmoothCoef;
            double* dlBuf = delayBuffer.getWritePointer(0);
            double* drBuf = delayBuffer.getWritePointer(1);
            const double rawDL = readLinear(dlBuf, delaySize, delayWrite, delayCurL);
            const double rawDR = readLinear(drBuf, delaySize, delayWrite, delayCurR);
            delayLp[0] += dlyLpCoef * (rawDL - delayLp[0]);
            delayLp[1] += dlyLpCoef * (rawDR - delayLp[1]);
            const double fbVal = dlyW > 0.001 ? dlyF : 0.0;
            dlBuf[delayWrite] = finiteValue(gL + delayLp[0] * fbVal) ? (gL + delayLp[0] * fbVal) : 0.0;
            drBuf[delayWrite] = finiteValue(gR + delayLp[1] * fbVal) ? (gR + delayLp[1] * fbVal) : 0.0;
            if (dlyW > 0.001)
            {
                gL += delayLp[0] * dlyW;
                gR += delayLp[1] * dlyW;
            }
            if (++delayWrite >= delaySize) delayWrite = 0;
        }

        // 8-Line Hadamard FDN Plate Reverb
        if (revW > 0.001)
        {
            double rL = 0.0, rR = 0.0;
            processReverb(gL, gR, revSz, revDc, revDp, rL, rR);
            gL += rL * revW;
            gR += rR * revW;
        }

        // Master Glue Saturation + Gain + Soft Ceiling + Dither
        const double gain = smMasterGain;
        double yL = gL * gain, yR = gR * gain;
        if (mDrive > 0.001)
        {
            const double drv = 1.0 + mDrive * 2.2;
            yL = std::tanh(yL * drv) / std::tanh(drv);
            yR = std::tanh(yR * drv) / std::tanh(drv);
        }
        yL /= std::sqrt(1.0 + yL * yL * 0.25);
        yR /= std::sqrt(1.0 + yR * yR * 0.25);

        const T sL = ditherOut<T>(yL, fpdL);
        const T sR = ditherOut<T>(yR, fpdR);
        outL[n] = sL;
        if (outR) outR[n] = sR;

        const float pk = static_cast<float>(std::max(std::abs(static_cast<double>(sL)), std::abs(static_cast<double>(sR))));
        if (pk > blockPeak) blockPeak = pk;

        if (++scopeDecim >= 4)
        {
            scopeDecim = 0;
            const int wi = scopeWrite.load(std::memory_order_relaxed);
            scopeRing[static_cast<size_t>(wi)].store(static_cast<float>(0.5 * (static_cast<double>(sL) + static_cast<double>(sR))),
                                                     std::memory_order_relaxed);
            scopeWrite.store((wi + 1) & static_cast<int>(scopeSize - 1), std::memory_order_relaxed);
        }
    }

    runningStep.store(seqOn ? lastStep : -1, std::memory_order_relaxed);
    lpgGlow.store(static_cast<float>(juce::jlimit(0.0, 1.0, maxGlow)), std::memory_order_relaxed);
    uiVu = blockPeak > uiVu ? (uiVu + 0.5f * (blockPeak - uiVu)) : (uiVu * 0.88f);
    vuLevel.store(juce::jlimit(0.0f, 1.0f, uiVu), std::memory_order_relaxed);
    if (blockPeak >= 0.96f) uiPeakHold = 12;
    else if (uiPeakHold > 0) --uiPeakHold;
    peakFlag.store(uiPeakHold > 0 ? 1.0f : 0.0f, std::memory_order_relaxed);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) { render(buffer, midi); }
void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midi) { render(buffer, midi); }

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("agentsynth");
    for (auto* p : getParameters())
        if (auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            xml.setAttribute(pid->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (!xml || !xml->hasTagName("agentsynth")) return;
    for (auto* p : getParameters())
    {
        auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        if (!pid || !xml->hasAttribute(pid->paramID)) continue;
        const double val = xml->getDoubleAttribute(pid->paramID);
        if (finiteValue(val)) p->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, val)));
    }
}

class PluginProcessor::Editor final : public BasePluginEditor
{
public:
    explicit Editor(PluginProcessor& owner) : BasePluginEditor(owner, CustomPanel{}), synth(owner)
    {
        setSize(1200, 784);
        auto place = [&](Param p, const juce::String& label, int x, int y, int w, int h,
                         Knob style = Knob::Standard, const SwitchSpec* sw = nullptr, bool fader = false)
        {
            placeControl(*synth.allParams[p], label, { x, y, w, h }, style, sw, fader);
        };

        // Top Deck — Col 1: OSC / COMPLEX
        place(oscWave, "Wave", 16, 78, 70, 84, Knob::PointerIvory);
        place(oscShape, "Shape", 88, 70, 84, 100, Knob::FlutedSilver);
        place(oscSub, "Sub", 176, 78, 70, 84, Knob::PointerBlack);
        static const SwitchSpec swSync { "osc_sync", Type::Toggle };
        place(oscSync, "Sync", 250, 82, 68, 76, Knob::Standard, &swSync);
        place(modRatio, "Mod Ratio", 18, 174, 72, 72, Knob::PointerBlue);
        place(modFm, "FM", 94, 174, 72, 72, Knob::PointerBlue);
        place(modRing, "Ring", 170, 174, 72, 72, Knob::PointerBlue);
        place(oscDrift, "Drift", 246, 174, 72, 72, Knob::PointerBrown);
        place(oscSpread, "Spread", 18, 248, 72, 70);
        place(glide, "Glide", 94, 248, 72, 70);
        place(voices, "Voices", 170, 248, 72, 70);
        static const SwitchSpec swMono { "mono_mode", Type::Toggle };
        place(monoMode, "Mono", 246, 248, 72, 70, Knob::Standard, &swMono);

        // Col 2: TIMBRE / FOLD + Live Oscilloscope
        place(timbreDrive, "Fold / Drv", 338, 70, 98, 100, Knob::FlutedSilver);
        place(timbreMode, "Mode", 444, 78, 96, 84, Knob::PointerBrown);
        place(timbreBias, "Bias / Sym", 392, 171, 96, 70, Knob::PointerBrown);

        // Col 3: FILTER (ZDF)
        place(fltCutoff, "Cutoff", 562, 70, 94, 100, Knob::FlutedSilver);
        place(fltReso, "Reso", 662, 76, 86, 88, Knob::PointerIvory);
        place(fltMode, "Filter", 754, 80, 98, 80, Knob::PointerBlack);
        place(fltDrive, "Drive", 560, 174, 72, 72, Knob::PointerBrown);
        place(fltEnv, "Env Amt", 635, 174, 72, 72, Knob::PointerBlue);
        place(fltKey, "Key Trk", 710, 174, 72, 72);
        place(fltFm, "Flt FM", 785, 174, 72, 72, Knob::PointerBlue);
        static const SwitchSpec swPar { "route_par", Type::Toggle };
        place(routePar, "Parallel", 666, 248, 82, 70, Knob::Standard, &swPar);

        // Col 4: BUCHLA 292 VACTROL LPG
        place(lpgOffset, "Offset", 876, 70, 98, 100, Knob::FlutedSilver);
        place(lpgStrike, "Strike", 980, 76, 90, 88, Knob::PointerIvory);
        place(lpgMode, "LPG Mode", 1076, 80, 102, 80, Knob::PointerBlack);
        place(lpgDecay, "Decay", 884, 174, 92, 72, Knob::PointerBrown);

        // Middle Deck: Envelopes (Vertical Hardware Faders)
        place(ampA, "A", 20, 360, 48, 152, Knob::Standard, nullptr, true);
        place(ampD, "D", 70, 360, 48, 152, Knob::Standard, nullptr, true);
        place(ampS, "S", 120, 360, 48, 152, Knob::Standard, nullptr, true);
        place(ampR, "R", 170, 360, 48, 152, Knob::Standard, nullptr, true);

        place(modA, "A", 240, 360, 48, 152, Knob::Standard, nullptr, true);
        place(modD, "D", 290, 360, 48, 152, Knob::Standard, nullptr, true);
        place(modS, "S", 340, 360, 48, 152, Knob::Standard, nullptr, true);
        place(modR, "R", 390, 360, 48, 152, Knob::Standard, nullptr, true);
        static const SwitchSpec swLoop { "env2_loop", Type::Toggle };
        place(env2Loop, "Loop", 442, 400, 56, 74, Knob::Standard, &swLoop);

        // LFO & Source of Uncertainty
        place(lfoWave, "LFO Wave", 516, 360, 76, 74, Knob::PointerBlack);
        place(lfoRate, "LFO Hz", 596, 360, 76, 74, Knob::PointerBlue);
        place(lfoWarp, "Warp", 676, 360, 76, 74, Knob::PointerBrown);
        place(uncRate, "Unc Hz", 516, 442, 76, 74, Knob::PointerIvory);
        place(uncSlew, "Slew", 596, 442, 76, 74, Knob::PointerIvory);
        place(uncAmt, "Amount", 676, 442, 76, 74, Knob::PointerBrown);

        // Direct Bipolar Mod Matrix (6 targets)
        constexpr int colX[3] { 772, 912, 1052 };
        for (size_t s = 0; s < numModSlots; ++s)
        {
            const int x = colX[s % 3];
            const int y = (s < 3) ? 366 : 450;
            place(static_cast<Param>(mod0Src + static_cast<int>(s * 2)), "Src", x, y, 64, 68, Knob::PointerBlack);
            place(static_cast<Param>(mod0Amt + static_cast<int>(s * 2)), "Amt", x + 66, y, 64, 68, Knob::PointerBlue);
        }

        // Bottom Deck: FX Rack & Master
        place(choMix, "Mix", 16, 568, 68, 74, Knob::PointerIvory);
        place(choRate, "Rate", 86, 568, 68, 74);
        place(choDepth, "Depth", 156, 568, 68, 74);

        place(dlyMix, "Mix", 236, 568, 68, 74, Knob::PointerIvory);
        place(dlyFb, "Fdbk", 306, 568, 68, 74);
        place(dlyTactL, "Tact L", 376, 568, 68, 74, Knob::PointerBlack);
        place(dlyTactR, "Tact R", 446, 568, 68, 74, Knob::PointerBlack);
        place(dlyTone, "Tone", 516, 568, 68, 74, Knob::PointerBrown);

        place(revMix, "Mix", 600, 568, 68, 74, Knob::PointerIvory);
        place(revSize, "Size", 670, 568, 68, 74);
        place(revDecay, "Decay", 740, 568, 68, 74);
        place(revDamp, "Damp", 810, 568, 68, 74, Knob::PointerBrown);

        place(masterDrive, "Glue", 894, 568, 68, 74, Knob::PointerBrown);
        place(masterGain, "Output", 964, 562, 76, 88, Knob::FlutedSilver);

        // 16-Step Zero-Crossing Gate Strip
        static const SwitchSpec swSeq { "step_on", Type::Toggle };
        place(stepOn, "Seq", 16, 692, 60, 74, Knob::Standard, &swSeq);
        place(stepRate, "Rate", 78, 692, 62, 74, Knob::PointerBlack);
        place(stepDepth, "Depth", 142, 692, 62, 74, Knob::PointerIvory);
        place(stepLp, "Step LP", 206, 692, 62, 74, Knob::PointerBrown);

        constexpr Finish colours[4] { Finish::Ivory, Finish::Ochre, Finish::Ivory, Finish::Brick };
        for (size_t i = 0; i < numSteps; ++i)
        {
            const auto param = static_cast<Param>(gate01 + static_cast<int>(i));
            const auto* id = dynamic_cast<const juce::AudioProcessorParameterWithID*>(synth.allParams[param]);
            stepSpecs[i] = { id->paramID, Type::Latch, colours[i / 4] };
            const auto num = juce::String(static_cast<int>(i + 1)).paddedLeft('0', 2);
            place(param, num, 276 + static_cast<int>(i) * 57, 698, 52, 70, Knob::Standard, &stepSpecs[i]);
        }
    }

    void paint(juce::Graphics& g) override
    {
        BasePluginEditor::paint(g);
        auto& ui = hardware();

        // Dividers
        for (int x : { 326, 550, 862 }) ui.drawSectionDivider(g, x, 50, 320);
        for (int x : { 230, 506, 762 }) ui.drawSectionDivider(g, x, 336, 526);
        for (int x : { 228, 590, 884 }) ui.drawSectionDivider(g, x, 542, 654);

        auto groove = [&](int y)
        {
            g.setColour(juce::Colour(0xFF151412));
            g.drawHorizontalLine(y, 12, 1188);
            g.setColour(juce::Colour(0xFF494741));
            g.drawHorizontalLine(y + 1, 12, 1188);
        };
        groove(326);
        groove(534);
        groove(660);

        auto title = [&](const char* txt, int x, int y, int w)
        {
            g.setColour(juce::Colour(0xFFD9D4C8));
            g.setFont(ui.makeBoldFont(11.5f));
            g.drawText(txt, x, y, w, 18, juce::Justification::centred);
        };
        title("OSC / COMPLEX", 12, 50, 312);
        title("TIMBRE / FOLD", 330, 50, 218);
        title("FILTER (ZDF)", 554, 50, 306);
        title("LOW-PASS GATE (292)", 866, 50, 322);

        title("AMP ENV", 16, 336, 208);
        title("ENV 2 / FUNC GEN", 236, 336, 264);
        title("LFO / UNCERTAINTY", 512, 336, 244);
        title("MOD MATRIX", 768, 336, 420);

        title("CHORUS", 12, 542, 214);
        title("DELAY (BPM)", 232, 542, 356);
        title("PLATE REVERB", 594, 542, 288);
        title("MASTER", 888, 542, 300);
        title("16-STEP GATE", 12, 668, 256);

        // Mod Matrix target sub-headers
        g.setFont(ui.makeMediumFont(9.5f));
        g.setColour(juce::Colour(0xFFE3A145));
        const char* targets[6] { "PITCH", "SHAPE", "FM", "FOLD", "CUTOFF", "LPG" };
        constexpr int colX[3] { 772, 912, 1052 };
        for (size_t s = 0; s < 6; ++s)
            g.drawText(targets[s], colX[s % 3], s < 3 ? 355 : 439, 130, 12, juce::Justification::centred);

        // Routing silkscreen hints
        g.setFont(ui.makeRegularFont(9.5f));
        g.setColour(juce::Colour(0xFF9F9A8E));
        g.drawText("SERIAL: FLT -> LPG", 560, 274, 106, 18, juce::Justification::centredRight);
        g.drawText("PAR: FLT + LPG", 748, 274, 106, 18, juce::Justification::centredLeft);

        // Live Amber Oscilloscope bezel (x=338..540, y=244..314)
        const juce::Rectangle<float> scope(338.0f, 244.0f, 202.0f, 70.0f);
        g.setColour(juce::Colour(0xFF494741));
        g.fillRoundedRectangle(scope.translated(0.0f, 1.0f), 4.0f);
        g.setColour(juce::Colour(0xFF141311));
        g.fillRoundedRectangle(scope, 4.0f);
        g.setColour(juce::Colour(0xFF1B1915));
        g.fillRoundedRectangle(scope.reduced(3.0f), 3.0f);
        g.setColour(juce::Colour(0xFF332D22));
        g.drawHorizontalLine(static_cast<int>(scope.getCentreY()), scope.getX() + 5.0f, scope.getRight() - 5.0f);
        for (int gx = 1; gx < 4; ++gx)
        {
            const float px = scope.getX() + scope.getWidth() * static_cast<float>(gx) * 0.25f;
            g.drawVerticalLine(static_cast<int>(px), scope.getY() + 5.0f, scope.getBottom() - 5.0f);
        }
        juce::Path trace;
        const int wi = synth.scopeWrite.load(std::memory_order_relaxed);
        const float midY = scope.getCentreY();
        const float ampY = scope.getHeight() * 0.40f;
        for (size_t i = 0; i < scopeSize; ++i)
        {
            const int idx = (wi + static_cast<int>(i)) & static_cast<int>(scopeSize - 1);
            const float s = juce::jlimit(-1.0f, 1.0f, synth.scopeRing[static_cast<size_t>(idx)].load(std::memory_order_relaxed));
            const float px = scope.getX() + 5.0f + (scope.getWidth() - 10.0f) * static_cast<float>(i) / static_cast<float>(scopeSize - 1);
            const float py = midY - s * ampY;
            if (i == 0) trace.startNewSubPath(px, py);
            else trace.lineTo(px, py);
        }
        g.setColour(juce::Colour(0xFFE3A145).withAlpha(0.28f));
        g.strokePath(trace, juce::PathStrokeType(3.2f));
        g.setColour(juce::Colour(0xFFF3BA60));
        g.strokePath(trace, juce::PathStrokeType(1.4f));

        // Buchla 292 Vactrol Glow cell indicator (x=992..1174, y=184..242)
        const float glow = synth.lpgGlow.load(std::memory_order_relaxed);
        const juce::Rectangle<float> cell(992.0f, 184.0f, 182.0f, 54.0f);
        g.setColour(juce::Colour(0xFF151412));
        g.fillRoundedRectangle(cell, 4.0f);
        g.setColour(juce::Colour(0xFF211F1B));
        g.fillRoundedRectangle(cell.reduced(2.0f), 3.0f);
        ui.drawIndicatorLamp(g, { cell.getX() + 12.0f, cell.getCentreY() - 9.0f, 18.0f, 18.0f }, glow > 0.05f,
                             juce::Colour(0xFFD9953B).interpolatedWith(juce::Colour(0xFFFFD480), glow));
        g.setColour(juce::Colour(0xFFD9D4C8));
        g.setFont(ui.makeMediumFont(10.0f));
        g.drawText("VACTROL CELL", static_cast<int>(cell.getX() + 36), static_cast<int>(cell.getY() + 8), 132, 14,
                   juce::Justification::left);
        const juce::Rectangle<float> bar(cell.getX() + 36.0f, cell.getY() + 28.0f, 132.0f, 12.0f);
        g.setColour(juce::Colour(0xFF0E0D0B));
        g.fillRoundedRectangle(bar, 2.0f);
        if (glow > 0.005f)
        {
            g.setColour(juce::Colour(0xFFD9953B).withAlpha(0.35f + 0.65f * glow));
            g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * glow).reduced(1.0f), 1.5f);
        }

        // Brief hardware legend in Col 4 Row C
        g.setColour(juce::Colour(0xFF8C877C));
        g.setFont(ui.makeRegularFont(9.5f));
        g.drawFittedText("Offset 100% = open pad path.\nLower Offset + raise Strike for\nBuchla 292 plucked decays.",
                         880, 256, 294, 52, juce::Justification::centred, 3);

        // VU Meter + Peak LED
        ui.drawVUMeter(g, { 1046.0f, 564.0f, 138.0f, 78.0f }, synth.vuLevel.load(std::memory_order_relaxed));
        ui.drawIndicatorLamp(g, { 1168.0f, 544.0f, 12.0f, 12.0f },
                             synth.peakFlag.load(std::memory_order_relaxed) > 0.5f, juce::Colour(0xFFE44C35));

        // 16-Step running amber LED lamps
        const int step = synth.runningStep.load(std::memory_order_relaxed);
        for (size_t i = 0; i < numSteps; ++i)
        {
            const float cx = 276.0f + static_cast<float>(i) * 57.0f + 26.0f;
            ui.drawIndicatorLamp(g, { cx - 7.0f, 676.0f, 14.0f, 14.0f }, step == static_cast<int>(i));
        }
    }

private:
    void refreshMeters() override
    {
        repaint(336, 242, 206, 74);    // live oscilloscope
        repaint(990, 182, 186, 58);    // vactrol cell glow
        repaint(1042, 540, 146, 106);  // VU meter + peak LED
        repaint(272, 672, 916, 22);    // 16-step running LEDs
    }

    PluginProcessor& synth;
    std::array<SwitchSpec, numSteps> stepSpecs {};
};

juce::AudioProcessorEditor* PluginProcessor::createEditor() { return new Editor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new PluginProcessor(); }
