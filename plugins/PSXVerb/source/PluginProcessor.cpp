#include "PluginProcessor.h"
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
constexpr uint32_t kSpuRamBytes = 0x80000u; // 512 KB
// WRAP GLT wet-only brickwall (never on the dry path, never moving with the knob).
constexpr double kGtlMaxFeed = 0.95;                   // feedback stays below unity, always
constexpr double kWrapCeiling = 0.30;                  // linear = -10.46 dBFS
constexpr double kWrapCeilingDb = -10.457574905606752; // 20*log10(kWrapCeiling)
constexpr double kWrapKneeDb = 1.5;                    // soft knee before the hard clamp
constexpr double kWrapKneeStartLin = 0.2751827806169339; // -11.21 dBFS, knee start
constexpr double kClampMinDb = -36.0;       // CLAMP 100% ceiling (0% = OFF)
constexpr double kClampMaxKneeDb = 12.0;    // Soft-to-hard knee width (always strictly <= ceiling)
constexpr double kMasterCeilingDb = -1.0;   // -1.0 dBFS always-on output safety ceiling
constexpr double kMasterKneeDb = 1.5;       // Transparent below -1.75 dBFS
constexpr double kMasterCeilingLin = 0.8912509381337456;
constexpr double kMasterKneeStartLin = 0.8175230379436498;
constexpr double kMasterKneeEndLin = 0.9716279515771061;

inline bool finiteValue(double x) noexcept
{
    const auto bits = std::bit_cast<uint64_t>(x);
    return (bits & 0x7ff0000000000000ull) != 0x7ff0000000000000ull;
}

inline double sanitize(double x) noexcept
{
    return finiteValue(x) ? x : 0.0;
}

inline int32_t clamp16(int32_t v) noexcept
{
    return v < -32768 ? -32768 : (v > 32767 ? 32767 : v);
}

inline size_t wrapIndex(int64_t idx, size_t len) noexcept
{
    if (len == 0) return 0;
    int64_t rem = idx % static_cast<int64_t>(len);
    if (rem < 0) rem += static_cast<int64_t>(len);
    return static_cast<size_t>(rem);
}

inline uint32_t nextXorshift(uint32_t& state) noexcept
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    if (state == 0) state = 1;
    return state;
}

template <typename T>
inline double ditherOffset(uint32_t& state) noexcept
{
    constexpr double scale = (sizeof(T) == 4) ? 5.5e-36 : 1.1e-44;
    return (static_cast<double>(nextXorshift(state)) - 2147483648.0) * scale;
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
    return juce::jlimit(0.0f, 1.0f, static_cast<float>(psxspu::regSigned(p.regs[idx])) / 32768.0f);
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
// Post-SPU Shaping Helpers (Butterworth RBJ Biquads + Schroeder Allpass)
// =============================================================================
void PluginProcessor::Biquad::setLowPass(double fc, double sr) noexcept
{
    const double safeSr = sr > 100.0 ? sr : 44100.0;
    const double f = juce::jlimit(20.0, 0.44 * safeSr, fc);
    const double w0 = kTwoPi * f / safeSr;
    const double c = std::cos(w0);
    const double alpha = std::sin(w0) * 0.7071067811865475;
    const double invA0 = 1.0 / (1.0 + alpha);
    b0 = ((1.0 - c) * 0.5) * invA0;
    b1 = (1.0 - c) * invA0;
    b2 = b0;
    a1 = (-2.0 * c) * invA0;
    a2 = (1.0 - alpha) * invA0;
}

void PluginProcessor::Biquad::setHighPass(double fc, double sr) noexcept
{
    const double safeSr = sr > 100.0 ? sr : 44100.0;
    const double f = juce::jlimit(10.0, 0.44 * safeSr, fc);
    const double w0 = kTwoPi * f / safeSr;
    const double c = std::cos(w0);
    const double alpha = std::sin(w0) * 0.7071067811865475;
    const double invA0 = 1.0 / (1.0 + alpha);
    b0 = ((1.0 + c) * 0.5) * invA0;
    b1 = -(1.0 + c) * invA0;
    b2 = b0;
    a1 = (-2.0 * c) * invA0;
    a2 = (1.0 - alpha) * invA0;
}

double PluginProcessor::Biquad::process(double x) noexcept
{
    const double s = sanitize(x);
    const double y = b0 * s + z1;
    z1 = sanitize(b1 * s - a1 * y + z2);
    z2 = sanitize(b2 * s - a2 * y);
    return sanitize(y);
}

double PluginProcessor::AllpassLine::process(double x, double g) noexcept
{
    if (buf.empty()) return x;
    const double delayed = buf[pos];
    const double s = sanitize(x);
    const double y = sanitize(-g * s + delayed);
    // AGENTS.md 7.2: saturator INSIDE the feedback loop. Flat (transparent) at
    // the +/-1 wet scale, tanh knee above bounds the loop state to +/-1.5.
    double fb = sanitize(s + g * y);
    constexpr double kKnee = 1.0;
    constexpr double kSpan = 0.5;
    if (fb > kKnee)
        fb = kKnee + kSpan * std::tanh((fb - kKnee) / kSpan);
    else if (fb < -kKnee)
        fb = -kKnee - kSpan * std::tanh((-fb - kKnee) / kSpan);
    buf[pos] = fb;
    if (++pos >= buf.size()) pos = 0;
    return y;
}

double PluginProcessor::PeakLimiter::process(double& l, double& r, double threshDb, double kneeDb,
                                             double threshLin, double kneeStartLin, double kneeEndLin,
                                             int holdSamples, double relCoef) noexcept
{
    const double pk = std::max(std::abs(l), std::abs(r));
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
    l = juce::jlimit(-threshLin, threshLin, l);
    r = juce::jlimit(-threshLin, threshLin, r);
    return grDb;
}

void PluginProcessor::PeakLimiter::releaseOnly(double& l, double& r, double relCoef) noexcept
{
    holdCounter = 0;
    if (grDb <= 0.0) return;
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
        // WRAP GLT: a delay stack, not a wrap morph. "rev_wrap_glitch" keeps its
        // ID and float type (AGENTS.md §4) and now means FEED.
        pRevWrapGlitch = addTo(*group, revWrapGlitch, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("rev_wrap_glitch", 1), "GTL Feed",
            pctRange, 0.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        pGtlTimeMs = addTo(*group, gtlTimeMs, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("gtl_time_ms", 1), "GTL Time",
            makeShiftedLogRange(500.0f, 5.0f, 0.1f), 5.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                [](float v, int) { return v < 10.0f ? (juce::String(v, 1) + " ms")
                                                   : (juce::String(juce::roundToInt(v)) + " ms"); })));
        pGtlPitchOct = addTo(*group, gtlPitchOct, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("gtl_pitch_oct", 1), "GTL Pitch",
            juce::NormalisableRange<float>(-12.0f, 12.0f, 1.0f), 0.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                [](float v, int)
                {
                    const int oct = juce::roundToInt(v);
                    return (oct > 0 ? juce::String("+") : juce::String()) + juce::String(oct) + " oct";
                })));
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
                    juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                        [](float v, int) { return formatMs(v); })));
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
        pMix = addTo(*group, mix, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("mix", 1), "Dry/Wet Mix", pctRange, 0.38f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(fmtPct)));
        pOutGain = addTo(*group, outGain, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("out_gain", 1), "Output Gain", consoleDbRange, 0.0f, dbAttrs));
        pMonoTv = addTo(*group, monoTv, std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("mono_tv", 1), "Mono Folddown", false));
        addParameterGroup(std::move(group));
    }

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
    const std::array<double, 3> revRates { 22050.0, 11025.0, sr };
    for (size_t i = 0; i < 3; ++i)
    {
        const double aaCut = (i == 2) ? (0.45 * sr) : std::min(0.42 * revRates[i], 0.45 * sr);
        aaCoefs[i] = 1.0 - std::exp(-kTwoPi * aaCut / sr);
    }

    wrapLpCoefAmt = -1.0; // tank-rate dependent: rebuild on next tick
    wrapLimRate = -1.0;
    regCoef = 1.0 - std::exp(-1.0 / (0.025 * sr));
    apfCoef = 1.0 - std::exp(-1.0 / (0.045 * sr));
    sizeCoef = 1.0 - std::exp(-1.0 / (0.110 * sr));
    maxSizeStep = 1.40 / sr;
    blendCoef = 1.0 - std::exp(-1.0 / (0.015 * sr));
    freezeCoef = 1.0 - std::exp(-1.0 / (0.025 * sr));
    pitchCoef = 1.0 - std::exp(-1.0 / (0.015 * sr));
    fadeDownStep = 1.0 / std::max(1.0, 0.018 * sr);
    fadeUpStep = 1.0 / std::max(1.0, 0.025 * sr);
    apfXfadeStep = 1.0 / std::max(1.0, 0.022 * sr);
    combXfadeStep = 1.0 / std::max(1.0, 0.045 * sr);
    limHoldSamples = std::max(1, static_cast<int>(std::llround(0.003 * sr)));
    limRelCoef = std::exp(-1.0 / std::max(1.0, 0.065 * sr));
    dcR = juce::jlimit(0.95, 0.9998, 1.0 - (kTwoPi * 8.0 / sr));
    wetEnvRel = std::exp(-1.0 / (0.045 * sr));
    followAtk = 1.0 - std::exp(-1.0 / (0.004 * sr));
    followRel = 1.0 - std::exp(-1.0 / (0.085 * sr));
    slowAtk = 1.0 - std::exp(-1.0 / (0.045 * sr));
    slowRel = 1.0 - std::exp(-1.0 / (0.220 * sr));
    retrigCoolSamples = std::max(1, static_cast<int>(std::llround(0.110 * sr)));
    lastLowCutHz = -1.0;
    lastDampHz = -1.0;
    lastCompClock = -1;
    lastCompViir = -2.0;
}

void PluginProcessor::clearReverbBuffersNow() noexcept
{
    std::fill(revBuf.begin(), revBuf.end(), 0.0);
    std::fill(revBufPriv.begin(), revBufPriv.end(), 0.0);
    for (auto& b : combBuf) std::fill(b.begin(), b.end(), 0.0);
    for (auto& b : apfBuf) std::fill(b.begin(), b.end(), 0.0);
    revPos = 0;
    combPos = 0;
    apfPos = 0;
    revPrevOutL = revPrevOutR = 0.0;
    revCurOutL = revCurOutR = 0.0;
    aaLpL = aaLpR = 0.0;
    wrapLp1L = wrapLp2L = 0.0;
    wrapLp1R = wrapLp2R = 0.0;
    wrapLpCoefAmt = -1.0;
    wrapLimRate = -1.0;
    wrapLimiter.reset();
    std::fill(gtlBufL.begin(), gtlBufL.end(), 0.0);
    std::fill(gtlBufR.begin(), gtlBufR.end(), 0.0);
    gtlPos = 0;
    gtlSweep.fill(0.0);
    gtlAaLpL = gtlAaLpR = 0.0;
    gtlDcX1L = gtlDcY1L = 0.0;
    gtlDcX1R = gtlDcY1R = 0.0;
    smGtlFeed = 0.0;
    smGtlTimeMs = 5.0;
    smGtlPitchOct = 0.0;
    dcX1L = dcY1L = 0.0;
    dcX1R = dcY1R = 0.0;
    lenDipPhase = 1.0;
    lenDipActive = false;
    lastWrIdx.fill(SIZE_MAX);
    lastWrVal.fill(0.0);
    lastWrIdxShrd.fill(SIZE_MAX);
    lastWrValShrd.fill(0.0);
    std::fill(preDelayBufL.begin(), preDelayBufL.end(), 0.0);
    std::fill(preDelayBufR.begin(), preDelayBufR.end(), 0.0);
    preDelayPos = 0;
    for (auto& a : diffL) a.reset();
    for (auto& a : diffR) a.reset();
    std::fill(modBufL.begin(), modBufL.end(), 0.0);
    std::fill(modBufR.begin(), modBufR.end(), 0.0);
    modPos = 0;
    lowCutL.reset(); lowCutR.reset();
    dampL.reset(); dampR.reset();
    lastWetEnv = 0.0;
}

void PluginProcessor::resetDspState() noexcept
{
    clearReverbBuffersNow();
    revPhase = 0.0;
    lastPresetLenIdx = -1;

    spuPhase = 0.0;
    noiseTimer = 0;
    noiseLevel = 0;
    lastNoise = 0.0;
    followEnv = 0.0;
    envTrigEnv = 0.0;
    envSlowEnv = 0.0;
    envRetrigCool = 0;
    sweepPhase = 0.0;

    for (auto& ch : adpcm) ch.reset();
    for (auto& pb : pitchBuf) std::fill(pb.begin(), pb.end(), 0.0);
    pitchWritePos = 0;
    grainPhase = 0.0;
    smPitchRatio = 1.0;
    pmonEnv = 0.0;
    smFreezeBlend = 0.0;
    smNoiseToRev = 1.0;
    smSweepDepth = 0.0;
    spuEnv.reset();
    modPhase = 0.0;

    smoothInit = false;
    smInL = smInR = smOutL = smOutR = 1.0;
    smAdpcmClamp = 0.0;
    cachedClampAmt = -1.0;
    adpcmLimiter.reset();
    masterLimiter.reset();
    wrapLimiter.reset();
    smSizeScale = 1.0;
    smDecayMacro = 1.0;
    smXfeed = 0.0;
    smSkew = 0.0;
    smDapf1 = 0x01A5;
    smDapf2 = 0x0139;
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
    apWrapAmt = 0.0;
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
    uiPeakHoldSec = 0.0;
    vuBallistic = 0.0;
    vuLevel.store(0.0f, std::memory_order_relaxed);
    peakFlag.store(0.0f, std::memory_order_relaxed);
    envPlayhead.store(-1.0f, std::memory_order_relaxed);
    gateLit.store(false, std::memory_order_relaxed);
    clearRevRequest.store(false, std::memory_order_relaxed);
    clearManualHold.store(false, std::memory_order_relaxed);
}

void PluginProcessor::prepareToPlay(double sampleRate, int)
{
    const double overallscale = (finiteValue(sampleRate) && sampleRate > 0.0) ? (sampleRate / 44100.0) : 1.0;
    currentSampleRate = 44100.0 * overallscale;

    ensureZeroed(revBuf, kMaxReverbBufLen);
    ensureZeroed(revBufPriv, kMaxReverbBufLen);
    for (auto& b : combBuf) ensureZeroed(b, kMaxCombBufLen);
    for (auto& b : apfBuf) ensureZeroed(b, kMaxApfBufLen);
    for (auto& pb : pitchBuf) ensureZeroed(pb, kPitchBufLen);

    // GTL stack buffer: 8 layers at up to 500 ms spacing each, plus one shifter
    // window of head travel.
    const size_t gtlLen = static_cast<size_t>(std::ceil((static_cast<double>(kGtlLayers) * 0.5 + 0.05) * currentSampleRate))
                        + static_cast<size_t>(kGtlWindow) + 8;
    ensureZeroed(gtlBufL, gtlLen);
    ensureZeroed(gtlBufR, gtlLen);
    for (int i = 0; i < kGtlGainN; ++i)
        gtlGainTable[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos(kTwoPi * static_cast<double>(i) / static_cast<double>(kGtlGainN));
    gtlPos = 0;
    gtlSweep.fill(0.0);
    gtlAaLpL = 0.0;
    gtlAaLpR = 0.0;

    const size_t maxPd = std::max<size_t>(64, static_cast<size_t>(std::ceil(0.510 * currentSampleRate)));
    ensureZeroed(preDelayBufL, maxPd);
    ensureZeroed(preDelayBufR, maxPd);

    constexpr std::array<int, 4> kDiffBaseL { 223, 349, 521, 787 };
    constexpr std::array<int, 4> kDiffBaseR { 251, 383, 563, 829 };
    for (size_t i = 0; i < 4; ++i)
    {
        diffL[i].allocate(static_cast<size_t>(std::llround(kDiffBaseL[i] * overallscale)));
        diffR[i].allocate(static_cast<size_t>(std::llround(kDiffBaseR[i] * overallscale)));
    }

    const size_t maxMod = std::max<size_t>(64, static_cast<size_t>(std::ceil(0.025 * currentSampleRate)));
    ensureZeroed(modBufL, maxMod);
    ensureZeroed(modBufR, maxMod);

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
// PS1 SPU-ADPCM Block-Predictor Crunch (causal closed-loop 28-sample blocks)
// =============================================================================
double PluginProcessor::stepAdpcm(AdpcmChannel& ch, double inSample, double amt,
                                  int shiftSel) noexcept
{
    const double dry = sanitize(inSample);
    const int32_t x16 = clamp16(static_cast<int32_t>(std::llround(dry * 32767.0)));
    const double absX = std::abs(static_cast<double>(x16));
    if (absX > ch.blockPeakAmp) ch.blockPeakAmp = absX;
    if (absX > ch.peakAmp) ch.peakAmp = absX;

    const auto& coeff = psxspu::kAdpcmFilters[static_cast<size_t>(juce::jlimit(0, 4, ch.autoFilter))];

    const int32_t pred = (coeff[0] * ch.s1 + coeff[1] * ch.s2 + 32) / 64;
    const int32_t res = x16 - pred;
    const double absRes = std::abs(static_cast<double>(res));
    if (absRes > ch.peakRes) ch.peakRes = absRes;

    const int32_t autoScale = 1 << (12 - juce::jlimit(0, 12, ch.autoShift));
    double scale = static_cast<double>(autoScale);
    if (shiftSel > 0)
    {
        if (shiftSel != ch.cachedShiftSel || ch.autoShift != ch.cachedAutoShift || ch.peakAmp != ch.cachedPeakAmp)
        {
            const double t = static_cast<double>(juce::jlimit(0, 12, shiftSel - 1)) / 12.0;
            const double maxSafeScale = std::max(scale, std::max(64.0, ch.peakAmp * 0.65));
            const double ratio = maxSafeScale / std::max(1.0, scale);
            ch.cachedScale = std::max(1.0, scale * std::pow(ratio, t));
            ch.cachedShiftSel = shiftSel;
            ch.cachedAutoShift = ch.autoShift;
            ch.cachedPeakAmp = ch.peakAmp;
        }
        scale = ch.cachedScale;
    }

    const int32_t nibble = juce::jlimit(-8, 7, static_cast<int32_t>(std::llround(static_cast<double>(res) / scale)));
    int32_t recon = clamp16(static_cast<int32_t>(std::llround(static_cast<double>(nibble) * scale)) + pred);
    if (shiftSel > 0)
    {
        // Prevent coarse manual quantization rounding from boosting peaks above the input envelope.
        const int32_t envCap = clamp16(static_cast<int32_t>(std::llround(std::max(absX, ch.peakAmp))));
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
        ch.peakAmp = std::max(64.0, std::max(ch.blockPeakAmp, ch.peakAmp * 0.72));
        ch.blockPeakAmp = 0.0;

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
                const int32_t pr = (fc[0] * e1 + fc[1] * e2 + 32) / 64;
                const double diff = static_cast<double>(ch.blockBuf[static_cast<size_t>(i)] - pr);
                err += diff * diff;
                e2 = e1;
                e1 = ch.blockBuf[static_cast<size_t>(i)];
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

    const double wet = static_cast<double>(recon) / 32768.0;
    return dry + (wet - dry) * juce::jlimit(0.0, 1.0, amt);
}

// =============================================================================
// PS1 SPU 16-bit LFSR Noise Generator (44.1 kHz)
// =============================================================================
double PluginProcessor::stepNoise44k(int shift, int stepVal) noexcept
{
    noiseTimer -= std::max(1, stepVal);
    const uint32_t parity = ((noiseLevel >> 15) ^ (noiseLevel >> 12) ^
                             (noiseLevel >> 11) ^ (noiseLevel >> 10) ^ 1u) & 1u;
    if (noiseTimer < 0)
    {
        noiseLevel = static_cast<uint16_t>((noiseLevel << 1) | parity);
        const int32_t reload = static_cast<int32_t>(0x20000u >> juce::jlimit(0, 15, shift));
        noiseTimer += reload;
        if (noiseTimer < 0) noiseTimer += reload;
    }
    return static_cast<double>(static_cast<int16_t>(noiseLevel)) / 32768.0;
}

double PluginProcessor::quantizeBufSample(double v, int bitMode) const noexcept
{
    const double s = sanitize(v);
    if (bitMode == 0)
        return juce::jlimit(-32768.0, 32767.0, std::round(s));
    if (bitMode == 1)
        return juce::jlimit(-32768.0, 32767.0, std::round(s / 256.0) * 256.0);

    constexpr double kKnee = 32768.0;
    constexpr double kSpan = 16384.0;
    if (s > kKnee)  return kKnee + kSpan * std::tanh((s - kKnee) / kSpan);
    if (s < -kKnee) return -kKnee + kSpan * std::tanh((s + kKnee) / kSpan);
    return s;
}

// =============================================================================
// PS1 SPU Programmable Reverb Engine (21 internal offsets set by preset)
// =============================================================================
void PluginProcessor::stepReverbTick(double inL, double inR,
                                     int presetIdx, int clockMode, int bitMode,
                                     double sizeScale, double decayMacro, double xfeed, double skew,
                                     double wrapAmt,
                                     double revRate,
                                     double dApf1F, double dApf2F,
                                     const std::array<double, 4>& combMs,
                                     const std::array<double, 12>& vols,
                                     double& outL, double& outR) noexcept
{
    if (revBuf.empty())
    {
        outL = outR = 0.0;
        return;
    }

    const int safePreset = juce::jlimit(0, static_cast<int>(psxspu::kReverbPresets.size()) - 1, presetIdx);
    const auto& preset = psxspu::kReverbPresets[static_cast<size_t>(safePreset)];
    const uint32_t baseBytes = static_cast<uint32_t>(preset.mBASE) * 8u;
    const uint32_t hwSizeBytes = (baseBytes < kSpuRamBytes) ? (kSpuRamBytes - baseBytes) : 8u;
    const double hwSamples = static_cast<double>(hwSizeBytes / 2u);
    const double totalScale = sizeScale * (revRate / kRevRateBase);

    wrapAmt = juce::jlimit(0.0, 1.0, wrapAmt);
    // No wrap-length shrink: shared-RAM wrap is the natural modulo at full preset length.
    double targetLenF = std::max(8.0, hwSamples * totalScale);

    const size_t newLen = juce::jlimit<size_t>(8, revBuf.size(), static_cast<size_t>(std::llround(targetLenF)));
    if (newLen != revActiveLen)
    {
        if (revPos >= newLen)
        {
            revPos %= newLen;
            lenDipActive = true;
            lenDipPhase = 0.0;
        }
        revActiveLen = newLen;
    }
    if (lastPresetLenIdx != safePreset)
    {
        lastPresetLenIdx = safePreset;
        if (revPos >= revActiveLen) revPos = 0;
    }

    const bool apfIsExact = !apfXfadeActive[0] && !apfXfadeActive[1];
    const bool exactHwMode = (clockMode == 0 && std::abs(sizeScale - 1.0) < 1e-6 && std::abs(skew) < 1e-6 && apfIsExact);

    auto mapOffF = [&](double regValF, double skewSide) noexcept -> double
    {
        if (exactHwMode)
            return static_cast<double>(static_cast<int64_t>(std::llround(regValF)) * 4);
        const double factor = std::max(0.15, 1.0 + skew * 0.18 * skewSide);
        return regValF * 4.0 * totalScale * factor;
    };

    const size_t len = revActiveLen;
    const int64_t cur = static_cast<int64_t>(revPos);

    // Shared-RAM reads (hardware topology). The private tank has its own RAM
    // (revBufPriv) so the two topologies can run in parallel without either one
    // ever reading the other's state.
    auto rd = [&](double offF) noexcept -> double
    {
        if (exactHwMode)
            return revBuf[wrapIndex(cur + static_cast<int64_t>(offF), len)];
        const int64_t i0 = static_cast<int64_t>(std::floor(offF));
        const double frac = offF - static_cast<double>(i0);
        const double s0 = revBuf[wrapIndex(cur + i0, len)];
        const double s1 = revBuf[wrapIndex(cur + i0 + 1, len)];
        return s0 + (s1 - s0) * frac;
    };

    auto rdPriv = [&](double offF) noexcept -> double
    {
        if (exactHwMode)
            return revBufPriv[wrapIndex(cur + static_cast<int64_t>(offF), len)];
        const int64_t i0 = static_cast<int64_t>(std::floor(offF));
        const double frac = offF - static_cast<double>(i0);
        const double s0 = revBufPriv[wrapIndex(cur + i0, len)];
        const double s1 = revBufPriv[wrapIndex(cur + i0 + 1, len)];
        return s0 + (s1 - s0) * frac;
    };

    const double writeGain = juce::jlimit(0.0, 1.0, 1.0 - smFreezeBlend);

    // One write helper, invoked once per RAM. The private tank and the shared-RAM
    // tank each own their state slots and their own write cursor, so a write in
    // one can never land in the other's memory.
    auto writeLane = [&](std::vector<double>& buf, std::array<size_t, 4>& lastIdx,
                         std::array<double, 4>& lastVal, size_t lane,
                         double offF, double val) noexcept
    {
        if (writeGain <= 1e-6) { lastIdx[lane] = SIZE_MAX; return; }
        const size_t wi = wrapIndex(cur + (exactHwMode ? static_cast<int64_t>(offF) : static_cast<int64_t>(std::llround(offF))), len);
        const double q = quantizeBufSample(val, bitMode);
        auto store = [&](size_t idx, double s) noexcept
        {
            if (writeGain >= 0.999999) buf[idx] = s;
            else buf[idx] += (s - buf[idx]) * writeGain;
        };
        if (!exactHwMode && lastIdx[lane] < len)
        {
            const size_t prev = lastIdx[lane];
            const int64_t fwd = static_cast<int64_t>((wi + len - prev) % len);
            const int64_t bwd = static_cast<int64_t>((prev + len - wi) % len);
            if (fwd > 1 && fwd <= 16)
            {
                const double pv = lastVal[lane];
                for (int64_t k = 1; k < fwd; ++k)
                    store((prev + static_cast<size_t>(k)) % len, pv + (q - pv) * (static_cast<double>(k) / static_cast<double>(fwd)));
            }
            else if (bwd > 1 && bwd <= 16)
            {
                const double pv = lastVal[lane];
                for (int64_t k = 1; k < bwd; ++k)
                    store((prev + len - static_cast<size_t>(k)) % len, pv + (q - pv) * (static_cast<double>(k) / static_cast<double>(bwd)));
            }
        }
        store(wi, q);
        lastIdx[lane] = wi;
        lastVal[lane] = q;
    };

    auto wrLane = [&](size_t lane, double offF, double val) noexcept
    {
        writeLane(revBufPriv, lastWrIdx, lastWrVal, lane, offF, val);
    };

    // Shared-RAM slot write: the hardware tank's own state slot, written at the
    // hardware address. Never blended by the WRAP GLT amount - the amount only
    // crossfades the two tank outputs, so it can never alter a tank's feedback.
    auto wrShared = [&](size_t lane, double offF, double val) noexcept
    {
        writeLane(revBuf, lastWrIdxShrd, lastWrValShrd, lane, offF, val);
    };

    // Single-slot write for the shared APF delay lines (one slot per tick).
    auto wrSharedSlot = [&](double offF, double val) noexcept
    {
        if (writeGain <= 1e-6) return;
        const size_t wi = wrapIndex(cur + (exactHwMode ? static_cast<int64_t>(offF) : static_cast<int64_t>(std::llround(offF))), len);
        const double q = quantizeBufSample(val, bitMode);
        if (writeGain >= 0.999999) revBuf[wi] = q;
        else revBuf[wi] += (q - revBuf[wi]) * writeGain;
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
        else
        {
            const double push = juce::jlimit(0.0, 1.0, decayMacro - 1.0);
            const double baseSign = (vols[7] > 0.0) ? 1.0 : -1.0;
            vWALL = baseSign * std::min(0.94, std::abs(vWALL) + (0.94 - std::abs(vWALL)) * push);
        }
    }
    const double wallLimit = (decayMacro > 1.01) ? 0.94 : 0.88;
    vWALL = juce::jlimit(-wallLimit, wallLimit, vWALL);
    const double vAPF1 = juce::jlimit(0.0, 1.0, vols[8]);
    const double vAPF2 = juce::jlimit(0.0, 1.0, vols[9]);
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
    const double dAPF1   = mapOffF(dApf1F, 0.0); // shared-RAM APF delays (direct knob value)
    const double dAPF2   = mapOffF(dApf2F, 0.0);
    const double dAPF1Priv = mapOffF(curDapf[0], 0.0); // private APF delays (crossfaded state)
    const double dAPF2Priv = mapOffF(curDapf[1], 0.0);
    const double mLSAME  = mapOffF(static_cast<double>(r[psxspu::R_mLSAME]), -1.0);
    const double mRSAME  = mapOffF(static_cast<double>(r[psxspu::R_mRSAME]),  1.0);
    const double mLCOMB1 = mapOffF(static_cast<double>(r[psxspu::R_mLCOMB1]), -1.0);
    const double mRCOMB1 = mapOffF(static_cast<double>(r[psxspu::R_mRCOMB1]),  1.0);
    const double mLCOMB2 = mapOffF(static_cast<double>(r[psxspu::R_mLCOMB2]), -1.0);
    const double mRCOMB2 = mapOffF(static_cast<double>(r[psxspu::R_mRCOMB2]),  1.0);
    const double dLSAME  = mapOffF(static_cast<double>(r[psxspu::R_dLSAME]), -1.0);
    const double dRSAME  = mapOffF(static_cast<double>(r[psxspu::R_dRSAME]),  1.0);
    const double mLDIFF  = mapOffF(static_cast<double>(r[psxspu::R_mLDIFF]), -1.0);
    const double mRDIFF  = mapOffF(static_cast<double>(r[psxspu::R_mRDIFF]),  1.0);
    const double mLCOMB3 = mapOffF(static_cast<double>(r[psxspu::R_mLCOMB3]), -1.0);
    const double mRCOMB3 = mapOffF(static_cast<double>(r[psxspu::R_mRCOMB3]),  1.0);
    const double mLCOMB4 = mapOffF(static_cast<double>(r[psxspu::R_mLCOMB4]), -1.0);
    const double mRCOMB4 = mapOffF(static_cast<double>(r[psxspu::R_mRCOMB4]),  1.0);
    const double dLDIFF  = mapOffF(static_cast<double>(r[psxspu::R_dLDIFF]), -1.0);
    const double dRDIFF  = mapOffF(static_cast<double>(r[psxspu::R_dRDIFF]),  1.0);
    const double mLAPF1  = mapOffF(static_cast<double>(r[psxspu::R_mLAPF1]), -1.0);
    const double mRAPF1  = mapOffF(static_cast<double>(r[psxspu::R_mRAPF1]),  1.0);
    const double mLAPF2  = mapOffF(static_cast<double>(r[psxspu::R_mLAPF2]), -1.0);
    const double mRAPF2  = mapOffF(static_cast<double>(r[psxspu::R_mRAPF2]),  1.0);

    const double xf = juce::jlimit(0.0, 1.0, xfeed);
    const double dryL16 = sanitize(inL) * 32767.0;
    const double dryR16 = sanitize(inR) * 32767.0;
    const double lin = vLIN * (dryL16 * (1.0 - 0.5 * xf) + dryR16 * (0.5 * xf));
    const double rin = vRIN * (dryR16 * (1.0 - 0.5 * xf) + dryL16 * (0.5 * xf));

    // Both tanks run the same four state equations on their own RAM. The shared
    // tank writes the identical hardware addresses, so it is a complete,
    // self-sufficient tank rather than something fed by the private one.
    double lSameOut = 0.0, rSameOut = 0.0, lDiffOut = 0.0, rDiffOut = 0.0;
    if (writeGain > 1e-6)
    {
        const double lSamePrev = rdPriv(mLSAME - 1.0);
        const double rSamePrev = rdPriv(mRSAME - 1.0);
        const double lSameVal = (lin + rdPriv(dLSAME) * vWALL - lSamePrev) * vIIR + lSamePrev;
        const double rSameVal = (rin + rdPriv(dRSAME) * vWALL - rSamePrev) * vIIR + rSamePrev;
        wrLane(0, mLSAME, lSameVal);
        wrLane(1, mRSAME, rSameVal);
        lSameOut = lSameVal;
        rSameOut = rSameVal;

        const double lDiffPrev = rdPriv(mLDIFF - 1.0);
        const double rDiffPrev = rdPriv(mRDIFF - 1.0);
        const double lDiffVal = (lin + rdPriv(dRDIFF) * vWALL - lDiffPrev) * vIIR + lDiffPrev;
        const double rDiffVal = (rin + rdPriv(dLDIFF) * vWALL - rDiffPrev) * vIIR + rDiffPrev;
        wrLane(2, mLDIFF, lDiffVal);
        wrLane(3, mRDIFF, rDiffVal);
        lDiffOut = lDiffVal;
        rDiffOut = rDiffVal;

        const double lSamePrevS = rd(mLSAME - 1.0);
        const double rSamePrevS = rd(mRSAME - 1.0);
        const double lSameValS = (lin + rd(dLSAME) * vWALL - lSamePrevS) * vIIR + lSamePrevS;
        const double rSameValS = (rin + rd(dRSAME) * vWALL - rSamePrevS) * vIIR + rSamePrevS;
        wrShared(0, mLSAME, lSameValS);
        wrShared(1, mRSAME, rSameValS);

        const double lDiffPrevS = rd(mLDIFF - 1.0);
        const double rDiffPrevS = rd(mRDIFF - 1.0);
        const double lDiffValS = (lin + rd(dRDIFF) * vWALL - lDiffPrevS) * vIIR + lDiffPrevS;
        const double rDiffValS = (rin + rd(dLDIFF) * vWALL - rDiffPrevS) * vIIR + rDiffPrevS;
        wrShared(2, mLDIFF, lDiffValS);
        wrShared(3, mRDIFF, rDiffValS);
    }

    if (!combBuf[0].empty())
    {
        if (writeGain >= 0.999999)
        {
            combBuf[0][combPos] = quantizeBufSample(lSameOut, bitMode);
            combBuf[1][combPos] = quantizeBufSample(rSameOut, bitMode);
            combBuf[2][combPos] = quantizeBufSample(lDiffOut, bitMode);
            combBuf[3][combPos] = quantizeBufSample(rDiffOut, bitMode);
        }
        else
        {
            combBuf[0][combPos] = rdPriv(mLSAME);
            combBuf[1][combPos] = rdPriv(mRSAME);
            combBuf[2][combPos] = rdPriv(mLDIFF);
            combBuf[3][combPos] = rdPriv(mRDIFF);
        }
    }

    auto readPrivateApf = [&](size_t lane, double delaySamples) noexcept -> double
    {
        const auto& buf = apfBuf[lane];
        const size_t cap = buf.size();
        const double d = juce::jlimit(1.0, static_cast<double>(cap - 2), delaySamples);
        if (exactHwMode)
            return buf[(apfPos + cap - static_cast<size_t>(std::llround(d))) % cap];
        const size_t i0 = static_cast<size_t>(std::floor(d));
        const double frac = d - static_cast<double>(i0);
        const size_t r0 = (apfPos + cap - i0) % cap;
        const size_t r1 = (r0 + cap - 1) % cap;
        return buf[r0] + (buf[r1] - buf[r0]) * frac;
    };

    const double dAPF1B = mapOffF(tgtDapf[0], 0.0);
    const double dAPF2B = mapOffF(tgtDapf[1], 0.0);
    auto smoothstep = [](double t) noexcept -> double
    {
        t = juce::jlimit(0.0, 1.0, t);
        return t * t * (3.0 - 2.0 * t);
    };
    const double apfMix1 = apfXfadeActive[0] ? smoothstep(apfXfadePos[0]) : 0.0;
    const double apfMix2 = apfXfadeActive[1] ? smoothstep(apfXfadePos[1]) : 0.0;

    auto runPrivateApf = [&](size_t lane, double x, double g, double dA, double dB, double xmix) noexcept -> double
    {
        if ((dA < 1.0 && dB < 1.0) || std::abs(g) < 1e-6)
        {
            apfBuf[lane][apfPos] = quantizeBufSample(x, bitMode);
            return x;
        }
        const double a = (dA < 1.0) ? 0.0 : readPrivateApf(lane, dA);
        const double delayed = (xmix <= 1e-6) ? a : (a + (((dB < 1.0) ? 0.0 : readPrivateApf(lane, dB)) - a) * xmix);
        const double q = quantizeBufSample(x - g * delayed, bitMode);
        apfBuf[lane][apfPos] = q;
        return q * g + delayed;
    };

    auto readComb = [&](size_t lane, double delaySamples) noexcept -> double
    {
        const auto& buf = combBuf[lane];
        const size_t cap = buf.size();
        const double d = juce::jlimit(0.0, static_cast<double>(cap - 2), delaySamples);
        const double nearest = std::round(d);
        if (exactHwMode && std::abs(d - nearest) < 1e-6)
            return buf[(combPos + cap - static_cast<size_t>(nearest)) % cap];
        const size_t i0 = static_cast<size_t>(std::floor(d));
        const double frac = d - static_cast<double>(i0);
        const size_t r0 = (combPos + cap - i0) % cap;
        const size_t r1 = (r0 + cap - 1) % cap;
        return buf[r0] + (buf[r1] - buf[r0]) * frac;
    };

    // Private comb (clean snapshots) and shared-RAM comb run in parallel;
    // WRAP GLT crossfades between their APF outputs below.
    double lCombPriv = 0.0, rCombPriv = 0.0;
    if (!combBuf[0].empty())
    {
        const double vCombs[4] = { vCOMB1, vCOMB2, vCOMB3, vCOMB4 };
        const double factorL = exactHwMode ? 1.0 : std::max(0.15, 1.0 - skew * 0.18);
        const double factorR = exactHwMode ? 1.0 : std::max(0.15, 1.0 + skew * 0.18);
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
            dL = sL * totalScale * factorL;
            dR = sR * totalScale * factorR;
        };

        for (size_t k = 0; k < 4; ++k)
        {
            if (std::abs(vCombs[k]) < 1e-6) continue;
            const size_t laneL = (k < 2) ? 0u : 2u;
            const size_t laneR = (k < 2) ? 1u : 3u;
            double dLA = 0.0, dRA = 0.0;
            combDelaySamples(k, combMs[k], dLA, dRA);
            // Comb time = 0 ms means this comb is OFF: send no signal at all.
            // (A zero-delay read would return the current input = dry leak.)
            double tapL = dLA > 0.0 ? readComb(laneL, dLA) : 0.0;
            double tapR = dRA > 0.0 ? readComb(laneR, dRA) : 0.0;
            if (combXfadeActive[k])
            {
                double dLB = 0.0, dRB = 0.0;
                combDelaySamples(k, tgtComb[k], dLB, dRB);
                const double xm = smoothstep(combXfadePos[k]);
                tapL += ((dLB > 0.0 ? readComb(laneL, dLB) : 0.0) - tapL) * xm;
                tapR += ((dRB > 0.0 ? readComb(laneR, dRB) : 0.0) - tapR) * xm;
            }
            lCombPriv += vCombs[k] * tapL;
            rCombPriv += vCombs[k] * tapR;
        }
    }
    const double lCombShrd = vCOMB1 * rd(mLCOMB1) + vCOMB2 * rd(mLCOMB2) + vCOMB3 * rd(mLCOMB3) + vCOMB4 * rd(mLCOMB4);
    const double rCombShrd = vCOMB1 * rd(mRCOMB1) + vCOMB2 * rd(mRCOMB2) + vCOMB3 * rd(mRCOMB3) + vCOMB4 * rd(mRCOMB4);

    // Private APFs (clean delay lines, crossfaded knob moves) fed by the private comb.
    double lApfPriv = lCombPriv, rApfPriv = rCombPriv;
    if (!apfBuf[0].empty())
    {
        lApfPriv = runPrivateApf(0, lCombPriv, vAPF1, dAPF1Priv, dAPF1B, apfMix1);
        rApfPriv = runPrivateApf(1, rCombPriv, vAPF1, dAPF1Priv, dAPF1B, apfMix1);
        lApfPriv = runPrivateApf(2, lApfPriv, vAPF2, dAPF2Priv, dAPF2B, apfMix2);
        rApfPriv = runPrivateApf(3, rApfPriv, vAPF2, dAPF2Priv, dAPF2B, apfMix2);
    }

    // Shared-RAM APFs (hardware slots in revBuf) fed by the shared comb.
    // At g == 0 this returns the delayed tap, exactly like hardware.
    const double lApf1Del = rd(mLAPF1 - dAPF1);
    const double rApf1Del = rd(mRAPF1 - dAPF1);
    const double lApf1New = lCombShrd - vAPF1 * lApf1Del;
    const double rApf1New = rCombShrd - vAPF1 * rApf1Del;
    wrSharedSlot(mLAPF1, lApf1New);
    wrSharedSlot(mRAPF1, rApf1New);
    const double lApf1Out = quantizeBufSample(lApf1New, bitMode) * vAPF1 + lApf1Del;
    const double rApf1Out = quantizeBufSample(rApf1New, bitMode) * vAPF1 + rApf1Del;

    const double lApf2Del = rd(mLAPF2 - dAPF2);
    const double rApf2Del = rd(mRAPF2 - dAPF2);
    const double lApf2New = lApf1Out - vAPF2 * lApf2Del;
    const double rApf2New = rApf1Out - vAPF2 * rApf2Del;
    wrSharedSlot(mLAPF2, lApf2New);
    wrSharedSlot(mRAPF2, rApf2New);
    const double lApfShrd = quantizeBufSample(lApf2New, bitMode) * vAPF2 + lApf2Del;
    const double rApfShrd = quantizeBufSample(rApf2New, bitMode) * vAPF2 + rApf2Del;

    const double lPrivOut = sanitize(lApfPriv * vLOUT * kInv32k);
    const double rPrivOut = sanitize(rApfPriv * vROUT * kInv32k);
    double lShrdOut = sanitize(lApfShrd * vLOUT * kInv32k);
    double rShrdOut = sanitize(rApfShrd * vROUT * kInv32k);

    // --- WRAP GLT conditioning: applied to the shared-RAM tank ONLY ---------
    // 1) High-frequency control. The shared-RAM topology produces dense,
    //    inharmonic high-frequency content; without control that is harsh and
    //    it is also the part that gets closest to the ceiling. A 2-pole
    //    lowpass glides log-wise from 0.45*revRate (transparent) at 0% to
    //    0.065*revRate at 100%, in step with the amount, so the tone change is
    //    proportional to the knob instead of jumping in above some threshold.
    if (std::abs(wrapLpCoefAmt - wrapAmt) > 1e-4)
    {
        wrapLpCoefAmt = wrapAmt;
        const double hiHz = 0.45 * revRate;
        const double loHz = 0.065 * revRate;
        const double cutoffHz = hiHz * std::pow(loHz / hiHz, juce::jlimit(0.0, 1.0, wrapAmt));
        wrapLpCoef = 1.0 - std::exp(-kTwoPi * cutoffHz / std::max(1.0, revRate));
    }
    wrapLp1L += (lShrdOut - wrapLp1L) * wrapLpCoef;
    wrapLp2L += (wrapLp1L - wrapLp2L) * wrapLpCoef;
    wrapLp1R += (rShrdOut - wrapLp1R) * wrapLpCoef;
    wrapLp2R += (wrapLp1R - wrapLp2R) * wrapLpCoef;
    lShrdOut = wrapLp2L;
    rShrdOut = wrapLp2R;

    // 2) Fixed brickwall on the shared-RAM tank. The ceiling is a constant
    //    (-10.46 dBFS) and never moves with the knob, so there is no threshold
    //    step to jump when the amount is turned down - it is a safety net for
    //    the wrapped tank, not a level control. PeakLimiter has instant attack,
    //    a short hold and a 65 ms release, then hard-clamps as a last resort.
    if (wrapLimRate != revRate)
    {
        wrapLimRate = revRate;
        wrapLimHold = std::max(1, static_cast<int>(std::llround(0.003 * revRate)));
        wrapLimRel = std::exp(-1.0 / std::max(1.0, 0.065 * revRate));
    }
    wrapLimiter.process(lShrdOut, rShrdOut, kWrapCeilingDb, kWrapKneeDb,
                        kWrapCeiling, kWrapKneeStartLin, kWrapCeiling,
                        wrapLimHold, wrapLimRel);

    // 3) Morph. At 0% this is exactly the private tank (bit-identical to the
    //    non-wrapped engine); both tanks are always valid, so the crossfade has
    //    nothing to fade in or clear.
    double rawOutL = lPrivOut + (lShrdOut - lPrivOut) * wrapAmt;
    double rawOutR = rPrivOut + (rShrdOut - rPrivOut) * wrapAmt;
    if (lenDipActive)
    {
        lenDipPhase += 1.0 / std::max(1.0, 0.014 * revRate);
        if (lenDipPhase >= 1.0)
        {
            lenDipPhase = 1.0;
            lenDipActive = false;
        }
        else
        {
            const double dip = 0.5 * (1.0 - std::cos(kPi * lenDipPhase));
            rawOutL *= dip;
            rawOutR *= dip;
        }
    }
    // Tank soft saturation, always on: the wrapped tank is already conditioned
    // above, and there is never an unbounded / raw path to the mix.
    outL = 0.96 * std::tanh(rawOutL / 0.96);
    outR = 0.96 * std::tanh(rawOutR / 0.96);

    if (++revPos >= len) revPos = 0;
    if (!combBuf[0].empty() && ++combPos >= combBuf[0].size()) combPos = 0;
    if (!apfBuf[0].empty() && ++apfPos >= apfBuf[0].size()) apfPos = 0;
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
    if (!outBus || !inBus || !(outBus->isEnabled() && inBus->isEnabled()))
    {
        buffer.clear();
        return;
    }

    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0 || buffer.getNumChannels() <= 0)
        return;

    // Short host buffers (fewer channels than the layout claims) must still
    // render the channels that are present (AGENTS.md §5) — never emit
    // silence, and never let JUCE's getBusBuffer() read past the host
    // buffer's channel array. Address raw channel pointers directly and
    // clamp the working channel count to what is actually in the buffer.
    const int bufCh = buffer.getNumChannels();
    const int inOff = getChannelIndexInProcessBlockBuffer(true, 0, 0);
    const int outOff = getChannelIndexInProcessBlockBuffer(false, 0, 0);
    // The headless partial AudioProcessor can report -1 offsets for a layout
    // it has not fully established; when the process block is an ordinary
    // interleaved main buffer, bus 0 inputs and outputs both start at 0.
    const int mainInOff = (inOff >= 0) ? inOff : 0;
    const int mainOutOff = (outOff >= 0) ? outOff : 0;
    if (mainInOff >= bufCh || mainOutOff >= bufCh)
        return;
    const int numIn = juce::jmin(getChannelCountOfBus(true, 0), juce::jmax(0, bufCh - mainInOff));
    const int numOut = juce::jmin(getChannelCountOfBus(false, 0), juce::jmax(0, bufCh - mainOutOff));
    if (numOut <= 0)
        return;

    for (int ch = mainInOff + numIn; ch < mainOutOff + numOut; ++ch)
        buffer.clear(ch, 0, numSamples);

    const double sr = currentSampleRate;
    const double invN = 1.0 / static_cast<double>(numSamples);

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
    // The shared-RAM wrap morph is retired: WRAP GLT is now its own delay stack.
    const double reqWrapAmt = 0.0;
    const double tGtlFeed = static_cast<double>(pRevWrapGlitch->get());
    const double tGtlTimeMs = static_cast<double>(pGtlTimeMs->get());
    const double tGtlPitchOct = static_cast<double>(pGtlPitchOct->get());
    const bool monoOn = pMonoTv->get();
    const double tMix = static_cast<double>(pMix->get());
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
    if (lowCutOn && lowCutHz != lastLowCutHz)
    {
        lowCutL.setHighPass(lowCutHz, sr);
        lowCutR.setHighPass(lowCutHz, sr);
        lastLowCutHz = lowCutHz;
    }
    if (dampOn && dampingHz != lastDampHz)
    {
        dampL.setLowPass(dampingHz, sr);
        dampR.setLowPass(dampingHz, sr);
        lastDampHz = dampingHz;
    }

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
            smDapf1 = tDapf1;
            smDapf2 = tDapf2;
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

    // WRAP GLT amount is deliberately excluded from modeHash/tank-clear:
    // it morphs continuously (both topologies always run), so dialing it
    // must never fade or clear the tank.
    const uint32_t modeHash = (static_cast<uint32_t>(reqClockMode) & 0x3u)
                            | (reqGauss ? (1u << 7) : 0u)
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

    if (!modeInit || (clearState == 0 && modeFadeState == 0 && lastWetEnv < 1e-5))
    {
        if (modeInit && needTankClear)
            clearReverbBuffersNow();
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

    if (!smoothInit)
    {
        smInL = tInL;
        smInR = tInR;
        smOutL = tOutL;
        smOutR = tOutR;
        smMix = tMix;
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
        smDapf1 = tDapf1;
        smDapf2 = tDapf2;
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
        smMonoBlend = monoOn ? 1.0 : 0.0;
        smEnvBlend = envEnabled ? 1.0 : 0.0;
        smLowCutBlend = lowCutOn ? 1.0 : 0.0;
        smDampBlend = dampOn ? 1.0 : 0.0;
        smPitchRatio = vxPitchToRatio(vxPitchSt);
        smFreezeBlend = reqFreeze ? 1.0 : 0.0;
        apWrapAmt = reqWrapAmt;
        smGtlFeed = tGtlFeed;
        smGtlTimeMs = tGtlTimeMs;
        smGtlPitchOct = tGtlPitchOct;
        smNoiseToRev = reqNToRev ? 1.0 : 0.0;
        smSweepDepth = sweepDepth;
        smRegsVol = targetVols;
        smoothInit = true;
    }

    const double tPitchRatio = vxPitchToRatio(vxPitchSt);
    const double tFreezeBlend = reqFreeze ? 1.0 : 0.0;
    const double tNoiseToRev = reqNToRev ? 1.0 : 0.0;
    const double tMonoBlend = monoOn ? 1.0 : 0.0;
    const double tEnvBlend = envEnabled ? 1.0 : 0.0;
    const double tLowCutBlend = lowCutOn ? 1.0 : 0.0;
    const double tDampBlend = dampOn ? 1.0 : 0.0;

    const double dMix = (tMix - smMix) * invN;
    const double dGain = (tOutGain - smOutGain) * invN;
    const double dAdpcm = (tAdpcmAmt - smAdpcmAmt) * invN;
    const double dNoise = (tNoiseMix - smNoiseMix) * invN;
    const double dPmon = (tPmonAmt - smPmonAmt) * invN;
    const double dPd = (tPreDelayMs - smPreDelayMs) * invN;
    const double dWidth = (tWidth - smWidth) * invN;
    const double dDiff = (tDiffusion - smDiffusion) * invN;
    const double dMod = (tModDepth - smModDepth) * invN;
    const double dGtlFeed = (tGtlFeed - smGtlFeed) * invN;
    const double dGtlTime = (tGtlTimeMs - smGtlTimeMs) * invN;
    const double dGtlPitch = (tGtlPitchOct - smGtlPitchOct) * invN;

    const bool stereo = numOut >= 2;
    T* outDataL = buffer.getWritePointer(mainOutOff);
    T* outDataR = stereo ? buffer.getWritePointer(mainOutOff + 1) : nullptr;
    const T* inDataL = numIn >= 1 ? buffer.getReadPointer(mainInOff) : nullptr;
    const T* inDataR = numIn >= 2 ? buffer.getReadPointer(mainInOff + 1) : inDataL;

    const double spuInc = kSpuRate / sr;
    const double invSr = 1.0 / sr;
    const double grainLen = juce::jlimit(256.0, 2800.0, 0.045 * sr);

    const double gtlMsToSamples = sr * 0.001;
    const double gtlAaCoef = 1.0 - std::exp(-kTwoPi * 0.35);
    auto gtlWrapPhase = [](double ph) noexcept -> double
    {
        if (!(ph >= -1.0e12 && ph <= 1.0e12)) return 0.0;
        return ph - kGtlWindow * std::floor(ph / kGtlWindow);   // wraps either sign
    };
    auto gtlGainAt = [this](double ph) noexcept -> double
    {
        int i = static_cast<int>(ph / kGtlWindow * static_cast<double>(kGtlGainN));
        i = juce::jlimit(0, kGtlGainN - 1, i);
        return gtlGainTable[static_cast<size_t>(i)];
    };
    auto gtlRead = [this](const std::vector<double>& b, double d) noexcept -> double
    {
        const size_t cap = b.size();
        const double dc = juce::jlimit(0.0, static_cast<double>(cap - 2), d);
        const size_t i0 = static_cast<size_t>(dc);
        const double f = dc - static_cast<double>(i0);
        const size_t r0 = (gtlPos + cap - i0) % cap;
        const size_t r1 = (r0 + cap - 1) % cap;
        return b[r0] + (b[r1] - b[r0]) * f;
    };

    double blockPeak = 0.0;
    double preLimitPeak = 0.0;
    double blockMaxGrDb = 0.0;
    double blockCeilLin = kMasterCeilingLin;
    double blockSumSq = 0.0;

    for (int n = 0; n < numSamples; ++n)
    {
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
                smDapf1 = tDapf1;
                smDapf2 = tDapf2;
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
        const size_t ci = static_cast<size_t>(juce::jlimit(0, 2, clockMode));
        const double revRate = (clockMode == 0) ? 22050.0 : (clockMode == 1) ? 11025.0 : sr;
        const double revInc = revRate * invSr;
        const double aaCoef = aaCoefs[ci];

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
        smMix += dMix;
        smOutGain += dGain;
        smGtlFeed += dGtlFeed;
        smGtlTimeMs += dGtlTime;
        smGtlPitchOct += dGtlPitch;
        smAdpcmAmt += dAdpcm;
        smNoiseMix += dNoise;
        smPmonAmt += dPmon;
        smPreDelayMs += dPd;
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
            smDapf1 += (tDapf1 - smDapf1) * apfCoef;
            if (std::abs(tDapf1 - smDapf1) < 1e-3) smDapf1 = tDapf1;
            smDapf2 += (tDapf2 - smDapf2) * apfCoef;
            if (std::abs(tDapf2 - smDapf2) < 1e-3) smDapf2 = tDapf2;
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
        smWidth += dWidth;
        smDiffusion += dDiff;
        smModDepth += dMod;
        smMonoBlend += (tMonoBlend - smMonoBlend) * blendCoef;
        smEnvBlend += (tEnvBlend - smEnvBlend) * blendCoef;
        smLowCutBlend += (tLowCutBlend - smLowCutBlend) * blendCoef;
        smDampBlend += (tDampBlend - smDampBlend) * blendCoef;
        smFreezeBlend += (tFreezeBlend - smFreezeBlend) * freezeCoef;
        if (std::abs(tFreezeBlend - smFreezeBlend) < 1e-4) smFreezeBlend = tFreezeBlend;
        apWrapAmt += (reqWrapAmt - apWrapAmt) * freezeCoef;
        if (std::abs(reqWrapAmt - apWrapAmt) < 1e-4) apWrapAmt = reqWrapAmt;
        smNoiseToRev += (tNoiseToRev - smNoiseToRev) * blendCoef;
        if (std::abs(tNoiseToRev - smNoiseToRev) < 1e-4) smNoiseToRev = tNoiseToRev;
        smSweepDepth += (sweepDepth - smSweepDepth) * blendCoef;
        smPitchRatio += (tPitchRatio - smPitchRatio) * pitchCoef;
        if (std::abs(tPitchRatio - smPitchRatio) < 1e-4) smPitchRatio = tPitchRatio;

        const double rawInL = inDataL ? sanitize(static_cast<double>(inDataL[n])) : 0.0;
        const double rawInR = inDataR ? sanitize(static_cast<double>(inDataR[n])) : rawInL;
        double inL = rawInL * smInL;
        double inR = rawInR * smInR;

        const double absIn = std::max(std::abs(inL), std::abs(inR));
        followEnv += (absIn - followEnv) * (absIn > followEnv ? followAtk : followRel);
        pmonEnv += (absIn - pmonEnv) * (absIn > pmonEnv ? followAtk : followRel);
        envTrigEnv += (absIn - envTrigEnv) * (absIn > envTrigEnv ? followAtk : followRel);
        const bool isTransient = (envRetrigCool <= 0) && (absIn > 0.045) && (absIn > envSlowEnv * 1.65);
        envSlowEnv += (absIn - envSlowEnv) * (absIn > envSlowEnv ? slowAtk : slowRel);
        if (envRetrigCool > 0) --envRetrigCool;
        bool pendingRetrig = false;
        if (isTransient)
        {
            pendingRetrig = true;
            envRetrigCool = retrigCoolSamples;
        }

        if (smAdpcmAmt > 1e-5)
        {
            inL = stepAdpcm(adpcm[0], inL, smAdpcmAmt, adpcmShiftSel);
            inR = stepAdpcm(adpcm[1], inR, smAdpcmAmt, adpcmShiftSel);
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
            const double aGr = adpcmLimiter.process(inL, inR, clampThreshDb, clampKneeDb,
                                                    clampThreshLin, clampKneeStartLin, clampKneeEndLin,
                                                    limHoldSamples, limRelCoef);
            if (aGr > blockMaxGrDb) blockMaxGrDb = aGr;
        }
        else
        {
            adpcmLimiter.releaseOnly(inL, inR, limRelCoef);
        }

        spuPhase += spuInc;
        double envGain = envEnabled ? spuEnv.level : 1.0;
        while (spuPhase >= 1.0)
        {
            spuPhase -= 1.0;
            lastNoise = stepNoise44k(nShift, nStep);
            if (envEnabled)
            {
                const bool trig = envHoldOn || (envTrigEnv > 0.015);
                const bool doRetrig = !envHoldOn && pendingRetrig;
                pendingRetrig = false;
                envGain = spuEnv.step44k(trig, doRetrig, envExpMode, envCoeffs);
            }
        }

        double dryL = inL;
        double dryR = inR;
        if (!pitchBuf[0].empty())
        {
            const size_t pCap = pitchBuf[0].size();
            pitchBuf[0][pitchWritePos] = inL;
            pitchBuf[1][pitchWritePos] = inR;

            const bool gaussEnabled = apGauss;
            const bool unityPitch = (std::abs(smPitchRatio - 1.0) < 1e-4) && (smPmonAmt < 1e-4);

            auto readPitchSample = [&](size_t ch, double delaySamp) noexcept -> double
            {
                const auto& buf = pitchBuf[ch];
                const double d = juce::jlimit(3.0, static_cast<double>(pCap - 4), delaySamp);
                const size_t i0 = static_cast<size_t>(std::floor(d));
                const double frac = d - static_cast<double>(i0);
                if (gaussEnabled)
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

            if (unityPitch)
            {
                if (gaussEnabled)
                {
                    dryL = readPitchSample(0, 4.5);
                    dryR = readPitchSample(1, 4.5);
                }
            }
            else
            {
                const double normFloor = std::max(0.08, pmonEnv);
                double modL = juce::jlimit(-1.0, 1.0, inR / normFloor);
                double modR = juce::jlimit(-1.0, 1.0, inL / normFloor);
                if (smNoiseMix > 0.01)
                {
                    modL = juce::jlimit(-1.0, 1.0, modL * 0.72 + lastNoise * 0.55);
                    modR = juce::jlimit(-1.0, 1.0, modR * 0.72 + lastNoise * 0.55);
                }
                if (apPmonGlitch)
                {
                    modL = static_cast<double>(static_cast<int16_t>(static_cast<int32_t>(std::llround(modL * 32767.0 * 2.4)))) * kInv32k;
                    modR = static_cast<double>(static_cast<int16_t>(static_cast<int32_t>(std::llround(modR * 32767.0 * 2.4)))) * kInv32k;
                }
                const double instRatio = juce::jlimit(0.20, 4.0, smPitchRatio * (1.0 + 0.5 * (modL + modR) * smPmonAmt * 0.70));
                grainPhase += (1.0 - instRatio) / grainLen;
                while (grainPhase >= 1.0) grainPhase -= 1.0;
                while (grainPhase < 0.0)  grainPhase += 1.0;

                const double p0 = grainPhase;
                const double p1 = (p0 >= 0.5) ? (p0 - 0.5) : (p0 + 0.5);
                const double w0 = 0.5 * (1.0 - std::cos(kTwoPi * p0));
                const double w1 = 1.0 - w0;
                const double d0 = 4.0 + p0 * grainLen;
                const double d1 = 4.0 + p1 * grainLen;
                dryL = readPitchSample(0, d0) * w0 + readPitchSample(0, d1) * w1;
                dryR = readPitchSample(1, d0) * w0 + readPitchSample(1, d1) * w1;
            }

            if (++pitchWritePos >= pCap) pitchWritePos = 0;
        }

        double noiseRev = 0.0;
        if (smNoiseMix > 1e-5)
        {
            const double envFollowNorm = juce::jlimit(0.0, 1.0, std::pow(followEnv * 2.2, 1.4));
            const double followGain = (1.0 - nFollow) + nFollow * envFollowNorm;
            const double noiseSig = lastNoise * std::pow(juce::jlimit(0.0, 1.0, smNoiseMix), 1.3) * 0.22 * followGain;
            const double noiseDry = noiseSig * (1.0 - smNoiseToRev);
            noiseRev = noiseSig * smNoiseToRev;
            dryL += noiseDry;
            dryR += noiseDry;
        }

        if (envEnabled || smEnvBlend > 1e-4)
        {
            const double eg = 1.0 + ((envEnabled ? envGain : 1.0) - 1.0) * smEnvBlend;
            dryL *= eg;
            dryR *= eg;
        }

        double revFeedL = dryL + noiseRev;
        double revFeedR = dryR + noiseRev;

        if (!preDelayBufL.empty())
        {
            const size_t pdLen = preDelayBufL.size();
            preDelayBufL[preDelayPos] = revFeedL;
            preDelayBufR[preDelayPos] = revFeedR;
            if (smPreDelayMs > 0.01)
            {
                const double dSamp = juce::jlimit(0.0, static_cast<double>(pdLen - 2), smPreDelayMs * 0.001 * sr);
                const size_t i0 = static_cast<size_t>(dSamp);
                const double frac = dSamp - static_cast<double>(i0);
                const size_t r0 = (preDelayPos + pdLen - i0) % pdLen;
                const size_t r1 = (r0 + pdLen - 1) % pdLen;
                revFeedL = preDelayBufL[r0] + (preDelayBufL[r1] - preDelayBufL[r0]) * frac;
                revFeedR = preDelayBufR[r0] + (preDelayBufR[r1] - preDelayBufR[r0]) * frac;
            }
            if (++preDelayPos >= pdLen) preDelayPos = 0;
        }

        const double tankFade = clearGain * modeGain;
        revFeedL *= tankFade;
        revFeedR *= tankFade;

        double wetL = 0.0;
        double wetR = 0.0;
        // Shared-RAM APFs always take the direct (instant) knob value;
        // the private APFs read the crossfaded curDapf state inside the tick.
        const double activeDapf1 = smDapf1;
        const double activeDapf2 = smDapf2;
        if (clockMode == 2)
        {
            stepReverbTick(revFeedL, revFeedR, apPreset, clockMode, apBitMode,
                           smSizeScale, smDecayMacro, smXfeed, smSkew,
                           apWrapAmt, revRate,
                           activeDapf1, activeDapf2, curComb,
                           smRegsVol, wetL, wetR);
        }
        else
        {
            aaLpL += (revFeedL - aaLpL) * aaCoef;
            aaLpR += (revFeedR - aaLpR) * aaCoef;
            revPhase += revInc;
            while (revPhase >= 1.0)
            {
                revPhase -= 1.0;
                revPrevOutL = revCurOutL;
                revPrevOutR = revCurOutR;
                stepReverbTick(aaLpL, aaLpR, apPreset, clockMode, apBitMode,
                               smSizeScale, smDecayMacro, smXfeed, smSkew,
                               apWrapAmt, revRate,
                               activeDapf1, activeDapf2, curComb,
                               smRegsVol, revCurOutL, revCurOutR);
            }
            wetL = revPrevOutL + (revCurOutL - revPrevOutL) * revPhase;
            wetR = revPrevOutR + (revCurOutR - revPrevOutR) * revPhase;
        }

        {
            const double dOutL = wetL - dcX1L + dcR * dcY1L;
            const double dOutR = wetR - dcX1R + dcR * dcY1R;
            dcX1L = wetL; dcY1L = sanitize(dOutL);
            dcX1R = wetR; dcY1R = sanitize(dOutR);
            wetL = dcY1L * tankFade;
            wetR = dcY1R * tankFade;
        }

        // ---- WRAP GLT: 8-tap octave delay stack, wet path only --------------
        // GTL Feed  = level returning each pass (0 = off, and then this block
        //             is a pure pass-through: bit-identical to the old engine)
        // GTL Time  = spacing between stacked layers, 0-500 ms
        // GTL Pitch = whole octaves added per repeat, -12..+12
        // Weights w_n = (1-g)*g^(n-1) sum to 1-g^8 <= 1, so the stack cannot add
        // gain (AGENTS.md §7). There is no recursion: eight finite taps read the
        // tank wet, so the structure is bounded by construction, and the whole
        // stage sits on the wet path only - the dry signal never passes through
        // it and no other knob changes meaning.
        if (!gtlBufL.empty())
        {
            gtlAaLpL += (wetL - gtlAaLpL) * gtlAaCoef;
            gtlAaLpR += (wetR - gtlAaLpR) * gtlAaCoef;

            const double feed = juce::jlimit(0.0, kGtlMaxFeed, smGtlFeed);
            const double oct = juce::jlimit(-12.0, 12.0, smGtlPitchOct);
            const bool shifting = std::abs(oct) > 1e-9;
            const double tMs = juce::jlimit(0.0, 500.0, smGtlTimeMs);

            // Anti-alias low-pass ahead of the shifter heads, and the DC blocker
            // after them: a pitch shift cannot move DC, so DC would otherwise
            // recirculate at the loop's highest gain.
            gtlBufL[gtlPos] = shifting ? gtlAaLpL : wetL;
            gtlBufR[gtlPos] = shifting ? gtlAaLpR : wetR;

            if (feed > 1e-6)
            {
                double w = 1.0 - feed;
                double accL = 0.0, accR = 0.0;
                for (int n = 0; n < kGtlLayers; ++n)
                {
                    const double dBase = static_cast<double>(n + 1) * tMs * gtlMsToSamples;
                    if (! shifting)
                    {
                        accL += w * gtlRead(gtlBufL, dBase);
                        accR += w * gtlRead(gtlBufR, dBase);
                    }
                    else
                    {
                        const double ratio = std::exp2(static_cast<double>(n + 1) * oct);
                        double& ph = gtlSweep[static_cast<size_t>(n)];
                        // Read index advances by `ratio` per output sample, so the
                        // head's delay offset must move by (1 - ratio): negative for
                        // an upshift, positive for a downshift.
                        ph += (1.0 - ratio);
                        if (!(ph >= -1.0e12 && ph <= 1.0e12)) ph = 0.0;   // magnitude guard, /fp:fast
                        ph -= kGtlWindow * std::floor(ph / kGtlWindow);   // wraps either sign
                        const double phB = gtlWrapPhase(ph + kGtlWindow * 0.5);
                        const double gA = gtlGainAt(ph);
                        accL += w * (gA * gtlRead(gtlBufL, dBase + ph) + (1.0 - gA) * gtlRead(gtlBufL, dBase + phB));
                        accR += w * (gA * gtlRead(gtlBufR, dBase + ph) + (1.0 - gA) * gtlRead(gtlBufR, dBase + phB));
                    }
                    w *= feed;
                }
                // DC blocker after the shifter heads: a transposition cannot move
                // DC, and folded high-ratio content lands at DC, so without this
                // the offset would sit in the wet path at the stack's full weight.
                const double yL = accL - gtlDcX1L + dcR * gtlDcY1L;
                const double yR = accR - gtlDcX1R + dcR * gtlDcY1R;
                gtlDcX1L = accL; gtlDcY1L = sanitize(yL);
                gtlDcX1R = accR; gtlDcY1R = sanitize(yR);
                wetL = 0.98 * std::tanh(gtlDcY1L / 0.98);
                wetR = 0.98 * std::tanh(gtlDcY1R / 0.98);
            }

            if (++gtlPos >= gtlBufL.size()) gtlPos = 0;
        }
        const double absWet = std::max(std::abs(wetL), std::abs(wetR));
        lastWetEnv = absWet > lastWetEnv ? absWet : (lastWetEnv * wetEnvRel);

        if (smDiffusion > 1e-4)
        {
            const double diffAmt = juce::jlimit(0.0, 1.0, smDiffusion);
            const double apfG = 0.50 + 0.22 * diffAmt;
            double dL = wetL;
            double dR = wetR;
            for (size_t i = 0; i < 4; ++i)
            {
                dL = diffL[i].process(dL, apfG);
                dR = diffR[i].process(dR, apfG);
            }
            wetL += (dL - wetL) * diffAmt;
            wetR += (dR - wetR) * diffAmt;
        }

        if (!modBufL.empty() && smModDepth > 1e-4)
        {
            const size_t mLen = modBufL.size();
            modBufL[modPos] = wetL;
            modBufR[modPos] = wetR;
            modPhase += modRateHz * invSr;
            if (modPhase >= 1.0) modPhase -= std::floor(modPhase);
            const double ang = modPhase * kTwoPi;
            const double center = 0.007 * sr;
            const double swing = smModDepth * 0.004 * sr;

            auto readMod = [&](const std::vector<double>& buf, double delaySamp) noexcept -> double
            {
                const double d = juce::jlimit(1.0, static_cast<double>(mLen - 2), delaySamp);
                const size_t i0 = static_cast<size_t>(d);
                const double frac = d - static_cast<double>(i0);
                const size_t r0 = (modPos + mLen - i0) % mLen;
                const size_t r1 = (r0 + mLen - 1) % mLen;
                return buf[r0] + (buf[r1] - buf[r0]) * frac;
            };

            const double blend = std::min(1.0, smModDepth * 1.35);
            wetL += (readMod(modBufL, center + std::sin(ang) * swing) - wetL) * blend;
            wetR += (readMod(modBufR, center + std::cos(ang) * swing) - wetR) * blend;
            if (++modPos >= mLen) modPos = 0;
        }

        if (smLowCutBlend > 1e-4)
        {
            wetL += (lowCutL.process(wetL) - wetL) * smLowCutBlend;
            wetR += (lowCutR.process(wetR) - wetR) * smLowCutBlend;
        }
        if (smDampBlend > 1e-4)
        {
            wetL += (dampL.process(wetL) - wetL) * smDampBlend;
            wetR += (dampR.process(wetR) - wetR) * smDampBlend;
        }
        if (std::abs(smWidth - 1.0) > 1e-4)
        {
            const double mid = 0.5 * (wetL + wetR);
            const double side = 0.5 * (wetL - wetR) * smWidth;
            wetL = mid + side;
            wetR = mid - side;
        }

        double outL = (dryL * (1.0 - smMix) + wetL * smMix) * smOutGain;
        double outR = (dryR * (1.0 - smMix) + wetR * smMix) * smOutGain;

        if (std::abs(smSweepDepth) > 1e-4)
        {
            sweepPhase += (0.15 + std::abs(smSweepDepth) * 3.05) * invSr;
            if (sweepPhase >= 1.0) sweepPhase -= std::floor(sweepPhase);
            const double lfo = std::sin(kTwoPi * sweepPhase);
            if (smSweepDepth > 0.0)
            {
                const double depth = juce::jlimit(0.0, 1.0, smSweepDepth);
                const double pan = 0.5 + 0.5 * depth * lfo;
                const double gL = std::cos(pan * (kPi * 0.5)) * 1.41421356237;
                const double gR = std::sin(pan * (kPi * 0.5)) * 1.41421356237;
                outL *= 1.0 + (gL - 1.0) * depth;
                outR *= 1.0 + (gR - 1.0) * depth;
            }
            else
            {
                const double depth = juce::jlimit(0.0, 1.0, -smSweepDepth);
                outL *= 1.0 - 0.35 * depth * (0.5 - 0.5 * lfo);
                outR *= 1.0 - depth * (1.0 - lfo);
            }
        }

        if (smMonoBlend > 1e-4)
        {
            const double m = 0.5 * (outL + outR);
            outL += (m - outL) * smMonoBlend;
            outR += (m - outR) * smMonoBlend;
        }

        outL *= smOutL;
        outR *= smOutR;

        outL = sanitize(outL);
        outR = sanitize(outR);

        // Stereo-linked envelope brickwall output limiter (-1.0 dBFS safety ceiling, or hard-knee
        // at the user's CLAMP ceiling when lower so no downstream stage can leak a peak past it
        // without double-applying the soft knee already shaped at the ADPCM stage).
        const bool useClampCeil = clampActive && (clampThreshDb < kMasterCeilingDb);
        const double outThreshDb = useClampCeil ? clampThreshDb : kMasterCeilingDb;
        const double outKneeDb = useClampCeil ? 0.0 : kMasterKneeDb;
        const double outThreshLin = useClampCeil ? clampThreshLin : kMasterCeilingLin;
        const double outKneeStartLin = useClampCeil ? clampThreshLin : kMasterKneeStartLin;
        const double outKneeEndLin = useClampCeil ? clampThreshLin : kMasterKneeEndLin;

        const double linkPk = std::max(std::abs(outL), std::abs(outR));
        if (linkPk > preLimitPeak) preLimitPeak = linkPk;
        const double grDb = masterLimiter.process(outL, outR, outThreshDb, outKneeDb,
                                                  outThreshLin, outKneeStartLin, outKneeEndLin,
                                                  limHoldSamples, limRelCoef);
        if (grDb > blockMaxGrDb) blockMaxGrDb = grDb;
        blockCeilLin = std::min(blockCeilLin, outThreshLin);

        outL = juce::jlimit(-outThreshLin, outThreshLin, outL + ditherOffset<T>(fpdL));
        outR = juce::jlimit(-outThreshLin, outThreshLin, outR + ditherOffset<T>(fpdR));

        const double pk = std::max(std::abs(outL), std::abs(outR));
        if (pk > blockPeak) blockPeak = pk;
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
    // IEC 60268-17 VU ballistics (99% step response in 300 ms -> tau = 0.3 / ln(100))
    // calibrated to standard digital mixing reference 0 VU = -18 dBFS RMS.
    // HardwareLookAndFeel::drawVUMeter puts 0 VU at needle = 10^(-3/20) = 0.707946,
    // so 10^((18 - 3) / 20) = 5.623413 maps -18 dBFS RMS directly onto the 0 VU mark.
    // Above 0 VU a soft exponential knee prevents hard pinning at +3 VU (matching XenoKoi).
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

    if (blockMaxGrDb > 0.05 || preLimitPeak >= blockCeilLin * 0.98)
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

        // Top row: 10 named preset LEDs + PANIC (directly on panel, no custom rack)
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

        addLed(proc.allParams[revFreeze],     "FREEZE",   578, 136, 90, 20);

        knob(reg_vIIR,  "TANK TONE",   532, 168, 92, 84, Knob::PointerBrown);
        knob(reg_vWALL, "WALL FB",     630, 168, 92, 84, Knob::PointerBrown);
        // WRAP GLT: GTL on top, TIME and PITCH under it, in a triangle where the
        // single morph knob used to sit.
        knob(revWrapGlitch, "GTL",   752, 134, 56, 60, Knob::SilverRed);
        knob(gtlTimeMs,     "TIME",  722, 192, 56, 60, Knob::PointerIvory);
        knob(gtlPitchOct,   "PITCH", 784, 192, 56, 60, Knob::PointerBlue);
        knob(combTime1, "C1 TIME",     516, 262, 78, 78, Knob::PointerIvory);
        knob(combTime2, "C2 TIME",     597, 262, 78, 78, Knob::PointerIvory);
        knob(combTime3, "C3 TIME",     678, 262, 78, 78, Knob::PointerIvory);
        knob(combTime4, "C4 TIME",     759, 262, 78, 78, Knob::PointerIvory);
        knob(reg_vAPF1, "APF1 FB",     516, 350, 78, 78, Knob::PointerBlack);
        knob(reg_vAPF2, "APF2 FB",     597, 350, 78, 78, Knob::PointerBlack);
        knob(reg_dAPF1, "APF1 TIME",   678, 350, 78, 78, Knob::PointerBlue);
        knob(reg_dAPF2, "APF2 TIME",   759, 350, 78, 78, Knob::PointerBlue);
        knob(revSkew,   "STEREO SKEW", 616, 438, 120, 80, Knob::PointerBrown);
        knob(revXfeed,  "XFEED",       746, 438, 92, 80, Knob::PointerBlue);

        // Column 4: I/O & OUTPUT
        knob(inGainL,  "IN L",     866, 216, 82, 76, Knob::PointerBlue);
        knob(inGainR,  "IN R",     952, 216, 82, 76, Knob::PointerBlue);
        knob(outGainL, "OUT L",    866, 296, 82, 76, Knob::SilverRed);
        knob(outGainR, "OUT R",    952, 296, 82, 76, Knob::SilverRed);
        knob(mix,       "MIX",      860, 378, 88, 94, Knob::FlutedSilver);
        knob(outGain,   "OUT GAIN", 952, 378, 88, 94, Knob::FlutedSilver);
        addLed(proc.allParams[monoTv], "MONO TV", 906, 492, 92, 22);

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

        // Use one uniform vertical mouse-drag throw across every rotary knob (250 px,
        // matching JUCE's built-in Slider default; BasePluginEditor defaults to 130 px).
        // Perceptual feel comes from each parameter's mathematical curve (true log Hz/ms/ratio,
        // console dB taper, semitones), not inconsistent per-knob mouse friction.
        // Visual knob sizes on screen are unchanged.
        for (int i = 0; i < PluginProcessor::numParams; ++i)
            setControlDragSensitivity(*proc.allParams[i], kStandardKnobDragPx);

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
