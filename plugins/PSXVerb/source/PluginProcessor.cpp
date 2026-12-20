#include "PluginProcessor.h"
#include <juce_dsp/juce_dsp.h>
#include "BasePluginEditor.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

namespace
{

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kLn10 = 2.30258509299404568402;
constexpr double kDbToLn = kLn10 / 20.0;
constexpr double kClampMinDb = -36.0;       // CLAMP 100% ceiling (0% = OFF)
constexpr double kClampMaxKneeDb = 12.0;    // Soft-to-hard knee width (always strictly <= ceiling)
constexpr double kSafetyCeilingLin = 2.0;   // AGENTS.md §7 mandatory guard: hard clamp to [-2.0, 2.0] (+6 dBFS)
constexpr double kMaxApfFeedback = 0.92;    // Maps 0-100% APF FB knob strictly below 1.0 (always decays)
constexpr double kTankSoftKnee16 = 28672.0; // 0.875 * 32768 (-1.16 dBFS): flat below, soft tanh above

inline bool finiteValue(double x) noexcept
{
    const auto bits = std::bit_cast<uint64_t>(x);
    return (bits & 0x7ff0000000000000ull) != 0x7ff0000000000000ull;
}

inline double sanitize(double x) noexcept
{
    return finiteValue(x) ? x : 0.0;
}

// /fp:fast-safe state guard: resets NaN/Inf and runaway finite magnitudes to 0.
inline double sanitizeState(double x, double limit = 100.0) noexcept
{
    return (finiteValue(x) && x >= -limit && x <= limit) ? x : 0.0;
}

// /fp:fast-safe clamp: NaN/Inf becomes 0; finite values are clamped to [-limit, limit].
inline double clampSafe(double x, double limit) noexcept
{
    if (!finiteValue(x)) return 0.0;
    return x < -limit ? -limit : (x > limit ? limit : x);
}

// Keep native filter state bounded even when hostile input reaches a filter.
inline double processFilter(juce::dsp::StateVariableTPTFilter<double>& filter, double input) noexcept
{
    const double output = filter.processSample(0, clampSafe(input, 100.0));
    if (!finiteValue(output) || output < -100.0 || output > 100.0)
    {
        filter.reset();
        return 0.0;
    }
    return output;
}

// Transparent below +/-knee, C1-continuous tanh soft saturation asymptoting to +/-ceil.
inline double softClipKnee(double x, double knee, double ceil) noexcept
{
    const double s = clampSafe(x, 1.0e9);
    const double span = ceil - knee;
    if (s > knee)  return knee + span * std::tanh((s - knee) / span);
    if (s < -knee) return -knee - span * std::tanh((-s - knee) / span);
    return s;
}

inline int32_t clamp16(int32_t v) noexcept
{
    return v < -32768 ? -32768 : (v > 32767 ? 32767 : v);
}

inline uint32_t nextXorshift(uint32_t& state) noexcept
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    if (state == 0) state = 1;
    return state;
}

inline double nextTpdfUnit(uint32_t& state) noexcept
{
    const double u1 = static_cast<double>(nextXorshift(state)) * (1.0 / 4294967296.0);
    const double u2 = static_cast<double>(nextXorshift(state)) * (1.0 / 4294967296.0);
    return u1 - u2; // [-1.0, +1.0] triangular PDF
}

template <typename T>
inline double ditherOffset(uint32_t& state) noexcept
{
    constexpr double scale = (sizeof(T) == 4) ? 5.5e-36 : 1.1e-44;
    return (static_cast<double>(nextXorshift(state)) - 2147483648.0) * scale;
}

inline double catmullRom4(double xm1, double x0, double x1, double x2, double t) noexcept
{
    const double c0 = x0;
    const double c1 = 0.5 * (x1 - xm1);
    const double c2 = xm1 - 2.5 * x0 + 2.0 * x1 - 0.5 * x2;
    const double c3 = 0.5 * (x2 - xm1) + 1.5 * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + c0;
}

inline double vxPitchToRatio(float semitones) noexcept
{
    return juce::jlimit(0.25, 4.0, std::exp2(static_cast<double>(semitones) / 12.0));
}

inline juce::String formatVxPitch(float semitones)
{
    const double st = juce::jlimit(-24.0, 24.0, static_cast<double>(semitones));
    char buf[24] {};
    if (std::abs(st) < 0.05)
        std::snprintf(buf, sizeof(buf), "0.0 st");
    else
        std::snprintf(buf, sizeof(buf), "%+.1f st", st);
    return buf;
}

constexpr float kConsoleMuteDb = -60.0f;
constexpr int kStandardKnobDragPx = 250; // JUCE Slider default (pixelsForFullDragExtent)

inline double dbToLinearGain(float db) noexcept
{
    if (db <= kConsoleMuteDb + 0.05f) return 0.0;
    return std::exp(static_cast<double>(db) * kDbToLn);
}

inline juce::String formatDbLevel(float db)
{
    if (db <= kConsoleMuteDb + 0.05f) return "-inf dB";
    char buf[24] {};
    if (std::abs(db) < 0.05f)
        std::snprintf(buf, sizeof(buf), "0.0 dB");
    else
        std::snprintf(buf, sizeof(buf), "%+.1f dB", db);
    return buf;
}

inline juce::String formatFreqHz(float hz)
{
    if (hz >= 1000.0f)
        return juce::String(hz * 0.001f, 2) + " kHz";
    return juce::String(juce::roundToInt(hz)) + " Hz";
}

inline juce::String formatTankToneHz(float alpha)
{
    if (alpha >= 0.9985f) return "OFF";
    const double a = juce::jlimit(0.05, 0.9985, static_cast<double>(alpha));
    const double fc = -std::log(1.0 - a) * (22050.0 / kTwoPi);
    return formatFreqHz(static_cast<float>(fc));
}

// True logarithmic mapping: equal angular travel = equal ratio / octaves (ISO 266).
inline juce::NormalisableRange<float> makeLogRange(float lo, float hi, float snapStep = 0.0f)
{
    const double lnRatio = std::log(static_cast<double>(hi) / static_cast<double>(lo));
    return juce::NormalisableRange<float>(
        lo, hi,
        [lnRatio](float s, float e, float u) noexcept
        {
            if (u <= 0.0f) return s;
            if (u >= 1.0f) return e;
            return juce::jlimit(s, e, static_cast<float>(static_cast<double>(s) * std::exp(static_cast<double>(u) * lnRatio)));
        },
        [lnRatio](float s, float e, float v) noexcept
        {
            if (v <= s) return 0.0f;
            if (v >= e) return 1.0f;
            return juce::jlimit(0.0f, 1.0f, static_cast<float>(std::log(static_cast<double>(v) / static_cast<double>(s)) / lnRatio));
        },
        [snapStep](float s, float e, float v) noexcept
        {
            const float c = juce::jlimit(s, e, v);
            return snapStep > 0.0f ? juce::jlimit(s, e, std::round(c / snapStep) * snapStep) : c;
        });
}

// Zero-anchored logarithmic mapping: t(u) = knee * ((hi/knee + 1)^u - 1).
inline juce::NormalisableRange<float> makeShiftedLogRange(float hi, float knee, float snapStep = 0.1f)
{
    const double lnBase = std::log(static_cast<double>(hi) / static_cast<double>(knee) + 1.0);
    return juce::NormalisableRange<float>(
        0.0f, hi,
        [knee, lnBase](float s, float e, float u) noexcept
        {
            if (u <= 0.0f) return s;
            if (u >= 1.0f) return e;
            return juce::jlimit(s, e, static_cast<float>(static_cast<double>(knee) * std::expm1(static_cast<double>(u) * lnBase)));
        },
        [knee, lnBase](float s, float e, float v) noexcept
        {
            if (v <= s) return 0.0f;
            if (v >= e) return 1.0f;
            return juce::jlimit(0.0f, 1.0f, static_cast<float>(std::log1p(static_cast<double>(v) / static_cast<double>(knee)) / lnBase));
        },
        [snapStep](float s, float e, float v) noexcept
        {
            const float c = juce::jlimit(s, e, v);
            return snapStep > 0.0f ? juce::jlimit(s, e, std::round(c / snapStep) * snapStep) : c;
        });
}

// Piecewise-linear console dB taper: -inf (mute) at 0%, 0.0 dB unity at 75% (3/4 travel),
// +12.0 dB at 100%, with ~0.2 dB/px uniform mixing resolution across -20..+12 dB at 250 px.
inline juce::NormalisableRange<float> makeConsoleDbRange()
{
    static constexpr float kU[6]  {  0.00f,  0.15f,  0.35f,  0.55f, 0.75f,  1.00f };
    static constexpr float kDb[6] { -60.0f, -40.0f, -20.0f, -10.0f, 0.0f,  +12.0f };
    return juce::NormalisableRange<float>(
        kConsoleMuteDb, 12.0f,
        [](float s, float e, float u) noexcept
        {
            if (u <= 0.0f) return s;
            if (u >= 1.0f) return e;
            for (int i = 0; i < 5; ++i)
                if (u <= kU[i + 1])
                    return kDb[i] + (kDb[i + 1] - kDb[i]) * ((u - kU[i]) / (kU[i + 1] - kU[i]));
            return e;
        },
        [](float s, float e, float db) noexcept
        {
            if (db <= s) return 0.0f;
            if (db >= e) return 1.0f;
            for (int i = 0; i < 5; ++i)
                if (db <= kDb[i + 1])
                    return kU[i] + (kU[i + 1] - kU[i]) * ((db - kDb[i]) / (kDb[i + 1] - kDb[i]));
            return 1.0f;
        },
        [](float s, float e, float db) noexcept
        {
            return juce::jlimit(s, e, std::round(db * 10.0f) * 0.1f);
        });
}

// PS1 SPU 1-pole vIIR coefficient [0.05..1.0] mapped logarithmically by nominal 22.05 kHz
// cutoff frequency (180 Hz..18 kHz, 100:1 = 2 decades; u=1.0 bypasses LP at alpha=1.0).
inline juce::NormalisableRange<float> makeTankToneRange()
{
    static constexpr double kFmin = 180.0;
    static constexpr double kLnRatio = 4.605170185988091; // ln(18000 / 180)
    static constexpr double kAlphaCeil = 0.99408365;      // 1 - exp(-2*pi*18000/22050)
    return juce::NormalisableRange<float>(
        0.05f, 1.0f,
        [](float s, float e, float u) noexcept
        {
            if (u <= 0.0f) return s;
            if (u >= 0.999f) return e;
            const double fc = kFmin * std::exp(static_cast<double>(u) * kLnRatio);
            const double a = 1.0 - std::exp(-kTwoPi * fc / 22050.0);
            return juce::jlimit(s, e, static_cast<float>(a));
        },
        [](float s, float e, float a) noexcept
        {
            if (a <= s) return 0.0f;
            if (a >= e || a >= 0.999f) return 1.0f;
            if (a >= static_cast<float>(kAlphaCeil)) return 0.999f;
            const double fc = -std::log(1.0 - static_cast<double>(a)) * (22050.0 / kTwoPi);
            return juce::jlimit(0.0f, 0.999f, static_cast<float>(std::log(std::max(kFmin, fc) / kFmin) / kLnRatio));
        },
        [](float s, float e, float a) noexcept
        {
            return juce::jlimit(s, e, std::round(a * 10000.0f) * 0.0001f);
        });
}

inline juce::String formatMs(float ms)
{
    return ms < 10.0f ? (juce::String(ms, 1) + " ms") : (juce::String(juce::roundToInt(ms)) + " ms");
}

inline float presetTankTone(const psxspu::ReverbPreset& p) noexcept
{
    return juce::jlimit(0.05f, 1.0f, static_cast<float>(psxspu::regSigned(p.regs[psxspu::R_vIIR])) / 32768.0f);
}

inline float presetWallFb(const psxspu::ReverbPreset& p) noexcept
{
    return juce::jlimit(-0.88f, 0.88f, static_cast<float>(psxspu::regSigned(p.regs[psxspu::R_vWALL])) / 32768.0f);
}

inline float presetApfGain(const psxspu::ReverbPreset& p, psxspu::RevRegIdx idx) noexcept
{
    const double hw = static_cast<double>(psxspu::regSigned(p.regs[idx])) / 32768.0;
    return juce::jlimit(0.0f, 1.0f, static_cast<float>(hw / kMaxApfFeedback));
}

inline float presetApfMs(const psxspu::ReverbPreset& p, psxspu::RevRegIdx idx) noexcept
{
    return juce::jlimit(0.0f, 300.0f, static_cast<float>(p.regs[idx]) * 4000.0f / 22050.0f);
}

inline uint32_t presetCombDiffRegs(const psxspu::ReverbPreset& p, size_t k, bool right) noexcept
{
    uint16_t wr = 0;
    uint16_t rd = 0;
    switch (k)
    {
        case 0: wr = p.regs[right ? psxspu::R_mRSAME : psxspu::R_mLSAME]; rd = p.regs[right ? psxspu::R_mRCOMB1 : psxspu::R_mLCOMB1]; break;
        case 1: wr = p.regs[right ? psxspu::R_mRSAME : psxspu::R_mLSAME]; rd = p.regs[right ? psxspu::R_mRCOMB2 : psxspu::R_mLCOMB2]; break;
        case 2: wr = p.regs[right ? psxspu::R_mRDIFF : psxspu::R_mLDIFF]; rd = p.regs[right ? psxspu::R_mRCOMB3 : psxspu::R_mLCOMB3]; break;
        default: wr = p.regs[right ? psxspu::R_mRDIFF : psxspu::R_mLDIFF]; rd = p.regs[right ? psxspu::R_mRCOMB4 : psxspu::R_mLCOMB4]; break;
    }
    return wr > rd ? static_cast<uint32_t>(wr - rd) : 0u;
}

inline float presetCombMs(const psxspu::ReverbPreset& p, size_t k) noexcept
{
    if (p.regs[psxspu::R_vCOMB1 + static_cast<int>(k)] == 0u)
        return 0.0f;
    const float maxMs = (k == 0) ? 800.0f : 250.0f;
    return juce::jlimit(0.5f, maxMs, static_cast<float>(presetCombDiffRegs(p, k, false)) * 4000.0f / 22050.0f);
}

inline double envAtkMs(int idx) noexcept
{
    const double t = static_cast<double>(juce::jlimit(0, 31, idx)) / 31.0;
    return 1.0 + 2499.0 * std::pow(t, 2.5);
}

inline double envDecMs(int idx) noexcept
{
    const double t = static_cast<double>(juce::jlimit(0, 15, idx)) / 15.0;
    return 10.0 + 2990.0 * std::pow(t, 2.2);
}

inline double envRelMs(int idx) noexcept
{
    const double t = static_cast<double>(juce::jlimit(0, 31, idx)) / 31.0;
    return 15.0 + 3985.0 * std::pow(t, 2.4);
}

inline juce::String formatEnvMs(double ms)
{
    if (ms >= 1000.0) return juce::String(ms * 0.001, 2) + " s";
    if (ms >= 100.0)  return juce::String(juce::roundToInt(ms)) + " ms";
    return juce::String(ms, 1) + " ms";
}

inline float envPlayheadPos(int atkIdx, int decIdx, int relIdx, int stage, double stagePos) noexcept
{
    const float a = std::max(0.06f, static_cast<float>(atkIdx) / 31.0f * 0.25f);
    const float d = std::max(0.06f, static_cast<float>(decIdx) / 15.0f * 0.25f);
    const float r = std::max(0.06f, static_cast<float>(relIdx) / 31.0f * 0.25f);
    const float s = std::max(0.10f, 1.0f - (a + d + r));
    const float t = juce::jlimit(0.0f, 1.0f, static_cast<float>(stagePos));
    switch (stage)
    {
        case 1: return a * t;
        case 2: return a + d * t;
        case 3: return a + d + s * 0.5f;
        case 4: return a + d + s + r * t;
        default: return -1.0f;
    }
}

inline void ensureZeroed(std::vector<double>& buf, size_t len)
{
    if (buf.size() != len)
        buf.resize(len);
    std::fill(buf.begin(), buf.end(), 0.0);
}

} // namespace

// =============================================================================
// Post-SPU Shaping Helpers (Schroeder Allpass)
// =============================================================================
double PluginProcessor::AllpassLine::process(double x, double g) noexcept
{
    if (buf.empty()) return x;
    const double delayed = sanitizeState(buf[pos], 10.0);
    const double s = clampSafe(x, 100.0);
    const double y = sanitize(-g * s + delayed);
    // Flat below +/-1.0, tanh knee above bounds the feedback loop state to +/-1.5.
    buf[pos] = softClipKnee(s + g * y, 1.0, 1.5);
    if (++pos >= buf.size()) pos = 0;
    return y;
}

double PluginProcessor::PeakLimiter::process(double& l, double& r, double threshDb, double kneeDb,
                                             double threshLin, double kneeStartLin, double kneeEndLin,
                                             int holdSamples, double relCoef) noexcept
{
    l = sanitize(l);
    r = sanitize(r);
    grDb = clampSafe(grDb, 144.0);
    if (grDb < 0.0) grDb = 0.0;

    const double pk = std::min(std::max(std::abs(l), std::abs(r)), 1.0e6);
    double targetGrDb = 0.0;
    if (pk > kneeStartLin)
    {
        const double inDb = 20.0 * std::log10(pk);
        if (pk >= kneeEndLin || kneeDb <= 1e-6)
        {
            targetGrDb = std::max(0.0, inDb - threshDb);
        }
        else
        {
            const double over = inDb - (threshDb - 0.5 * kneeDb);
            targetGrDb = (over * over) / (2.0 * kneeDb);
        }
    }

    if (targetGrDb > grDb)
    {
        grDb = targetGrDb;
        holdCounter = holdSamples;
    }
    else if (targetGrDb > 0.0 && targetGrDb == grDb)
    {
        holdCounter = holdSamples;
    }
    else if (holdCounter > 0)
    {
        --holdCounter;
    }
    else
    {
        grDb *= relCoef;
        if (grDb < 1e-6) grDb = 0.0;
    }

    if (grDb > 0.0)
    {
        const double g = std::exp(-grDb * kDbToLn);
        l *= g;
        r *= g;
    }
    l = clampSafe(l, kSafetyCeilingLin);
    r = clampSafe(r, kSafetyCeilingLin);
    return grDb;
}

void PluginProcessor::PeakLimiter::releaseOnly(double& l, double& r, double relCoef) noexcept
{
    holdCounter = 0;
    if (!finiteValue(grDb) || grDb <= 0.0)
    {
        grDb = 0.0;
        return;
    }
    grDb *= relCoef;
    if (grDb < 1e-6)
    {
        grDb = 0.0;
        return;
    }
    const double g = std::exp(-grDb * kDbToLn);
    l *= g;
    r *= g;
}

// =============================================================================
// PS1 SPU ADSR Envelope Follower (44.1 kHz, block-precomputed coefficients)
// =============================================================================
PluginProcessor::SpuEnv::Coeffs PluginProcessor::SpuEnv::makeCoeffs(int atkIdx, int decIdx,
                                                                    int susIdx, int relIdx) noexcept
{
    constexpr double kTickMs = 1000.0 / 44100.0;
    Coeffs c;
    c.atkRate = kTickMs / std::max(0.5, envAtkMs(atkIdx));

    const double decMs = envDecMs(decIdx);
    c.decCoef = 1.0 - std::exp(-1.0 / std::max(1.0, (decMs * 0.30) / kTickMs));
    c.decMinStep = kTickMs / std::max(1.0, decMs * 3.0);

    c.susTarget = juce::jlimit(0.0625, 1.0, static_cast<double>(juce::jlimit(0, 15, susIdx) + 1) / 16.0);

    const double relMs = envRelMs(relIdx);
    c.relCoef = 1.0 - std::exp(-1.0 / std::max(1.0, (relMs * 0.32) / kTickMs));
    c.relMinStep = kTickMs / std::max(1.0, relMs * 2.5);
    c.relLinStep = kTickMs / std::max(0.5, relMs);
    return c;
}

double PluginProcessor::SpuEnv::step44k(bool trigger, bool retrigger, bool expMode, const Coeffs& c) noexcept
{
    if ((trigger && !gateOpen) || (trigger && retrigger && gateOpen))
    {
        gateOpen = true;
        stage = EnvStage::Attack;
        stagePos = level;
    }
    else if (!trigger && gateOpen)
    {
        gateOpen = false;
        if (stage != EnvStage::Idle)
        {
            stage = EnvStage::Release;
            relStartLevel = std::max(0.01, level);
            stagePos = 0.0;
        }
    }

    if (stage == EnvStage::Idle)
    {
        level = 0.0;
        stagePos = 0.0;
        return 0.0;
    }

    if (stage == EnvStage::Sustain)
    {
        const double diff = c.susTarget - level;
        level += diff * 0.02;
        if (std::abs(diff) < 1e-4) level = c.susTarget;
        stagePos = 0.5;
        return level;
    }

    if (stage == EnvStage::Attack)
    {
        // PS1 fake-exponential attack slows to 1/4 rate above 75% (6000h / 8000h).
        level += (expMode && level > 0.75) ? (c.atkRate * 0.25) : c.atkRate;
        if (level >= 1.0)
        {
            level = 1.0;
            stage = EnvStage::Decay;
            stagePos = 0.0;
        }
        else
        {
            stagePos = level;
        }
        return level;
    }

    if (stage == EnvStage::Decay)
    {
        level += (c.susTarget - level) * c.decCoef - c.decMinStep * 0.25;
        const double span = std::max(0.01, 1.0 - c.susTarget);
        if (level <= c.susTarget + 0.001)
        {
            level = c.susTarget;
            stage = EnvStage::Sustain;
            stagePos = 0.5;
        }
        else
        {
            stagePos = juce::jlimit(0.0, 1.0, (1.0 - level) / span);
        }
        return level;
    }

    if (expMode)
        level -= level * c.relCoef + c.relMinStep * 0.15;
    else
        level -= c.relLinStep;

    if (level <= 0.0005)
    {
        level = 0.0;
        stage = EnvStage::Idle;
        stagePos = 0.0;
    }
    else
    {
        stagePos = juce::jlimit(0.0, 1.0, 1.0 - (level / std::max(0.01, relStartLevel)));
    }
    return level;
}

// =============================================================================
// Constructor & Grouped Parameter Registration (55 parameters, Hall default)
// =============================================================================
PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto addTo = [&](juce::AudioProcessorParameterGroup& group, Param idx, auto uptr)
    {
        auto* raw = uptr.get();
        allParams[idx] = raw;
        group.addChild(std::move(uptr));
        return raw;
    };

    const auto pctRange = juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f);
    const auto biRange = juce::NormalisableRange<float>(-1.0f, 1.0f, 0.001f);
    const auto fmtPct = [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; };
    const auto fmtSignedFloatPct = [](float v, int) { return juce::String::formatted("%+.0f%%", v * 100.0f); };

    // Preset (selects the 21 internal RAM-offset registers; clicking an LED also loads the 14 reverb knobs)
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>("preset", "Preset", " | ");
        juce::StringArray names;
        for (const auto& pr : psxspu::kReverbPresets)
            names.add(pr.name);
        pRevPreset = addTo(*group, revPreset, std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("rev_preset", 1), "Reverb Preset", names, psxspu::kDefaultPresetIndex));
        addParameterGroup(std::move(group));
    }

    // ADPCM & Pitch
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>("adpcm_pitch", "ADPCM & Pitch", " | ");
        pAdpcmOn = addTo(*group, adpcmOn, std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("adpcm_on", 1), "ADPCM Enable", false));
        pAdpcmAmt = addTo(*group, adpcmAmt, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("adpcm_amt", 1), "ADPCM Amount", pctRange, 1.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        pAdpcmShift = addTo(*group, adpcmShift, std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID("adpcm_shift", 1), "ADPCM Shift", 0, 13, 0,
            juce::AudioParameterIntAttributes().withStringFromValueFunction(
                [](int v, int) { return v == 0 ? juce::String("AUTO") : ("Shift " + juce::String(v - 1)); })));
        pAdpcmClamp = addTo(*group, adpcmClamp, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("adpcm_clamp", 1), "ADPCM Clamp", pctRange, 0.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                [](float v, int)
                {
                    if (v <= 1e-4f) return juce::String("OFF");
                    return juce::String::formatted("%.1f dB", kClampMinDb * static_cast<double>(v));
                })));
        pVxPitch = addTo(*group, vxPitch, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("vx_pitch", 1), "Pitch Shift",
            juce::NormalisableRange<float>(-24.0f, 24.0f, 0.01f), 0.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                [](float v, int) { return formatVxPitch(v); })));
        pGaussOn = addTo(*group, gaussOn, std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("gauss_on", 1), "Gaussian Interp", true));
        pPmonAmt = addTo(*group, pmonAmt, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("pmon_amt", 1), "Pitch Mod Depth", pctRange, 0.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        pPmonGlitch = addTo(*group, pmonGlitch, std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("pmon_glitch", 1), "PMON Sign Wrap", false));
        addParameterGroup(std::move(group));
    }

    // SPU 16-bit LFSR Noise
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>("noise", "SPU 16-bit LFSR Noise", " | ");
        pNoiseShift = addTo(*group, noiseShift, std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID("noise_shift", 1), "Noise Clock Shift", 0, 15, 9,
            juce::AudioParameterIntAttributes().withStringFromValueFunction(
                [](int v, int) { return "S" + juce::String(v); })));
        pNoiseStep = addTo(*group, noiseStep, std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID("noise_step", 1), "Noise Step", 4, 15, 4,
            juce::AudioParameterIntAttributes().withStringFromValueFunction(
                [this](int v, int)
                {
                    if (v > 7 && (pNoiseExt == nullptr || !pNoiseExt->get()))
                        return juce::String("7x CAP");
                    return juce::String(v) + "x";
                })));
        pNoiseMix = addTo(*group, noiseMix, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("noise_mix", 1), "Noise Mix", pctRange, 0.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        pNoiseFollow = addTo(*group, noiseFollow, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("noise_follow", 1), "Noise Follow", pctRange, 0.5f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        pNoiseToRev = addTo(*group, noiseToRev, std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("noise_to_rev", 1), "Noise To Reverb", true));
        pNoiseExt = addTo(*group, noiseExt, std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("noise_ext", 1), "Noise Ext Step", false));
        addParameterGroup(std::move(group));
    }

    // Envelope & Sweep
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>("env_sweep", "Env & Sweep", " | ");
        pEnvOn = addTo(*group, envOn, std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("env_on", 1), "ADSR Enable", false));
        pEnvExp = addTo(*group, envExp, std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("env_exp", 1), "ADSR Exp Mode", true));
        pEnvHold = addTo(*group, envHold, std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("env_hold", 1), "ADSR Hold Gate", false));
        pEnvAtk = addTo(*group, envAtk, std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID("env_atk", 1), "Attack", 0, 31, 8,
            juce::AudioParameterIntAttributes().withStringFromValueFunction(
                [](int v, int) { return formatEnvMs(envAtkMs(v)); })));
        pEnvDec = addTo(*group, envDec, std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID("env_dec", 1), "Decay", 0, 15, 5,
            juce::AudioParameterIntAttributes().withStringFromValueFunction(
                [](int v, int) { return formatEnvMs(envDecMs(v)); })));
        pEnvSus = addTo(*group, envSus, std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID("env_sus", 1), "Sustain Level", 0, 15, 8,
            juce::AudioParameterIntAttributes().withStringFromValueFunction(
                [](int v, int) { return juce::String(juce::roundToInt(static_cast<double>(v + 1) * 100.0 / 16.0)) + "%"; })));
        pEnvRel = addTo(*group, envRel, std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID("env_rel", 1), "Release", 0, 31, 12,
            juce::AudioParameterIntAttributes().withStringFromValueFunction(
                [](int v, int) { return formatEnvMs(envRelMs(v)); })));
        pSweepAmt = addTo(*group, sweepAmt, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("sweep_amt", 1), "Sweep Depth", biRange, 0.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtSignedFloatPct)));
        addParameterGroup(std::move(group));
    }

    const auto& hall = psxspu::kReverbPresets[psxspu::kDefaultPresetIndex];
    const auto fmtMs = [](float v, int) { return formatMs(v); };
    const auto fmtApfMs = [](float v, int) { return v <= 0.0f ? juce::String("0 ms") : formatMs(v); };
    const auto fmtDb = [](float v, int) { return formatDbLevel(v); };
    const auto parseDb = [](const juce::String& s)
    {
        if (s.containsIgnoreCase("inf")) return kConsoleMuteDb;
        return juce::jlimit(kConsoleMuteDb, 12.0f, s.getFloatValue());
    };
    const auto dbAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction(fmtDb)
        .withValueFromStringFunction(parseDb);

    // Reverb Core
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>("reverb_core", "Reverb Core", " | ");
        pRevClock = addTo(*group, revClock, std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("rev_clock", 1), "Reverb Sample Rate",
            juce::StringArray{ "22.05 kHz", "11.03 kHz", "Host Rate" }, 0));
        pRevBits = addTo(*group, revBits, std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("rev_bits", 1), "Reverb Bit Depth",
            juce::StringArray{ "16-bit PCM", "8-bit PCM", "32-bit Float" }, 0));
        pRevFreeze = addTo(*group, revFreeze, std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("rev_freeze", 1), "Reverb Freeze", false));
        pVIir = addTo(*group, reg_vIIR, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("vIIR", 1), "Tank Tone",
            makeTankToneRange(), presetTankTone(hall),
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                [](float v, int) { return formatTankToneHz(v); })));
        pVWall = addTo(*group, reg_vWALL, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("vWALL", 1), "Wall Feedback",
            juce::NormalisableRange<float>(-0.88f, 0.88f, 0.001f), presetWallFb(hall),
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtSignedFloatPct)));
        pRevXfeed = addTo(*group, revXfeed, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("rev_xfeed", 1), "Stereo Crossfeed", pctRange, 0.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        const auto comb1Range = makeShiftedLogRange(800.0f, 0.5f, 0.1f);
        const auto combSubRange = makeShiftedLogRange(250.0f, 0.5f, 0.1f);
        const char* combIds[4]   { "comb_time1", "comb_time2", "comb_time3", "comb_time4" };
        const char* combNames[4] { "Comb 1 Time", "Comb 2 Time", "Comb 3 Time", "Comb 4 Time" };
        for (size_t k = 0; k < 4; ++k)
        {
            pCombTime[k] = addTo(*group, static_cast<Param>(combTime1 + static_cast<int>(k)),
                std::make_unique<juce::AudioParameterFloat>(
                    juce::ParameterID(combIds[k], 1), combNames[k],
                    (k == 0) ? comb1Range : combSubRange, presetCombMs(hall, k),
                    juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtMs)));
        }
        const juce::NormalisableRange<float> apfGainRange(0.0f, 1.0f, 0.001f);
        pVApf1 = addTo(*group, reg_vAPF1, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("vAPF1", 1), "APF 1 Feedback", apfGainRange, presetApfGain(hall, psxspu::R_vAPF1),
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        pVApf2 = addTo(*group, reg_vAPF2, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("vAPF2", 1), "APF 2 Feedback", apfGainRange, presetApfGain(hall, psxspu::R_vAPF2),
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        const auto apfTimeRange = makeShiftedLogRange(300.0f, 2.0f, 0.1f);
        pDApf1 = addTo(*group, reg_dAPF1, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("dAPF1", 1), "APF 1 Time", apfTimeRange, presetApfMs(hall, psxspu::R_dAPF1),
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtApfMs)));
        pDApf2 = addTo(*group, reg_dAPF2, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("dAPF2", 1), "APF 2 Time", apfTimeRange, presetApfMs(hall, psxspu::R_dAPF2),
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtApfMs)));
        pRevSkew = addTo(*group, revSkew, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("rev_skew", 1), "Stereo Tap Skew", biRange, 0.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtSignedFloatPct)));
        addParameterGroup(std::move(group));
    }

    // Reverb Shaping (true log ISO-266 frequency/ratio/time ranges matching studio reverbs)
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>("reverb_shaping", "Reverb Shaping", " | ");
        pRevPreDelay = addTo(*group, revPreDelay, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("rev_pre_delay", 1), "Pre-Delay",
            makeShiftedLogRange(500.0f, 5.0f, 0.1f), 0.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                [](float v, int) { return v < 10.0f ? (juce::String(v, 1) + " ms") : (juce::String(juce::roundToInt(v)) + " ms"); })));
        pRevSize = addTo(*group, revSize, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("rev_size", 1), "Reverb Size",
            makeLogRange(0.125f, 8.0f, 0.005f), 1.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                [](float v, int) { return (v < 0.2f ? juce::String(v, 3) : juce::String(v, 2)) + "x"; })));
        pRevDecay = addTo(*group, revDecay, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("rev_decay", 1), "Decay Scale",
            juce::NormalisableRange<float>(0.0f, 2.0f, 0.005f), 1.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        pRevLowCut = addTo(*group, revLowCut, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("rev_lowcut", 1), "Low-Cut Frequency",
            makeLogRange(20.0f, 2000.0f, 1.0f), 20.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                [](float v, int) { return v <= 20.5f ? juce::String("OFF") : formatFreqHz(v); })));
        pRevDamping = addTo(*group, revDamping, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("rev_damping", 1), "Damping Frequency",
            makeLogRange(500.0f, 20000.0f, 1.0f), 20000.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                [](float v, int) { return v >= 19950.0f ? juce::String("OFF") : formatFreqHz(v); })));
        pRevWidth = addTo(*group, revWidth, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("rev_width", 1), "Width",
            juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        pRevDiffusion = addTo(*group, revDiffusion, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("rev_diffusion", 1), "Diffusion", pctRange, 0.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        pRevModRate = addTo(*group, revModRate, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("rev_mod_rate", 1), "Mod Rate",
            makeLogRange(0.05f, 5.0f, 0.01f), 0.45f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                [](float v, int) { return juce::String(v, 2) + " Hz"; })));
        pRevModDepth = addTo(*group, revModDepth, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("rev_mod_depth", 1), "Mod Depth", pctRange, 0.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        addParameterGroup(std::move(group));
    }

    // I/O & Output (console piecewise-linear dB taper: -inf mute, 0.0 dB at 75%, +12.0 dB max)
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>("io", "I/O", " | ");
        const auto consoleDbRange = makeConsoleDbRange();
        pInL = addTo(*group, inGainL, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("in_l", 1), "Input L", consoleDbRange, 0.0f, dbAttrs));
        pInR = addTo(*group, inGainR, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("in_r", 1), "Input R", consoleDbRange, 0.0f, dbAttrs));
        pOutL = addTo(*group, outGainL, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("out_l", 1), "Output L", consoleDbRange, 0.0f, dbAttrs));
        pOutR = addTo(*group, outGainR, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("out_r", 1), "Output R", consoleDbRange, 0.0f, dbAttrs));
        pDryLevel = addTo(*group, dryLevel, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("dry_level", 1), "Dry Level", pctRange, 1.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        pWetLevel = addTo(*group, wetLevel, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wet_level", 1), "Wet Level", pctRange, 1.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        pOutGain = addTo(*group, outGain, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("out_gain", 1), "Output Gain", consoleDbRange, 0.0f, dbAttrs));
        pMonoTv = addTo(*group, monoTv, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("mono_tv", 1), "Mono", pctRange, 0.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        addParameterGroup(std::move(group));
    }

    lowCutSmooth.reset(44100.0, 0.025);
    dampSmooth.reset(44100.0, 0.025);
    lowCutSmooth.setCurrentAndTargetValue(20.0);
    dampSmooth.setCurrentAndTargetValue(20000.0);
    lowCutL.setCutoffFrequency(lowCutSmooth.getCurrentValue()); lowCutR.setCutoffFrequency(lowCutSmooth.getCurrentValue());
    dampL.setCutoffFrequency(dampSmooth.getCurrentValue()); dampR.setCutoffFrequency(dampSmooth.getCurrentValue());
    updateSampleRateCoeffs();
    resetDspState();
}

void PluginProcessor::loadHardwarePreset(int index)
{
    constexpr int count = static_cast<int>(psxspu::kReverbPresets.size());
    if (index < 0 || index >= count)
        return;

    const auto& preset = psxspu::kReverbPresets[static_cast<size_t>(index)];
    pRevPreset->beginChangeGesture();
    pRevPreset->setValueNotifyingHost(static_cast<float>(index) / static_cast<float>(count - 1));
    pRevPreset->endChangeGesture();

    auto setFloatParam = [](juce::AudioParameterFloat* p, float val)
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost(p->convertTo0to1(juce::jlimit(p->range.start, p->range.end, val)));
        p->endChangeGesture();
    };

    setFloatParam(pVIir, presetTankTone(preset));
    setFloatParam(pVWall, presetWallFb(preset));
    for (size_t k = 0; k < 4; ++k)
        setFloatParam(pCombTime[k], presetCombMs(preset, k));
    setFloatParam(pVApf1, presetApfGain(preset, psxspu::R_vAPF1));
    setFloatParam(pVApf2, presetApfGain(preset, psxspu::R_vAPF2));
    setFloatParam(pDApf1, presetApfMs(preset, psxspu::R_dAPF1));
    setFloatParam(pDApf2, presetApfMs(preset, psxspu::R_dAPF2));

    requestClearReverbBuffer();
}

void PluginProcessor::updateSampleRateCoeffs() noexcept
{
    const double sr = currentSampleRate;

    // 2-pole Butterworth anti-aliasing filters for 22.05 kHz and 11.025 kHz SPU clock modes
    aaFilter22L.setCutoffFrequency(std::min(0.42 * 22050.0, 0.44 * sr));
    aaFilter22R.setCutoffFrequency(std::min(0.42 * 22050.0, 0.44 * sr));
    aaFilter11L.setCutoffFrequency(std::min(0.42 * 11025.0, 0.44 * sr));
    aaFilter11R.setCutoffFrequency(std::min(0.42 * 11025.0, 0.44 * sr));

    regCoef = 1.0 - std::exp(-1.0 / (0.025 * sr));
    apfCoef = 1.0 - std::exp(-1.0 / (0.045 * sr));
    sizeCoef = 1.0 - std::exp(-1.0 / (0.110 * sr));
    maxSizeStep = 1.40 / sr;
    blendCoef = 1.0 - std::exp(-1.0 / (0.015 * sr));
    freezeCoef = 1.0 - std::exp(-1.0 / (0.025 * sr));
    pitchCoef = 1.0 - std::exp(-1.0 / (0.015 * sr));
    fadeDownStep = 1.0 / std::max(1.0, 0.018 * sr);
    fadeUpStep = 1.0 / std::max(1.0, 0.025 * sr);
    apfXfadeStep = 1.0 / std::max(1.0, 0.016 * sr);
    combXfadeStep = 1.0 / std::max(1.0, 0.015 * sr);
    limHoldSamples = std::max(1, static_cast<int>(std::llround(0.003 * sr)));
    limRelCoef = std::exp(-1.0 / std::max(1.0, 0.065 * sr));
    dcR = juce::jlimit(0.95, 0.9998, 1.0 - (kTwoPi * 8.0 / sr));
    tankDcR = 1.0 - (kTwoPi * 2.5 / kRevRateBase);
    wetEnvRel = std::exp(-1.0 / (0.045 * sr));
    followAtk = 1.0 - std::exp(-1.0 / (0.004 * sr));
    followRel = 1.0 - std::exp(-1.0 / (0.085 * sr));
    slowAtk = 1.0 - std::exp(-1.0 / (0.045 * sr));
    slowRel = 1.0 - std::exp(-1.0 / (0.220 * sr));
    retrigCoolSamples = std::max(1, static_cast<int>(std::llround(0.110 * sr)));
    lastCompClock = -1;
    lastCompViir = -2.0;
}

void PluginProcessor::clearReverbBuffersNow() noexcept
{
    for (auto& b : combBuf) std::fill(b.begin(), b.end(), 0.0);
    for (auto& b : apfBuf) std::fill(b.begin(), b.end(), 0.0);
    combPos = 0;
    apfPos = 0;
    revPrevOutL = revPrevOutR = 0.0;
    revCurOutL = revCurOutR = 0.0;
    aaFilter22L.reset(); aaFilter22R.reset();
    aaFilter11L.reset(); aaFilter11R.reset();
    dcX1L = dcY1L = 0.0;
    dcX1R = dcY1R = 0.0;
    tankDcX1.fill(0.0);
    tankDcY1.fill(0.0);
    preDelay.reset();
    for (auto& a : diffL) a.reset();
    for (auto& a : diffR) a.reset();
    lowCutL.reset(); lowCutR.reset();
    dampL.reset(); dampR.reset();
    lastWetEnv = 0.0;
}

void PluginProcessor::resetDspState() noexcept
{
    clearReverbBuffersNow();
    revPhase = 0.0;
    tankModPhase = 0.0;

    spuPhase = 0.0;
    noiseTimer = 0;
    noiseLevel = 0;
    lastNoise = 0.0;
    followEnv = 0.0;
    envTrigEnv = 0.0;
    envSlowEnv = 0.0;
    envRetrigCool = 0;
    envPendingRetrig = false;
    sweepPhase = 0.0;

    for (auto& ch : adpcm) ch.reset();
    for (auto& pb : pitchBuf) std::fill(pb.begin(), pb.end(), 0.0);
    pitchWritePos = 0;
    grainPhase = { 0.0, 0.0 };
    smPitchRatio = 1.0;
    smPitchBlend = 0.0;
    smGaussBlend = 1.0;
    pmonEnv = 0.0;
    smFreezeBlend = 0.0;
    smNoiseToRev = 1.0;
    smSweepDepth = 0.0;
    spuEnv.reset();

    smoothInit = false;
    smInL = smInR = smOutL = smOutR = 1.0;
    smAdpcmClamp = 0.0;
    cachedClampAmt = -1.0;
    adpcmLimiter.reset();
    smSizeScale = 1.0;
    smDecayMacro = 1.0;
    smXfeed = 0.0;
    smSkew = 0.0;
    smMonoBlend = 0.0;
    smEnvBlend = 0.0;
    smLowCutBlend = 0.0;
    smDampBlend = 0.0;
    smRegsVol.fill(0.0);

    clearState = 0;
    clearPhase = 1.0;
    clearGain = 1.0;
    clearHoldRemaining = 0.0;
    clearHoldTarget = 0.0;
    modeInit = false;
    lastModeHash = 0;
    apPreset = psxspu::kDefaultPresetIndex;
    modeFadeState = 0;
    modePhase = 1.0;
    modeGain = 1.0;
    modeClearTank = false;
    apClockMode = 0;
    apBitMode = 0;
    apGauss = true;
    apPmonGlitch = false;
    curDapf = { 0x01A5, 0x0139 };
    tgtDapf = { 0x01A5, 0x0139 };
    apfXfadePos = { 0.0, 0.0 };
    apfXfadeActive = { false, false };
    const auto& hall = psxspu::kReverbPresets[psxspu::kDefaultPresetIndex];
    for (size_t k = 0; k < 4; ++k)
    {
        curComb[k] = static_cast<double>(presetCombMs(hall, k));
        tgtComb[k] = curComb[k];
    }
    combXfadePos = { 0.0, 0.0, 0.0, 0.0 };
    combXfadeActive = { false, false, false, false };

    fpdL = 0x783ad71bu;
    fpdR = 0xb67026d3u;
    tankDitherRng = 0x4f1bbcdcu;
    uiPeakHoldSec = 0.0;
    vuBallistic = 0.0;
    vuLevel.store(0.0f, std::memory_order_relaxed);
    peakFlag.store(0.0f, std::memory_order_relaxed);
    envPlayhead.store(-1.0f, std::memory_order_relaxed);
    gateLit.store(false, std::memory_order_relaxed);
    clearRevRequest.store(false, std::memory_order_relaxed);
    clearManualHold.store(false, std::memory_order_relaxed);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    const double overallscale = (finiteValue(sampleRate) && sampleRate > 0.0) ? (sampleRate / 44100.0) : 1.0;
    currentSampleRate = 44100.0 * overallscale;

    // Dynamically scale tank delay capacity for high host sample rates + 8x size + 2:1 skew
    const size_t combLen = juce::jlimit(kMinCombBufLen, kMaxCombBufLen,
                                        static_cast<size_t>(std::ceil(9.2 * currentSampleRate)));
    const size_t apfLen = juce::jlimit(kMinApfBufLen, kMaxApfBufLen,
                                       static_cast<size_t>(std::ceil(3.6 * currentSampleRate)));
    const size_t pitchLen = std::max(kMinPitchBufLen,
                                     static_cast<size_t>(std::ceil(0.060 * currentSampleRate)));

    for (auto& b : combBuf) ensureZeroed(b, combLen);
    for (auto& b : apfBuf) ensureZeroed(b, apfLen);
    for (auto& pb : pitchBuf) ensureZeroed(pb, pitchLen);

    const size_t maxPd = std::max<size_t>(64, static_cast<size_t>(std::ceil(0.510 * currentSampleRate)));
    const juce::dsp::ProcessSpec monoSpec { currentSampleRate, static_cast<juce::uint32>(std::max(1, samplesPerBlock)), 1 };
    const juce::dsp::ProcessSpec stereoSpec { currentSampleRate, static_cast<juce::uint32>(std::max(1, samplesPerBlock)), 2 };
    preDelay.setMaximumDelayInSamples(static_cast<int>(maxPd));
    preDelay.prepare(stereoSpec);
    for (auto* filter : { &aaFilter22L, &aaFilter22R, &aaFilter11L, &aaFilter11R, &lowCutL, &lowCutR, &dampL, &dampR })
    {
        filter->prepare(monoSpec);
        filter->setResonance(0.7071067811865476);
    }
    for (auto* filter : { &lowCutL, &lowCutR })
        filter->setType(juce::dsp::StateVariableTPTFilterType::highpass);
    lowCutSmooth.reset(currentSampleRate, 0.025);
    dampSmooth.reset(currentSampleRate, 0.025);
    lowCutSmooth.setCurrentAndTargetValue(juce::jlimit(10.0, currentSampleRate * 0.44, static_cast<double>(pRevLowCut->get())));
    dampSmooth.setCurrentAndTargetValue(juce::jlimit(10.0, currentSampleRate * 0.44, static_cast<double>(pRevDamping->get())));

    // Compact prime diffuser lengths (~8 ms total at 44.1 kHz) so diffusion smears
    // cleanly without adding sluggish slapback latency.
    constexpr std::array<int, 4> kDiffBaseL { 43, 67, 101, 149 };
    constexpr std::array<int, 4> kDiffBaseR { 53, 83, 113, 167 };
    for (size_t i = 0; i < 4; ++i)
    {
        diffL[i].allocate(static_cast<size_t>(std::llround(kDiffBaseL[i] * overallscale)));
        diffR[i].allocate(static_cast<size_t>(std::llround(kDiffBaseR[i] * overallscale)));
    }

    lowCutL.setCutoffFrequency(lowCutSmooth.getCurrentValue()); lowCutR.setCutoffFrequency(lowCutSmooth.getCurrentValue());
    dampL.setCutoffFrequency(dampSmooth.getCurrentValue()); dampR.setCutoffFrequency(dampSmooth.getCurrentValue());
    updateSampleRateCoeffs();
    resetDspState();
}

void PluginProcessor::reset()
{
    resetDspState();
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto inSet = layouts.getMainInputChannelSet();
    const auto outSet = layouts.getMainOutputChannelSet();
    if (inSet != outSet) return false;
    return inSet == juce::AudioChannelSet::mono() || inSet == juce::AudioChannelSet::stereo();
}

// =============================================================================
// PS1 SPU-ADPCM Block-Predictor Crunch (44.1 kHz SPU-clocked, 28-sample blocks)
// =============================================================================
double PluginProcessor::stepAdpcm44k(AdpcmChannel& ch, double inSample, int shiftSel) noexcept
{
    // Preserve +12 dBFS headroom ([-131072..+131072]) instead of hard-clipping at 0 dBFS,
    // using symmetric 32768.0 scaling for unity dry/wet gain matching.
    constexpr double kInv32k = 1.0 / 32768.0;
    const double dry = clampSafe(inSample, 4.0);
    const int32_t x16 = static_cast<int32_t>(std::llround(dry * 32768.0));
    const double absX = std::abs(static_cast<double>(x16));
    if (absX > ch.blockPeakAmp) ch.blockPeakAmp = absX;
    ch.smoothEnv += (absX - ch.smoothEnv) * 0.005;

    const auto& coeff = psxspu::kAdpcmFilters[static_cast<size_t>(juce::jlimit(0, 4, ch.autoFilter))];
    const int32_t pred = static_cast<int32_t>(
        std::floor((static_cast<double>(coeff[0]) * ch.s1 + static_cast<double>(coeff[1]) * ch.s2 + 32.0) / 64.0));
    const int32_t res = x16 - pred;
    const double absRes = std::abs(static_cast<double>(res));
    if (absRes > ch.peakRes) ch.peakRes = absRes;

    const int32_t autoScale = 1 << (12 - juce::jlimit(0, 12, ch.autoShift));
    double scale = static_cast<double>(autoScale);
    if (shiftSel > 0)
    {
        const double t = static_cast<double>(juce::jlimit(0, 12, shiftSel - 1)) / 12.0;
        const double envRef = std::max(64.0, ch.smoothEnv * 0.65);
        const double maxSafeScale = std::max(scale, envRef);
        const double ratio = maxSafeScale / std::max(1.0, scale);
        scale = std::max(1.0, scale * std::pow(ratio, t));
    }

    // Catastrophic-clip rescue: snap up the 2^k ladder if a transient exceeds 7 * scale
    // so the 4-bit nibble doesn't erase onsets, holding that floor for the rest of the block.
    const double neededScale = absRes / 7.0;
    if (neededScale > scale)
    {
        const int rung = static_cast<int>(std::ceil(std::log2(neededScale)));
        ch.blockScaleFloor = std::max(ch.blockScaleFloor, std::ldexp(1.0, rung));
    }
    scale = std::max(scale, ch.blockScaleFloor);

    const int32_t nibble = juce::jlimit(-8, 7, static_cast<int32_t>(std::llround(static_cast<double>(res) / scale)));
    int32_t recon = static_cast<int32_t>(std::llround(static_cast<double>(nibble) * scale)) + pred;
    recon = juce::jlimit(-131072, 131071, recon);
    if (shiftSel > 0)
    {
        const int32_t envCap = static_cast<int32_t>(std::llround(std::max(absX, ch.smoothEnv * 1.15)));
        recon = juce::jlimit(-envCap, envCap, recon);
    }
    ch.s2 = ch.s1;
    ch.s1 = recon;

    ch.blockBuf[static_cast<size_t>(ch.blockPos)] = x16;
    if (++ch.blockPos >= 28)
    {
        int bestShift = 0;
        for (int s = 12; s >= 0; --s)
        {
            if (ch.peakRes <= static_cast<double>(7 * (1 << (12 - s))))
            {
                bestShift = s;
                break;
            }
        }
        ch.autoShift = bestShift;
        ch.blockPeakAmp = 0.0;
        ch.blockScaleFloor = 0.0;

        // Closed-loop 5-filter search simulating quantized reconstruction error
        // so filter 4 (122, -60) cannot accumulate low-frequency DC drift under heavy crunch.
        const double evalScale = std::max(scale, static_cast<double>(1 << (12 - bestShift)));
        int bestFilt = 0;
        double bestErr = 1e30;
        for (int f = 0; f < 5; ++f)
        {
            const auto& fc = psxspu::kAdpcmFilters[static_cast<size_t>(f)];
            int32_t e1 = ch.encS1;
            int32_t e2 = ch.encS2;
            double err = 0.0;
            for (int i = 0; i < 28; ++i)
            {
                const int32_t target = ch.blockBuf[static_cast<size_t>(i)];
                const int32_t pr = static_cast<int32_t>(
                    std::floor((static_cast<double>(fc[0]) * e1 + static_cast<double>(fc[1]) * e2 + 32.0) / 64.0));
                const int32_t nib = juce::jlimit(-8, 7, static_cast<int32_t>(std::llround(static_cast<double>(target - pr) / evalScale)));
                const int32_t rec = juce::jlimit(-131072, 131071, static_cast<int32_t>(std::llround(static_cast<double>(nib) * evalScale)) + pr);
                const double diff = static_cast<double>(target - rec);
                err += diff * diff;
                e2 = e1;
                e1 = rec;
            }
            if (err < bestErr)
            {
                bestErr = err;
                bestFilt = f;
            }
        }
        ch.autoFilter = bestFilt;
        ch.encS2 = ch.blockBuf[26];
        ch.encS1 = ch.blockBuf[27];
        ch.peakRes = 0.0;
        ch.blockPos = 0;
    }

    return static_cast<double>(recon) * kInv32k;
}

// =============================================================================
// PS1 SPU 16-bit LFSR Noise Generator (44.1 kHz, overflow-safe reload loop)
// =============================================================================
double PluginProcessor::stepNoise44k(int shift, int stepVal) noexcept
{
    noiseTimer -= std::max(1, stepVal);
    const int32_t reload = static_cast<int32_t>(0x20000u >> juce::jlimit(0, 15, shift));
    int guard = 0;
    while (noiseTimer < 0 && guard++ < 8)
    {
        const uint32_t parity = ((noiseLevel >> 15) ^ (noiseLevel >> 12) ^
                                 (noiseLevel >> 11) ^ (noiseLevel >> 10) ^ 1u) & 1u;
        noiseLevel = static_cast<uint16_t>((noiseLevel << 1) | parity);
        noiseTimer += reload;
    }
    if (noiseTimer < 0)
        noiseTimer = 0;
    return static_cast<double>(static_cast<int16_t>(noiseLevel)) / 32768.0;
}

double PluginProcessor::quantizeTankLoop(double v, int bitMode, bool freezeActive) const noexcept
{
    if (freezeActive)
        return softClipKnee(v, 32768.0, 49152.0);
    if (bitMode == 0)
        return juce::jlimit(-32768.0, 32767.0, std::trunc(softClipKnee(v, kTankSoftKnee16, 32767.0)));
    if (bitMode == 1)
    {
        // Keep internal feedback loop at 11-bit (32-step) resolution so tails
        // decay past -42 dBFS without premature gating; 8-bit grit is applied on tap read.
        return juce::jlimit(-32768.0, 32767.0, std::trunc(softClipKnee(v, kTankSoftKnee16, 32512.0) / 32.0) * 32.0);
    }
    return softClipKnee(v, 32768.0, 49152.0);
}

double PluginProcessor::quantizeTankTap(double v, int bitMode) noexcept
{
    if (bitMode != 1)
        return v;
    const double mag = std::abs(v);
    if (mag < 2.0)
        return 0.0;
    // Signal-scaled TPDF dither before 8-bit (256-step) quantization preserves quiet tails
    // below -42 dBFS with authentic 8-bit crunch and zero stuck limit cycles.
    const double ditherScale = std::min(1.0, mag / 512.0) * 128.0;
    const double q = std::round((v + nextTpdfUnit(tankDitherRng) * ditherScale) / 256.0) * 256.0;
    return juce::jlimit(-32768.0, 32767.0, q);
}

// =============================================================================
// PS1 SPU Programmable Reverb Engine (4 isolated wall lanes + 4 combs + 2 APFs)
// =============================================================================
void PluginProcessor::stepReverbTick(double inL, double inR,
                                     int presetIdx, int clockMode, int bitMode,
                                     double sizeScale, double decayMacro, double xfeed, double skew,
                                     double modDepth, double modRateHz,
                                     double revRate,
                                     double dApf1F, double dApf2F,
                                     const std::array<double, 4>& combMs,
                                     const std::array<double, 12>& vols,
                                     double& outL, double& outR) noexcept
{
    if (combBuf[0].empty() || apfBuf[0].empty())
    {
        outL = outR = 0.0;
        return;
    }

    const int safePreset = juce::jlimit(0, static_cast<int>(psxspu::kReverbPresets.size()) - 1, presetIdx);
    const auto& preset = psxspu::kReverbPresets[static_cast<size_t>(safePreset)];
    const double totalScale = sizeScale * (revRate / kRevRateBase);
    const bool modActive = modDepth > 1e-4;
    const bool exactHwMode = (clockMode == 0 && std::abs(sizeScale - 1.0) < 1e-6 && std::abs(skew) < 1e-6 && !modActive);
    const bool freezeActive = smFreezeBlend > 0.99;

    // Quadrature tank LFO modulation (replaces old post-tank 7ms flanger)
    double modTapL = 0.0;
    double modTapR = 0.0;
    if (modActive)
    {
        tankModPhase += modRateHz / std::max(1000.0, revRate);
        if (tankModPhase >= 1.0) tankModPhase -= std::floor(tankModPhase);
        const double ang = tankModPhase * kTwoPi;
        const double swing = juce::jlimit(0.0, 1.0, modDepth) * 0.0022 * revRate;
        modTapL = std::sin(ang) * swing;
        modTapR = std::cos(ang) * swing;
    }

    // Constant-size symmetric stereo skew: +/-100% yields a clean 2:1 L/R delay ratio.
    const double clampedSkew = juce::jlimit(-1.0, 1.0, skew);
    const double factorL = (exactHwMode && !modActive) ? 1.0 : std::exp2(-clampedSkew * 0.5);
    const double factorR = (exactHwMode && !modActive) ? 1.0 : std::exp2(clampedSkew * 0.5);

    const size_t combCap = combBuf[0].size();
    auto readLane = [&](size_t lane, double delaySamples, double minDelay) noexcept -> double
    {
        const auto& buf = combBuf[lane];
        const double maxD = static_cast<double>(combCap - 3);
        const double d = juce::jlimit(minDelay, maxD, delaySamples);
        const double nearest = std::round(d);
        if (exactHwMode && std::abs(d - nearest) < 1e-6)
            return buf[(combPos + combCap - static_cast<size_t>(nearest)) % combCap];
        if (d < 1.0)
        {
            const size_t r0 = combPos;
            const size_t r1 = (combPos + combCap - 1) % combCap;
            return buf[r0] + (buf[r1] - buf[r0]) * d;
        }
        const size_t i0 = static_cast<size_t>(std::floor(d));
        const double frac = d - static_cast<double>(i0);
        const double xm1 = buf[(combPos + combCap - (i0 - 1)) % combCap];
        const double x0  = buf[(combPos + combCap - i0) % combCap];
        const double x1  = buf[(combPos + combCap - (i0 + 1)) % combCap];
        const double x2  = buf[(combPos + combCap - (i0 + 2)) % combCap];
        return catmullRom4(xm1, x0, x1, x2, frac);
    };

    constexpr double kInv32k = 1.0 / 32768.0;
    const double vLOUT  = vols[0];
    const double vROUT  = vols[1];
    double vIIR         = vols[2];
    const double vCOMB1 = vols[3];
    const double vCOMB2 = vols[4];
    const double vCOMB3 = vols[5];
    const double vCOMB4 = vols[6];
    double vWALL        = vols[7];

    if (std::abs(decayMacro - 1.0) > 1e-4)
    {
        if (decayMacro < 1.0)
        {
            vWALL *= juce::jlimit(0.0, 1.0, decayMacro);
        }
        else if (std::abs(vols[7]) > 1e-5)
        {
            const double push = juce::jlimit(0.0, 1.0, decayMacro - 1.0);
            const double baseSign = (vols[7] >= 0.0) ? 1.0 : -1.0;
            vWALL = baseSign * std::min(0.94, std::abs(vWALL) + (0.94 - std::abs(vWALL)) * push);
        }
        else
        {
            const double push = juce::jlimit(0.0, 1.0, decayMacro - 1.0);
            vWALL = -0.82 * push;
        }
    }
    const double wallLimit = (decayMacro > 1.01) ? 0.94 : 0.88;
    vWALL = juce::jlimit(-wallLimit, wallLimit, vWALL);
    const double vAPF1 = juce::jlimit(0.0, 1.0, vols[8]) * kMaxApfFeedback;
    const double vAPF2 = juce::jlimit(0.0, 1.0, vols[9]) * kMaxApfFeedback;
    const double vLIN  = vols[10];
    const double vRIN  = vols[11];

    vIIR = juce::jlimit(0.05, 1.0, vIIR);
    if (clockMode != 0 && vIIR < 1.0)
    {
        if (clockMode != lastCompClock || vIIR != lastCompViir)
        {
            cachedCompViir = 1.0 - std::pow(std::max(0.0, 1.0 - vIIR), kRevRateBase / revRate);
            lastCompClock = clockMode;
            lastCompViir = vIIR;
        }
        vIIR = cachedCompViir;
    }

    const auto& r = preset.regs;
    auto wallDelay = [&](uint16_t wrReg, uint16_t rdReg, double factor, double modOff) noexcept -> double
    {
        if (wrReg <= rdReg) return 0.0;
        const double base = static_cast<double>(wrReg - rdReg) * 4.0;
        const double d = exactHwMode ? base : (base * totalScale * factor + modOff);
        return std::max(1.0, d);
    };

    const double lenLSame = wallDelay(r[psxspu::R_mLSAME], r[psxspu::R_dLSAME], factorL, modTapL);
    const double lenRSame = wallDelay(r[psxspu::R_mRSAME], r[psxspu::R_dRSAME], factorR, modTapR);
    const double lenLDiff = wallDelay(r[psxspu::R_mLDIFF], r[psxspu::R_dLDIFF], factorL, -modTapR);
    const double lenRDiff = wallDelay(r[psxspu::R_mRDIFF], r[psxspu::R_dRDIFF], factorR, -modTapL);

    const double sameTailL = (lenLSame > 0.0) ? readLane(0, lenLSame, 1.0) : 0.0;
    const double sameTailR = (lenRSame > 0.0) ? readLane(1, lenRSame, 1.0) : 0.0;
    const double diffTailL = (lenLDiff > 0.0) ? readLane(2, lenLDiff, 1.0) : 0.0;
    const double diffTailR = (lenRDiff > 0.0) ? readLane(3, lenRDiff, 1.0) : 0.0;

    const double xf = juce::jlimit(0.0, 1.0, xfeed);
    const double fbSameL = sameTailL * (1.0 - xf) + sameTailR * xf;
    const double fbSameR = sameTailR * (1.0 - xf) + sameTailL * xf;

    const double lin = vLIN * clampSafe(inL, 64.0) * 32767.0;
    const double rin = vRIN * clampSafe(inR, 64.0) * 32767.0;
    const double writeGain = juce::jlimit(0.0, 1.0, 1.0 - smFreezeBlend);
    const bool applyPosWallDcLeak = (!freezeActive && vWALL > 0.02);
    const double laneDcCoef = std::pow(tankDcR, kRevRateBase / std::max(1000.0, revRate));

    auto updateWall = [&](size_t lane, double input, double fbTap, bool active) noexcept
    {
        if (!active)
        {
            combBuf[lane][combPos] = 0.0;
            tankDcX1[lane] = 0.0;
            tankDcY1[lane] = 0.0;
            return;
        }
        const double prev = readLane(lane, 1.0, 1.0);
        double driven = (input + fbTap * vWALL - prev) * vIIR + prev;
        if (applyPosWallDcLeak)
        {
            const double dcOut = driven - tankDcX1[lane] + laneDcCoef * tankDcY1[lane];
            tankDcX1[lane] = driven;
            tankDcY1[lane] = sanitizeState(dcOut, 65536.0);
            driven = tankDcY1[lane];
        }
        else
        {
            tankDcX1[lane] = 0.0;
            tankDcY1[lane] = 0.0;
        }
        const double next = fbTap + (driven - fbTap) * writeGain;
        combBuf[lane][combPos] = quantizeTankLoop(next, bitMode, freezeActive);
    };

    updateWall(0, lin, fbSameL, lenLSame > 0.0);
    updateWall(1, rin, fbSameR, lenRSame > 0.0);
    updateWall(2, lin, diffTailR, lenLDiff > 0.0);
    updateWall(3, rin, diffTailL, lenRDiff > 0.0);

    auto combDelaySamples = [&](size_t k, double msVal, double& dL, double& dR) noexcept
    {
        const double baseL = static_cast<double>(presetCombDiffRegs(preset, k, false)) * 4.0;
        const double baseR = static_cast<double>(presetCombDiffRegs(preset, k, true)) * 4.0;
        const double exactMs = static_cast<double>(presetCombMs(preset, k));
        double sL = msVal * (kRevRateBase / 1000.0);
        double sR = (baseL > 1.0 && baseR > 1.0) ? (sL * (baseR / baseL)) : sL;
        if (std::abs(msVal - exactMs) < 0.06 && baseL > 0.0)
        {
            sL = baseL;
            sR = baseR;
        }
        if (sL <= 0.0)
        {
            dL = 0.0;
            dR = 0.0;
            return;
        }
        dL = exactHwMode ? sL : std::max(1.0, sL * totalScale * factorL + (k < 2 ? modTapL : -modTapL));
        dR = exactHwMode ? sR : std::max(1.0, sR * totalScale * factorR + (k < 2 ? modTapR : -modTapR));
    };

    auto smoothstep = [](double t) noexcept -> double
    {
        t = juce::jlimit(0.0, 1.0, t);
        return t * t * (3.0 - 2.0 * t);
    };

    const double vCombs[4] = { vCOMB1, vCOMB2, vCOMB3, vCOMB4 };
    double lOut = 0.0;
    double rOut = 0.0;
    for (size_t k = 0; k < 4; ++k)
    {
        if (std::abs(vCombs[k]) < 1e-6) continue;
        const size_t laneL = (k < 2) ? 0u : 2u;
        const size_t laneR = (k < 2) ? 1u : 3u;
        double dLA = 0.0, dRA = 0.0;
        combDelaySamples(k, combMs[k], dLA, dRA);
        double tapL = dLA > 0.0 ? quantizeTankTap(readLane(laneL, dLA, 0.0), bitMode) : 0.0;
        double tapR = dRA > 0.0 ? quantizeTankTap(readLane(laneR, dRA, 0.0), bitMode) : 0.0;
        if (combXfadeActive[k])
        {
            double dLB = 0.0, dRB = 0.0;
            combDelaySamples(k, tgtComb[k], dLB, dRB);
            const double xm = smoothstep(combXfadePos[k]);
            const double tapLB = dLB > 0.0 ? quantizeTankTap(readLane(laneL, dLB, 0.0), bitMode) : 0.0;
            const double tapRB = dRB > 0.0 ? quantizeTankTap(readLane(laneR, dRB, 0.0), bitMode) : 0.0;
            tapL += (tapLB - tapL) * xm;
            tapR += (tapRB - tapR) * xm;
        }
        lOut += vCombs[k] * tapL;
        rOut += vCombs[k] * tapR;
    }

    auto readApf = [&](size_t lane, double delaySamples) noexcept -> double
    {
        const auto& buf = apfBuf[lane];
        const size_t cap = buf.size();
        const double d = juce::jlimit(1.0, static_cast<double>(cap - 3), delaySamples);
        const double nearest = std::round(d);
        if (exactHwMode && std::abs(d - nearest) < 1e-6)
            return buf[(apfPos + cap - static_cast<size_t>(nearest)) % cap];
        const size_t i0 = static_cast<size_t>(std::floor(d));
        const double frac = d - static_cast<double>(i0);
        const double xm1 = buf[(apfPos + cap - (i0 - 1)) % cap];
        const double x0  = buf[(apfPos + cap - i0) % cap];
        const double x1  = buf[(apfPos + cap - (i0 + 1)) % cap];
        const double x2  = buf[(apfPos + cap - (i0 + 2)) % cap];
        return catmullRom4(xm1, x0, x1, x2, frac);
    };

    auto runApf = [&](size_t lane, double x, double g, double dA, double dB, double xmix) noexcept -> double
    {
        const bool hasA = dA >= 1.0;
        const bool hasB = (xmix > 1e-6) ? (dB >= 1.0) : hasA;
        if (!hasA && !hasB)
        {
            apfBuf[lane][apfPos] = quantizeTankLoop(x, bitMode, freezeActive);
            return x;
        }
        const double dActiveA = hasA ? dA : dB;
        const double dActiveB = hasB ? dB : dA;
        const double a = readApf(lane, dActiveA);
        const double delayed = (xmix <= 1e-6 || dActiveA == dActiveB)
            ? a
            : (a + (readApf(lane, dActiveB) - a) * xmix);
        const double q = quantizeTankLoop(x - g * delayed, bitMode, freezeActive);
        apfBuf[lane][apfPos] = q;
        const double apfOut = q * g + delayed;
        const double wet = (hasA ? (1.0 - xmix) : 0.0) + (hasB ? xmix : 0.0);
        return x + (apfOut - x) * wet;
    };

    const double apfScale = exactHwMode ? 4.0 : (4.0 * totalScale);
    const double dAPF1A = dApf1F * apfScale;
    const double dAPF1B = tgtDapf[0] * apfScale;
    const double dAPF2A = dApf2F * apfScale;
    const double dAPF2B = tgtDapf[1] * apfScale;
    const double apfMix1 = apfXfadeActive[0] ? smoothstep(apfXfadePos[0]) : 0.0;
    const double apfMix2 = apfXfadeActive[1] ? smoothstep(apfXfadePos[1]) : 0.0;

    lOut = runApf(0, lOut, vAPF1, dAPF1A, dAPF1B, apfMix1);
    rOut = runApf(1, rOut, vAPF1, dAPF1A, dAPF1B, apfMix1);
    lOut = runApf(2, lOut, vAPF2, dAPF2A, dAPF2B, apfMix2);
    rOut = runApf(3, rOut, vAPF2, dAPF2A, dAPF2B, apfMix2);

    outL = softClipKnee(quantizeTankTap(lOut, bitMode) * vLOUT * kInv32k, 0.85, 1.15);
    outR = softClipKnee(quantizeTankTap(rOut, bitMode) * vROUT * kInv32k, 0.85, 1.15);

    if (++combPos >= combCap) combPos = 0;
    if (++apfPos >= apfBuf[0].size()) apfPos = 0;
}

// =============================================================================
// Main Render Loop (float + double)
// =============================================================================
template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const auto* outBus = getBus(false, 0);
    const auto* inBus = getBus(true, 0);
    const int reqChannels = juce::jmax(getChannelCountOfBus(true, 0), getChannelCountOfBus(false, 0));
    if (!outBus || !inBus || !(outBus->isEnabled() && inBus->isEnabled()) || buffer.getNumChannels() < reqChannels)
    {
        buffer.clear();
        return;
    }

    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0)
        return;

    const int totalIn = getTotalNumInputChannels();
    const int totalOut = juce::jmin(getTotalNumOutputChannels(), buffer.getNumChannels());
    for (int ch = totalIn; ch < totalOut; ++ch)
        buffer.clear(ch, 0, numSamples);

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const int numIn = mainInput.getNumChannels();
    const int numOut = mainOutput.getNumChannels();
    if (numIn <= 0 || numOut <= 0)
    {
        if (numOut > 0) mainOutput.clear();
        return;
    }

    const double sr = currentSampleRate;
    const double invN = 1.0 / static_cast<double>(numSamples);
    const bool exact44k = std::abs(sr - kSpuRate) < 0.5;

    const int reqPreset = getActivePreset();
    const double tInL = dbToLinearGain(pInL->get());
    const double tInR = dbToLinearGain(pInR->get());
    const double tOutL = dbToLinearGain(pOutL->get());
    const double tOutR = dbToLinearGain(pOutR->get());
    const double tAdpcmAmt = pAdpcmOn->get() ? static_cast<double>(pAdpcmAmt->get()) : 0.0;
    const int adpcmShiftSel = pAdpcmShift->get();
    const double tAdpcmClamp = static_cast<double>(pAdpcmClamp->get());

    const float vxPitchSt = pVxPitch->get();
    const bool reqGauss = pGaussOn->get();
    const double tPmonAmt = static_cast<double>(pPmonAmt->get());
    const bool reqPmonGlitch = pPmonGlitch->get();

    const int nShift = pNoiseShift->get();
    const int nStep = pNoiseExt->get() ? juce::jlimit(4, 15, pNoiseStep->get())
                                       : juce::jlimit(4, 7, pNoiseStep->get());
    const double tNoiseMix = static_cast<double>(pNoiseMix->get());
    const double nFollow = static_cast<double>(pNoiseFollow->get());
    const bool reqNToRev = pNoiseToRev->get();

    const bool envEnabled = pEnvOn->get();
    const bool envExpMode = pEnvExp->get();
    const bool envHoldOn = pEnvHold->get();
    const int envAtkShift = pEnvAtk->get();
    const int envDecShift = pEnvDec->get();
    const int envSusIdx = pEnvSus->get();
    const int envRelShift = pEnvRel->get();
    const SpuEnv::Coeffs envCoeffs = envEnabled
        ? SpuEnv::makeCoeffs(envAtkShift, envDecShift, envSusIdx, envRelShift)
        : SpuEnv::Coeffs{};
    const double sweepDepth = static_cast<double>(pSweepAmt->get());

    const int reqClockMode = pRevClock->getIndex();
    const int reqBitMode = pRevBits->getIndex();
    const double sizeScale = static_cast<double>(pRevSize->get());
    const double decayMacro = static_cast<double>(pRevDecay->get());
    const double xfeed = static_cast<double>(pRevXfeed->get());
    const double skew = static_cast<double>(pRevSkew->get());
    const bool reqFreeze = pRevFreeze->get();
    const double tMono = static_cast<double>(pMonoTv->get());
    const double tDryLevel = static_cast<double>(pDryLevel->get());
    const double tWetLevel = static_cast<double>(pWetLevel->get());
    const double tOutGain = dbToLinearGain(pOutGain->get());

    const double tPreDelayMs = static_cast<double>(pRevPreDelay->get());
    const double lowCutHz = static_cast<double>(pRevLowCut->get());
    const double dampingHz = static_cast<double>(pRevDamping->get());
    const double tWidth = static_cast<double>(pRevWidth->get());
    const double tDiffusion = static_cast<double>(pRevDiffusion->get());
    const double modRateHz = static_cast<double>(pRevModRate->get());
    const double tModDepth = static_cast<double>(pRevModDepth->get());

    const bool lowCutOn = lowCutHz > 20.5;
    const bool dampOn = dampingHz < 19950.0;
    lowCutSmooth.setTargetValue(juce::jlimit(10.0, sr * 0.44, lowCutHz));
    dampSmooth.setTargetValue(juce::jlimit(10.0, sr * 0.44, dampingHz));

    constexpr double kInv32k = 1.0 / 32768.0;
    const auto& reqPr = psxspu::kReverbPresets[static_cast<size_t>(reqPreset)];
    const double safeOutGain = static_cast<double>(psxspu::regSigned(reqPr.safeOutVol)) * kInv32k;
    const std::array<double, 12> targetVols {
        safeOutGain,
        safeOutGain,
        static_cast<double>(pVIir->get()),
        static_cast<double>(psxspu::regSigned(reqPr.regs[psxspu::R_vCOMB1])) * kInv32k,
        static_cast<double>(psxspu::regSigned(reqPr.regs[psxspu::R_vCOMB2])) * kInv32k,
        static_cast<double>(psxspu::regSigned(reqPr.regs[psxspu::R_vCOMB3])) * kInv32k,
        static_cast<double>(psxspu::regSigned(reqPr.regs[psxspu::R_vCOMB4])) * kInv32k,
        static_cast<double>(pVWall->get()),
        static_cast<double>(pVApf1->get()),
        static_cast<double>(pVApf2->get()),
        static_cast<double>(psxspu::regSigned(reqPr.regs[psxspu::R_vLIN])) * kInv32k,
        static_cast<double>(psxspu::regSigned(reqPr.regs[psxspu::R_vRIN])) * kInv32k
    };
    auto apfMsToReg = [&](float ms, psxspu::RevRegIdx idx) noexcept -> double
    {
        if (std::abs(static_cast<double>(ms) - static_cast<double>(presetApfMs(reqPr, idx))) < 0.06)
            return static_cast<double>(reqPr.regs[idx]);
        return static_cast<double>(ms) * (kRevRateBase / 4000.0);
    };
    const double tDapf1 = apfMsToReg(pDApf1->get(), psxspu::R_dAPF1);
    const double tDapf2 = apfMsToReg(pDApf2->get(), psxspu::R_dAPF2);
    const std::array<double, 4> tCombMs {
        static_cast<double>(pCombTime[0]->get()),
        static_cast<double>(pCombTime[1]->get()),
        static_cast<double>(pCombTime[2]->get()),
        static_cast<double>(pCombTime[3]->get())
    };

    if (clearRevRequest.exchange(false, std::memory_order_acq_rel))
    {
        const bool manual = clearManualHold.exchange(false, std::memory_order_relaxed);
        clearHoldTarget = manual ? 0.045 : 0.0;
        if (lastWetEnv < 1e-5 || !smoothInit)
        {
            clearReverbBuffersNow();
            smRegsVol = targetVols;
            curDapf = { tDapf1, tDapf2 };
            tgtDapf = { tDapf1, tDapf2 };
            apfXfadePos = { 0.0, 0.0 };
            apfXfadeActive = { false, false };
            curComb = tCombMs;
            tgtComb = tCombMs;
            combXfadePos = { 0.0, 0.0, 0.0, 0.0 };
            combXfadeActive = { false, false, false, false };
            apPreset = reqPreset;
            clearHoldRemaining = clearHoldTarget;
            if (clearHoldRemaining > 0.0)
            {
                clearState = 2;
                clearPhase = 0.0;
                clearGain = 0.0;
            }
            else
            {
                clearState = 0;
                clearPhase = 1.0;
                clearGain = 1.0;
            }
        }
        else if (clearState != 1)
        {
            clearState = 1;
            clearPhase = 0.0;
        }
    }

    const uint32_t modeHash = (static_cast<uint32_t>(reqClockMode) & 0x3u)
                            | (reqPmonGlitch ? (1u << 9) : 0u);
    const bool presetChanged = (reqPreset != apPreset);
    const bool needTankClear = (reqClockMode != apClockMode) || presetChanged;

    auto applyRequestedModes = [&]() noexcept
    {
        apClockMode = reqClockMode;
        apBitMode = reqBitMode;
        apGauss = reqGauss;
        apPmonGlitch = reqPmonGlitch;
        apPreset = reqPreset;
        lastModeHash = modeHash;
    };

    apBitMode = reqBitMode;
    apGauss = reqGauss;

    if (!modeInit || (clearState == 0 && modeFadeState == 0 && lastWetEnv < 1e-5))
    {
        if (modeInit && needTankClear)
        {
            clearReverbBuffersNow();
            smRegsVol = targetVols;
            curDapf = { tDapf1, tDapf2 };
            tgtDapf = { tDapf1, tDapf2 };
            apfXfadePos = { 0.0, 0.0 };
            apfXfadeActive = { false, false };
            curComb = tCombMs;
            tgtComb = tCombMs;
            combXfadePos = { 0.0, 0.0, 0.0, 0.0 };
            combXfadeActive = { false, false, false, false };
        }
        applyRequestedModes();
        modeInit = true;
        modeFadeState = 0;
        modePhase = 1.0;
        modeGain = 1.0;
        modeClearTank = false;
    }
    else if (clearState == 0 && (modeHash != lastModeHash || presetChanged) && modeFadeState == 0)
    {
        modeClearTank = needTankClear;
        modeFadeState = 1;
        modePhase = 0.0;
    }

    const double tPitchRatio = vxPitchToRatio(vxPitchSt);
    const double tPitchBlend = (std::abs(tPitchRatio - 1.0) >= 1e-4 || tPmonAmt >= 1e-4) ? 1.0 : 0.0;
    const double tGaussBlend = reqGauss ? 1.0 : 0.0;
    const double tFreezeBlend = reqFreeze ? 1.0 : 0.0;
    const double tNoiseToRev = reqNToRev ? 1.0 : 0.0;
    const double tMonoBlend = tMono;
    const double tEnvBlend = envEnabled ? 1.0 : 0.0;
    const double tLowCutBlend = lowCutOn ? 1.0 : 0.0;
    const double tDampBlend = dampOn ? 1.0 : 0.0;

    if (!smoothInit)
    {
        smInL = tInL;
        smInR = tInR;
        smOutL = tOutL;
        smOutR = tOutR;
        smDryLevel = tDryLevel;
        smWetLevel = tWetLevel;
        smOutGain = tOutGain;
        smAdpcmAmt = tAdpcmAmt;
        smAdpcmClamp = tAdpcmClamp;
        smNoiseMix = tNoiseMix;
        smPmonAmt = tPmonAmt;
        smPreDelayMs = tPreDelayMs;
        smSizeScale = sizeScale;
        smDecayMacro = decayMacro;
        smXfeed = xfeed;
        smSkew = skew;
        curDapf = { tDapf1, tDapf2 };
        tgtDapf = { tDapf1, tDapf2 };
        apfXfadePos = { 0.0, 0.0 };
        apfXfadeActive = { false, false };
        curComb = tCombMs;
        tgtComb = tCombMs;
        combXfadePos = { 0.0, 0.0, 0.0, 0.0 };
        combXfadeActive = { false, false, false, false };
        apPreset = reqPreset;
        smWidth = tWidth;
        smDiffusion = tDiffusion;
        smModDepth = tModDepth;
        smMonoBlend = tMonoBlend;
        smEnvBlend = tEnvBlend;
        smLowCutBlend = tLowCutBlend;
        smDampBlend = tDampBlend;
        smPitchRatio = tPitchRatio;
        smPitchBlend = tPitchBlend;
        smGaussBlend = tGaussBlend;
        smFreezeBlend = tFreezeBlend;
        smNoiseToRev = tNoiseToRev;
        smSweepDepth = sweepDepth;
        smRegsVol = targetVols;
        smoothInit = true;
    }

    const bool stereo = numOut >= 2;
    T* outDataL = mainOutput.getWritePointer(0);
    T* outDataR = stereo ? mainOutput.getWritePointer(1) : nullptr;
    const T* inDataL = numIn >= 1 ? mainInput.getReadPointer(0) : nullptr;
    const T* inDataR = numIn >= 2 ? mainInput.getReadPointer(1) : inDataL;

    const double spuInc = kSpuRate / sr;
    const double invSr = 1.0 / sr;
    const double maxPitchGrain = pitchBuf[0].empty() ? 1984.0 : static_cast<double>(pitchBuf[0].size() - 16);
    const double grainLen = juce::jlimit(256.0, maxPitchGrain, 0.045 * sr);

    double blockMaxGrDb = 0.0;
    bool blockSafetyGuardHit = false;
    double blockSumSq = 0.0;

    for (int n = 0; n < numSamples; ++n)
    {
        if (lowCutSmooth.isSmoothing())
        {
            const auto frequency = lowCutSmooth.getNextValue();
            lowCutL.setCutoffFrequency(frequency); lowCutR.setCutoffFrequency(frequency);
        }
        if (dampSmooth.isSmoothing())
        {
            const auto frequency = dampSmooth.getNextValue();
            dampL.setCutoffFrequency(frequency); dampR.setCutoffFrequency(frequency);
        }
        if (clearState == 1)
        {
            clearPhase += fadeDownStep;
            if (clearPhase >= 1.0)
            {
                clearPhase = 0.0;
                clearGain = 0.0;
                clearReverbBuffersNow();
                applyRequestedModes();
                smRegsVol = targetVols;
                curDapf = { tDapf1, tDapf2 };
                tgtDapf = { tDapf1, tDapf2 };
                apfXfadePos = { 0.0, 0.0 };
                apfXfadeActive = { false, false };
                curComb = tCombMs;
                tgtComb = tCombMs;
                combXfadePos = { 0.0, 0.0, 0.0, 0.0 };
                combXfadeActive = { false, false, false, false };
                smSizeScale = sizeScale;
                smDecayMacro = decayMacro;
                smXfeed = xfeed;
                smSkew = skew;
                clearHoldRemaining = clearHoldTarget;
                clearState = (clearHoldRemaining > 0.0) ? 2 : 3;
            }
            else
            {
                clearGain = 0.5 * (1.0 + std::cos(kPi * clearPhase));
            }
        }
        else if (clearState == 2)
        {
            clearGain = 0.0;
            clearHoldRemaining -= invSr;
            if (clearHoldRemaining <= 0.0)
            {
                clearHoldRemaining = 0.0;
                clearReverbBuffersNow();
                clearPhase = 0.0;
                clearState = 3;
            }
        }
        else if (clearState == 3)
        {
            clearPhase += fadeUpStep;
            if (clearPhase >= 1.0) { clearPhase = 1.0; clearGain = 1.0; clearHoldTarget = 0.0; clearState = 0; }
            else { clearGain = 0.5 * (1.0 - std::cos(kPi * clearPhase)); }
        }

        if (modeFadeState == 1)
        {
            modePhase += fadeDownStep;
            if (modePhase >= 1.0)
            {
                modePhase = 0.0;
                modeGain = 0.0;
                if (modeClearTank) clearReverbBuffersNow();
                applyRequestedModes();
                if (modeClearTank)
                {
                    smRegsVol = targetVols;
                    curDapf = { tDapf1, tDapf2 };
                    tgtDapf = { tDapf1, tDapf2 };
                    apfXfadePos = { 0.0, 0.0 };
                    apfXfadeActive = { false, false };
                    curComb = tCombMs;
                    tgtComb = tCombMs;
                    combXfadePos = { 0.0, 0.0, 0.0, 0.0 };
                    combXfadeActive = { false, false, false, false };
                }
                modeClearTank = false;
                modeFadeState = 2;
            }
            else
            {
                modeGain = 0.5 * (1.0 + std::cos(kPi * modePhase));
            }
        }
        else if (modeFadeState == 2)
        {
            modePhase += fadeUpStep;
            if (modePhase >= 1.0) { modePhase = 1.0; modeGain = 1.0; modeFadeState = 0; }
            else { modeGain = 0.5 * (1.0 - std::cos(kPi * modePhase)); }
        }

        const int clockMode = apClockMode;
        const double revRate = (clockMode == 0) ? 22050.0 : (clockMode == 1) ? 11025.0 : sr;
        const double revInc = revRate * invSr;

        // Buffer-size-invariant exponential smoothing
        smInL += (tInL - smInL) * regCoef;
        if (std::abs(tInL - smInL) < 1e-5) smInL = tInL;
        smInR += (tInR - smInR) * regCoef;
        if (std::abs(tInR - smInR) < 1e-5) smInR = tInR;
        smOutL += (tOutL - smOutL) * regCoef;
        if (std::abs(tOutL - smOutL) < 1e-5) smOutL = tOutL;
        smOutR += (tOutR - smOutR) * regCoef;
        if (std::abs(tOutR - smOutR) < 1e-5) smOutR = tOutR;
        smAdpcmClamp += (tAdpcmClamp - smAdpcmClamp) * blendCoef;
        if (std::abs(tAdpcmClamp - smAdpcmClamp) < 1e-5) smAdpcmClamp = tAdpcmClamp;
        smDryLevel += (tDryLevel - smDryLevel) * blendCoef;
        if (std::abs(tDryLevel - smDryLevel) < 1e-5) smDryLevel = tDryLevel;
        smWetLevel += (tWetLevel - smWetLevel) * blendCoef;
        if (std::abs(tWetLevel - smWetLevel) < 1e-5) smWetLevel = tWetLevel;
        smOutGain += (tOutGain - smOutGain) * blendCoef;
        if (std::abs(tOutGain - smOutGain) < 1e-5) smOutGain = tOutGain;
        smAdpcmAmt += (tAdpcmAmt - smAdpcmAmt) * blendCoef;
        if (std::abs(tAdpcmAmt - smAdpcmAmt) < 1e-5) smAdpcmAmt = tAdpcmAmt;
        smNoiseMix += (tNoiseMix - smNoiseMix) * blendCoef;
        if (std::abs(tNoiseMix - smNoiseMix) < 1e-5) smNoiseMix = tNoiseMix;
        smPmonAmt += (tPmonAmt - smPmonAmt) * blendCoef;
        if (std::abs(tPmonAmt - smPmonAmt) < 1e-5) smPmonAmt = tPmonAmt;
        smPreDelayMs += (tPreDelayMs - smPreDelayMs) * regCoef;
        if (std::abs(tPreDelayMs - smPreDelayMs) < 1e-4) smPreDelayMs = tPreDelayMs;
        smWidth += (tWidth - smWidth) * blendCoef;
        if (std::abs(tWidth - smWidth) < 1e-5) smWidth = tWidth;
        smDiffusion += (tDiffusion - smDiffusion) * blendCoef;
        if (std::abs(tDiffusion - smDiffusion) < 1e-5) smDiffusion = tDiffusion;
        smModDepth += (tModDepth - smModDepth) * blendCoef;
        if (std::abs(tModDepth - smModDepth) < 1e-5) smModDepth = tModDepth;

        if (clearState != 1 && modeFadeState != 1)
        {
            smSizeScale += juce::jlimit(-maxSizeStep, maxSizeStep, (sizeScale - smSizeScale) * sizeCoef);
            if (std::abs(sizeScale - smSizeScale) < 1e-5) smSizeScale = sizeScale;
            smDecayMacro += (decayMacro - smDecayMacro) * regCoef;
            if (std::abs(decayMacro - smDecayMacro) < 1e-5) smDecayMacro = decayMacro;
            smXfeed += (xfeed - smXfeed) * regCoef;
            if (std::abs(xfeed - smXfeed) < 1e-5) smXfeed = xfeed;
            smSkew += (skew - smSkew) * apfCoef;
            if (std::abs(skew - smSkew) < 1e-5) smSkew = skew;
            for (size_t ri = 0; ri < 12; ++ri)
            {
                smRegsVol[ri] += (targetVols[ri] - smRegsVol[ri]) * regCoef;
                if (std::abs(targetVols[ri] - smRegsVol[ri]) < 1e-5) smRegsVol[ri] = targetVols[ri];
            }

            const double tDapfs[2] = { tDapf1, tDapf2 };
            for (size_t k = 0; k < 2; ++k)
            {
                if (!apfXfadeActive[k])
                {
                    if (std::abs(tDapfs[k] - curDapf[k]) > 0.5)
                    {
                        tgtDapf[k] = tDapfs[k];
                        apfXfadePos[k] = 0.0;
                        apfXfadeActive[k] = true;
                    }
                }
                else
                {
                    apfXfadePos[k] += apfXfadeStep;
                    if (apfXfadePos[k] >= 1.0)
                    {
                        curDapf[k] = tgtDapf[k];
                        apfXfadePos[k] = 0.0;
                        apfXfadeActive[k] = false;
                    }
                }
            }

            for (size_t k = 0; k < 4; ++k)
            {
                if (!combXfadeActive[k])
                {
                    if (std::abs(tCombMs[k] - curComb[k]) > 0.05)
                    {
                        tgtComb[k] = tCombMs[k];
                        combXfadePos[k] = 0.0;
                        combXfadeActive[k] = true;
                    }
                }
                else
                {
                    combXfadePos[k] += combXfadeStep;
                    if (combXfadePos[k] >= 1.0)
                    {
                        curComb[k] = tgtComb[k];
                        combXfadePos[k] = 0.0;
                        combXfadeActive[k] = false;
                    }
                }
            }
        }
        smMonoBlend += (tMonoBlend - smMonoBlend) * blendCoef;
        smEnvBlend += (tEnvBlend - smEnvBlend) * blendCoef;
        smLowCutBlend += (tLowCutBlend - smLowCutBlend) * blendCoef;
        if (smLowCutBlend <= 1e-5 && !lowCutOn)
        {
            smLowCutBlend = 0.0;
            lowCutL.reset();
            lowCutR.reset();
        }
        smDampBlend += (tDampBlend - smDampBlend) * blendCoef;
        if (smDampBlend <= 1e-5 && !dampOn)
        {
            smDampBlend = 0.0;
            dampL.reset();
            dampR.reset();
        }
        smFreezeBlend += (tFreezeBlend - smFreezeBlend) * freezeCoef;
        if (std::abs(tFreezeBlend - smFreezeBlend) < 1e-4) smFreezeBlend = tFreezeBlend;
        smNoiseToRev += (tNoiseToRev - smNoiseToRev) * blendCoef;
        if (std::abs(tNoiseToRev - smNoiseToRev) < 1e-4) smNoiseToRev = tNoiseToRev;
        smSweepDepth += (sweepDepth - smSweepDepth) * blendCoef;
        smPitchRatio += (tPitchRatio - smPitchRatio) * pitchCoef;
        if (std::abs(tPitchRatio - smPitchRatio) < 1e-4) smPitchRatio = tPitchRatio;
        smPitchBlend += (tPitchBlend - smPitchBlend) * blendCoef;
        if (smPitchBlend <= 1e-5 && tPitchBlend <= 0.0)
        {
            smPitchBlend = 0.0;
            grainPhase = { 0.0, 0.0 };
        }
        smGaussBlend += (tGaussBlend - smGaussBlend) * blendCoef;
        if (std::abs(tGaussBlend - smGaussBlend) < 1e-5) smGaussBlend = tGaussBlend;

        const double rawInL = inDataL ? clampSafe(static_cast<double>(inDataL[n]), 64.0) : 0.0;
        const double rawInR = inDataR ? clampSafe(static_cast<double>(inDataR[n]), 64.0) : rawInL;
        const double inL = rawInL * smInL;
        const double inR = rawInR * smInR;

        const double absIn = std::max(std::abs(inL), std::abs(inR));
        followEnv += (absIn - followEnv) * (absIn > followEnv ? followAtk : followRel);
        pmonEnv += (absIn - pmonEnv) * (absIn > pmonEnv ? followAtk : followRel);
        envTrigEnv += (absIn - envTrigEnv) * (absIn > envTrigEnv ? followAtk : followRel);
        const bool isTransient = (envRetrigCool <= 0) && (absIn > 0.045) && (absIn > envSlowEnv * 1.65);
        envSlowEnv += (absIn - envSlowEnv) * (absIn > envSlowEnv ? slowAtk : slowRel);
        if (envRetrigCool > 0) --envRetrigCool;
        if (isTransient)
        {
            envPendingRetrig = true;
            envRetrigCool = retrigCoolSamples;
        }

        // Parallel routing: dry is the clean input (input trim only). Every
        // effect below lives on the wet chain: ADPCM -> pitch -> LFSR noise ->
        // reverb -> env & sweep, summed back at DRY/WET levels.
        const double dryL = inL;
        const double dryR = inR;
        double wetL = inL;
        double wetR = inR;

        const bool adpcmActive = (smAdpcmAmt > 1e-5);
        spuPhase += spuInc;
        double envGain = envEnabled ? spuEnv.level : 1.0;
        while (spuPhase >= 1.0)
        {
            spuPhase -= 1.0;
            lastNoise = stepNoise44k(nShift, nStep);
            if (adpcmActive)
            {
                adpcm[0].prevWet = adpcm[0].curWet;
                adpcm[1].prevWet = adpcm[1].curWet;
                adpcm[0].curWet = stepAdpcm44k(adpcm[0], wetL, adpcmShiftSel);
                adpcm[1].curWet = stepAdpcm44k(adpcm[1], wetR, adpcmShiftSel);
            }
            if (envEnabled)
            {
                const bool trig = envHoldOn || (envTrigEnv > 0.015);
                const bool doRetrig = !envHoldOn && envPendingRetrig;
                envPendingRetrig = false;
                envGain = spuEnv.step44k(trig, doRetrig, envExpMode, envCoeffs);
            }
        }

        if (adpcmActive)
        {
            const double adpcmOutL = exact44k ? adpcm[0].curWet : (adpcm[0].prevWet + (adpcm[0].curWet - adpcm[0].prevWet) * spuPhase);
            const double adpcmOutR = exact44k ? adpcm[1].curWet : (adpcm[1].prevWet + (adpcm[1].curWet - adpcm[1].prevWet) * spuPhase);
            wetL += (adpcmOutL - wetL) * juce::jlimit(0.0, 1.0, smAdpcmAmt);
            wetR += (adpcmOutR - wetR) * juce::jlimit(0.0, 1.0, smAdpcmAmt);
        }
        else
        {
            adpcm[0].reset();
            adpcm[1].reset();
        }

        const bool clampActive = (smAdpcmClamp > 1e-4);
        if (clampActive)
        {
            const double c = juce::jlimit(0.0, 1.0, smAdpcmClamp);
            if (std::abs(c - cachedClampAmt) > 1e-6)
            {
                const double fade = std::min(1.0, c * 8.0);
                clampThreshDb = kClampMinDb * c;
                clampKneeDb = kClampMaxKneeDb * (1.0 - c) * fade;
                clampThreshLin = std::exp(clampThreshDb * kDbToLn);
                clampKneeStartLin = std::exp((clampThreshDb - 0.5 * clampKneeDb) * kDbToLn);
                clampKneeEndLin = std::exp((clampThreshDb + 0.5 * clampKneeDb) * kDbToLn);
                cachedClampAmt = c;
            }
            const double aGr = adpcmLimiter.process(wetL, wetR, clampThreshDb, clampKneeDb,
                                                    clampThreshLin, clampKneeStartLin, clampKneeEndLin,
                                                    limHoldSamples, limRelCoef);
            if (aGr > blockMaxGrDb) blockMaxGrDb = aGr;
        }
        else
        {
            adpcmLimiter.releaseOnly(wetL, wetR, limRelCoef);
        }

        if (!pitchBuf[0].empty())
        {
            const size_t pCap = pitchBuf[0].size();
            pitchBuf[0][pitchWritePos] = wetL;
            pitchBuf[1][pitchWritePos] = wetR;

            auto readPitchSample = [&](size_t ch, double delaySamp, bool useGauss) noexcept -> double
            {
                const auto& buf = pitchBuf[ch];
                const double d = juce::jlimit(3.0, static_cast<double>(pCap - 4), delaySamp);
                const size_t i0 = static_cast<size_t>(std::floor(d));
                const double frac = d - static_cast<double>(i0);
                if (useGauss)
                {
                    const size_t gi = static_cast<size_t>(juce::jlimit(0, 255, static_cast<int>(frac * 256.0)));
                    const double s0 = buf[(pitchWritePos + pCap - (i0 + 2)) % pCap];
                    const double s1 = buf[(pitchWritePos + pCap - (i0 + 1)) % pCap];
                    const double s2 = buf[(pitchWritePos + pCap - i0) % pCap];
                    const double s3 = buf[(pitchWritePos + pCap - (i0 - 1)) % pCap];
                    return (static_cast<double>(psxspu::kGaussTable[0x000 + gi]) * s0
                          + static_cast<double>(psxspu::kGaussTable[0x100 + gi]) * s1
                          + static_cast<double>(psxspu::kGaussTable[0x1FF - gi]) * s2
                          + static_cast<double>(psxspu::kGaussTable[0x0FF - gi]) * s3) * kInv32k;
                }
                const double s0 = buf[(pitchWritePos + pCap - i0) % pCap];
                const double s1 = buf[(pitchWritePos + pCap - (i0 + 1)) % pCap];
                return s0 + (s1 - s0) * frac;
            };

            const bool useGauss = smGaussBlend > 0.5;
            double unityL = wetL;
            double unityR = wetR;
            if (smGaussBlend > 1e-5)
            {
                const double gL = readPitchSample(0, 4.5, true);
                const double gR = readPitchSample(1, 4.5, true);
                unityL += (gL - unityL) * smGaussBlend;
                unityR += (gR - unityR) * smGaussBlend;
            }

            if (smPitchBlend > 1e-5)
            {
                const double normFloor = std::max(0.08, pmonEnv);
                double modL = juce::jlimit(-1.0, 1.0, wetR / normFloor);
                double modR = juce::jlimit(-1.0, 1.0, wetL / normFloor);
                if (smNoiseMix > 0.01)
                {
                    modL = juce::jlimit(-1.0, 1.0, modL * 0.72 + lastNoise * 0.55);
                    modR = juce::jlimit(-1.0, 1.0, modR * 0.72 + lastNoise * 0.55);
                }
                if (apPmonGlitch)
                {
                    auto wrap16 = [](double v) noexcept -> double
                    {
                        const int32_t raw = static_cast<int32_t>(std::llround(v * 32767.0 * 2.4));
                        const int32_t wrapped = ((raw + 32768) & 0xFFFF) - 32768;
                        return static_cast<double>(wrapped) * kInv32k;
                    };
                    modL = wrap16(modL);
                    modR = wrap16(modR);
                }

                // Independent stereo cross-coupled PMON prevents out-of-phase cancellation
                const double instRatioL = juce::jlimit(0.20, 4.0, smPitchRatio * (1.0 + modL * smPmonAmt * 0.70));
                const double instRatioR = juce::jlimit(0.20, 4.0, smPitchRatio * (1.0 + modR * smPmonAmt * 0.70));

                auto stepGrain = [&](size_t ch, double instRatio) noexcept -> double
                {
                    double gp = grainPhase[ch] + (1.0 - instRatio) / grainLen;
                    while (gp >= 1.0) gp -= 1.0;
                    while (gp < 0.0)  gp += 1.0;
                    grainPhase[ch] = gp;

                    const double p0 = gp;
                    const double p1 = (p0 >= 0.5) ? (p0 - 0.5) : (p0 + 0.5);
                    const double w0 = 0.5 * (1.0 - std::cos(kTwoPi * p0));
                    const double w1 = 1.0 - w0;
                    const double d0 = 4.0 + p0 * grainLen;
                    const double d1 = 4.0 + p1 * grainLen;
                    return readPitchSample(ch, d0, useGauss) * w0 + readPitchSample(ch, d1, useGauss) * w1;
                };

                const double pL = stepGrain(0, instRatioL);
                const double pR = stepGrain(1, instRatioR);
                wetL = unityL + (pL - unityL) * smPitchBlend;
                wetR = unityR + (pR - unityR) * smPitchBlend;
            }
            else
            {
                wetL = unityL;
                wetR = unityR;
            }

            if (++pitchWritePos >= pCap) pitchWritePos = 0;
        }

        double noiseRev = 0.0;
        double noiseDirect = 0.0;
        if (smNoiseMix > 1e-5)
        {
            const double envFollowNorm = juce::jlimit(0.0, 1.0, std::pow(followEnv * 2.2, 1.4));
            const double followGain = (1.0 - nFollow) + nFollow * envFollowNorm;
            const double noiseSig = lastNoise * std::pow(juce::jlimit(0.0, 1.0, smNoiseMix), 1.3) * 0.22 * followGain;
            noiseDirect = noiseSig * (1.0 - smNoiseToRev);
            noiseRev = noiseSig * smNoiseToRev;
        }

        double revFeedL = wetL + noiseRev;
        double revFeedR = wetR + noiseRev;

        preDelay.pushSample(0, revFeedL);
        preDelay.pushSample(1, revFeedR);
        const double delaySamples = smPreDelayMs > 0.01 ? smPreDelayMs * 0.001 * sr : 0.0;
        // Advance both read heads even when bypassed, keeping the warm buffer aligned.
        const double readDelay = std::max(1.0, delaySamples);
        const double delayedL = preDelay.popSample(0, readDelay);
        const double delayedR = preDelay.popSample(1, readDelay);
        if (delaySamples >= 1.0)
        {
            revFeedL = delayedL;
            revFeedR = delayedR;
        }

        const double tankFade = clearGain * modeGain;
        revFeedL *= tankFade;
        revFeedR *= tankFade;

        wetL = 0.0;
        wetR = 0.0;
        if (clockMode == 2)
        {
            stepReverbTick(revFeedL, revFeedR, apPreset, clockMode, apBitMode,
                           smSizeScale, smDecayMacro, smXfeed, smSkew,
                           smModDepth, modRateHz,
                           revRate,
                           curDapf[0], curDapf[1], curComb,
                           smRegsVol, wetL, wetR);
        }
        else
        {
            // 2-pole Butterworth anti-aliasing filter before downsampling to 22.05 / 11.025 kHz
            const double aaL = (clockMode == 0) ? processFilter(aaFilter22L, revFeedL) : processFilter(aaFilter11L, revFeedL);
            const double aaR = (clockMode == 0) ? processFilter(aaFilter22R, revFeedR) : processFilter(aaFilter11R, revFeedR);
            revPhase += revInc;
            while (revPhase >= 1.0)
            {
                revPhase -= 1.0;
                revPrevOutL = revCurOutL;
                revPrevOutR = revCurOutR;
                stepReverbTick(aaL, aaR, apPreset, clockMode, apBitMode,
                               smSizeScale, smDecayMacro, smXfeed, smSkew,
                               smModDepth, modRateHz,
                               revRate,
                               curDapf[0], curDapf[1], curComb,
                               smRegsVol, revCurOutL, revCurOutR);
            }
            wetL = revPrevOutL + (revCurOutL - revPrevOutL) * revPhase;
            wetR = revPrevOutR + (revCurOutR - revPrevOutR) * revPhase;
        }

        {
            const double dOutL = wetL - dcX1L + dcR * dcY1L;
            const double dOutR = wetR - dcX1R + dcR * dcY1R;
            dcX1L = wetL; dcY1L = sanitizeState(dOutL);
            dcX1R = wetR; dcY1R = sanitizeState(dOutR);
            wetL = dcY1L * tankFade;
            wetR = dcY1R * tankFade;
        }

        const double absWet = std::max(std::abs(wetL), std::abs(wetR));
        lastWetEnv = absWet > lastWetEnv ? absWet : (lastWetEnv * wetEnvRel);

        // Phase-coherent Schroeder allpass diffusion:
        // 0..5% gently crossfades into g=0 delay; 5%..100% stays 100% allpass-wet while
        // sweeping feedback g = 0..0.72 so magnitude stays flat with zero comb notches.
        if (smDiffusion > 1e-4)
        {
            const double diffAmt = juce::jlimit(0.0, 1.0, smDiffusion);
            const double apfG = (diffAmt > 0.05) ? (0.72 * (diffAmt - 0.05) / 0.95) : 0.0;
            const double mix = (diffAmt < 0.05) ? (diffAmt / 0.05) : 1.0;
            double dL = wetL;
            double dR = wetR;
            for (size_t i = 0; i < 4; ++i)
            {
                dL = diffL[i].process(dL, apfG);
                dR = diffR[i].process(dR, apfG);
            }
            wetL += (dL - wetL) * mix;
            wetR += (dR - wetR) * mix;
        }

        if (smLowCutBlend > 1e-4)
        {
            wetL += (processFilter(lowCutL, wetL) - wetL) * smLowCutBlend;
            wetR += (processFilter(lowCutR, wetR) - wetR) * smLowCutBlend;
        }
        if (smDampBlend > 1e-4)
        {
            wetL += (processFilter(dampL, wetL) - wetL) * smDampBlend;
            wetR += (processFilter(dampR, wetR) - wetR) * smDampBlend;
        }
        if (std::abs(smWidth - 1.0) > 1e-4)
        {
            const double mid = 0.5 * (wetL + wetR);
            const double side = 0.5 * (wetL - wetR) * smWidth;
            wetL = mid + side;
            wetR = mid - side;
        }

        wetL += noiseDirect;
        wetR += noiseDirect;

        if (envEnabled || smEnvBlend > 1e-4)
        {
            const double eg = 1.0 + ((envEnabled ? envGain : 1.0) - 1.0) * smEnvBlend;
            wetL *= eg;
            wetR *= eg;
        }

        if (std::abs(smSweepDepth) > 1e-4)
        {
            sweepPhase += (0.15 + std::abs(smSweepDepth) * 3.05) * invSr;
            if (sweepPhase >= 1.0) sweepPhase -= std::floor(sweepPhase);
            const double lfo = std::sin(kTwoPi * sweepPhase);
            if (smSweepDepth > 0.0)
            {
                // Equal-power stereo auto-pan
                const double depth = juce::jlimit(0.0, 1.0, smSweepDepth);
                const double pan = 0.5 + 0.5 * depth * lfo;
                const double gL = std::cos(pan * (kPi * 0.5)) * 1.41421356237;
                const double gR = std::sin(pan * (kPi * 0.5)) * 1.41421356237;
                wetL *= gL;
                wetR *= gR;
            }
            else
            {
                // Balanced quadrature stereo tremolo (no polarity inversion)
                const double depth = juce::jlimit(0.0, 1.0, -smSweepDepth);
                wetL *= 1.0 - depth * (0.5 + 0.5 * lfo);
                wetR *= 1.0 - depth * (0.5 - 0.5 * lfo);
            }
        }

        double outL = dryL * smDryLevel + wetL * smWetLevel;
        double outR = dryR * smDryLevel + wetR * smWetLevel;

        if (smMonoBlend > 1e-4)
        {
            const double m = 0.5 * (outL + outR);
            outL += (m - outL) * smMonoBlend;
            outR += (m - outR) * smMonoBlend;
        }

        outL *= smOutGain;
        outR *= smOutGain;
        outL *= smOutL;
        outR *= smOutR;

        outL = sanitize(outL);
        outR = sanitize(outR);

        outL += ditherOffset<T>(fpdL);
        outR += ditherOffset<T>(fpdR);

        const bool safetyGuardHit = (std::abs(outL) > kSafetyCeilingLin || std::abs(outR) > kSafetyCeilingLin);
        if (safetyGuardHit) blockSafetyGuardHit = true;

        // Mandatory Output Safety Guard (AGENTS.md §7): final per-sample hard
        // clamp to [-2.0, 2.0] (+6 dBFS) at the very end of processBlock().
        outL = clampSafe(outL, kSafetyCeilingLin);
        outR = clampSafe(outR, kSafetyCeilingLin);

        blockSumSq += 0.5 * (outL * outL + outR * outR);

        if (stereo)
        {
            outDataL[n] = static_cast<T>(outL);
            outDataR[n] = static_cast<T>(outR);
        }
        else
        {
            outDataL[n] = static_cast<T>(0.5 * (outL + outR));
        }
    }

    const double blockDt = static_cast<double>(numSamples) * invSr;
    const double blockRms = std::sqrt(blockSumSq * invN);
    constexpr double kVuZero = 0.7079457843841379;       // 10^(-3/20)
    constexpr double kVuScale = 5.623413251903491;       // 10^((18 - 3)/20)
    constexpr double kVuTauSec = 0.300 / 4.605170185988; // 99% in 300 ms
    const double scaledVu = blockRms * kVuScale;
    const double targetVu = (scaledVu <= kVuZero)
        ? scaledVu
        : kVuZero + (1.0 - kVuZero) * (1.0 - std::exp(-(scaledVu - kVuZero) / (1.0 - kVuZero)));
    const double vuCoef = 1.0 - std::exp(-blockDt / kVuTauSec);
    vuBallistic += (juce::jlimit(0.0, 1.0, targetVu) - vuBallistic) * vuCoef;
    vuLevel.store(static_cast<float>(vuBallistic), std::memory_order_relaxed);

    if (blockMaxGrDb > 0.05 || blockSafetyGuardHit)
        uiPeakHoldSec = 0.45;
    else if (uiPeakHoldSec > 0.0)
        uiPeakHoldSec = std::max(0.0, uiPeakHoldSec - blockDt);
    peakFlag.store(uiPeakHoldSec > 0.0 ? 1.0f : 0.0f, std::memory_order_relaxed);

    if (envEnabled)
    {
        envPlayhead.store(envPlayheadPos(envAtkShift, envDecShift, envRelShift,
                                         static_cast<int>(spuEnv.stage), spuEnv.stagePos),
                          std::memory_order_relaxed);
        gateLit.store(envHoldOn || (envTrigEnv > 0.015), std::memory_order_relaxed);
    }
    else
    {
        envPlayhead.store(-1.0f, std::memory_order_relaxed);
        gateLit.store(false, std::memory_order_relaxed);
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) { render(buffer); }
void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer&) { render(buffer); }

// =============================================================================
// State Persistence
// =============================================================================
void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("psxverb");
    for (auto* p : getParameters())
        if (auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            xml.setAttribute(pid->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0) return;
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (!xml || !xml->hasTagName("psxverb")) return;
    for (auto* p : getParameters())
    {
        auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        if (!pid || !xml->hasAttribute(pid->paramID)) continue;
        const double val = xml->getDoubleAttribute(pid->paramID);
        if (finiteValue(val))
            p->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, val)));
    }
    requestClearReverbBuffer();
}

// =============================================================================
// Single-Page Shared Hardware Editor (BasePluginEditor + HardwareLookAndFeel)
// =============================================================================
class PluginProcessor::Editor final : public BasePluginEditor
{
public:
    explicit Editor(PluginProcessor& owner)
        : BasePluginEditor(owner, CustomPanel{}), proc(owner)
    {
        setSize(1060, 668);

        constexpr juce::uint32 kLedRed = 0xFFE44C35;
        constexpr juce::uint32 kLedAmber = 0xFFD9953B;

        auto knob = [&](Param idx, const char* label, int x, int y, int w, int h, Knob style = Knob::Standard)
        {
            placeControl(*proc.allParams[idx], label, { x, y, w, h }, style);
        };

        auto addLed = [&](juce::AudioProcessorParameter* param, const char* label,
                          int x, int y, int w, int h,
                          int choice = -1, int choices = 2,
                          juce::Colour col = juce::Colour(0xFFE44C35),
                          std::function<void()> onClick = {},
                          std::function<bool()> isActive = {}) -> LedButton*
        {
            auto ctrl = std::make_unique<LedButton>(*this, param, label, choice, choices, col,
                                                    std::move(onClick), std::move(isActive));
            auto* raw = ctrl.get();
            addAndMakeVisible(*ctrl);
            ctrl->setBounds(x, y, w, h);
            leds.push_back(std::move(ctrl));
            return raw;
        };

        // Top row: 10 named preset LEDs + CLR RAM (directly on panel, no custom rack)
        constexpr int numPresets = static_cast<int>(psxspu::kReverbPresets.size());
        for (int i = 0; i < numPresets; ++i)
        {
            addLed(proc.pRevPreset, psxspu::kReverbPresets[static_cast<size_t>(i)].shortLabel,
                   18 + i * 91, 50, 88, 22, i, numPresets, juce::Colour(kLedRed),
                   [this, i] { proc.loadHardwarePreset(i); });
        }
        clearBtn = addLed(nullptr, "CLR RAM", 960, 50, 84, 22, -1, 2, juce::Colour(kLedAmber),
                          [this]
                          {
                              proc.requestClearReverbBuffer(true);
                              clearFlashTicks = 8;
                          },
                          [this] { return clearFlashTicks > 0; });

        // Column 1 (top): ADPCM & PITCH
        addLed(proc.allParams[adpcmOn],    "ADPCM", 24,  108, 72, 20);
        addLed(proc.allParams[gaussOn],    "GAUSS", 100, 108, 72, 20);
        addLed(proc.allParams[pmonGlitch], "SIGN!", 176, 108, 68, 20);

        knob(adpcmAmt,    "AMT",    20,  134, 74, 76, Knob::SilverRed);
        knob(adpcmShift,  "SHIFT",  96,  134, 74, 76, Knob::PointerIvory);
        knob(adpcmClamp,  "CLAMP",  172, 134, 74, 76, Knob::PointerIvory);
        knob(vxPitch,     "PITCH",  28,  214, 102, 92, Knob::FlutedSilver);
        knob(pmonAmt,     "PMON",   142, 218, 92,  84, Knob::PointerBlue);

        // Column 1 (bottom): SPU 16-bit LFSR NOISE
        knob(noiseShift,  "SHIFT",  30,  342, 96, 76, Knob::SilverRed);
        knob(noiseStep,   "STEP",   140, 342, 96, 76, Knob::SilverRed);
        knob(noiseMix,    "MIX",    30,  420, 96, 74, Knob::PointerBlack);
        knob(noiseFollow, "FOLLOW", 140, 420, 96, 74, Knob::PointerBlue);
        addLed(proc.allParams[noiseToRev], "TO REV",   34,  500, 90, 20);
        addLed(proc.allParams[noiseExt],   "EXT STEP", 138, 500, 94, 20);

        // Column 2: ENV & SWEEP
        adsrWidget = std::make_unique<AdsrWidget>(
            *this, *proc.allParams[envAtk], *proc.allParams[envDec],
            *proc.allParams[envSus], *proc.allParams[envRel], proc.envPlayhead);
        addAndMakeVisible(*adsrWidget);
        adsrWidget->setBounds(272, 108, 214, 100);

        addLed(proc.allParams[envOn],   "ENV ON", 272, 214, 74, 20);
        addLed(proc.allParams[envExp],  "EXP",    354, 214, 58, 20);
        addLed(proc.allParams[envHold], "HOLD",   420, 214, 66, 20);

        knob(envAtk,   "ATTACK",  278, 244, 96, 78, Knob::SilverRed);
        knob(envDec,   "DECAY",   384, 244, 96, 78, Knob::SilverRed);
        knob(envSus,   "SUSTAIN", 278, 328, 96, 78, Knob::SilverRed);
        knob(envRel,   "RELEASE", 384, 328, 96, 78, Knob::SilverRed);
        knob(sweepAmt, "SWEEP",   290, 424, 112, 94, Knob::PointerBrown);

        // Column 3: SPU REVERB CORE
        addLed(proc.allParams[revClock], "22k",  516, 108, 50, 20, 0, 3);
        addLed(proc.allParams[revClock], "11k",  568, 108, 50, 20, 1, 3);
        addLed(proc.allParams[revClock], "FULL", 620, 108, 56, 20, 2, 3);
        addLed(proc.allParams[revBits],  "16b",  690, 108, 48, 20, 0, 3);
        addLed(proc.allParams[revBits],  "8b",   740, 108, 44, 20, 1, 3);
        addLed(proc.allParams[revBits],  "FLT",  786, 108, 50, 20, 2, 3);

        addLed(proc.allParams[revFreeze], "FREEZE", 631, 136, 90, 20);

        knob(reg_vIIR,  "TANK TONE",   532, 168, 92, 84, Knob::PointerBrown);
        knob(reg_vWALL, "WALL FB",     630, 168, 92, 84, Knob::PointerBrown);
        knob(revXfeed,  "XFEED",       728, 168, 92, 84, Knob::PointerBlue);
        knob(combTime1, "C1 TIME",     516, 262, 78, 78, Knob::PointerIvory);
        knob(combTime2, "C2 TIME",     597, 262, 78, 78, Knob::PointerIvory);
        knob(combTime3, "C3 TIME",     678, 262, 78, 78, Knob::PointerIvory);
        knob(combTime4, "C4 TIME",     759, 262, 78, 78, Knob::PointerIvory);
        knob(reg_vAPF1, "APF1 FB",     516, 350, 78, 78, Knob::PointerBlack);
        knob(reg_vAPF2, "APF2 FB",     597, 350, 78, 78, Knob::PointerBlack);
        knob(reg_dAPF1, "APF1 TIME",   678, 350, 78, 78, Knob::PointerBlue);
        knob(reg_dAPF2, "APF2 TIME",   759, 350, 78, 78, Knob::PointerBlue);
        knob(revSkew,   "STEREO SKEW", 616, 438, 120, 80, Knob::PointerBrown);

        // Column 4: I/O & OUTPUT
        knob(inGainL,  "IN L",     866, 214, 82, 70, Knob::PointerBlue);
        knob(inGainR,  "IN R",     952, 214, 82, 70, Knob::PointerBlue);
        knob(outGainL, "OUT L",    866, 288, 82, 70, Knob::SilverRed);
        knob(outGainR, "OUT R",    952, 288, 82, 70, Knob::SilverRed);
        knob(dryLevel, "DRY",      860, 362, 88, 84, Knob::FlutedSilver);
        knob(wetLevel, "WET",      952, 362, 88, 84, Knob::FlutedSilver);
        knob(monoTv,   "MONO",     860, 450, 88, 78, Knob::FlutedSilver);
        knob(outGain,  "OUT GAIN", 952, 450, 88, 78, Knob::FlutedSilver);

        // Bottom deck: REVERB SHAPING
        struct ShapeItem { Param p; const char* label; Knob style; };
        constexpr ShapeItem shaping[9] {
            { revPreDelay,  "PRE-DELAY", Knob::PointerBlue },
            { revSize,      "SIZE",      Knob::FlutedSilver },
            { revDecay,     "DECAY",     Knob::SilverRed },
            { revLowCut,    "LOW-CUT",   Knob::PointerIvory },
            { revDamping,   "DAMPING",   Knob::PointerIvory },
            { revWidth,     "WIDTH",     Knob::PointerBrown },
            { revDiffusion, "DIFFUSION", Knob::PointerBlack },
            { revModRate,   "MOD RATE",  Knob::PointerBlue },
            { revModDepth,  "MOD DEPTH", Knob::PointerBlue },
        };
        for (int i = 0; i < 9; ++i)
            knob(shaping[i].p, shaping[i].label, 26 + i * 112, 560, 106, 94, shaping[i].style);

        for (int i = 0; i < PluginProcessor::numParams; ++i)
            if (auto* p = proc.allParams[i])
                setControlDragSensitivity(*p, kStandardKnobDragPx);
    }

    void paint(juce::Graphics& g) override
    {
        BasePluginEditor::paint(g);
        auto& ui = hardware();

        auto groove = [&](int y, int x0, int x1)
        {
            g.setColour(juce::Colour(0xFF151412));
            g.drawHorizontalLine(y, static_cast<float>(x0), static_cast<float>(x1));
            g.setColour(juce::Colour(0xFF494741));
            g.drawHorizontalLine(y + 1, static_cast<float>(x0), static_cast<float>(x1));
        };

        groove(78, 14, 1046);
        groove(312, 20, 246);
        groove(414, 268, 490);
        groove(532, 14, 1046);

        ui.drawSectionDivider(g, 944, 49, 73);
        ui.drawSectionDivider(g, 682, 109, 127);
        for (int x : { 256, 502, 850 })
            ui.drawSectionDivider(g, x, 84, 524);

        auto title = [&](const char* txt, int x, int y, int w)
        {
            g.setColour(juce::Colour(0xFFD9D4C8));
            g.drawFittedText(txt, x, y, w, 18, juce::Justification::centred, 1, 0.85f);
        };
        g.setFont(ui.makeBoldFont(11.5f));
        title("ADPCM & PITCH", 14, 84, 238);
        title("SPU 16-BIT LFSR NOISE", 14, 318, 238);
        title("ENV & SWEEP", 260, 84, 238);
        title("SPU REVERB CORE", 506, 84, 340);
        title("I/O & OUTPUT", 854, 84, 192);
        title("REVERB SHAPING", 14, 538, 1032);

        g.setFont(ui.makeMediumFont(9.5f));
        title("GATE", 420, 448, 52);
        ui.drawIndicatorLamp(g, { 438.0f, 468.0f, 16.0f, 16.0f }, shownGate);

        ui.drawVUMeter(g, { 868.0f, 108.0f, 164.0f, 88.0f }, shownVu);
        g.setColour(juce::Colour(0xFFD9D4C8));
        g.setFont(ui.makeMediumFont(9.0f));
        g.drawText("LIM", 982, 198, 30, 14, juce::Justification::centredRight);
        ui.drawIndicatorLamp(g, { 1016.0f, 199.0f, 12.0f, 12.0f }, shownPeak, juce::Colour(0xFFE44C35));
    }

private:
    class LedButton final : public juce::Component,
                            private juce::AudioProcessorParameter::Listener
    {
    public:
        LedButton(Editor& ownerEditor, juce::AudioProcessorParameter* parameter,
                  const juce::String& labelText, int choiceIdx, int numChoices,
                  juce::Colour ledCol, std::function<void()> onClickFn,
                  std::function<bool()> isActiveFn)
            : editor(ownerEditor), param(parameter), label(labelText),
              choice(choiceIdx), choices(std::max(2, numChoices)), colour(ledCol),
              clickAction(std::move(onClickFn)), activeQuery(std::move(isActiveFn))
        {
            setRepaintsOnMouseActivity(true);
            if (param != nullptr)
                param->addListener(this);
        }

        ~LedButton() override
        {
            if (param != nullptr)
                param->removeListener(this);
        }

        void paint(juce::Graphics& g) override
        {
            const auto b = getLocalBounds().toFloat();
            const float ledSz = std::min(16.0f, b.getHeight() - 2.0f);
            const juce::Rectangle<float> ledRect(b.getX() + 1.0f, b.getCentreY() - ledSz * 0.5f, ledSz, ledSz);
            const bool active = isActive();
            const bool hover = isMouseOverOrDragging();
            editor.hardware().drawLedButton(g, ledRect, active, hover, colour);

            g.setColour(active ? juce::Colour(0xFFE5E0D5)
                               : hover ? juce::Colour(0xFFE3A145)
                                       : juce::Colour(0xFFB8B3A6));
            g.setFont(editor.hardware().makeMediumFont(9.5f));
            g.drawFittedText(label, b.withLeft(ledRect.getRight() + 4.0f).toNearestInt(),
                             juce::Justification::centredLeft, 1, 0.80f);
        }

        void mouseDown(const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu())
            {
                if (param != nullptr)
                    editor.showContextMenuForParameter(*param, *this);
                return;
            }
            if (clickAction)
            {
                clickAction();
                repaint();
                return;
            }
            if (param == nullptr) return;
            param->beginChangeGesture();
            if (choice < 0)
                param->setValueNotifyingHost(param->getValue() >= 0.5f ? 0.0f : 1.0f);
            else
                param->setValueNotifyingHost(static_cast<float>(choice) / static_cast<float>(choices - 1));
            param->endChangeGesture();
            repaint();
        }

        void syncIfDirty()
        {
            if (dirty.exchange(false, std::memory_order_acquire))
                repaint();
        }

    private:
        bool isActive() const noexcept
        {
            if (activeQuery) return activeQuery();
            if (param == nullptr) return false;
            if (choice < 0) return param->getValue() >= 0.5f;
            return juce::roundToInt(param->getValue() * static_cast<float>(choices - 1)) == choice;
        }

        void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
        void parameterGestureChanged(int, bool) override {}

        Editor& editor;
        juce::AudioProcessorParameter* param = nullptr;
        juce::String label;
        int choice = -1;
        int choices = 2;
        juce::Colour colour;
        std::function<void()> clickAction;
        std::function<bool()> activeQuery;
        std::atomic<bool> dirty { false };
    };

    class AdsrWidget final : public juce::Component,
                             private juce::AudioProcessorParameter::Listener
    {
    public:
        AdsrWidget(Editor& ownerEditor,
                   juce::AudioProcessorParameter& a, juce::AudioProcessorParameter& d,
                   juce::AudioProcessorParameter& s, juce::AudioProcessorParameter& r,
                   std::atomic<float>& playheadAtomic)
            : editor(ownerEditor), params{ &a, &d, &s, &r }, playhead(playheadAtomic)
        {
            for (auto* p : params) p->addListener(this);
        }

        ~AdsrWidget() override
        {
            for (auto* p : params) p->removeListener(this);
        }

        void paint(juce::Graphics& g) override
        {
            auto env = currentEnv();
            env.activeNode = dragNode >= 0 ? dragNode : hoverNode;
            env.playhead = shownPlayhead;
            editor.hardware().drawADSRDisplay(g, getLocalBounds().toFloat(), env);
        }

        void mouseMove(const juce::MouseEvent& e) override
        {
            const int hit = hitTestNode(e.position);
            if (hit != hoverNode) { hoverNode = hit; repaint(); }
        }

        void mouseExit(const juce::MouseEvent&) override
        {
            if (dragNode < 0 && hoverNode >= 0) { hoverNode = -1; repaint(); }
        }

        void mouseDown(const juce::MouseEvent& e) override
        {
            const int hit = hitTestNode(e.position);
            if (e.mods.isPopupMenu())
            {
                if (hit >= 0)
                    editor.showContextMenuForParameter(*params[static_cast<size_t>(hit)], *this);
                return;
            }
            dragNode = hit;
            if (dragNode < 0) return;
            forEachDragged(dragNode, [](juce::AudioProcessorParameter& p) { p.beginChangeGesture(); });
            applyDrag(e.position);
        }

        void mouseDrag(const juce::MouseEvent& e) override
        {
            if (dragNode >= 0) applyDrag(e.position);
        }

        void mouseUp(const juce::MouseEvent&) override
        {
            if (dragNode < 0) return;
            forEachDragged(dragNode, [](juce::AudioProcessorParameter& p) { p.endChangeGesture(); });
            dragNode = -1;
            repaint();
        }

        void syncIfDirty()
        {
            const float ph = playhead.load(std::memory_order_relaxed);
            if (dirty.exchange(false, std::memory_order_acquire) || std::abs(ph - shownPlayhead) > 0.004f)
            {
                shownPlayhead = ph;
                repaint();
            }
        }

    private:
        template <typename Fn>
        void forEachDragged(int node, Fn&& fn)
        {
            fn(*params[static_cast<size_t>(node)]);
            if (node == 1) fn(*params[2]);
        }

        HardwareLookAndFeel::ADSR currentEnv() const noexcept
        {
            HardwareLookAndFeel::ADSR env;
            env.attack = params[0]->getValue();
            env.decay = params[1]->getValue();
            env.sustain = params[2]->getValue();
            env.release = params[3]->getValue();
            return env;
        }

        int hitTestNode(juce::Point<float> pos) const
        {
            const auto pts = HardwareLookAndFeel::adsrNodePoints(getLocalBounds().toFloat(), currentEnv());
            int best = -1;
            float bestD = 14.0f;
            for (size_t i = 0; i < pts.size(); ++i)
            {
                const float dist = pos.getDistanceFrom(pts[i]);
                if (dist < bestD) { bestD = dist; best = static_cast<int>(i); }
            }
            return best;
        }

        void applyDrag(juce::Point<float> pos)
        {
            const auto next = HardwareLookAndFeel::dragADSRNode(getLocalBounds().toFloat(), currentEnv(), dragNode, pos);
            const float vals[4] { next.attack, next.decay, next.sustain, next.release };
            auto setIf = [&](size_t idx)
            {
                if (!juce::approximatelyEqual(params[idx]->getValue(), vals[idx]))
                    params[idx]->setValueNotifyingHost(vals[idx]);
            };
            setIf(static_cast<size_t>(dragNode));
            if (dragNode == 1) setIf(2);
            repaint();
        }

        void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
        void parameterGestureChanged(int, bool) override {}

        Editor& editor;
        std::array<juce::AudioProcessorParameter*, 4> params;
        std::atomic<float>& playhead;
        std::atomic<bool> dirty { false };
        int hoverNode = -1;
        int dragNode = -1;
        float shownPlayhead = -1.0f;
    };

    void refreshMeters() override
    {
        for (auto& led : leds) led->syncIfDirty();
        if (adsrWidget) adsrWidget->syncIfDirty();

        if (clearFlashTicks > 0)
        {
            --clearFlashTicks;
            if (clearBtn != nullptr && clearFlashTicks == 0)
                clearBtn->repaint();
        }

        const float vu = proc.vuLevel.load(std::memory_order_relaxed);
        const bool pk = proc.peakFlag.load(std::memory_order_relaxed) > 0.5f;
        if (std::abs(vu - shownVu) > 0.005f || pk != shownPeak)
        {
            shownVu = vu;
            shownPeak = pk;
            repaint(860, 104, 180, 112);
        }

        const bool gate = proc.gateLit.load(std::memory_order_relaxed);
        if (gate != shownGate)
        {
            shownGate = gate;
            repaint(430, 460, 32, 32);
        }
    }

    PluginProcessor& proc;
    std::vector<std::unique_ptr<LedButton>> leds;
    LedButton* clearBtn = nullptr;
    std::unique_ptr<AdsrWidget> adsrWidget;
    int clearFlashTicks = 0;
    float shownVu = 0.0f;
    bool shownPeak = false;
    bool shownGate = false;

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
